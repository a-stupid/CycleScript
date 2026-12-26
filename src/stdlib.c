#include "table.h"
#include "vm.h"

#include <errno.h>
#include <math.h>

static bool arg_to_double(CyValue v, double* out) {
    if (v.type == CY_VAL_INT)   { *out = (double)v.as.integer; return true; }
    if (v.type == CY_VAL_FLOAT) { *out = v.as.number; return true; }
    return false;
}

/* ===================== Core & Conversion ===================== */

static enum CyStatus native_print(CyVM* vm, uint8_t argc, CyValue* argv,
                                  CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    (void)out_ret;
    (void)max_ret;
    for (uint8_t i = 0; i < argc; i++) {
        if (i > 0) putchar(' ');
        CyString* s = nullptr;
        enum CyStatus st = cy_vm_tostring(vm, argv[i], &s);
        if (st != CY_OK) return st;
        fwrite(s->chars, 1, s->length, stdout);
    }
    putchar('\n');
    *out_count = 0;
    return CY_OK;
}

static enum CyStatus native_tostring(CyVM* vm, uint8_t argc, CyValue* argv,
                                     CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    CyValue v = argc >= 1 ? argv[0] : cy_nil();
    CyString* s = nullptr;
    enum CyStatus st = cy_vm_tostring(vm, v, &s);
    if (st != CY_OK) return st;
    if (max_ret >= 1) {
        out_ret[0] = cy_obj_val((CyObj*)s);
        *out_count = 1;
    } else {
        *out_count = 0;
    }
    return CY_OK;
}

static enum CyStatus native_tonumber(CyVM* vm, uint8_t argc, CyValue* argv,
                                     CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    (void)vm;
    CyValue res = cy_nil();
    if (argc >= 1) {
        if (argv[0].type == CY_VAL_INT || argv[0].type == CY_VAL_FLOAT) {
            res = argv[0];
        } else if (argv[0].type == CY_VAL_OBJ && argv[0].as.obj->type == CY_OBJ_STRING) {
            const CyString* s = (const CyString*)argv[0].as.obj;
            if (s->length > 0) {
                char* end = nullptr;
                errno = 0;
                long long iv = strtoll(s->chars, &end, 0);
                if (errno == 0 && end == s->chars + s->length) {
                    res = cy_int((int64_t)iv);
                } else {
                    errno = 0;
                    double dv = strtod(s->chars, &end);
                    if (errno == 0 && end == s->chars + s->length) {
                        res = cy_float(dv);
                    }
                }
            }
        }
    }
    if (max_ret >= 1) { out_ret[0] = res; *out_count = 1; } else *out_count = 0;
    return CY_OK;
}

static enum CyStatus native_typeof(CyVM* vm, uint8_t argc, CyValue* argv,
                                   CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    const char* name = "nil";
    if (argc >= 1) {
        switch (argv[0].type) {
            case CY_VAL_NIL:   name = "nil"; break;
            case CY_VAL_BOOL:  name = "bool"; break;
            case CY_VAL_INT:   name = "int"; break;
            case CY_VAL_FLOAT: name = "float"; break;
            case CY_VAL_OBJ:
                switch (argv[0].as.obj->type) {
                    case CY_OBJ_STRING:  name = "string"; break;
                    case CY_OBJ_TABLE:   name = "table"; break;
                    case CY_OBJ_CLOSURE:
                    case CY_OBJ_NATIVE:  name = "function"; break;
                    default:             name = "object"; break;
                }
                break;
        }
    }
    if (max_ret >= 1) {
        out_ret[0] = cy_obj_val((CyObj*)cy_string_from_cstr(vm, name));
        *out_count = 1;
    } else {
        *out_count = 0;
    }
    return CY_OK;
}

/* ===================== Metatables ===================== */

