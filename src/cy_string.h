#ifndef CY_STRING_H
#define CY_STRING_H

#include "gc.h"

struct CyString {
    CyObj    header;
    uint32_t length;
    uint32_t hash;
    char     chars[]; /* Null-terminated UTF-8 flexible array */
};

CyString* cy_string_copy(CyVM* vm, const char* chars, size_t length);
CyString* cy_string_from_cstr(CyVM* vm, const char* cstr);

/* Internal: remove dead-white strings from weak intern table during GC_ATOMIC */
void cy_string_sweep_intern_table(CyVM* vm, enum CyGCColor dead_white);

#endif /* CY_STRING_H */
