#include "vm.h"
#include "compiler.h"
#include "parser.h"
#include "table.h"

#include <inttypes.h>
#include <math.h>
#include <stdarg.h>

enum CyStatus cy_vm_error(CyVM* vm, uint32_t line, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    if (line > 0) {
        int n = snprintf(vm->error_msg, sizeof(vm->error_msg), "[line %u] Runtime error: ", line);
        if (n > 0 && (size_t)n < sizeof(vm->error_msg)) {
            vsnprintf(vm->error_msg + n, sizeof(vm->error_msg) - (size_t)n, fmt, args);
        }
    } else {
        vsnprintf(vm->error_msg, sizeof(vm->error_msg), fmt, args);
    }
    va_end(args);
    vm->error_obj = cy_obj_val((CyObj*)cy_string_from_cstr(vm, vm->error_msg));
    return CY_ERR_RUNTIME;
}

static bool to_double(CyValue v, double* out) {
    if (v.type == CY_VAL_INT)   { *out = (double)v.as.integer; return true; }
    if (v.type == CY_VAL_FLOAT) { *out = v.as.number; return true; }
    return false;
}

static bool to_i64_exact(CyValue v, int64_t* out) {
    if (v.type == CY_VAL_INT) {
        *out = v.as.integer;
        return true;
    }
    if (v.type == CY_VAL_FLOAT) {
        double d = v.as.number;
        if (!isnan(d) && !isinf(d) &&
            d >= -9223372036854775808.0 && d < 9223372036854775808.0) {
            int64_t i = (int64_t)d;
            if ((double)i == d) {
                *out = i;
                return true;
            }
        }
    }
    return false;
}

static int64_t floor_div_i64(int64_t a, int64_t b) {
    int64_t q = a / b;
    int64_t r = a % b;
    if (r != 0 && ((r < 0) != (b < 0))) {
        q--;
    }
    return q;
}

static CyString* concat_strings(CyVM* vm, CyString* a, CyString* b) {
    size_t total = (size_t)a->length + (size_t)b->length;
    char* tmp = (char*)malloc(total + 1u);
    if (tmp == nullptr) abort();
    memcpy(tmp, a->chars, a->length);
    memcpy(tmp + a->length, b->chars, b->length);
    tmp[total] = '\0';
    CyString* res = cy_string_copy(vm, tmp, total);
    free(tmp);
    return res;
}

/* ===================== Metamethod Helpers ===================== */

static CyValue get_metamethod(CyVM* vm, CyValue v, const char* event) {
    if (v.type != CY_VAL_OBJ || v.as.obj->type != CY_OBJ_TABLE) return cy_nil();
    const CyTable* t = (const CyTable*)v.as.obj;
    if (t->metatable == nullptr) return cy_nil();
    return cy_table_get_str(t->metatable, cy_string_from_cstr(vm, event));
}

static enum CyStatus call_bin_meta(CyVM* vm, CyValue a, CyValue b, const char* event,
                                   bool* out_found, CyValue* out_res) {
    CyValue mm = get_metamethod(vm, a, event);
    if (cy_is_nil(mm)) mm = get_metamethod(vm, b, event);
    if (cy_is_nil(mm)) {
        *out_found = false;
        return CY_OK;
    }
    *out_found = true;
    CyValue args[2] = { a, b };
    uint8_t n = 0;
    *out_res = cy_nil();
    return cy_vm_call_value(vm, mm, 2, args, out_res, 1, &n);
}

static enum CyStatus call_unary_meta(CyVM* vm, CyValue a, const char* event,
                                     bool* out_found, CyValue* out_res) {
    CyValue mm = get_metamethod(vm, a, event);
    if (cy_is_nil(mm)) {
        *out_found = false;
        return CY_OK;
    }
    *out_found = true;
    uint8_t n = 0;
    *out_res = cy_nil();
    return cy_vm_call_value(vm, mm, 1, &a, out_res, 1, &n);
}

enum CyStatus cy_vm_tostring(CyVM* vm, CyValue v, CyString** out_str) {
    if (v.type == CY_VAL_OBJ && v.as.obj->type == CY_OBJ_STRING) {
        *out_str = (CyString*)v.as.obj;
        return CY_OK;
    }
    bool found = false;
    CyValue mm_res = cy_nil();
    enum CyStatus st = call_unary_meta(vm, v, "__tostring", &found, &mm_res);
    if (st != CY_OK) return st;
    if (found) {
        if (mm_res.type == CY_VAL_OBJ && mm_res.as.obj->type == CY_OBJ_STRING) {
            *out_str = (CyString*)mm_res.as.obj;
            return CY_OK;
        }
        return cy_vm_error(vm, 0, "'__tostring' must return a string");
    }

    char buf[64];
    int n = 0;
    switch (v.type) {
        case CY_VAL_NIL:   *out_str = cy_string_from_cstr(vm, "nil"); return CY_OK;
        case CY_VAL_BOOL:  *out_str = cy_string_from_cstr(vm, v.as.boolean ? "true" : "false"); return CY_OK;
        case CY_VAL_INT:   n = snprintf(buf, sizeof(buf), "%" PRId64, v.as.integer); break;
        case CY_VAL_FLOAT: n = snprintf(buf, sizeof(buf), "%.14g", v.as.number); break;
        case CY_VAL_OBJ:
            if (v.as.obj->type == CY_OBJ_TABLE) {
                n = snprintf(buf, sizeof(buf), "table: %p", (const void*)v.as.obj);
            } else if (v.as.obj->type == CY_OBJ_CLOSURE || v.as.obj->type == CY_OBJ_NATIVE) {
                n = snprintf(buf, sizeof(buf), "function: %p", (const void*)v.as.obj);
            } else {
                n = snprintf(buf, sizeof(buf), "obj: %p", (const void*)v.as.obj);
            }
            break;
    }
    *out_str = cy_string_copy(vm, buf, (size_t)(n > 0 ? n : 0));
    return CY_OK;
}

