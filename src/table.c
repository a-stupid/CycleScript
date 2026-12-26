#include "table.h"

#include <math.h>

static const uint32_t CY_TABLE_HASH_INIT_CAP  = 8u;
static const uint32_t CY_TABLE_ARRAY_INIT_CAP = 8u;

/* Normalize exact-integer float keys (e.g. 2.0 -> 2) for consistent array/hash lookup */
static CyValue normalize_key(CyValue key) {
    if (key.type == CY_VAL_FLOAT) {
        double d = key.as.number;
        if (!isnan(d) && !isinf(d) &&
            d >= -9223372036854775808.0 && d < 9223372036854775808.0) {
            int64_t i = (int64_t)d;
            if ((double)i == d) {
                return cy_int(i);
            }
        }
    }
    return key;
}

static void array_grow(CyVM* vm, CyTable* t, uint32_t min_cap) {
    uint32_t old_cap = t->array_cap;
    uint32_t new_cap = old_cap == 0 ? CY_TABLE_ARRAY_INIT_CAP : old_cap;
    while (new_cap < min_cap) {
        new_cap *= 2u;
    }

    bool prev = vm->gc_inhibited;
    vm->gc_inhibited = true;

    CyValue* new_arr = (CyValue*)cy_realloc_raw(
        vm, t->array,
        sizeof(CyValue) * old_cap,
        sizeof(CyValue) * new_cap);

    for (uint32_t i = old_cap; i < new_cap; i++) {
        new_arr[i] = cy_nil();
    }

    t->array     = new_arr;
    t->array_cap = new_cap;

    /* Migrate any sparse integer keys in [old_cap, new_cap) from Hash Part into Array Part */
    if (t->hash_cap > 0 && t->hash_live > 0) {
        for (uint32_t i = 0; i < t->hash_cap; i++) {
            CyTableEntry* e = &t->entries[i];
            if (e->key.type == CY_VAL_INT && e->key.as.integer >= (int64_t)old_cap &&
                (uint64_t)e->key.as.integer < new_cap) {
                t->array[(uint32_t)e->key.as.integer] = e->value;
                e->key       = cy_nil();
                e->value     = cy_nil();
                e->tombstone = true;
                t->hash_live--;
            }
        }
    }

    vm->gc_inhibited = prev;
}

static CyTableEntry* hash_find_entry(CyTableEntry* entries, uint32_t cap, CyValue key, uint32_t hash) {
    uint32_t mask = cap - 1u;
    uint32_t idx  = hash & mask;
    CyTableEntry* first_tombstone = nullptr;

    for (;;) {
        CyTableEntry* e = &entries[idx];
        if (e->key.type == CY_VAL_NIL) {
            if (!e->tombstone) {
                return first_tombstone != nullptr ? first_tombstone : e;
            }
            if (first_tombstone == nullptr) {
                first_tombstone = e;
            }
        } else if (cy_val_equal(e->key, key)) {
            return e;
        }
        idx = (idx + 1u) & mask;
    }
}

static void hash_resize(CyVM* vm, CyTable* t, uint32_t new_cap) {
    bool prev = vm->gc_inhibited;
    vm->gc_inhibited = true;

    CyTableEntry* new_entries = (CyTableEntry*)cy_realloc_raw(
        vm, nullptr, 0, sizeof(CyTableEntry) * new_cap);
    for (uint32_t i = 0; i < new_cap; i++) {
        new_entries[i].key       = cy_nil();
        new_entries[i].value     = cy_nil();
        new_entries[i].tombstone = false;
    }

    uint32_t live = 0;
    for (uint32_t i = 0; i < t->hash_cap; i++) {
        CyTableEntry* old = &t->entries[i];
        if (old->key.type == CY_VAL_NIL) continue;
        uint32_t h = cy_val_hash(old->key);
        CyTableEntry* dst = hash_find_entry(new_entries, new_cap, old->key, h);
        dst->key       = old->key;
        dst->value     = old->value;
        dst->tombstone = false;
        live++;
    }

    if (t->entries != nullptr) {
        cy_realloc_raw(vm, t->entries, sizeof(CyTableEntry) * t->hash_cap, 0);
    }

    t->entries    = new_entries;
    t->hash_cap   = new_cap;
    t->hash_count = live;
    t->hash_live  = live;

    vm->gc_inhibited = prev;
}

static void update_array_len(CyTable* t) {
    uint32_t len = 0;
    while (len < t->array_cap && !cy_is_nil(t->array[len])) {
        len++;
    }
    t->array_len = len;
}

CyTable* cy_table_new(CyVM* vm) {
    CyTable* t = (CyTable*)cy_gc_alloc_obj(vm, sizeof(CyTable), CY_OBJ_TABLE);
    t->array      = nullptr;
    t->array_cap  = 0;
    t->array_len  = 0;
    t->entries    = nullptr;
    t->hash_cap   = 0;
    t->hash_count = 0;
    t->hash_live  = 0;
    t->metatable  = nullptr;
    return t;
}

