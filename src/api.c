#include "cyclescript.h"
#include "cy_string.h"
#include "gc.h"
#include "object.h"
#include "table.h"
#include "vm.h"

/* ===================== Sandbox Controls ===================== */

void cy_vm_set_instruction_limit(CyVM* vm, uint64_t limit) {
    if (vm == nullptr) return;
    vm->instruction_limit = limit;
}

void cy_vm_reset_instructions(CyVM* vm) {
    if (vm == nullptr) return;
    vm->instructions_executed = 0;
}

uint64_t cy_vm_get_instructions_executed(const CyVM* vm) {
    return vm != nullptr ? vm->instructions_executed : 0;
}

/* ===================== Global Setters / Getters ===================== */

void cy_vm_set_global_int(CyVM* vm, const char* name, int64_t val) {
    CyString* k = cy_string_from_cstr(vm, name);
    cy_table_set_str(vm, vm->globals, k, cy_int(val));
}

void cy_vm_set_global_float(CyVM* vm, const char* name, double val) {
    CyString* k = cy_string_from_cstr(vm, name);
    cy_table_set_str(vm, vm->globals, k, cy_float(val));
}

void cy_vm_set_global_bool(CyVM* vm, const char* name, bool val) {
    CyString* k = cy_string_from_cstr(vm, name);
    cy_table_set_str(vm, vm->globals, k, cy_bool(val));
}

void cy_vm_set_global_string(CyVM* vm, const char* name, const char* str) {
    bool prev = vm->gc_inhibited;
    vm->gc_inhibited = true;
    CyString* k = cy_string_from_cstr(vm, name);
    CyString* v = cy_string_from_cstr(vm, str != nullptr ? str : "");
    cy_table_set_str(vm, vm->globals, k, cy_obj_val((CyObj*)v));
    vm->gc_inhibited = prev;
}

static CyValue lookup_global_const(const CyVM* vm, const char* name) {
    if (vm == nullptr || name == nullptr || vm->globals == nullptr) return cy_nil();
    /* Linear search in hash part by string content without allocating a new CyString */
    size_t len = strlen(name);
    uint32_t h = cy_hash_bytes(name, len);
    const CyTable* g = vm->globals;
    if (g->hash_cap == 0) return cy_nil();
    uint32_t mask = g->hash_cap - 1u;
    uint32_t idx  = h & mask;
    for (;;) {
        const CyTableEntry* e = &g->entries[idx];
        if (e->key.type == CY_VAL_NIL) {
            if (!e->tombstone) return cy_nil();
        } else if (e->key.type == CY_VAL_OBJ && e->key.as.obj->type == CY_OBJ_STRING) {
            const CyString* ks = (const CyString*)e->key.as.obj;
            if (ks->hash == h && ks->length == len &&
                (len == 0 || memcmp(ks->chars, name, len) == 0)) {
                return e->value;
            }
        }
        idx = (idx + 1u) & mask;
    }
}

bool cy_vm_get_global_int(const CyVM* vm, const char* name, int64_t* out) {
    CyValue v = lookup_global_const(vm, name);
    if (v.type == CY_VAL_INT) {
        if (out != nullptr) *out = v.as.integer;
        return true;
    }
    return false;
}

bool cy_vm_get_global_float(const CyVM* vm, const char* name, double* out) {
    CyValue v = lookup_global_const(vm, name);
    if (v.type == CY_VAL_FLOAT) {
        if (out != nullptr) *out = v.as.number;
        return true;
    }
    if (v.type == CY_VAL_INT) {
        if (out != nullptr) *out = (double)v.as.integer;
        return true;
    }
    return false;
}

bool cy_vm_get_global_bool(const CyVM* vm, const char* name, bool* out) {
    CyValue v = lookup_global_const(vm, name);
    if (v.type == CY_VAL_BOOL) {
        if (out != nullptr) *out = v.as.boolean;
        return true;
    }
    return false;
}

bool cy_vm_get_global_string(const CyVM* vm, const char* name, const char** out_str, size_t* out_len) {
    CyValue v = lookup_global_const(vm, name);
    if (v.type == CY_VAL_OBJ && v.as.obj->type == CY_OBJ_STRING) {
        const CyString* s = (const CyString*)v.as.obj;
        if (out_str != nullptr) *out_str = s->chars;
        if (out_len != nullptr) *out_len = s->length;
        return true;
    }
    return false;
}

