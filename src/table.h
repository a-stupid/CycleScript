#ifndef CY_TABLE_H
#define CY_TABLE_H

#include "gc.h"
#include "cy_string.h"

typedef struct CyTableEntry {
    CyValue key;
    CyValue value;
    bool    tombstone;
} CyTableEntry;

struct CyTable {
    CyObj          header;

    /* 0-based Array Part: contiguous integer keys [0, array_cap) */
    CyValue*       array;
    uint32_t       array_cap;
    uint32_t       array_len;

    /* Power-of-2 Open-Addressing Hash Part */
    CyTableEntry*  entries;
    uint32_t       hash_cap;
    uint32_t       hash_count; /* Live + tombstones */
    uint32_t       hash_live;

    /* Metatable (nullptr if none) */
    CyTable*       metatable;
};

CyTable* cy_table_new(CyVM* vm);
CyTable* cy_table_new_sized(CyVM* vm, uint32_t array_hint, uint32_t hash_hint);

/* General get / set / delete (triggers write barriers automatically) */
CyValue  cy_table_get(const CyTable* table, CyValue key);
void     cy_table_set(CyVM* vm, CyTable* table, CyValue key, CyValue value);
bool     cy_table_delete(CyTable* table, CyValue key);

/* Fast-path helpers */
CyValue  cy_table_get_int(const CyTable* table, int64_t index);
void     cy_table_set_int(CyVM* vm, CyTable* table, int64_t index, CyValue value);
CyValue  cy_table_get_str(const CyTable* table, CyString* key);
void     cy_table_set_str(CyVM* vm, CyTable* table, CyString* key, CyValue value);

/* 0-based contiguous array length (for #table and ipairs) */
uint32_t cy_table_len(const CyTable* table);

/* Metatable API (triggers forward write barrier) */
void     cy_table_set_metatable(CyVM* vm, CyTable* table, CyTable* metatable);
CyTable* cy_table_get_metatable(const CyTable* table);

/* Iterator helper for pairs(): pass *cursor = 0 initially; returns false when done */
bool     cy_table_next(const CyTable* table, uint32_t* cursor, CyValue* out_key, CyValue* out_val);

/* GC hooks */
void     cy_table_trace(CyVM* vm, CyTable* table);
void     cy_table_free_buffers(CyVM* vm, CyTable* table);

#endif /* CY_TABLE_H */