static enum CyStatus native_setmetatable(CyVM* vm, uint8_t argc, CyValue* argv,
                                         CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    if (argc < 2 || argv[0].type != CY_VAL_OBJ || argv[0].as.obj->type != CY_OBJ_TABLE) {
        return cy_vm_error(vm, 0, "setmetatable expects (table, table|nil)");
    }
    CyTable* t = (CyTable*)argv[0].as.obj;
    CyTable* m = nullptr;
    if (argv[1].type == CY_VAL_OBJ && argv[1].as.obj->type == CY_OBJ_TABLE) {
        m = (CyTable*)argv[1].as.obj;
    } else if (argv[1].type != CY_VAL_NIL) {
        return cy_vm_error(vm, 0, "setmetatable second argument must be table or nil");
    }
    cy_table_set_metatable(vm, t, m);
    if (max_ret >= 1) { out_ret[0] = argv[0]; *out_count = 1; } else *out_count = 0;
    return CY_OK;
}

static enum CyStatus native_getmetatable(CyVM* vm, uint8_t argc, CyValue* argv,
                                         CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    (void)vm;
    if (max_ret >= 1) {
        if (argc >= 1 && argv[0].type == CY_VAL_OBJ && argv[0].as.obj->type == CY_OBJ_TABLE) {
            CyTable* m = cy_table_get_metatable((const CyTable*)argv[0].as.obj);
            out_ret[0] = m != nullptr ? cy_obj_val((CyObj*)m) : cy_nil();
        } else {
            out_ret[0] = cy_nil();
        }
        *out_count = 1;
    } else {
        *out_count = 0;
    }
    return CY_OK;
}

/* ===================== Iterators (0-based ipairs & pairs) ===================== */

static enum CyStatus native_ipairs_next(CyVM* vm, uint8_t argc, CyValue* argv,
                                        CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    (void)vm;
    if (argc < 2 || argv[0].type != CY_VAL_OBJ || argv[0].as.obj->type != CY_OBJ_TABLE ||
        argv[1].type != CY_VAL_INT) {
        if (max_ret >= 1) { out_ret[0] = cy_nil(); *out_count = 1; } else *out_count = 0;
        return CY_OK;
    }
    const CyTable* t = (const CyTable*)argv[0].as.obj;
    int64_t next_idx = argv[1].as.integer + 1; /* 0-based: -1 + 1 = 0 */
    CyValue v = cy_table_get_int(t, next_idx);
    if (cy_is_nil(v)) {
        if (max_ret >= 1) { out_ret[0] = cy_nil(); *out_count = 1; } else *out_count = 0;
        return CY_OK;
    }
    uint8_t n = 0;
    if (max_ret >= 1) { out_ret[0] = cy_int(next_idx); n = 1; }
    if (max_ret >= 2) { out_ret[1] = v;                n = 2; }
    *out_count = n;
    return CY_OK;
}

static enum CyStatus native_ipairs(CyVM* vm, uint8_t argc, CyValue* argv,
                                   CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    if (argc < 1 || argv[0].type != CY_VAL_OBJ || argv[0].as.obj->type != CY_OBJ_TABLE) {
        return cy_vm_error(vm, 0, "ipairs expects a table");
    }
    CyNativeFn* iter = cy_native_new(vm, cy_string_from_cstr(vm, "__ipairs_next"), native_ipairs_next);
    uint8_t n = 0;
    if (max_ret >= 1) { out_ret[0] = cy_obj_val((CyObj*)iter); n = 1; }
    if (max_ret >= 2) { out_ret[1] = argv[0];                  n = 2; }
    if (max_ret >= 3) { out_ret[2] = cy_int(-1);               n = 3; }
    *out_count = n;
    return CY_OK;
}

