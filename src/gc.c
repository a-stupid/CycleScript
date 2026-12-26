#include "gc.h"
#include "cy_string.h"
#include "object.h"
#include "table.h"

#include <time.h>

static const size_t CY_GC_INITIAL_THRESHOLD = 16 * 1024;
static const size_t CY_GC_MIN_THRESHOLD     = 8 * 1024;
static const size_t CY_GC_DEFAULT_STEP_WORK = 16;

static inline enum CyGCColor other_white(enum CyGCColor w) {
    return (w == CY_GC_WHITE0) ? CY_GC_WHITE1 : CY_GC_WHITE0;
}

static inline bool is_white(const CyObj* obj) {
    return obj->gc_color == CY_GC_WHITE0 || obj->gc_color == CY_GC_WHITE1;
}

static void gray_push(CyVM* vm, CyObj* obj) {
    if (vm->gray_count == vm->gray_cap) {
        size_t new_cap = vm->gray_cap == 0 ? 64 : vm->gray_cap * 2;
        vm->gray_stack = (CyObj**)realloc(vm->gray_stack, sizeof(CyObj*) * new_cap);
        if (vm->gray_stack == nullptr) abort();
        vm->gray_cap = new_cap;
    }
    vm->gray_stack[vm->gray_count++] = obj;
}

static void gray_again_push(CyVM* vm, CyObj* obj) {
    if (vm->gray_again_count == vm->gray_again_cap) {
        size_t new_cap = vm->gray_again_cap == 0 ? 32 : vm->gray_again_cap * 2;
        vm->gray_again = (CyObj**)realloc(vm->gray_again, sizeof(CyObj*) * new_cap);
        if (vm->gray_again == nullptr) abort();
        vm->gray_again_cap = new_cap;
    }
    vm->gray_again[vm->gray_again_count++] = obj;
}

void* cy_realloc_raw(CyVM* vm, void* ptr, size_t old_size, size_t new_size) {
    if (new_size > old_size) {
        size_t delta = new_size - old_size;
        vm->bytes_allocated += delta;
        vm->gc_debt += (int64_t)delta;
    } else {
        size_t delta = old_size - new_size;
        vm->bytes_allocated = (vm->bytes_allocated >= delta) ? (vm->bytes_allocated - delta) : 0;
    }

    if (!vm->gc_inhibited && new_size > old_size) {
        if (vm->gc_state == CY_GC_PAUSE && vm->bytes_allocated >= vm->next_gc_threshold) {
            cy_gc_step(vm, CY_GC_DEFAULT_STEP_WORK);
        } else if (vm->gc_state != CY_GC_PAUSE && vm->gc_debt >= 1024) {
            cy_gc_step(vm, CY_GC_DEFAULT_STEP_WORK);
        }
    }

    if (new_size == 0) {
        free(ptr);
        return nullptr;
    }
    void* res = realloc(ptr, new_size);
    if (res == nullptr) {
        /* Last-ditch full GC attempt before giving up */
        if (!vm->gc_inhibited) {
            cy_gc_collect_full(vm);
            res = realloc(ptr, new_size);
        }
        if (res == nullptr) abort();
    }
    return res;
}

CyObj* cy_gc_alloc_obj(CyVM* vm, size_t size, enum CyObjType type) {
    CyObj* obj = (CyObj*)cy_realloc_raw(vm, nullptr, 0, size);
    obj->type     = type;
    obj->gc_color = vm->current_white;
    obj->gc_flags = 0;

    obj->next   = vm->objects;
    vm->objects = obj;
    vm->total_objects++;

    /* If an incremental sweep is currently positioned at the head (&vm->objects),
       skip past the newly allocated object (it already has the new current_white). */
    if (vm->gc_state == CY_GC_SWEEP && vm->sweep_cursor == &vm->objects) {
        vm->sweep_cursor = &obj->next;
    }
    return obj;
}