/* Lookup key on table, supporting both __index table chain and __index function */
static enum CyStatus table_get_with_meta(CyVM* vm, CyTable* tbl, CyValue key,
                                         uint32_t line, CyValue* out_val) {
    CyValue v = cy_table_get(tbl, key);
    if (!cy_is_nil(v)) {
        *out_val = v;
        return CY_OK;
    }

    CyString* idx_key = cy_string_from_cstr(vm, "__index");
    CyTable* cur = tbl;
    for (int depth = 0; depth < 32 && cur->metatable != nullptr; depth++) {
        CyValue idx = cy_table_get_str(cur->metatable, idx_key);
        if (cy_is_nil(idx)) break;
        if (idx.type == CY_VAL_OBJ && idx.as.obj->type == CY_OBJ_TABLE) {
            cur = (CyTable*)idx.as.obj;
            v = cy_table_get(cur, key);
            if (!cy_is_nil(v)) {
                *out_val = v;
                return CY_OK;
            }
        } else {
            /* __index is a function/callable: call idx(cur, key) */
            CyValue args[2] = { cy_obj_val((CyObj*)cur), key };
            uint8_t n = 0;
            *out_val = cy_nil();
            return cy_vm_call_value(vm, idx, 2, args, out_val, 1, &n);
        }
    }
    (void)line;
    *out_val = cy_nil();
    return CY_OK;
}

/* Write key on table, supporting __newindex table or function when key is absent */
static enum CyStatus table_set_with_meta(CyVM* vm, CyTable* tbl, CyValue key, CyValue val,
                                         uint32_t line) {
    CyString* newidx_key = cy_string_from_cstr(vm, "__newindex");
    CyTable* cur = tbl;
    for (int depth = 0; depth < 32; depth++) {
        CyValue existing = cy_table_get(cur, key);
        if (!cy_is_nil(existing) || cur->metatable == nullptr) {
            cy_table_set(vm, cur, key, val);
            return CY_OK;
        }
        CyValue ni = cy_table_get_str(cur->metatable, newidx_key);
        if (cy_is_nil(ni)) {
            cy_table_set(vm, cur, key, val);
            return CY_OK;
        }
        if (ni.type == CY_VAL_OBJ && ni.as.obj->type == CY_OBJ_TABLE) {
            cur = (CyTable*)ni.as.obj;
            continue;
        }
        /* __newindex is a function/callable: call ni(cur, key, val) */
        CyValue args[3] = { cy_obj_val((CyObj*)cur), key, val };
        uint8_t n = 0;
        return cy_vm_call_value(vm, ni, 3, args, nullptr, 0, &n);
    }
    return cy_vm_error(vm, line, "'__newindex' chain too deep");
}

/* ===================== Upvalues & Traceback ===================== */

static CyUpvalue* capture_upvalue(CyVM* vm, CyValue* slot) {
    CyUpvalue* prev = nullptr;
    CyUpvalue* cur  = vm->open_upvalues;
    while (cur != nullptr && cur->location > slot) {
        prev = cur;
        cur  = cur->next_open;
    }
    if (cur != nullptr && cur->location == slot) {
        return cur;
    }
    CyUpvalue* created = cy_upvalue_new(vm, slot);
    created->next_open = cur;
    if (prev == nullptr) {
        vm->open_upvalues = created;
    } else {
        prev->next_open = created;
    }
    return created;
}

void cy_vm_close_upvalues(CyVM* vm, CyValue* last_slot) {
    while (vm->open_upvalues != nullptr && vm->open_upvalues->location >= last_slot) {
        CyUpvalue* uv = vm->open_upvalues;
        uv->closed   = *uv->location;
        uv->location = &uv->closed;
        if (uv->closed.type == CY_VAL_OBJ) {
            cy_gc_barrier_fwd(vm, (CyObj*)uv, uv->closed.as.obj);
        }
        vm->open_upvalues = uv->next_open;
        uv->next_open = nullptr;
    }
}

CyString* cy_vm_format_traceback(CyVM* vm, CyValue err_val) {
    char buf[2048];
    size_t pos = 0;

    if (err_val.type == CY_VAL_OBJ && err_val.as.obj->type == CY_OBJ_STRING) {
        const CyString* es = (const CyString*)err_val.as.obj;
        int n = snprintf(buf, sizeof(buf), "%.*s\nstack traceback:", (int)es->length, es->chars);
        if (n > 0) pos = (size_t)n;
    } else {
        int n = snprintf(buf, sizeof(buf), "error\nstack traceback:");
        if (n > 0) pos = (size_t)n;
    }

    for (int i = (int)vm->frame_count - 1; i >= 0 && pos + 64 < sizeof(buf); i--) {
        const CyCallFrame* f = &vm->frames[i];
        if (f->closure == nullptr || f->closure->proto == nullptr) continue;
        const CyProto* p = f->closure->proto;
        uint32_t ins_idx = f->pc > 0 ? f->pc - 1u : 0u;
        uint32_t line = (ins_idx < p->code_count) ? p->lines[ins_idx] : 0u;
        const char* fn_name = (p->name != nullptr) ? p->name->chars : "<anon>";
        int n = snprintf(buf + pos, sizeof(buf) - pos, "\n  in %s (line %u)", fn_name, line);
        if (n > 0) pos += (size_t)n;
    }

    return cy_string_copy(vm, buf, pos);
}

/* ===================== Register VM Dispatch Loop ===================== */