static enum CyStatus native_pairs_next(CyVM* vm, uint8_t argc, CyValue* argv,
                                       CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    if (argc < 1 || argv[0].type != CY_VAL_OBJ || argv[0].as.obj->type != CY_OBJ_TABLE) {
        if (max_ret >= 1) { out_ret[0] = cy_nil(); *out_count = 1; } else *out_count = 0;
        return CY_OK;
    }
    CyTable* state = (CyTable*)argv[0].as.obj;
    CyValue tbl_val = cy_table_get_int(state, 0);
    CyValue cur_val = cy_table_get_int(state, 1);
    if (tbl_val.type != CY_VAL_OBJ || tbl_val.as.obj->type != CY_OBJ_TABLE ||
        cur_val.type != CY_VAL_INT) {
        if (max_ret >= 1) { out_ret[0] = cy_nil(); *out_count = 1; } else *out_count = 0;
        return CY_OK;
    }
    uint32_t cursor = (uint32_t)cur_val.as.integer;
    CyValue k, v;
    if (!cy_table_next((const CyTable*)tbl_val.as.obj, &cursor, &k, &v)) {
        if (max_ret >= 1) { out_ret[0] = cy_nil(); *out_count = 1; } else *out_count = 0;
        return CY_OK;
    }
    cy_table_set_int(vm, state, 1, cy_int((int64_t)cursor));
    uint8_t n = 0;
    if (max_ret >= 1) { out_ret[0] = k; n = 1; }
    if (max_ret >= 2) { out_ret[1] = v; n = 2; }
    *out_count = n;
    return CY_OK;
}

static enum CyStatus native_pairs(CyVM* vm, uint8_t argc, CyValue* argv,
                                  CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    if (argc < 1 || argv[0].type != CY_VAL_OBJ || argv[0].as.obj->type != CY_OBJ_TABLE) {
        return cy_vm_error(vm, 0, "pairs expects a table");
    }
    bool prev = vm->gc_inhibited;
    vm->gc_inhibited = true;
    CyTable* state = cy_table_new_sized(vm, 2, 0);
    cy_table_set_int(vm, state, 0, argv[0]);
    cy_table_set_int(vm, state, 1, cy_int(0));
    CyNativeFn* iter = cy_native_new(vm, cy_string_from_cstr(vm, "__pairs_next"), native_pairs_next);
    vm->gc_inhibited = prev;

    uint8_t n = 0;
    if (max_ret >= 1) { out_ret[0] = cy_obj_val((CyObj*)iter);  n = 1; }
    if (max_ret >= 2) { out_ret[1] = cy_obj_val((CyObj*)state); n = 2; }
    if (max_ret >= 3) { out_ret[2] = cy_nil();                  n = 3; }
    *out_count = n;
    return CY_OK;
}

/* ===================== Error Handling (error, assert, pcall, xpcall, traceback) ===================== */

static enum CyStatus native_error(CyVM* vm, uint8_t argc, CyValue* argv,
                                  CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    (void)out_ret;
    (void)max_ret;
    *out_count = 0;
    CyValue msg = argc >= 1 ? argv[0] : cy_obj_val((CyObj*)cy_string_from_cstr(vm, "error"));
    vm->error_obj = msg;
    if (msg.type == CY_VAL_OBJ && msg.as.obj->type == CY_OBJ_STRING) {
        const CyString* s = (const CyString*)msg.as.obj;
        snprintf(vm->error_msg, sizeof(vm->error_msg), "%.*s", (int)s->length, s->chars);
    } else {
        snprintf(vm->error_msg, sizeof(vm->error_msg), "runtime error");
    }
    return CY_ERR_RUNTIME;
}

static enum CyStatus native_assert(CyVM* vm, uint8_t argc, CyValue* argv,
                                   CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    if (argc < 1 || !cy_is_truthy(argv[0])) {
        CyValue msg = (argc >= 2)
            ? argv[1]
            : cy_obj_val((CyObj*)cy_string_from_cstr(vm, "assertion failed!"));
        vm->error_obj = msg;
        if (msg.type == CY_VAL_OBJ && msg.as.obj->type == CY_OBJ_STRING) {
            const CyString* s = (const CyString*)msg.as.obj;
            snprintf(vm->error_msg, sizeof(vm->error_msg), "%.*s", (int)s->length, s->chars);
        } else {
            snprintf(vm->error_msg, sizeof(vm->error_msg), "assertion failed!");
        }
        return CY_ERR_RUNTIME;
    }
    if (max_ret >= 1) { out_ret[0] = argv[0]; *out_count = 1; } else *out_count = 0;
    return CY_OK;
}