CyTable* cy_table_new_sized(CyVM* vm, uint32_t array_hint, uint32_t hash_hint) {
    CyTable* t = cy_table_new(vm);
    if (array_hint > 0) {
        array_grow(vm, t, cy_next_pow2_u32(array_hint));
    }
    if (hash_hint > 0) {
        uint32_t cap = cy_next_pow2_u32(hash_hint * 2u);
        if (cap < CY_TABLE_HASH_INIT_CAP) cap = CY_TABLE_HASH_INIT_CAP;
        hash_resize(vm, t, cap);
    }
    return t;
}

CyValue cy_table_get_int(const CyTable* table, int64_t index) {
    if (index >= 0 && (uint64_t)index < table->array_cap) {
        return table->array[(uint32_t)index];
    }
    if (table->hash_cap == 0) return cy_nil();
    CyValue k = cy_int(index);
    CyTableEntry* e = hash_find_entry(table->entries, table->hash_cap, k, cy_val_hash(k));
    return (e->key.type == CY_VAL_NIL) ? cy_nil() : e->value;
}

CyValue cy_table_get_str(const CyTable* table, CyString* key) {
    if (table->hash_cap == 0 || key == nullptr) return cy_nil();
    CyValue k = cy_obj_val((CyObj*)key);
    CyTableEntry* e = hash_find_entry(table->entries, table->hash_cap, k, key->hash);
    return (e->key.type == CY_VAL_NIL) ? cy_nil() : e->value;
}

CyValue cy_table_get(const CyTable* table, CyValue key) {
    key = normalize_key(key);
    if (key.type == CY_VAL_NIL) return cy_nil();
    if (key.type == CY_VAL_INT) {
        return cy_table_get_int(table, key.as.integer);
    }
    if (table->hash_cap == 0) return cy_nil();
    CyTableEntry* e = hash_find_entry(table->entries, table->hash_cap, key, cy_val_hash(key));
    return (e->key.type == CY_VAL_NIL) ? cy_nil() : e->value;
}

void cy_table_set_int(CyVM* vm, CyTable* table, int64_t index, CyValue value) {
    /* Fit contiguous 0-based keys into the Array Part */
    if (index >= 0) {
        uint64_t uidx = (uint64_t)index;
        bool fits_array = (uidx < table->array_cap) ||
                          (uidx == table->array_len && uidx < (1u << 24)) ||
                          (table->array_cap == 0 && uidx < CY_TABLE_ARRAY_INIT_CAP);

        if (fits_array && !cy_is_nil(value)) {
            if (uidx >= table->array_cap) {
                array_grow(vm, table, (uint32_t)uidx + 1u);
            }
            table->array[(uint32_t)uidx] = value;
            cy_gc_barrier_back(vm, (CyObj*)table, value);
            if ((uint32_t)uidx == table->array_len) {
                update_array_len(table);
            }
            return;
        }
        if (uidx < table->array_cap && cy_is_nil(value)) {
            table->array[(uint32_t)uidx] = cy_nil();
            if ((uint32_t)uidx < table->array_len) {
                table->array_len = (uint32_t)uidx;
            }
            return;
        }
    }

    /* Fallback to Hash Part for sparse or negative integer keys */
    CyValue k = cy_int(index);
    if (cy_is_nil(value)) {
        cy_table_delete(table, k);
        return;
    }
    if (table->hash_cap == 0 || (table->hash_count + 1u) * 4u >= table->hash_cap * 3u) {
        uint32_t next_cap = table->hash_cap == 0 ? CY_TABLE_HASH_INIT_CAP : table->hash_cap * 2u;
        hash_resize(vm, table, next_cap);
    }
    CyTableEntry* e = hash_find_entry(table->entries, table->hash_cap, k, cy_val_hash(k));
    bool is_new = (e->key.type == CY_VAL_NIL);
    if (is_new) {
        if (!e->tombstone) table->hash_count++;
        table->hash_live++;
        e->key       = k;
        e->tombstone = false;
    }
    e->value = value;
    cy_gc_barrier_back(vm, (CyObj*)table, value);
}

void cy_table_set_str(CyVM* vm, CyTable* table, CyString* key, CyValue value) {
    CyValue k = cy_obj_val((CyObj*)key);
    if (cy_is_nil(value)) {
        cy_table_delete(table, k);
        return;
    }
    if (table->hash_cap == 0 || (table->hash_count + 1u) * 4u >= table->hash_cap * 3u) {
        uint32_t next_cap = table->hash_cap == 0 ? CY_TABLE_HASH_INIT_CAP : table->hash_cap * 2u;
        hash_resize(vm, table, next_cap);
    }
    CyTableEntry* e = hash_find_entry(table->entries, table->hash_cap, k, key->hash);
    bool is_new = (e->key.type == CY_VAL_NIL);
    if (is_new) {
        if (!e->tombstone) table->hash_count++;
        table->hash_live++;
        e->key       = k;
        e->tombstone = false;
        cy_gc_barrier_back(vm, (CyObj*)table, k);
    }
    e->value = value;
    cy_gc_barrier_back(vm, (CyObj*)table, value);
}

