#include "cy_string.h"

#define CY_INTERN_TOMBSTONE ((CyString*)(uintptr_t)1)
#define CY_INTERN_INIT_CAP  64u

static void intern_resize(CyVM* vm, uint32_t new_cap) {
    CyString** new_buckets = (CyString**)cy_realloc_raw(
        vm, nullptr, 0, sizeof(CyString*) * new_cap);
    memset(new_buckets, 0, sizeof(CyString*) * new_cap);

    uint32_t mask = new_cap - 1u;
    uint32_t new_count = 0;

    for (uint32_t i = 0; i < vm->intern_cap; i++) {
        CyString* s = vm->intern_buckets[i];
        if (s == nullptr || s == CY_INTERN_TOMBSTONE) continue;
        uint32_t idx = s->hash & mask;
        while (new_buckets[idx] != nullptr) {
            idx = (idx + 1u) & mask;
        }
        new_buckets[idx] = s;
        new_count++;
    }

    if (vm->intern_buckets != nullptr) {
        cy_realloc_raw(vm, vm->intern_buckets,
                       sizeof(CyString*) * vm->intern_cap, 0);
    }
    vm->intern_buckets = new_buckets;
    vm->intern_cap     = new_cap;
    vm->intern_count   = new_count;
}

static CyString* intern_find(const CyVM* vm, const char* chars, size_t len, uint32_t hash) {
    if (vm->intern_cap == 0) return nullptr;
    uint32_t mask = vm->intern_cap - 1u;
    uint32_t idx  = hash & mask;

    for (;;) {
        CyString* s = vm->intern_buckets[idx];
        if (s == nullptr) {
            return nullptr;
        }
        if (s != CY_INTERN_TOMBSTONE &&
            s->hash == hash &&
            s->length == len &&
            (len == 0 || memcmp(s->chars, chars, len) == 0)) {
            return s;
        }
        idx = (idx + 1u) & mask;
    }
}

static void intern_insert(CyVM* vm, CyString* str) {
    if (vm->intern_cap == 0 || (vm->intern_count + 1u) * 4u >= vm->intern_cap * 3u) {
        uint32_t next_cap = vm->intern_cap == 0 ? CY_INTERN_INIT_CAP : vm->intern_cap * 2u;
        intern_resize(vm, next_cap);
    }

    uint32_t mask = vm->intern_cap - 1u;
    uint32_t idx  = str->hash & mask;
    for (;;) {
        CyString* slot = vm->intern_buckets[idx];
        if (slot == nullptr || slot == CY_INTERN_TOMBSTONE) {
            vm->intern_buckets[idx] = str;
            if (slot == nullptr) {
                vm->intern_count++;
            }
            return;
        }
        idx = (idx + 1u) & mask;
    }
}

CyString* cy_string_copy(CyVM* vm, const char* chars, size_t length) {
    uint32_t hash = cy_hash_bytes(chars, length);
    CyString* existing = intern_find(vm, chars, length, hash);
    if (existing != nullptr) {
        /* If an incremental sweep is in progress and this string was about to be swept,
           resurrect it into the current white color so it stays alive! */
        if (vm->gc_state == CY_GC_SWEEP && existing->header.gc_color == vm->sweep_white) {
            existing->header.gc_color = vm->current_white;
        }
        return existing;
    }

    size_t alloc_size = sizeof(CyString) + length + 1u;
    CyString* str = (CyString*)cy_gc_alloc_obj(vm, alloc_size, CY_OBJ_STRING);
    str->length = (uint32_t)length;
    str->hash   = hash;
    if (length > 0) {
        memcpy(str->chars, chars, length);
    }
    str->chars[length] = '\0';

    /* Protect newly created string while potentially resizing intern table */
    bool prev_inhibit = vm->gc_inhibited;
    vm->gc_inhibited = true;
    intern_insert(vm, str);
    vm->gc_inhibited = prev_inhibit;

    return str;
}

CyString* cy_string_from_cstr(CyVM* vm, const char* cstr) {
    return cy_string_copy(vm, cstr, strlen(cstr));
}

void cy_string_sweep_intern_table(CyVM* vm, enum CyGCColor dead_white) {
    for (uint32_t i = 0; i < vm->intern_cap; i++) {
        CyString* s = vm->intern_buckets[i];
        if (s != nullptr && s != CY_INTERN_TOMBSTONE && s->header.gc_color == dead_white) {
            vm->intern_buckets[i] = CY_INTERN_TOMBSTONE;
        }
    }
}