static enum CyStatus native_traceback(CyVM* vm, uint8_t argc, CyValue* argv,
                                      CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    CyValue err = argc >= 1 ? argv[0] : cy_nil();
    CyString* tb = cy_vm_format_traceback(vm, err);
    if (max_ret >= 1) { out_ret[0] = cy_obj_val((CyObj*)tb); *out_count = 1; } else *out_count = 0;
    return CY_OK;
}

static enum CyStatus native_pcall(CyVM* vm, uint8_t argc, CyValue* argv,
                                  CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    if (argc < 1) {
        return cy_vm_error(vm, 0, "pcall expects at least 1 argument");
    }

    uint32_t saved_frames = vm->frame_count;
    uint32_t saved_top    = vm->stack_top;
    uint8_t  inner_max    = max_ret > 1 ? (uint8_t)(max_ret - 1u) : 0u;
    CyValue  inner_ret[16];
    uint8_t  inner_cnt    = 0;

    enum CyStatus st = cy_vm_call_value(vm, argv[0], (uint8_t)(argc - 1u), argv + 1,
                                        inner_ret, inner_max, &inner_cnt);
    if (st == CY_OK) {
        if (max_ret >= 1) out_ret[0] = cy_bool(true);
        for (uint8_t i = 0; i < inner_cnt && (uint8_t)(i + 1u) < max_ret; i++) {
            out_ret[i + 1u] = inner_ret[i];
        }
        *out_count = (uint8_t)(max_ret >= 1 ? (inner_cnt + 1u) : 0u);
        return CY_OK;
    }

    /* Unwind call stack & close open upvalues cleanly */
    cy_vm_close_upvalues(vm, &vm->stack[saved_top]);
    vm->frame_count = saved_frames;
    vm->stack_top   = saved_top;

    CyValue err = !cy_is_nil(vm->error_obj)
        ? vm->error_obj
        : cy_obj_val((CyObj*)cy_string_from_cstr(vm, vm->error_msg));
    vm->error_obj    = cy_nil();
    vm->error_msg[0] = '\0';

    if (max_ret >= 1) out_ret[0] = cy_bool(false);
    if (max_ret >= 2) out_ret[1] = err;
    *out_count = max_ret >= 2 ? 2 : max_ret;
    return CY_OK;
}

static enum CyStatus native_xpcall(CyVM* vm, uint8_t argc, CyValue* argv,
                                   CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    if (argc < 2) {
        return cy_vm_error(vm, 0, "xpcall expects (fn, errHandler, ...)");
    }

    uint32_t saved_frames = vm->frame_count;
    uint32_t saved_top    = vm->stack_top;
    uint8_t  inner_max    = max_ret > 1 ? (uint8_t)(max_ret - 1u) : 0u;
    CyValue  inner_ret[16];
    uint8_t  inner_cnt    = 0;

    enum CyStatus st = cy_vm_call_value(vm, argv[0], (uint8_t)(argc - 2u), argv + 2,
                                        inner_ret, inner_max, &inner_cnt);
    if (st == CY_OK) {
        if (max_ret >= 1) out_ret[0] = cy_bool(true);
        for (uint8_t i = 0; i < inner_cnt && (uint8_t)(i + 1u) < max_ret; i++) {
            out_ret[i + 1u] = inner_ret[i];
        }
        *out_count = (uint8_t)(max_ret >= 1 ? (inner_cnt + 1u) : 0u);
        return CY_OK;
    }

    CyValue err = !cy_is_nil(vm->error_obj)
        ? vm->error_obj
        : cy_obj_val((CyObj*)cy_string_from_cstr(vm, vm->error_msg));
    vm->error_obj    = cy_nil();
    vm->error_msg[0] = '\0';

    /* Invoke errHandler BEFORE unwinding frames so traceback() sees the full stack! */
    CyValue handler_res = err;
    uint8_t h_cnt = 0;
    cy_vm_push_root(vm, err);
    enum CyStatus h_st = cy_vm_call_value(vm, argv[1], 1, &err, &handler_res, 1, &h_cnt);
    cy_vm_pop_root(vm);
    if (h_st != CY_OK) {
        handler_res = cy_obj_val((CyObj*)cy_string_from_cstr(vm, "error in error handler"));
    }

    /* Now unwind crashed frames and close upvalues */
    cy_vm_close_upvalues(vm, &vm->stack[saved_top]);
    vm->frame_count = saved_frames;
    vm->stack_top   = saved_top;

    if (max_ret >= 1) out_ret[0] = cy_bool(false);
    if (max_ret >= 2) out_ret[1] = handler_res;
    *out_count = max_ret >= 2 ? 2 : max_ret;
    return CY_OK;
}