/* ===================== Host Native Function Trampoline ===================== */

#define CY_MAX_HOST_FNS 128

typedef struct CyHostFnSlot {
    CyVM*      vm;
    CyString*  name;
    CyHostFunc fn;
} CyHostFnSlot;

/* Lightweight per-registration trampoline table (maps native name -> host callback) */
static CyHostFnSlot g_host_fns[CY_MAX_HOST_FNS];
static size_t       g_host_fn_count = 0;

static CyCVal val_to_cval(CyValue v) {
    switch (v.type) {
        case CY_VAL_NIL:   return cy_cval_nil();
        case CY_VAL_BOOL:  return cy_cval_bool(v.as.boolean);
        case CY_VAL_INT:   return cy_cval_int(v.as.integer);
        case CY_VAL_FLOAT: return cy_cval_float(v.as.number);
        case CY_VAL_OBJ:
            if (v.as.obj->type == CY_OBJ_STRING) {
                return cy_cval_string(((const CyString*)v.as.obj)->chars);
            }
            return cy_cval_nil();
    }
    return cy_cval_nil();
}

static CyValue cval_to_val(CyVM* vm, CyCVal cv) {
    switch (cv.kind) {
        case CY_CVAL_NIL:    return cy_nil();
        case CY_CVAL_BOOL:   return cy_bool(cv.as.boolean);
        case CY_CVAL_INT:    return cy_int(cv.as.integer);
        case CY_CVAL_FLOAT:  return cy_float(cv.as.number);
        case CY_CVAL_STRING: return cy_obj_val((CyObj*)cy_string_from_cstr(vm, cv.as.string ? cv.as.string : ""));
    }
    return cy_nil();
}

static enum CyStatus host_fn_trampoline(CyVM* vm, uint8_t argc, CyValue* argv,
                                        CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    /* Identify which registered host function is currently in the caller's callee slot */
    CyHostFunc fn = nullptr;
    if (vm->frame_count > 0) {
        const CyCallFrame* f = &vm->frames[vm->frame_count - 1];
        uint32_t ins = f->closure->proto->code[f->pc - 1u];
        CyValue callee = vm->stack[f->base + cy_get_a(ins)];
        if (callee.type == CY_VAL_OBJ && callee.as.obj->type == CY_OBJ_NATIVE) {
            CyString* fname = ((const CyNativeFn*)callee.as.obj)->name;
            for (size_t i = g_host_fn_count; i > 0; i--) {
                if (g_host_fns[i - 1].vm == vm && g_host_fns[i - 1].name == fname) {
                    fn = g_host_fns[i - 1].fn;
                    break;
                }
            }
        }
    }
    if (fn == nullptr) {
        return cy_vm_error(vm, 0, "unregistered host function");
    }

    CyCVal cargs[32];
    int n = argc < 32 ? (int)argc : 32;
    for (int i = 0; i < n; i++) {
        cargs[i] = val_to_cval(argv[i]);
    }
    CyCVal cret = cy_cval_nil();
    int rc = fn(vm, n, cargs, &cret);
    if (rc < 0) {
        return cy_vm_error(vm, 0, "host function returned error");
    }
    if (rc > 0 && max_ret >= 1) {
        out_ret[0] = cval_to_val(vm, cret);
        *out_count = 1;
    } else {
        *out_count = 0;
    }
    return CY_OK;
}

void cy_vm_register_fn(CyVM* vm, const char* name, CyHostFunc fn) {
    if (vm == nullptr || name == nullptr || fn == nullptr) return;
    bool prev = vm->gc_inhibited;
    vm->gc_inhibited = true;

    CyString* s = cy_string_from_cstr(vm, name);
    /* Update existing slot for (vm, name) or append new */
    bool updated = false;
    for (size_t i = 0; i < g_host_fn_count; i++) {
        if (g_host_fns[i].vm == vm && g_host_fns[i].name == s) {
            g_host_fns[i].fn = fn;
            updated = true;
            break;
        }
    }
    if (!updated && g_host_fn_count < CY_MAX_HOST_FNS) {
        g_host_fns[g_host_fn_count++] = (CyHostFnSlot){ .vm = vm, .name = s, .fn = fn };
    }

    CyNativeFn* nf = cy_native_new(vm, s, host_fn_trampoline);
    cy_table_set_str(vm, vm->globals, s, cy_obj_val((CyObj*)nf));
    vm->gc_inhibited = prev;
}