void cy_gc_mark_obj(CyVM* vm, CyObj* obj) {
    if (obj == nullptr) return;
    if (!is_white(obj)) return;

    /* Strings have no outgoing references: mark directly BLACK */
    if (obj->type == CY_OBJ_STRING) {
        obj->gc_color = CY_GC_BLACK;
        return;
    }

    obj->gc_color = CY_GC_GRAY;
    gray_push(vm, obj);
}

void cy_gc_mark_val(CyVM* vm, CyValue val) {
    if (val.type == CY_VAL_OBJ) {
        cy_gc_mark_obj(vm, val.as.obj);
    }
}

void cy_gc_barrier_back(CyVM* vm, CyObj* parent, CyValue child_val) {
    if (child_val.type != CY_VAL_OBJ || child_val.as.obj == nullptr) return;
    if (parent->gc_color == CY_GC_BLACK && is_white(child_val.as.obj)) {
        parent->gc_color = CY_GC_GRAY;
        gray_again_push(vm, parent);
    }
}

void cy_gc_barrier_fwd(CyVM* vm, CyObj* parent, CyObj* child) {
    if (child == nullptr) return;
    if (parent->gc_color == CY_GC_BLACK && is_white(child)) {
        if (vm->gc_state == CY_GC_PROPAGATE || vm->gc_state == CY_GC_ATOMIC) {
            cy_gc_mark_obj(vm, child);
        } else {
            /* During SWEEP/PAUSE, simply make parent current_white to avoid redundant barriers */
            parent->gc_color = vm->current_white;
        }
    }
}

static void blacken_object(CyVM* vm, CyObj* obj) {
    obj->gc_color = CY_GC_BLACK;
    switch (obj->type) {
        case CY_OBJ_STRING:
            break;
        case CY_OBJ_TABLE:
            cy_table_trace(vm, (CyTable*)obj);
            break;
        case CY_OBJ_PROTO:
            cy_proto_trace(vm, (CyProto*)obj);
            break;
        case CY_OBJ_CLOSURE:
            cy_closure_trace(vm, (CyClosure*)obj);
            break;
        case CY_OBJ_UPVALUE:
            cy_upvalue_trace(vm, (CyUpvalue*)obj);
            break;
        case CY_OBJ_NATIVE:
            cy_native_trace(vm, (CyNativeFn*)obj);
            break;
    }
}

static void free_object(CyVM* vm, CyObj* obj) {
    vm->total_objects--;
    switch (obj->type) {
        case CY_OBJ_STRING: {
            CyString* s = (CyString*)obj;
            cy_realloc_raw(vm, s, sizeof(CyString) + s->length + 1u, 0);
            break;
        }
        case CY_OBJ_TABLE: {
            CyTable* t = (CyTable*)obj;
            cy_table_free_buffers(vm, t);
            cy_realloc_raw(vm, t, sizeof(CyTable), 0);
            break;
        }
        case CY_OBJ_PROTO: {
            CyProto* p = (CyProto*)obj;
            cy_proto_free_buffers(vm, p);
            cy_realloc_raw(vm, p, sizeof(CyProto), 0);
            break;
        }
        case CY_OBJ_CLOSURE: {
            CyClosure* cl = (CyClosure*)obj;
            cy_closure_free_buffers(vm, cl);
            cy_realloc_raw(vm, cl, sizeof(CyClosure), 0);
            break;
        }
        case CY_OBJ_UPVALUE:
            cy_realloc_raw(vm, obj, sizeof(CyUpvalue), 0);
            break;
        case CY_OBJ_NATIVE:
            cy_realloc_raw(vm, obj, sizeof(CyNativeFn), 0);
            break;
    }
}