/* ===================== Modules (import & reload) ===================== */

static enum CyStatus native_import(CyVM* vm, uint8_t argc, CyValue* argv,
                                   CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    if (argc < 1 || argv[0].type != CY_VAL_OBJ || argv[0].as.obj->type != CY_OBJ_STRING) {
        return cy_vm_error(vm, 0, "import expects a module path string");
    }
    CyValue exports = cy_nil();
    enum CyStatus st = cy_vm_import_module(vm, (CyString*)argv[0].as.obj, false, &exports);
    if (st != CY_OK) return st;
    if (max_ret >= 1) { out_ret[0] = exports; *out_count = 1; } else *out_count = 0;
    return CY_OK;
}

static enum CyStatus native_reload(CyVM* vm, uint8_t argc, CyValue* argv,
                                   CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    if (argc < 1 || argv[0].type != CY_VAL_OBJ || argv[0].as.obj->type != CY_OBJ_STRING) {
        return cy_vm_error(vm, 0, "reload expects a module path string");
    }
    CyValue exports = cy_nil();
    enum CyStatus st = cy_vm_import_module(vm, (CyString*)argv[0].as.obj, true, &exports);
    if (st != CY_OK) return st;
    if (max_ret >= 1) { out_ret[0] = exports; *out_count = 1; } else *out_count = 0;
    return CY_OK;
}

/* ===================== Math Library ===================== */

static enum CyStatus math_sqrt(CyVM* vm, uint8_t argc, CyValue* argv,
                               CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    double x = 0;
    if (argc < 1 || !arg_to_double(argv[0], &x)) return cy_vm_error(vm, 0, "math.sqrt expects a number");
    if (max_ret >= 1) { out_ret[0] = cy_float(sqrt(x)); *out_count = 1; } else *out_count = 0;
    return CY_OK;
}

static enum CyStatus math_abs(CyVM* vm, uint8_t argc, CyValue* argv,
                              CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    if (argc < 1) return cy_vm_error(vm, 0, "math.abs expects a number");
    CyValue res = cy_nil();
    if (argv[0].type == CY_VAL_INT) {
        int64_t v = argv[0].as.integer;
        res = cy_int(v < 0 ? -v : v);
    } else if (argv[0].type == CY_VAL_FLOAT) {
        res = cy_float(fabs(argv[0].as.number));
    } else {
        return cy_vm_error(vm, 0, "math.abs expects a number");
    }
    if (max_ret >= 1) { out_ret[0] = res; *out_count = 1; } else *out_count = 0;
    return CY_OK;
}

static enum CyStatus math_floor(CyVM* vm, uint8_t argc, CyValue* argv,
                                CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    double x = 0;
    if (argc < 1 || !arg_to_double(argv[0], &x)) return cy_vm_error(vm, 0, "math.floor expects a number");
    if (max_ret >= 1) { out_ret[0] = cy_int((int64_t)floor(x)); *out_count = 1; } else *out_count = 0;
    return CY_OK;
}

static enum CyStatus math_ceil(CyVM* vm, uint8_t argc, CyValue* argv,
                               CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    double x = 0;
    if (argc < 1 || !arg_to_double(argv[0], &x)) return cy_vm_error(vm, 0, "math.ceil expects a number");
    if (max_ret >= 1) { out_ret[0] = cy_int((int64_t)ceil(x)); *out_count = 1; } else *out_count = 0;
    return CY_OK;
}