static enum CyStatus vm_run_until(CyVM* vm, uint32_t stop_depth) {
    while (vm->frame_count > stop_depth) {
        CyCallFrame* frame = &vm->frames[vm->frame_count - 1];
        CyProto*     p     = frame->closure->proto;
        CyValue*     regs  = &vm->stack[frame->base];
        uint32_t     ins   = p->code[frame->pc];
        uint32_t     line  = p->lines[frame->pc];
        frame->pc++;

        vm->instructions_executed++;
        if (vm->instruction_limit > 0 && vm->instructions_executed > vm->instruction_limit) {
            return cy_vm_error(vm, line, "instruction limit exceeded");
        }

        enum CyOpCode op = cy_get_op(ins);
        uint8_t a = cy_get_a(ins);

        switch (op) {
            case OP_MOVE:
                regs[a] = regs[cy_get_b(ins)];
                break;

            case OP_LOADK:
                regs[a] = p->constants[cy_get_bx(ins)];
                break;

            case OP_LOADNIL: {
                uint8_t b = cy_get_b(ins);
                for (uint8_t i = 0; i <= b; i++) {
                    regs[a + i] = cy_nil();
                }
                break;
            }

            case OP_LOADBOOL:
                regs[a] = cy_bool(cy_get_b(ins) != 0);
                if (cy_get_c(ins) != 0) frame->pc++;
                break;

            case OP_LOADINT:
                regs[a] = cy_int((int64_t)cy_get_sbx(ins));
                break;

            case OP_GETGLOBAL: {
                CyValue k = p->constants[cy_get_bx(ins)];
                regs[a] = cy_table_get(vm->globals, k);
                break;
            }

            case OP_SETGLOBAL: {
                CyValue k = p->constants[cy_get_bx(ins)];
                cy_table_set(vm, vm->globals, k, regs[a]);
                break;
            }

            case OP_EXPORT: {
                CyValue k = p->constants[cy_get_bx(ins)];
                CyTable* target = vm->current_exports != nullptr ? vm->current_exports : vm->globals;
                cy_table_set(vm, target, k, regs[a]);
                break;
            }

            case OP_GETUPVAL: {
                uint8_t b = cy_get_b(ins);
                regs[a] = *frame->closure->upvalues[b]->location;
                break;
            }

            case OP_SETUPVAL: {
                uint8_t b = cy_get_b(ins);
                CyUpvalue* uv = frame->closure->upvalues[b];
                *uv->location = regs[a];
                if (uv->location == &uv->closed && regs[a].type == CY_VAL_OBJ) {
                    cy_gc_barrier_fwd(vm, (CyObj*)uv, regs[a].as.obj);
                }
                break;
            }

            case OP_CLOSE:
                cy_vm_close_upvalues(vm, &regs[a]);
                break;

            case OP_NEWTABLE: {
                uint8_t ah = cy_get_b(ins);
                uint8_t hh = cy_get_c(ins);
                CyTable* t = cy_table_new_sized(vm, ah, hh);
                regs[a] = cy_obj_val((CyObj*)t);
                break;
            }

            case OP_GETTABLE: {
                CyValue obj = regs[cy_get_b(ins)];
                CyValue key = regs[cy_get_c(ins)];
                if (obj.type != CY_VAL_OBJ || obj.as.obj->type != CY_OBJ_TABLE) {
                    return cy_vm_error(vm, line, "cannot index non-table value");
                }
                CyValue res = cy_nil();
                enum CyStatus st = table_get_with_meta(vm, (CyTable*)obj.as.obj, key, line, &res);
                if (st != CY_OK) return st;
                vm->stack[frame->base + a] = res;
                break;
            }

            case OP_SETTABLE: {
                CyValue obj = regs[a];
                CyValue key = regs[cy_get_b(ins)];
                CyValue val = regs[cy_get_c(ins)];
                if (obj.type != CY_VAL_OBJ || obj.as.obj->type != CY_OBJ_TABLE) {
                    return cy_vm_error(vm, line, "cannot set index on non-table value");
                }
                enum CyStatus st = table_set_with_meta(vm, (CyTable*)obj.as.obj, key, val, line);
                if (st != CY_OK) return st;
                break;
            }

            case OP_GETFIELD: {
                CyValue obj = regs[cy_get_b(ins)];
                CyValue key = p->constants[cy_get_c(ins)];
                if (obj.type != CY_VAL_OBJ || obj.as.obj->type != CY_OBJ_TABLE) {
                    return cy_vm_error(vm, line, "cannot read field of non-table value");
                }
                CyValue res = cy_nil();
                enum CyStatus st = table_get_with_meta(vm, (CyTable*)obj.as.obj, key, line, &res);
                if (st != CY_OK) return st;
                vm->stack[frame->base + a] = res;
                break;
            }

            case OP_SETFIELD: {
                CyValue obj = regs[a];
                CyValue key = p->constants[cy_get_b(ins)];
                CyValue val = regs[cy_get_c(ins)];
                if (obj.type != CY_VAL_OBJ || obj.as.obj->type != CY_OBJ_TABLE) {
                    return cy_vm_error(vm, line, "cannot write field of non-table value");
                }
                enum CyStatus st = table_set_with_meta(vm, (CyTable*)obj.as.obj, key, val, line);
                if (st != CY_OK) return st;
                break;
            }

            case OP_SELF: {
                CyValue obj = regs[cy_get_b(ins)];
                CyValue key = p->constants[cy_get_c(ins)];
                if (obj.type != CY_VAL_OBJ || obj.as.obj->type != CY_OBJ_TABLE) {
                    return cy_vm_error(vm, line, "cannot call method on non-table value");
                }
                CyValue res = cy_nil();
                enum CyStatus st = table_get_with_meta(vm, (CyTable*)obj.as.obj, key, line, &res);
                if (st != CY_OK) return st;
                vm->stack[frame->base + a + 1] = obj;
                vm->stack[frame->base + a]     = res;
                break;
            }

            case OP_ADD_INT: {
                CyValue vb = regs[cy_get_b(ins)], vc = regs[cy_get_c(ins)];
                if (vb.type == CY_VAL_INT && vc.type == CY_VAL_INT) {
                    regs[a] = cy_int((int64_t)((uint64_t)vb.as.integer + (uint64_t)vc.as.integer));
                    break;
                }
                [[fallthrough]];
            }
            case OP_ADD: {
                CyValue vb = regs[cy_get_b(ins)], vc = regs[cy_get_c(ins)];
                if (vb.type == CY_VAL_INT && vc.type == CY_VAL_INT) {
                    regs[a] = cy_int((int64_t)((uint64_t)vb.as.integer + (uint64_t)vc.as.integer));
                } else if ((vb.type == CY_VAL_OBJ && vb.as.obj->type == CY_OBJ_STRING) ||
                           (vc.type == CY_VAL_OBJ && vc.as.obj->type == CY_OBJ_STRING)) {
                    CyString* sa = nullptr;
                    CyString* sb = nullptr;
                    enum CyStatus st = cy_vm_tostring(vm, vb, &sa);
                    if (st != CY_OK) return st;
                    cy_vm_push_root(vm, cy_obj_val((CyObj*)sa));
                    st = cy_vm_tostring(vm, vc, &sb);
                    if (st != CY_OK) { cy_vm_pop_root(vm); return st; }
                    cy_vm_push_root(vm, cy_obj_val((CyObj*)sb));
                    CyString* res = concat_strings(vm, sa, sb);
                    cy_vm_pop_root(vm);
                    cy_vm_pop_root(vm);
                    vm->stack[frame->base + a] = cy_obj_val((CyObj*)res);
                } else {
                    double db, dc;
                    if (to_double(vb, &db) && to_double(vc, &dc)) {
                        regs[a] = cy_float(db + dc);
                    } else {
                        bool found = false;
                        CyValue res = cy_nil();
                        enum CyStatus st = call_bin_meta(vm, vb, vc, "__add", &found, &res);
                        if (st != CY_OK) return st;
                        if (!found) return cy_vm_error(vm, line, "invalid operands for '+'");
                        vm->stack[frame->base + a] = res;
                    }
                }
                break;
            }

            case OP_SUB_INT: {
                CyValue vb = regs[cy_get_b(ins)], vc = regs[cy_get_c(ins)];
                if (vb.type == CY_VAL_INT && vc.type == CY_VAL_INT) {
                    regs[a] = cy_int((int64_t)((uint64_t)vb.as.integer - (uint64_t)vc.as.integer));
                    break;
                }
                [[fallthrough]];
            }
            case OP_SUB: {
                CyValue vb = regs[cy_get_b(ins)], vc = regs[cy_get_c(ins)];
                if (vb.type == CY_VAL_INT && vc.type == CY_VAL_INT) {
                    regs[a] = cy_int((int64_t)((uint64_t)vb.as.integer - (uint64_t)vc.as.integer));
                } else {
                    double db, dc;
                    if (to_double(vb, &db) && to_double(vc, &dc)) {
                        regs[a] = cy_float(db - dc);
                    } else {
                        bool found = false;
                        CyValue res = cy_nil();
                        enum CyStatus st = call_bin_meta(vm, vb, vc, "__sub", &found, &res);
                        if (st != CY_OK) return st;
                        if (!found) return cy_vm_error(vm, line, "invalid operands for '-'");
                        vm->stack[frame->base + a] = res;
                    }
                }
                break;
            }

            case OP_MUL_INT: {
                CyValue vb = regs[cy_get_b(ins)], vc = regs[cy_get_c(ins)];
                if (vb.type == CY_VAL_INT && vc.type == CY_VAL_INT) {
                    regs[a] = cy_int((int64_t)((uint64_t)vb.as.integer * (uint64_t)vc.as.integer));
                    break;
                }
                [[fallthrough]];
            }
            case OP_MUL: {
                CyValue vb = regs[cy_get_b(ins)], vc = regs[cy_get_c(ins)];
                if (vb.type == CY_VAL_INT && vc.type == CY_VAL_INT) {
                    regs[a] = cy_int((int64_t)((uint64_t)vb.as.integer * (uint64_t)vc.as.integer));
                } else {
                    double db, dc;
                    if (to_double(vb, &db) && to_double(vc, &dc)) {
                        regs[a] = cy_float(db * dc);
                    } else {
                        bool found = false;
                        CyValue res = cy_nil();
                        enum CyStatus st = call_bin_meta(vm, vb, vc, "__mul", &found, &res);
                        if (st != CY_OK) return st;
                        if (!found) return cy_vm_error(vm, line, "invalid operands for '*'");
                        vm->stack[frame->base + a] = res;
                    }
                }
                break;
            }

            case OP_DIV: {
                CyValue vb = regs[cy_get_b(ins)], vc = regs[cy_get_c(ins)];
                double db, dc;
                if (to_double(vb, &db) && to_double(vc, &dc)) {
                    if (dc == 0.0) return cy_vm_error(vm, line, "division by zero");
                    regs[a] = cy_float(db / dc);
                } else {
                    bool found = false;
                    CyValue res = cy_nil();
                    enum CyStatus st = call_bin_meta(vm, vb, vc, "__div", &found, &res);
                    if (st != CY_OK) return st;
                    if (!found) return cy_vm_error(vm, line, "invalid operands for '/'");
                    vm->stack[frame->base + a] = res;
                }
                break;
            }

            case OP_IDIV: {
                CyValue vb = regs[cy_get_b(ins)], vc = regs[cy_get_c(ins)];
                if (vb.type == CY_VAL_INT && vc.type == CY_VAL_INT) {
                    if (vc.as.integer == 0) return cy_vm_error(vm, line, "floor division by zero");
                    if (vb.as.integer == INT64_MIN && vc.as.integer == -1) {
                        regs[a] = cy_int(INT64_MIN);
                    } else {
                        regs[a] = cy_int(floor_div_i64(vb.as.integer, vc.as.integer));
                    }
                } else {
                    double db, dc;
                    if (to_double(vb, &db) && to_double(vc, &dc)) {
                        if (dc == 0.0) return cy_vm_error(vm, line, "floor division by zero");
                        regs[a] = cy_float(floor(db / dc));
                    } else {
                        bool found = false;
                        CyValue res = cy_nil();
                        enum CyStatus st = call_bin_meta(vm, vb, vc, "__idiv", &found, &res);
                        if (st != CY_OK) return st;
                        if (!found) return cy_vm_error(vm, line, "invalid operands for '//'");
                        vm->stack[frame->base + a] = res;
                    }
                }
                break;
            }

            case OP_MOD: {
                CyValue vb = regs[cy_get_b(ins)], vc = regs[cy_get_c(ins)];
                if (vb.type == CY_VAL_INT && vc.type == CY_VAL_INT) {
                    if (vc.as.integer == 0) return cy_vm_error(vm, line, "modulo by zero");
                    if (vb.as.integer == INT64_MIN && vc.as.integer == -1) {
                        regs[a] = cy_int(0);
                    } else {
                        regs[a] = cy_int(vb.as.integer % vc.as.integer);
                    }
                } else {
                    double db, dc;
                    if (to_double(vb, &db) && to_double(vc, &dc)) {
                        if (dc == 0.0) return cy_vm_error(vm, line, "modulo by zero");
                        regs[a] = cy_float(fmod(db, dc));
                    } else {
                        bool found = false;
                        CyValue res = cy_nil();
                        enum CyStatus st = call_bin_meta(vm, vb, vc, "__mod", &found, &res);
                        if (st != CY_OK) return st;
                        if (!found) return cy_vm_error(vm, line, "invalid operands for '%'");
                        vm->stack[frame->base + a] = res;
                    }
                }
                break;
            }

            case OP_POW: {
                CyValue vb = regs[cy_get_b(ins)], vc = regs[cy_get_c(ins)];
                if (vb.type == CY_VAL_INT && vc.type == CY_VAL_INT &&
                    vc.as.integer >= 0 && vc.as.integer <= 62) {
                    uint64_t base = (uint64_t)vb.as.integer, res = 1;
                    int64_t exp = vc.as.integer;
                    while (exp > 0) {
                        if (exp & 1) res *= base;
                        base *= base;
                        exp >>= 1;
                    }
                    regs[a] = cy_int((int64_t)res);
                } else {
                    double db, dc;
                    if (to_double(vb, &db) && to_double(vc, &dc)) {
                        regs[a] = cy_float(pow(db, dc));
                    } else {
                        bool found = false;
                        CyValue res = cy_nil();
                        enum CyStatus st = call_bin_meta(vm, vb, vc, "__pow", &found, &res);
                        if (st != CY_OK) return st;
                        if (!found) return cy_vm_error(vm, line, "invalid operands for '**'");
                        vm->stack[frame->base + a] = res;
                    }
                }
                break;
            }

            case OP_UNM: {
                CyValue vb = regs[cy_get_b(ins)];
                if (vb.type == CY_VAL_INT) {
                    regs[a] = cy_int((int64_t)(0ULL - (uint64_t)vb.as.integer));
                } else if (vb.type == CY_VAL_FLOAT) {
                    regs[a] = cy_float(-vb.as.number);
                } else {
                    bool found = false;
                    CyValue res = cy_nil();
                    enum CyStatus st = call_unary_meta(vm, vb, "__unm", &found, &res);
                    if (st != CY_OK) return st;
                    if (!found) return cy_vm_error(vm, line, "invalid operand for unary '-'");
                    vm->stack[frame->base + a] = res;
                }
                break;
            }

            case OP_NOT:
                regs[a] = cy_bool(!cy_is_truthy(regs[cy_get_b(ins)]));
                break;

            case OP_LEN: {
                CyValue vb = regs[cy_get_b(ins)];
                if (vb.type == CY_VAL_OBJ && vb.as.obj->type == CY_OBJ_STRING) {
                    regs[a] = cy_int((int64_t)((const CyString*)vb.as.obj)->length);
                } else if (vb.type == CY_VAL_OBJ && vb.as.obj->type == CY_OBJ_TABLE) {
                    bool found = false;
                    CyValue res = cy_nil();
                    enum CyStatus st = call_unary_meta(vm, vb, "__len", &found, &res);
                    if (st != CY_OK) return st;
                    vm->stack[frame->base + a] = found
                        ? res
                        : cy_int((int64_t)cy_table_len((const CyTable*)vb.as.obj));
                } else {
                    return cy_vm_error(vm, line, "invalid operand for '#'");
                }
                break;
            }

            case OP_BAND:
            case OP_BOR:
            case OP_BXOR:
            case OP_SHL:
            case OP_SHR:
            case OP_USHR: {
                CyValue vb = regs[cy_get_b(ins)], vc = regs[cy_get_c(ins)];
                int64_t ib, ic;
                if (to_i64_exact(vb, &ib) && to_i64_exact(vc, &ic)) {
                    int64_t r = 0;
                    switch (op) {
                        case OP_BAND: r = ib & ic; break;
                        case OP_BOR:  r = ib | ic; break;
                        case OP_BXOR: r = ib ^ ic; break;
                        case OP_SHL:  r = (int64_t)((uint64_t)ib << (ic & 63)); break;
                        case OP_SHR:  r = ib >> (ic & 63); break;
                        case OP_USHR: r = (int64_t)((uint64_t)ib >> (ic & 63)); break;
                        default: break;
                    }
                    regs[a] = cy_int(r);
                } else {
                    const char* ev = "__band";
                    if (op == OP_BOR)  ev = "__bor";
                    if (op == OP_BXOR) ev = "__bxor";
                    if (op == OP_SHL)  ev = "__shl";
                    if (op == OP_SHR)  ev = "__shr";
                    if (op == OP_USHR) ev = "__ushr";
                    bool found = false;
                    CyValue res = cy_nil();
                    enum CyStatus st = call_bin_meta(vm, vb, vc, ev, &found, &res);
                    if (st != CY_OK) return st;
                    if (!found) return cy_vm_error(vm, line, "bitwise operator requires integer operands");
                    vm->stack[frame->base + a] = res;
                }
                break;
            }

            case OP_BNOT: {
                CyValue vb = regs[cy_get_b(ins)];
                int64_t ib;
                if (to_i64_exact(vb, &ib)) {
                    regs[a] = cy_int(~ib);
                } else {
                    bool found = false;
                    CyValue res = cy_nil();
                    enum CyStatus st = call_unary_meta(vm, vb, "__bnot", &found, &res);
                    if (st != CY_OK) return st;
                    if (!found) return cy_vm_error(vm, line, "'~' requires integer operand");
                    vm->stack[frame->base + a] = res;
                }
                break;
            }

            case OP_EQ:
            case OP_NEQ: {
                CyValue vb = regs[cy_get_b(ins)], vc = regs[cy_get_c(ins)];
                bool eq = cy_val_equal(vb, vc);
                if (!eq && vb.type == CY_VAL_OBJ && vc.type == CY_VAL_OBJ &&
                    vb.as.obj->type == CY_OBJ_TABLE && vc.as.obj->type == CY_OBJ_TABLE) {
                    bool found = false;
                    CyValue res = cy_nil();
                    enum CyStatus st = call_bin_meta(vm, vb, vc, "__eq", &found, &res);
                    if (st != CY_OK) return st;
                    if (found) eq = cy_is_truthy(res);
                }
                vm->stack[frame->base + a] = cy_bool(op == OP_EQ ? eq : !eq);
                break;
            }

            case OP_LT:
            case OP_LE:
            case OP_GT:
            case OP_GE: {
                CyValue vb = regs[cy_get_b(ins)], vc = regs[cy_get_c(ins)];
                bool res = false;
                if (vb.type == CY_VAL_INT && vc.type == CY_VAL_INT) {
                    if (op == OP_LT) res = vb.as.integer <  vc.as.integer;
                    if (op == OP_LE) res = vb.as.integer <= vc.as.integer;
                    if (op == OP_GT) res = vb.as.integer >  vc.as.integer;
                    if (op == OP_GE) res = vb.as.integer >= vc.as.integer;
                    regs[a] = cy_bool(res);
                } else {
                    double db, dc;
                    if (to_double(vb, &db) && to_double(vc, &dc)) {
                        if (op == OP_LT) res = db <  dc;
                        if (op == OP_LE) res = db <= dc;
                        if (op == OP_GT) res = db >  dc;
                        if (op == OP_GE) res = db >= dc;
                        regs[a] = cy_bool(res);
                    } else {
                        /* Support __lt and __le (flip operands for > and >=) */
                        bool found = false;
                        CyValue mres = cy_nil();
                        const char* ev = (op == OP_LT || op == OP_GT) ? "__lt" : "__le";
                        CyValue lhs = (op == OP_GT || op == OP_GE) ? vc : vb;
                        CyValue rhs = (op == OP_GT || op == OP_GE) ? vb : vc;
                        enum CyStatus st = call_bin_meta(vm, lhs, rhs, ev, &found, &mres);
                        if (st != CY_OK) return st;
                        if (!found) return cy_vm_error(vm, line, "invalid operands for comparison");
                        vm->stack[frame->base + a] = cy_bool(cy_is_truthy(mres));
                    }
                }
                break;
            }

            case OP_JMP:
                frame->pc = (uint32_t)((int32_t)frame->pc + cy_get_sbx(ins));
                break;

            case OP_JMP_FALSE:
                if (!cy_is_truthy(regs[a])) {
                    frame->pc = (uint32_t)((int32_t)frame->pc + cy_get_sbx(ins));
                }
                break;

            case OP_JMP_TRUE:
                if (cy_is_truthy(regs[a])) {
                    frame->pc = (uint32_t)((int32_t)frame->pc + cy_get_sbx(ins));
                }
                break;

            case OP_CLOSURE: {
                CyProto* child_p = p->protos[cy_get_bx(ins)];
                CyClosure* cl = cy_closure_new(vm, child_p);
                /* Root closure on VM stack BEFORE capture_upvalue can trigger GC! */
                regs[a] = cy_obj_val((CyObj*)cl);
                for (uint32_t i = 0; i < child_p->upval_count; i++) {
                    CyUpvalDesc d = child_p->upvalues[i];
                    if (d.is_local) {
                        cl->upvalues[i] = capture_upvalue(vm, &regs[d.index]);
                    } else {
                        cl->upvalues[i] = frame->closure->upvalues[d.index];
                    }
                    cy_gc_barrier_fwd(vm, (CyObj*)cl, (CyObj*)cl->upvalues[i]);
                }
                break;
            }

            case OP_CALL: {
                uint8_t argc   = cy_get_b(ins);
                uint8_t wanted = cy_get_c(ins);
                CyValue callee = regs[a];

                if (callee.type != CY_VAL_OBJ) {
                    return cy_vm_error(vm, line, "attempt to call non-function value");
                }

                if (callee.as.obj->type == CY_OBJ_NATIVE) {
                    CyNativeFn* nf = (CyNativeFn*)callee.as.obj;
                    CyValue ret_buf[16];
                    uint8_t ret_cnt = 0;
                    uint8_t cap = wanted > 16 ? 16 : wanted;
                    enum CyStatus st = nf->fn(vm, argc, &regs[a + 1], ret_buf, cap, &ret_cnt);
                    if (st != CY_OK) return st;
                    for (uint8_t i = 0; i < wanted; i++) {
                        vm->stack[frame->base + a + i] = (i < ret_cnt) ? ret_buf[i] : cy_nil();
                    }
                } else if (callee.as.obj->type == CY_OBJ_CLOSURE) {
                    if (vm->frame_count >= CY_MAX_FRAMES) {
                        return cy_vm_error(vm, line, "call stack overflow");
                    }
                    CyClosure* cl = (CyClosure*)callee.as.obj;
                    uint32_t new_base = frame->base + a + 1u;
                    uint32_t needed   = new_base + cl->proto->max_registers;
                    if (needed >= CY_MAX_STACK) {
                        return cy_vm_error(vm, line, "register stack overflow");
                    }
                    for (uint32_t i = argc; i < cl->proto->max_registers; i++) {
                        vm->stack[new_base + i] = cy_nil();
                    }
                    if (needed > vm->stack_top) vm->stack_top = needed;

                    vm->frames[vm->frame_count++] = (CyCallFrame){
                        .closure        = cl,
                        .pc             = 0,
                        .base           = new_base,
                        .ret_slot       = frame->base + a,
                        .wanted_results = wanted,
                    };
                } else if (callee.as.obj->type == CY_OBJ_TABLE) {
                    /* Support __call metamethod on tables */
                    CyValue mm = get_metamethod(vm, callee, "__call");
                    if (cy_is_nil(mm)) {
                        return cy_vm_error(vm, line, "attempt to call table without '__call'");
                    }
                    CyValue call_args[65];
                    uint8_t total_args = (argc < 64) ? (uint8_t)(argc + 1u) : 64u;
                    call_args[0] = callee;
                    for (uint8_t i = 0; i + 1u < total_args; i++) {
                        call_args[i + 1u] = regs[a + 1u + i];
                    }
                    CyValue ret_buf[16];
                    uint8_t ret_cnt = 0;
                    uint8_t cap = wanted > 16 ? 16 : wanted;
                    enum CyStatus st = cy_vm_call_value(vm, mm, total_args, call_args, ret_buf, cap, &ret_cnt);
                    if (st != CY_OK) return st;
                    for (uint8_t i = 0; i < wanted; i++) {
                        vm->stack[frame->base + a + i] = (i < ret_cnt) ? ret_buf[i] : cy_nil();
                    }
                } else {
                    return cy_vm_error(vm, line, "attempt to call non-function object");
                }
                break;
            }

            case OP_RETURN: {
                uint8_t ret_count = cy_get_b(ins);
                cy_vm_close_upvalues(vm, &vm->stack[frame->base]);

                uint32_t dst_slot = frame->ret_slot;
                uint8_t  wanted   = frame->wanted_results;
                uint32_t src_slot = frame->base + a;

                for (uint8_t i = 0; i < wanted; i++) {
                    vm->stack[dst_slot + i] = (i < ret_count) ? vm->stack[src_slot + i] : cy_nil();
                }

                vm->frame_count--;
                if (vm->frame_count > 0) {
                    CyCallFrame* caller = &vm->frames[vm->frame_count - 1];
                    vm->stack_top = caller->base + caller->closure->proto->max_registers;
                } else {
                    vm->stack_top = 0;
                }
                break;
            }
        }
    }
    return CY_OK;
}