void cy_table_set(CyVM* vm, CyTable* table, CyValue key, CyValue value) {
    key = normalize_key(key);
    if (key.type == CY_VAL_NIL) return; /* Nil keys are ignored */
    if (key.type == CY_VAL_INT) {
        cy_table_set_int(vm, table, key.as.integer, value);
        return;
    }
    if (key.type == CY_VAL_OBJ && key.as.obj->type == CY_OBJ_STRING) {
        cy_table_set_str(vm, table, (CyString*)key.as.obj, value);
        return;
    }
    if (cy_is_nil(value)) {
        cy_table_delete(table, key);
        return;
    }
    if (table->hash_cap == 0 || (table->hash_count + 1u) * 4u >= table->hash_cap * 3u) {
        uint32_t next_cap = table->hash_cap == 0 ? CY_TABLE_HASH_INIT_CAP : table->hash_cap * 2u;
        hash_resize(vm, table, next_cap);
    }
    CyTableEntry* e = hash_find_entry(table->entries, table->hash_cap, key, cy_val_hash(key));
    bool is_new = (e->key.type == CY_VAL_NIL);
    if (is_new) {
        if (!e->tombstone) table->hash_count++;
        table->hash_live++;
        e->key       = key;
        e->tombstone = false;
        cy_gc_barrier_back(vm, (CyObj*)table, key);
    }
    e->value = value;
    cy_gc_barrier_back(vm, (CyObj*)table, value);
}

bool cy_table_delete(CyTable* table, CyValue key) {
    key = normalize_key(key);
    if (key.type == CY_VAL_NIL) return false;

    if (key.type == CY_VAL_INT && key.as.integer >= 0 &&
        (uint64_t)key.as.integer < table->array_cap) {
        uint32_t idx = (uint32_t)key.as.integer;
        if (cy_is_nil(table->array[idx])) return false;
        table->array[idx] = cy_nil();
        if (idx < table->array_len) table->array_len = idx;
        return true;
    }

    if (table->hash_cap == 0) return false;
    CyTableEntry* e = hash_find_entry(table->entries, table->hash_cap, key, cy_val_hash(key));
    if (e->key.type == CY_VAL_NIL) return false;

    e->key       = cy_nil();
    e->value     = cy_nil();
    e->tombstone = true;
    table->hash_live--;
    return true;
}

uint32_t cy_table_len(const CyTable* table) {
    return table->array_len;
}

void cy_table_set_metatable(CyVM* vm, CyTable* table, CyTable* metatable) {
    table->metatable = metatable;
    if (metatable != nullptr) {
        cy_gc_barrier_fwd(vm, (CyObj*)table, (CyObj*)metatable);
    }
}

CyTable* cy_table_get_metatable(const CyTable* table) {
    return table->metatable;
}

bool cy_table_next(const CyTable* table, uint32_t* cursor, CyValue* out_key, CyValue* out_val) {
    uint32_t c = *cursor;

    /* 1. Walk Array Part [0 .. array_cap - 1] */
    while (c < table->array_cap) {
        if (!cy_is_nil(table->array[c])) {
            *out_key = cy_int((int64_t)c);
            *out_val = table->array[c];
            *cursor  = c + 1u;
            return true;
        }
        c++;
    }

    /* 2. Walk Hash Part [array_cap .. array_cap + hash_cap - 1] */
    uint32_t hidx = c - table->array_cap;
    while (hidx < table->hash_cap) {
        const CyTableEntry* e = &table->entries[hidx];
        if (e->key.type != CY_VAL_NIL) {
            *out_key = e->key;
            *out_val = e->value;
            *cursor  = table->array_cap + hidx + 1u;
            return true;
        }
        hidx++;
    }

    *cursor = table->array_cap + table->hash_cap;
    return false;
}

void cy_table_trace(CyVM* vm, CyTable* table) {
    if (table->metatable != nullptr) {
        cy_gc_mark_obj(vm, (CyObj*)table->metatable);
    }
    for (uint32_t i = 0; i < table->array_cap; i++) {
        cy_gc_mark_val(vm, table->array[i]);
    }
    for (uint32_t i = 0; i < table->hash_cap; i++) {
        if (table->entries[i].key.type != CY_VAL_NIL) {
            cy_gc_mark_val(vm, table->entries[i].key);
            cy_gc_mark_val(vm, table->entries[i].value);
        }
    }
}

void cy_table_free_buffers(CyVM* vm, CyTable* table) {
    if (table->array != nullptr) {
        cy_realloc_raw(vm, table->array, sizeof(CyValue) * table->array_cap, 0);
        table->array     = nullptr;
        table->array_cap = 0;
        table->array_len = 0;
    }
    if (table->entries != nullptr) {
        cy_realloc_raw(vm, table->entries, sizeof(CyTableEntry) * table->hash_cap, 0);
        table->entries    = nullptr;
        table->hash_cap   = 0;
        table->hash_count = 0;
        table->hash_live  = 0;
    }
}
