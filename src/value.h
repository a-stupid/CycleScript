#ifndef CY_VALUE_H
#define CY_VALUE_H

#include "common.h"

enum CyValueType : uint8_t {
    CY_VAL_NIL = 0,
    CY_VAL_BOOL,
    CY_VAL_INT,
    CY_VAL_FLOAT,
    CY_VAL_OBJ,
};

typedef struct CyObj CyObj;

typedef struct CyValue {
    enum CyValueType type;
    union {
        bool    boolean;
        int64_t integer;
        double  number;
        CyObj*  obj;
    } as;
} CyValue;

static_assert(sizeof(CyValue) == 16, "CyValue must be 16 bytes");

static inline CyValue cy_nil(void) {
    return (CyValue){ .type = CY_VAL_NIL, .as.integer = 0 };
}

static inline CyValue cy_bool(bool b) {
    return (CyValue){ .type = CY_VAL_BOOL, .as.boolean = b };
}

static inline CyValue cy_int(int64_t i) {
    return (CyValue){ .type = CY_VAL_INT, .as.integer = i };
}

static inline CyValue cy_float(double f) {
    return (CyValue){ .type = CY_VAL_FLOAT, .as.number = f };
}

static inline CyValue cy_obj_val(CyObj* o) {
    return (CyValue){ .type = CY_VAL_OBJ, .as.obj = o };
}

static inline bool cy_is_nil(CyValue v)   { return v.type == CY_VAL_NIL; }
static inline bool cy_is_bool(CyValue v)  { return v.type == CY_VAL_BOOL; }
static inline bool cy_is_int(CyValue v)   { return v.type == CY_VAL_INT; }
static inline bool cy_is_float(CyValue v) { return v.type == CY_VAL_FLOAT; }
static inline bool cy_is_obj(CyValue v)   { return v.type == CY_VAL_OBJ; }

static inline bool cy_is_truthy(CyValue v) {
    if (v.type == CY_VAL_NIL) return false;
    if (v.type == CY_VAL_BOOL) return v.as.boolean;
    return true;
}

bool     cy_val_equal(CyValue a, CyValue b);
uint32_t cy_val_hash(CyValue v);
void     cy_val_print(CyValue v, FILE* out);

#endif /* CY_VALUE_H */