enum CyStatus cy_vm_call_value(CyVM* vm, CyValue callee, uint8_t argc, const CyValue* argv,
                               CyValue* out_ret, uint8_t max_ret, uint8_t* out_count) {
    if (callee.type != CY_VAL_OBJ) {
        return cy_vm_error(vm, 0, "attempt to call non-function value");
    }

    if (callee.as.obj->type == CY_OBJ_NATIVE) {
        CyNativeFn* nf = (CyNativeFn*)callee.as.obj;
        CyValue tmp_args[64];
        for (uint8_t i = 0; i < argc && i < 64; i++) tmp_args[i] = argv[i];
        return nf->fn(vm, argc, tmp_args, out_ret, max_ret, out_count);
    }

    if (callee.as.obj->type == CY_OBJ_TABLE) {
        CyValue mm = get_metamethod(vm, callee, "__call");
        if (cy_is_nil(mm)) {
            return cy_vm_error(vm, 0, "attempt to call table without '__call'");
        }
        CyValue call_args[65];
        uint8_t total = (argc < 64) ? (uint8_t)(argc + 1u) : 64u;
        call_args[0] = callee;
        for (uint8_t i = 0; i + 1u < total; i++) call_args[i + 1u] = argv[i];
        return cy_vm_call_value(vm, mm, total, call_args, out_ret, max_ret, out_count);
    }

    if (callee.as.obj->type != CY_OBJ_CLOSURE) {
        return cy_vm_error(vm, 0, "attempt to call non-function object");
    }

    if (vm->frame_count >= CY_MAX_FRAMES) {
        return cy_vm_error(vm, 0, "call stack overflow");
    }

    CyClosure* cl = (CyClosure*)callee.as.obj;
    uint32_t saved_depth = vm->frame_count;
    uint32_t saved_top   = vm->stack_top;
    uint32_t ret_slot    = saved_top;
    uint32_t new_base    = ret_slot + (max_ret > 0 ? max_ret : 1u);
    uint32_t needed      = new_base + cl->proto->max_registers;

    if (needed >= CY_MAX_STACK) {
        return cy_vm_error(vm, 0, "register stack overflow");
    }

    for (uint32_t i = 0; i < max_ret; i++) {
        vm->stack[ret_slot + i] = cy_nil();
    }
    for (uint32_t i = 0; i < cl->proto->max_registers; i++) {
        vm->stack[new_base + i] = (i < argc) ? argv[i] : cy_nil();
    }
    vm->stack_top = needed;

    vm->frames[vm->frame_count++] = (CyCallFrame){
        .closure        = cl,
        .pc             = 0,
        .base           = new_base,
        .ret_slot       = ret_slot,
        .wanted_results = max_ret,
    };

    enum CyStatus st = vm_run_until(vm, saved_depth);
    if (st != CY_OK) {
        /* Note: leave frames intact on error so xpcall handler can capture traceback! */
        return st;
    }

    for (uint8_t i = 0; i < max_ret; i++) {
        if (out_ret != nullptr) out_ret[i] = vm->stack[ret_slot + i];
    }
    if (out_count != nullptr) *out_count = max_ret;
    vm->stack_top = saved_top;
    return CY_OK;
}