static enum CyStatus math_min(CyVM* vm, uint8_t argc, CyValue* argv,
                              CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    double a = 0, b = 0;
    if (argc < 2 || !arg_to_double(argv[0], &a) || !arg_to_double(argv[1], &b)) {
        return cy_vm_error(vm, 0, "math.min expects 2 numbers");
    }
    if (max_ret >= 1) { out_ret[0] = (a <= b) ? argv[0] : argv[1]; *out_count = 1; } else *out_count = 0;
    return CY_OK;
}

static enum CyStatus math_max(CyVM* vm, uint8_t argc, CyValue* argv,
                              CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    double a = 0, b = 0;
    if (argc < 2 || !arg_to_double(argv[0], &a) || !arg_to_double(argv[1], &b)) {
        return cy_vm_error(vm, 0, "math.max expects 2 numbers");
    }
    if (max_ret >= 1) { out_ret[0] = (a >= b) ? argv[0] : argv[1]; *out_count = 1; } else *out_count = 0;
    return CY_OK;
}

static enum CyStatus math_sin(CyVM* vm, uint8_t argc, CyValue* argv,
                              CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    double x = 0;
    if (argc < 1 || !arg_to_double(argv[0], &x)) return cy_vm_error(vm, 0, "math.sin expects a number");
    if (max_ret >= 1) { out_ret[0] = cy_float(sin(x)); *out_count = 1; } else *out_count = 0;
    return CY_OK;
}

static enum CyStatus math_cos(CyVM* vm, uint8_t argc, CyValue* argv,
                              CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    double x = 0;
    if (argc < 1 || !arg_to_double(argv[0], &x)) return cy_vm_error(vm, 0, "math.cos expects a number");
    if (max_ret >= 1) { out_ret[0] = cy_float(cos(x)); *out_count = 1; } else *out_count = 0;
    return CY_OK;
}

/* ===================== Registration ===================== */

static void register_in(CyVM* vm, CyTable* target, const char* name, CyNativeCallback cb) {
    CyString* s = cy_string_from_cstr(vm, name);
    CyNativeFn* nf = cy_native_new(vm, s, cb);
    cy_table_set_str(vm, target, s, cy_obj_val((CyObj*)nf));
}

void cy_vm_register_builtins(CyVM* vm) {
    bool prev = vm->gc_inhibited;
    vm->gc_inhibited = true;

    register_in(vm, vm->globals, "print",        native_print);
    register_in(vm, vm->globals, "tostring",     native_tostring);
    register_in(vm, vm->globals, "tonumber",     native_tonumber);
    register_in(vm, vm->globals, "typeof",       native_typeof);
    register_in(vm, vm->globals, "setmetatable", native_setmetatable);
    register_in(vm, vm->globals, "getmetatable", native_getmetatable);
    register_in(vm, vm->globals, "ipairs",       native_ipairs);
    register_in(vm, vm->globals, "pairs",        native_pairs);
    register_in(vm, vm->globals, "error",        native_error);
    register_in(vm, vm->globals, "assert",       native_assert);
    register_in(vm, vm->globals, "pcall",        native_pcall);
    register_in(vm, vm->globals, "xpcall",       native_xpcall);
    register_in(vm, vm->globals, "traceback",    native_traceback);
    register_in(vm, vm->globals, "import",       native_import);
    register_in(vm, vm->globals, "reload",       native_reload);

    CyTable* math_tbl = cy_table_new_sized(vm, 0, 12);
    register_in(vm, math_tbl, "sqrt",  math_sqrt);
    register_in(vm, math_tbl, "abs",   math_abs);
    register_in(vm, math_tbl, "floor", math_floor);
    register_in(vm, math_tbl, "ceil",  math_ceil);
    register_in(vm, math_tbl, "min",   math_min);
    register_in(vm, math_tbl, "max",   math_max);
    register_in(vm, math_tbl, "sin",   math_sin);
    register_in(vm, math_tbl, "cos",   math_cos);
    cy_table_set_str(vm, math_tbl, cy_string_from_cstr(vm, "pi"), cy_float(3.14159265358979323846));
    cy_table_set_str(vm, vm->globals, cy_string_from_cstr(vm, "math"), cy_obj_val((CyObj*)math_tbl));

    vm->gc_inhibited = prev;
}
