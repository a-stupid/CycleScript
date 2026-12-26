#include "value.h"
#include "gc.h"
#include "cy_string.h"

#include <inttypes.h>
#include <math.h>

static bool double_to_exact_i64(double d, int64_t* out) {
    if (isnan(d) || isinf(d)) return false;
    /* Range of int64_t representable cleanly in IEEE-754 double */
    if (d < -9223372036854775808.0 || d >= 9223372036854775808.0) return false;
    int64_t i = (int64_t)d;
    if ((double)i == d) {
        *out = i;
        return true;
    }
    return false;
}

bool cy_val_equal(CyValue a, CyValue b) {
    if (a.type == b.type) {
        switch (a.type) {
            case CY_VAL_NIL:   return true;
            case CY_VAL_BOOL:  return a.as.boolean == b.as.boolean;
            case CY_VAL_INT:   return a.as.integer == b.as.integer;
            case CY_VAL_FLOAT: return a.as.number == b.as.number; /* NaN != NaN */
            case CY_VAL_OBJ:   return a.as.obj == b.as.obj; /* Strings are interned */
        }
    }
    /* Cross int / float equality (Lua 5.3+ semantics: 1 == 1.0) */
    if (a.type == CY_VAL_INT && b.type == CY_VAL_FLOAT) {
        int64_t bi = 0;
        return double_to_exact_i64(b.as.number, &bi) && a.as.integer == bi;
    }
    if (a.type == CY_VAL_FLOAT && b.type == CY_VAL_INT) {
        int64_t ai = 0;
        return double_to_exact_i64(a.as.number, &ai) && ai == b.as.integer;
    }
    return false;
}

uint32_t cy_val_hash(CyValue v) {
    switch (v.type) {
        case CY_VAL_NIL:
            return 0u;
        case CY_VAL_BOOL:
            return v.as.boolean ? 0x9e3779b9u : 0x517cc1b7u;
        case CY_VAL_INT:
            return cy_hash_u64((uint64_t)v.as.integer);
        case CY_VAL_FLOAT: {
            int64_t exact = 0;
            if (double_to_exact_i64(v.as.number, &exact)) {
                return cy_hash_u64((uint64_t)exact);
            }
            double d = (v.as.number == 0.0) ? 0.0 : v.as.number;
            uint64_t bits = 0;
            memcpy(&bits, &d, sizeof(bits));
            return cy_hash_u64(bits);
        }
        case CY_VAL_OBJ:
            if (v.as.obj->type == CY_OBJ_STRING) {
                return ((const CyString*)v.as.obj)->hash;
            }
            return cy_hash_u64((uintptr_t)v.as.obj);
    }
    return 0u;
}

void cy_val_print(CyValue v, FILE* out) {
    switch (v.type) {
        case CY_VAL_NIL:
            fputs("nil", out);
            break;
        case CY_VAL_BOOL:
            fputs(v.as.boolean ? "true" : "false", out);
            break;
        case CY_VAL_INT:
            fprintf(out, "%" PRId64, v.as.integer);
            break;
        case CY_VAL_FLOAT:
            fprintf(out, "%.14g", v.as.number);
            break;
        case CY_VAL_OBJ:
            switch (v.as.obj->type) {
                case CY_OBJ_STRING: {
                    const CyString* s = (const CyString*)v.as.obj;
                    fwrite(s->chars, 1, s->length, out);
                    break;
                }
                case CY_OBJ_TABLE:
                    fprintf(out, "table: %p", (const void*)v.as.obj);
                    break;
                default:
                    fprintf(out, "obj: %p", (const void*)v.as.obj);
                    break;
            }
            break;
    }
}