enum CyStatus cy_vm_run_proto(CyVM* vm, CyProto* proto) {
    CyClosure* main_cl = cy_closure_new(vm, proto);
    cy_vm_push_root(vm, cy_obj_val((CyObj*)main_cl));
    uint8_t cnt = 0;
    enum CyStatus st = cy_vm_call_value(vm, cy_obj_val((CyObj*)main_cl), 0, nullptr, nullptr, 0, &cnt);
    cy_vm_pop_root(vm);
    if (st != CY_OK) {
        /* Unwind top-level failure cleanly */
        cy_vm_close_upvalues(vm, &vm->stack[0]);
        vm->frame_count = 0;
        vm->stack_top   = 0;
    }
    return st;
}

static char* read_module_file(const char* path) {
    FILE* f = fopen(path, "rb");
    if (f == nullptr) return nullptr;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    if (sz < 0) { fclose(f); return nullptr; }
    char* buf = (char*)malloc((size_t)sz + 1u);
    if (buf == nullptr) { fclose(f); return nullptr; }
    size_t n = fread(buf, 1, (size_t)sz, f);
    buf[n] = '\0';
    fclose(f);
    return buf;
}

enum CyStatus cy_vm_import_module(CyVM* vm, CyString* path, bool force_reload, CyValue* out_exports) {
    if (!force_reload) {
        CyValue cached = cy_table_get_str(vm->modules, path);
        if (!cy_is_nil(cached)) {
            *out_exports = cached;
            return CY_OK;
        }
    } else {
        cy_table_delete(vm->modules, cy_obj_val((CyObj*)path));
    }