static void mark_roots(CyVM* vm) {
    if (vm->globals != nullptr) {
        cy_gc_mark_obj(vm, (CyObj*)vm->globals);
    }
    if (vm->modules != nullptr) {
        cy_gc_mark_obj(vm, (CyObj*)vm->modules);
    }
    if (vm->current_exports != nullptr) {
        cy_gc_mark_obj(vm, (CyObj*)vm->current_exports);
    }
    for (uint32_t i = 0; i < vm->stack_top; i++) {
        cy_gc_mark_val(vm, vm->stack[i]);
    }
    for (uint32_t i = 0; i < vm->frame_count; i++) {
        if (vm->frames[i].closure != nullptr) {
            cy_gc_mark_obj(vm, (CyObj*)vm->frames[i].closure);
        }
    }
    for (CyUpvalue* uv = vm->open_upvalues; uv != nullptr; uv = uv->next_open) {
        cy_gc_mark_obj(vm, (CyObj*)uv);
    }
    cy_gc_mark_val(vm, vm->error_obj);
    for (size_t i = 0; i < vm->root_count; i++) {
        cy_gc_mark_val(vm, vm->roots[i]);
    }
}

static void atomic_phase(CyVM* vm) {
    /* Re-mark roots and drain gray_again (tables dirtied via backward write barrier) */
    mark_roots(vm);

    for (size_t i = 0; i < vm->gray_again_count; i++) {
        CyObj* obj = vm->gray_again[i];
        if (obj->gc_color == CY_GC_GRAY) {
            blacken_object(vm, obj);
        }
    }
    vm->gray_again_count = 0;

    /* Drain any newly discovered gray objects */
    while (vm->gray_count > 0) {
        CyObj* obj = vm->gray_stack[--vm->gray_count];
        blacken_object(vm, obj);
    }

    /* Dead white is the white of the cycle we just finished marking */
    enum CyGCColor dead_white = vm->current_white;
    cy_string_sweep_intern_table(vm, dead_white);

    /* Flip current_white BEFORE sweep so newly allocated objects survive */
    vm->sweep_white   = dead_white;
    vm->current_white = other_white(dead_white);
    vm->sweep_cursor  = &vm->objects;
    vm->gc_state      = CY_GC_SWEEP;
}

void cy_gc_step(CyVM* vm, size_t work_budget) {
    if (vm->gc_inhibited) return;
    vm->gc_inhibited = true;
    vm->gc_steps_executed++;

    size_t work_done = 0;
    if (work_budget == 0) work_budget = 1;

    switch (vm->gc_state) {
        case CY_GC_PAUSE:
            vm->gc_state = CY_GC_MARK_ROOTS;
            [[fallthrough]];

        case CY_GC_MARK_ROOTS:
            mark_roots(vm);
            vm->gc_state = CY_GC_PROPAGATE;
            work_done++;
            break;

        case CY_GC_PROPAGATE:
            while (work_done < work_budget && vm->gray_count > 0) {
                CyObj* obj = vm->gray_stack[--vm->gray_count];
                blacken_object(vm, obj);
                work_done++;
            }
            if (vm->gray_count == 0) {
                vm->gc_state = CY_GC_ATOMIC;
            }
            break;

        case CY_GC_ATOMIC:
            atomic_phase(vm);
            work_done++;
            break;

        case CY_GC_SWEEP: {
            while (work_done < work_budget && *vm->sweep_cursor != nullptr) {
                CyObj* obj = *vm->sweep_cursor;
                if (obj->gc_color == vm->sweep_white) {
                    /* Unlink and free dead object */
                    *vm->sweep_cursor = obj->next;
                    free_object(vm, obj);
                } else {
                    /* Live object: reset color to current_white for next cycle */
                    obj->gc_color = vm->current_white;
                    vm->sweep_cursor = &obj->next;
                }
                work_done++;
            }
            if (*vm->sweep_cursor == nullptr) {
                vm->gc_state = CY_GC_PAUSE;
                vm->gc_cycles_completed++;
                size_t next = vm->bytes_allocated * 2;
                vm->next_gc_threshold = (next < CY_GC_MIN_THRESHOLD) ? CY_GC_MIN_THRESHOLD : next;
                vm->gc_debt = 0;
            }
            break;
        }
    }

    if (vm->gc_debt > 0) {
        int64_t relief = (int64_t)(work_done * 128u);
        vm->gc_debt = (vm->gc_debt > relief) ? (vm->gc_debt - relief) : 0;
    }

    vm->gc_inhibited = false;
}