    /* Try resolving: <base>/<path>.cy, <base>/<path>, <path>.cy, <path> */
    char candidate[1024];
    char* src = nullptr;

    snprintf(candidate, sizeof(candidate), "%s/%s.cy", vm->module_base_dir, path->chars);
    src = read_module_file(candidate);
    if (src == nullptr) {
        snprintf(candidate, sizeof(candidate), "%s/%s", vm->module_base_dir, path->chars);
        src = read_module_file(candidate);
    }
    if (src == nullptr) {
        snprintf(candidate, sizeof(candidate), "%s.cy", path->chars);
        src = read_module_file(candidate);
    }
    if (src == nullptr) {
        snprintf(candidate, sizeof(candidate), "%s", path->chars);
        src = read_module_file(candidate);
    }
    if (src == nullptr) {
        return cy_vm_error(vm, 0, "module '%s' not found", path->chars);
    }

    CyAstArena arena;
    cy_ast_arena_init(&arena);
    CyAstNode* ast = cy_parse(src, &arena, vm->error_msg, sizeof(vm->error_msg));
    if (ast == nullptr) {
        cy_ast_arena_free(&arena);
        free(src);
        vm->error_obj = cy_obj_val((CyObj*)cy_string_from_cstr(vm, vm->error_msg));
        return CY_ERR_SYNTAX;
    }

    CyProto* proto = cy_compile(vm, ast, candidate, vm->error_msg, sizeof(vm->error_msg));
    cy_ast_arena_free(&arena);
    free(src);
    if (proto == nullptr) {
        vm->error_obj = cy_obj_val((CyObj*)cy_string_from_cstr(vm, vm->error_msg));
        return CY_ERR_COMPILE;
    }

    CyTable* exports = cy_table_new(vm);
    CyTable* prev_exports = vm->current_exports;
    vm->current_exports = exports;

    /* Cache before executing so circular/re-entrant imports see the exports table */
    cy_table_set_str(vm, vm->modules, path, cy_obj_val((CyObj*)exports));
    cy_vm_push_root(vm, cy_obj_val((CyObj*)proto));
    cy_vm_push_root(vm, cy_obj_val((CyObj*)exports));

    CyClosure* cl = cy_closure_new(vm, proto);
    uint8_t cnt = 0;
    enum CyStatus st = cy_vm_call_value(vm, cy_obj_val((CyObj*)cl), 0, nullptr, nullptr, 0, &cnt);

    vm->current_exports = prev_exports;
    cy_vm_pop_root(vm);
    cy_vm_pop_root(vm);

    if (st != CY_OK) {
        cy_table_delete(vm->modules, cy_obj_val((CyObj*)path));
        return st;
    }