void cy_gc_collect_full(CyVM* vm) {
    bool prev = vm->gc_inhibited;
    vm->gc_inhibited = false;

    /* If already mid-cycle, finish it; if paused, run a complete cycle */
    if (vm->gc_state == CY_GC_PAUSE) {
        cy_gc_step(vm, 64);
    }
    while (vm->gc_state != CY_GC_PAUSE) {
        cy_gc_step(vm, 256);
    }

    vm->gc_inhibited = prev;
}

static uint64_t now_microseconds(void) {
    struct timespec ts;
    if (timespec_get(&ts, TIME_UTC) != TIME_UTC) return 0;
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)(ts.tv_nsec / 1000);
}

size_t cy_gc_step_budget(CyVM* vm, uint64_t max_microseconds) {
    if (vm == nullptr || vm->gc_inhibited) return 0;
    uint64_t start = now_microseconds();
    size_t steps = 0;

    /* If paused and below threshold, nothing to do */
    if (vm->gc_state == CY_GC_PAUSE && vm->bytes_allocated < vm->next_gc_threshold) {
        return 0;
    }

    do {
        cy_gc_step(vm, 8);
        steps++;
        if (vm->gc_state == CY_GC_PAUSE) break;
    } while ((now_microseconds() - start) < max_microseconds);

    return steps;
}

CyGCStats cy_gc_get_stats(const CyVM* vm) {
    return (CyGCStats){
        .bytes_allocated     = vm->bytes_allocated,
        .next_gc_threshold   = vm->next_gc_threshold,
        .total_objects       = vm->total_objects,
        .gc_cycles_completed = vm->gc_cycles_completed,
        .gc_steps_executed   = vm->gc_steps_executed,
    };
}

void cy_vm_push_root(CyVM* vm, CyValue val) {
    if (vm->root_count == vm->root_cap) {
        size_t new_cap = vm->root_cap == 0 ? 32 : vm->root_cap * 2;
        vm->roots = (CyValue*)realloc(vm->roots, sizeof(CyValue) * new_cap);
        if (vm->roots == nullptr) abort();
        vm->root_cap = new_cap;
    }
    vm->roots[vm->root_count++] = val;
}

void cy_vm_pop_root(CyVM* vm) {
    assert(vm->root_count > 0);
    vm->root_count--;
}

CyVM* cy_vm_new(void) {
    CyVM* vm = (CyVM*)calloc(1, sizeof(CyVM));
    if (vm == nullptr) return nullptr;

    vm->stack  = (CyValue*)calloc(CY_MAX_STACK, sizeof(CyValue));
    vm->frames = (CyCallFrame*)calloc(CY_MAX_FRAMES, sizeof(CyCallFrame));
    if (vm->stack == nullptr || vm->frames == nullptr) {
        free(vm->stack);
        free(vm->frames);
        free(vm);
        return nullptr;
    }

    vm->gc_state          = CY_GC_PAUSE;
    vm->current_white     = CY_GC_WHITE0;
    vm->sweep_white       = CY_GC_WHITE1;
    vm->next_gc_threshold = CY_GC_INITIAL_THRESHOLD;
    vm->error_obj         = cy_nil();

    vm->gc_inhibited = true;
    vm->globals         = cy_table_new(vm);
    vm->modules         = cy_table_new(vm);
    vm->current_exports = vm->globals;
    snprintf(vm->module_base_dir, sizeof(vm->module_base_dir), ".");
    vm->gc_inhibited = false;

    extern void cy_vm_register_builtins(CyVM* vm);
    cy_vm_register_builtins(vm);
    vm->gc_debt = 0;

    return vm;
}

void cy_vm_free(CyVM* vm) {
    if (vm == nullptr) return;
    vm->gc_inhibited = true;

    CyObj* obj = vm->objects;
    while (obj != nullptr) {
        CyObj* next = obj->next;
        free_object(vm, obj);
        obj = next;
    }
    vm->objects = nullptr;

    free(vm->stack);
    free(vm->frames);
    free(vm->intern_buckets);
    free(vm->gray_stack);
    free(vm->gray_again);
    free(vm->roots);
    free(vm);
}