    *out_exports = cy_obj_val((CyObj*)exports);
    return CY_OK;
}

enum CyStatus cy_vm_eval(CyVM* vm, const char* source, const char* chunk_name) {
    vm->error_msg[0] = '\0';
    vm->error_obj    = cy_nil();

    CyAstArena arena;
    cy_ast_arena_init(&arena);

    CyAstNode* ast = cy_parse(source, &arena, vm->error_msg, sizeof(vm->error_msg));
    if (ast == nullptr) {
        cy_ast_arena_free(&arena);
        return CY_ERR_SYNTAX;
    }

    CyProto* proto = cy_compile(vm, ast, chunk_name, vm->error_msg, sizeof(vm->error_msg));
    cy_ast_arena_free(&arena);
    if (proto == nullptr) {
        return CY_ERR_COMPILE;
    }

    CyTable* prev_exports = vm->current_exports;
    vm->current_exports   = vm->globals;

    cy_vm_push_root(vm, cy_obj_val((CyObj*)proto));
    enum CyStatus st = cy_vm_run_proto(vm, proto);
    cy_vm_pop_root(vm);

    vm->current_exports = prev_exports;
    return st;
}

const char* cy_vm_last_error(const CyVM* vm) {
    return vm->error_msg;
}

void cy_vm_set_module_dir(CyVM* vm, const char* dir) {
    if (vm == nullptr || dir == nullptr) return;
    snprintf(vm->module_base_dir, sizeof(vm->module_base_dir), "%s", dir);
}
