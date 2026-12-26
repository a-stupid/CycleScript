#include "compiler.h"

#include <stdarg.h>

#define CY_MAX_LOCALS 200
#define CY_MAX_LOOPS  32
#define CY_MAX_BREAKS 64

typedef struct CyLocal {
    CyStrSlice      name;
    int             depth;
    uint8_t         reg;
    enum CyTypeHint hint;
    bool            is_const;
    bool            is_captured;
} CyLocal;

typedef struct CyLoopCtx {
    uint32_t start_pc;
    int      scope_depth;
    uint32_t break_pcs[CY_MAX_BREAKS];
    uint32_t break_count;
} CyLoopCtx;

typedef struct CyCompilerState {
    CyVM* vm;
    bool  had_error;
    char  error_msg[256];
} CyCompilerState;

typedef struct CyFuncCompiler {
    struct CyFuncCompiler* enclosing;
    CyCompilerState*       state;
    CyProto*               proto;

    CyLocal   locals[CY_MAX_LOCALS];
    uint32_t  local_count;
    int       scope_depth;
    uint8_t   reg_top;

    CyLoopCtx loops[CY_MAX_LOOPS];
    uint32_t  loop_count;
} CyFuncCompiler;

static void compile_error(CyFuncCompiler* fc, uint32_t line, const char* fmt, ...) {
    if (fc->state->had_error) return;
    fc->state->had_error = true;
    va_list args;
    va_start(args, fmt);
    int n = snprintf(fc->state->error_msg, sizeof(fc->state->error_msg),
                     "[line %u] Compile error: ", line);
    if (n > 0 && (size_t)n < sizeof(fc->state->error_msg)) {
        vsnprintf(fc->state->error_msg + n, sizeof(fc->state->error_msg) - (size_t)n, fmt, args);
    }
    va_end(args);
}

static bool slice_eq(CyStrSlice a, CyStrSlice b) {
    return a.len == b.len && (a.len == 0 || memcmp(a.ptr, b.ptr, a.len) == 0);
}

static uint8_t alloc_reg(CyFuncCompiler* fc, uint32_t line) {
    if (fc->reg_top >= 250) {
        compile_error(fc, line, "too many registers in function");
        return 250;
    }
    uint8_t r = fc->reg_top++;
    if (fc->reg_top > fc->proto->max_registers) {
        fc->proto->max_registers = fc->reg_top;
    }
    return r;
}

static void emit(CyFuncCompiler* fc, uint32_t ins, uint32_t line) {
    cy_proto_emit(fc->state->vm, fc->proto, ins, line);
}

static uint32_t emit_jump(CyFuncCompiler* fc, enum CyOpCode op, uint8_t reg, uint32_t line) {
    return cy_proto_emit(fc->state->vm, fc->proto, cy_ins_asbx(op, reg, 0), line);
}

static void patch_jump(CyFuncCompiler* fc, uint32_t jmp_pc) {
    int32_t offset = (int32_t)fc->proto->code_count - (int32_t)jmp_pc - 1;
    uint32_t old = fc->proto->code[jmp_pc];
    fc->proto->code[jmp_pc] = cy_ins_asbx(cy_get_op(old), cy_get_a(old), offset);
}

static uint16_t make_str_const(CyFuncCompiler* fc, CyStrSlice s) {
    CyString* str = cy_string_copy(fc->state->vm, s.ptr, s.len);
    return cy_proto_add_const(fc->state->vm, fc->proto, cy_obj_val((CyObj*)str));
}

static uint8_t add_local_hint(CyFuncCompiler* fc, CyStrSlice name, bool is_const,
                              enum CyTypeHint hint, uint32_t line) {
    if (fc->local_count >= CY_MAX_LOCALS) {
        compile_error(fc, line, "too many local variables in function");
        return 0;
    }
    uint8_t reg = alloc_reg(fc, line);
    CyLocal* loc = &fc->locals[fc->local_count++];
    loc->name        = name;
    loc->depth       = fc->scope_depth;
    loc->reg         = reg;
    loc->hint        = hint;
    loc->is_const    = is_const;
    loc->is_captured = false;
    return reg;
}

static uint8_t add_local(CyFuncCompiler* fc, CyStrSlice name, bool is_const, uint32_t line) {
    return add_local_hint(fc, name, is_const, CY_HINT_UNKNOWN, line);
}

static int resolve_local(const CyFuncCompiler* fc, CyStrSlice name, bool* out_const) {
    for (int i = (int)fc->local_count - 1; i >= 0; i--) {
        if (slice_eq(fc->locals[i].name, name)) {
            if (out_const != nullptr) *out_const = fc->locals[i].is_const;
            return (int)fc->locals[i].reg;
        }
    }
    return -1;
}

static enum CyTypeHint infer_expr_hint(const CyFuncCompiler* fc, const CyAstNode* node) {
    if (node == nullptr) return CY_HINT_UNKNOWN;
    switch (node->kind) {
        case AST_INT:
            return CY_HINT_INT;
        case AST_FLOAT:
            return CY_HINT_FLOAT;
        case AST_STRING:
            return CY_HINT_STRING;
        case AST_IDENT:
            for (int i = (int)fc->local_count - 1; i >= 0; i--) {
                if (slice_eq(fc->locals[i].name, node->as.str_lit.slice)) {
                    return fc->locals[i].hint;
                }
            }
            return CY_HINT_UNKNOWN;
        case AST_BINARY:
            if (node->as.binary.op == TOK_PLUS || node->as.binary.op == TOK_MINUS ||
                node->as.binary.op == TOK_STAR) {
                if (infer_expr_hint(fc, node->as.binary.left) == CY_HINT_INT &&
                    infer_expr_hint(fc, node->as.binary.right) == CY_HINT_INT) {
                    return CY_HINT_INT;
                }
            }
            return CY_HINT_UNKNOWN;
        default:
            return CY_HINT_UNKNOWN;
    }
}

static int resolve_upvalue(CyFuncCompiler* fc, CyStrSlice name, bool* out_const) {
    if (fc->enclosing == nullptr) return -1;

    bool is_const = false;
    int local_reg = resolve_local(fc->enclosing, name, &is_const);
    if (local_reg >= 0) {
        for (int i = (int)fc->enclosing->local_count - 1; i >= 0; i--) {
            if (fc->enclosing->locals[i].reg == (uint8_t)local_reg) {
                fc->enclosing->locals[i].is_captured = true;
                break;
            }
        }
        if (out_const != nullptr) *out_const = is_const;
        return (int)cy_proto_add_upval(fc->state->vm, fc->proto, (uint8_t)local_reg, true);
    }

    int upval = resolve_upvalue(fc->enclosing, name, &is_const);
    if (upval >= 0) {
        if (out_const != nullptr) *out_const = is_const;
        return (int)cy_proto_add_upval(fc->state->vm, fc->proto, (uint8_t)upval, false);
    }
    return -1;
}

static void begin_scope(CyFuncCompiler* fc) {
    fc->scope_depth++;
}

static void close_scope_upvalues(CyFuncCompiler* fc, int target_depth, uint32_t line) {
    int lowest = -1;
    for (int i = (int)fc->local_count - 1; i >= 0 && fc->locals[i].depth > target_depth; i--) {
        if (fc->locals[i].is_captured) {
            lowest = (int)fc->locals[i].reg;
        }
    }
    if (lowest >= 0) {
        emit(fc, cy_ins_abc(OP_CLOSE, (uint8_t)lowest, 0, 0), line);
    }
}

static void end_scope(CyFuncCompiler* fc, uint32_t line) {
    close_scope_upvalues(fc, fc->scope_depth - 1, line);
    while (fc->local_count > 0 && fc->locals[fc->local_count - 1].depth == fc->scope_depth) {
        fc->local_count--;
    }
    fc->scope_depth--;
    fc->reg_top = (fc->local_count > 0)
        ? (uint8_t)(fc->locals[fc->local_count - 1].reg + 1u)
        : 0;
}

/* Forward declarations */
static void compile_stmt(CyFuncCompiler* fc, const CyAstNode* node);
static void compile_expr_into(CyFuncCompiler* fc, const CyAstNode* node, uint8_t dst);
static void compile_call_into(CyFuncCompiler* fc, const CyAstNode* node, uint8_t dst, uint8_t wanted);

static enum CyOpCode compound_to_binop(enum CyTokenType op) {
    switch (op) {
        case TOK_PLUS_ASSIGN:      return OP_ADD;
        case TOK_MINUS_ASSIGN:     return OP_SUB;
        case TOK_STAR_ASSIGN:      return OP_MUL;
        case TOK_SLASH_ASSIGN:     return OP_DIV;
        case TOK_FLOOR_DIV_ASSIGN: return OP_IDIV;
        case TOK_PERCENT_ASSIGN:   return OP_MOD;
        case TOK_POW_ASSIGN:       return OP_POW;
        case TOK_AMP_ASSIGN:       return OP_BAND;
        case TOK_PIPE_ASSIGN:      return OP_BOR;
        case TOK_CARET_ASSIGN:     return OP_BXOR;
        case TOK_LSHIFT_ASSIGN:    return OP_SHL;
        case TOK_RSHIFT_ASSIGN:    return OP_SHR;
        case TOK_URSHIFT_ASSIGN:   return OP_USHR;
        default:                   return OP_ADD;
    }
}

static enum CyOpCode binary_to_opcode(enum CyTokenType op) {
    switch (op) {
        case TOK_PLUS:        return OP_ADD;
        case TOK_MINUS:       return OP_SUB;
        case TOK_STAR:        return OP_MUL;
        case TOK_SLASH:       return OP_DIV;
        case TOK_SLASH_SLASH: return OP_IDIV;
        case TOK_PERCENT:     return OP_MOD;
        case TOK_STAR_STAR:   return OP_POW;
        case TOK_AMP:         return OP_BAND;
        case TOK_PIPE:        return OP_BOR;
        case TOK_CARET:       return OP_BXOR;
        case TOK_LSHIFT:      return OP_SHL;
        case TOK_RSHIFT:      return OP_SHR;
        case TOK_URSHIFT:     return OP_USHR;
        case TOK_EQ:          return OP_EQ;
        case TOK_NEQ:         return OP_NEQ;
        case TOK_LT:          return OP_LT;
        case TOK_LE:          return OP_LE;
        case TOK_GT:          return OP_GT;
        case TOK_GE:          return OP_GE;
        default:              return OP_ADD;
    }
}

static CyProto* compile_function_body(CyFuncCompiler* parent, CyStrSlice name,
                                      const CyStrSlice* params, uint32_t param_count,
                                      bool inject_self, const CyAstNode* body, uint32_t line) {
    CyString* fn_name = (name.len > 0)
        ? cy_string_copy(parent->state->vm, name.ptr, name.len)
        : cy_string_from_cstr(parent->state->vm, "<anon>");

    CyFuncCompiler child = { 0 };
    child.enclosing   = parent;
    child.state       = parent->state;
    child.proto       = cy_proto_new(parent->state->vm, fn_name);
    child.scope_depth = 1;

    /* Root child proto while compiling so incremental GC cannot collect it */
    cy_vm_push_root(parent->state->vm, cy_obj_val((CyObj*)child.proto));

    if (inject_self) {
        CyStrSlice self_slice = { "self", 4 };
        add_local(&child, self_slice, false, line);
    }
    for (uint32_t i = 0; i < param_count; i++) {
        add_local(&child, params[i], false, line);
    }
    child.proto->num_params = (uint8_t)(param_count + (inject_self ? 1u : 0u));

    for (uint32_t i = 0; i < body->as.block.count && !child.state->had_error; i++) {
        compile_stmt(&child, body->as.block.stmts[i]);
    }

    close_scope_upvalues(&child, 0, line);
    emit(&child, cy_ins_abc(OP_RETURN, 0, 0, 0), line);

    cy_vm_pop_root(parent->state->vm);
    return child.proto;
}

static void compile_call_into(CyFuncCompiler* fc, const CyAstNode* node, uint8_t dst, uint8_t wanted) {
    uint8_t saved_top = fc->reg_top;

    if (node->kind == AST_CALL) {
        uint8_t base = (dst == saved_top - 1) ? dst : alloc_reg(fc, node->line);
        compile_expr_into(fc, node->as.call.callee, base);
        for (uint32_t i = 0; i < node->as.call.arg_count; i++) {
            uint8_t arg_reg = alloc_reg(fc, node->line);
            compile_expr_into(fc, node->as.call.args[i], arg_reg);
        }
        emit(fc, cy_ins_abc(OP_CALL, base, (uint8_t)node->as.call.arg_count, wanted), node->line);
        if (base != dst) {
            for (uint8_t i = 0; i < wanted; i++) {
                emit(fc, cy_ins_abc(OP_MOVE, (uint8_t)(dst + i), (uint8_t)(base + i), 0), node->line);
            }
        }
    } else if (node->kind == AST_METHOD_CALL) {
        uint8_t base = (dst == saved_top - 1) ? dst : alloc_reg(fc, node->line);
        uint8_t self_reg = alloc_reg(fc, node->line); /* base + 1 */
        (void)self_reg;
        uint8_t obj_reg = alloc_reg(fc, node->line);
        compile_expr_into(fc, node->as.method_call.object, obj_reg);

        uint16_t k = make_str_const(fc, node->as.method_call.method);
        if (k > 255) {
            compile_error(fc, node->line, "too many constants for method name");
            fc->reg_top = saved_top;
            return;
        }
        emit(fc, cy_ins_abc(OP_SELF, base, obj_reg, (uint8_t)k), node->line);
        /* Reset temp obj_reg; args start at base + 2 */
        fc->reg_top = (uint8_t)(base + 2u);
        for (uint32_t i = 0; i < node->as.method_call.arg_count; i++) {
            uint8_t arg_reg = alloc_reg(fc, node->line);
            compile_expr_into(fc, node->as.method_call.args[i], arg_reg);
        }
        emit(fc, cy_ins_abc(OP_CALL, base, (uint8_t)(node->as.method_call.arg_count + 1u), wanted),
             node->line);
        if (base != dst) {
            for (uint8_t i = 0; i < wanted; i++) {
                emit(fc, cy_ins_abc(OP_MOVE, (uint8_t)(dst + i), (uint8_t)(base + i), 0), node->line);
            }
        }
    }

    fc->reg_top = saved_top;
}

static void compile_expr_into(CyFuncCompiler* fc, const CyAstNode* node, uint8_t dst) {
    if (fc->state->had_error || node == nullptr) return;
    uint8_t saved_top = fc->reg_top;

    switch (node->kind) {
        case AST_NIL:
            emit(fc, cy_ins_abc(OP_LOADNIL, dst, 0, 0), node->line);
            break;

        case AST_BOOL:
            emit(fc, cy_ins_abc(OP_LOADBOOL, dst, node->as.bool_lit.value ? 1u : 0u, 0), node->line);
            break;

        case AST_INT: {
            int64_t v = node->as.int_lit.value;
            if (v >= -32768 && v <= 32767) {
                emit(fc, cy_ins_asbx(OP_LOADINT, dst, (int32_t)v), node->line);
            } else {
                uint16_t k = cy_proto_add_const(fc->state->vm, fc->proto, cy_int(v));
                emit(fc, cy_ins_abx(OP_LOADK, dst, k), node->line);
            }
            break;
        }

        case AST_FLOAT: {
            uint16_t k = cy_proto_add_const(fc->state->vm, fc->proto, cy_float(node->as.float_lit.value));
            emit(fc, cy_ins_abx(OP_LOADK, dst, k), node->line);
            break;
        }

        case AST_STRING: {
            uint16_t k = make_str_const(fc, node->as.str_lit.slice);
            emit(fc, cy_ins_abx(OP_LOADK, dst, k), node->line);
            break;
        }

        case AST_SELF: {
            CyStrSlice s = { "self", 4 };
            int loc = resolve_local(fc, s, nullptr);
            if (loc >= 0) {
                if ((uint8_t)loc != dst) emit(fc, cy_ins_abc(OP_MOVE, dst, (uint8_t)loc, 0), node->line);
            } else {
                int up = resolve_upvalue(fc, s, nullptr);
                if (up >= 0) {
                    emit(fc, cy_ins_abc(OP_GETUPVAL, dst, (uint8_t)up, 0), node->line);
                } else {
                    compile_error(fc, node->line, "'self' used outside of a method");
                }
            }
            break;
        }

        case AST_IDENT: {
            CyStrSlice name = node->as.str_lit.slice;
            int loc = resolve_local(fc, name, nullptr);
            if (loc >= 0) {
                if ((uint8_t)loc != dst) emit(fc, cy_ins_abc(OP_MOVE, dst, (uint8_t)loc, 0), node->line);
            } else {
                int up = resolve_upvalue(fc, name, nullptr);
                if (up >= 0) {
                    emit(fc, cy_ins_abc(OP_GETUPVAL, dst, (uint8_t)up, 0), node->line);
                } else {
                    uint16_t k = make_str_const(fc, name);
                    emit(fc, cy_ins_abx(OP_GETGLOBAL, dst, k), node->line);
                }
            }
            break;
        }

        case AST_ARRAY: {
            uint8_t hint = node->as.array.count > 255 ? 255 : (uint8_t)node->as.array.count;
            emit(fc, cy_ins_abc(OP_NEWTABLE, dst, hint, 0), node->line);
            uint8_t rk = alloc_reg(fc, node->line);
            uint8_t rv = alloc_reg(fc, node->line);
            for (uint32_t i = 0; i < node->as.array.count; i++) {
                emit(fc, cy_ins_asbx(OP_LOADINT, rk, (int32_t)i), node->line);
                compile_expr_into(fc, node->as.array.elements[i], rv);
                emit(fc, cy_ins_abc(OP_SETTABLE, dst, rk, rv), node->line);
            }
            break;
        }

        case AST_TABLE: {
            uint8_t hint = node->as.table.count > 255 ? 255 : (uint8_t)node->as.table.count;
            emit(fc, cy_ins_abc(OP_NEWTABLE, dst, 0, hint), node->line);
            uint8_t rk = alloc_reg(fc, node->line);
            uint8_t rv = alloc_reg(fc, node->line);
            for (uint32_t i = 0; i < node->as.table.count; i++) {
                const CyTableFieldAst* f = &node->as.table.fields[i];
                if (f->key->kind == AST_STRING) {
                    uint16_t k = make_str_const(fc, f->key->as.str_lit.slice);
                    compile_expr_into(fc, f->value, rv);
                    if (k <= 255) {
                        emit(fc, cy_ins_abc(OP_SETFIELD, dst, (uint8_t)k, rv), node->line);
                    } else {
                        emit(fc, cy_ins_abx(OP_LOADK, rk, k), node->line);
                        emit(fc, cy_ins_abc(OP_SETTABLE, dst, rk, rv), node->line);
                    }
                } else {
                    compile_expr_into(fc, f->key, rk);
                    compile_expr_into(fc, f->value, rv);
                    emit(fc, cy_ins_abc(OP_SETTABLE, dst, rk, rv), node->line);
                }
            }
            break;
        }

        case AST_FUNC_EXPR: {
            CyStrSlice anon = { nullptr, 0 };
            CyProto* child = compile_function_body(fc, anon,
                                                   node->as.func_expr.params,
                                                   node->as.func_expr.param_count,
                                                   false, node->as.func_expr.body, node->line);
            uint16_t pidx = cy_proto_add_proto(fc->state->vm, fc->proto, child);
            emit(fc, cy_ins_abx(OP_CLOSURE, dst, pidx), node->line);
            break;
        }

        case AST_UNARY: {
            uint8_t r = alloc_reg(fc, node->line);
            compile_expr_into(fc, node->as.unary.operand, r);
            enum CyOpCode op = OP_UNM;
            if (node->as.unary.op == TOK_BANG)  op = OP_NOT;
            if (node->as.unary.op == TOK_TILDE) op = OP_BNOT;
            if (node->as.unary.op == TOK_HASH)  op = OP_LEN;
            emit(fc, cy_ins_abc(op, dst, r, 0), node->line);
            break;
        }

        case AST_BINARY: {
            if (node->as.binary.op == TOK_AND) {
                compile_expr_into(fc, node->as.binary.left, dst);
                uint32_t j = emit_jump(fc, OP_JMP_FALSE, dst, node->line);
                compile_expr_into(fc, node->as.binary.right, dst);
                patch_jump(fc, j);
            } else if (node->as.binary.op == TOK_OR) {
                compile_expr_into(fc, node->as.binary.left, dst);
                uint32_t j = emit_jump(fc, OP_JMP_TRUE, dst, node->line);
                compile_expr_into(fc, node->as.binary.right, dst);
                patch_jump(fc, j);
            } else {
                uint8_t rl = alloc_reg(fc, node->line);
                uint8_t rr = alloc_reg(fc, node->line);
                compile_expr_into(fc, node->as.binary.left, rl);
                compile_expr_into(fc, node->as.binary.right, rr);
                enum CyOpCode op = binary_to_opcode(node->as.binary.op);
                if (infer_expr_hint(fc, node->as.binary.left) == CY_HINT_INT &&
                    infer_expr_hint(fc, node->as.binary.right) == CY_HINT_INT) {
                    if (op == OP_ADD) op = OP_ADD_INT;
                    else if (op == OP_SUB) op = OP_SUB_INT;
                    else if (op == OP_MUL) op = OP_MUL_INT;
                }
                emit(fc, cy_ins_abc(op, dst, rl, rr), node->line);
            }
            break;
        }

        case AST_FIELD: {
            uint8_t ro = alloc_reg(fc, node->line);
            compile_expr_into(fc, node->as.field_expr.object, ro);
            uint16_t k = make_str_const(fc, node->as.field_expr.field);
            if (k <= 255) {
                emit(fc, cy_ins_abc(OP_GETFIELD, dst, ro, (uint8_t)k), node->line);
            } else {
                uint8_t rk = alloc_reg(fc, node->line);
                emit(fc, cy_ins_abx(OP_LOADK, rk, k), node->line);
                emit(fc, cy_ins_abc(OP_GETTABLE, dst, ro, rk), node->line);
            }
            break;
        }

        case AST_INDEX: {
            uint8_t ro = alloc_reg(fc, node->line);
            uint8_t ri = alloc_reg(fc, node->line);
            compile_expr_into(fc, node->as.index_expr.object, ro);
            compile_expr_into(fc, node->as.index_expr.index, ri);
            emit(fc, cy_ins_abc(OP_GETTABLE, dst, ro, ri), node->line);
            break;
        }

        case AST_CALL:
        case AST_METHOD_CALL:
            compile_call_into(fc, node, dst, 1);
            break;

        default:
            compile_error(fc, node->line, "unexpected AST node in expression");
            break;
    }

    fc->reg_top = saved_top;
}

static void compile_stmt(CyFuncCompiler* fc, const CyAstNode* node) {
    if (fc->state->had_error || node == nullptr) return;
    uint8_t saved_top = fc->reg_top;

    switch (node->kind) {
        case AST_TYPE_DECL:
            /* Type Erasure: type declarations emit zero runtime bytecode */
            break;

        case AST_BLOCK:
            begin_scope(fc);
            for (uint32_t i = 0; i < node->as.block.count && !fc->state->had_error; i++) {
                compile_stmt(fc, node->as.block.stmts[i]);
            }
            end_scope(fc, node->line);
            break;

        case AST_VAR_DECL: {
            uint32_t n = node->as.var_decl.name_count;
            uint8_t first_reg = fc->reg_top;

            if (node->as.var_decl.init != nullptr) {
                const CyAstNode* init = node->as.var_decl.init;
                if (n > 1 && (init->kind == AST_CALL || init->kind == AST_METHOD_CALL)) {
                    for (uint32_t i = 0; i < n; i++) {
                        add_local(fc, node->as.var_decl.names[i], node->as.var_decl.is_const, node->line);
                    }
                    compile_call_into(fc, init, first_reg, (uint8_t)n);
                } else {
                    uint8_t r_tmp = alloc_reg(fc, node->line);
                    compile_expr_into(fc, init, r_tmp);
                    fc->reg_top = first_reg;
                    uint8_t r0 = add_local_hint(fc, node->as.var_decl.names[0],
                                                node->as.var_decl.is_const,
                                                node->as.var_decl.type_hint, node->line);
                    if (r0 != r_tmp) emit(fc, cy_ins_abc(OP_MOVE, r0, r_tmp, 0), node->line);
                    for (uint32_t i = 1; i < n; i++) {
                        uint8_t ri = add_local(fc, node->as.var_decl.names[i], node->as.var_decl.is_const, node->line);
                        emit(fc, cy_ins_abc(OP_LOADNIL, ri, 0, 0), node->line);
                    }
                }
            } else {
                for (uint32_t i = 0; i < n; i++) {
                    uint8_t ri = add_local(fc, node->as.var_decl.names[i], node->as.var_decl.is_const, node->line);
                    emit(fc, cy_ins_abc(OP_LOADNIL, ri, 0, 0), node->line);
                }
            }

            /* Top-level public variables are exported to current_exports */
            if (node->as.var_decl.is_public && fc->scope_depth == 0) {
                for (uint32_t i = 0; i < n; i++) {
                    uint16_t k = make_str_const(fc, node->as.var_decl.names[i]);
                    emit(fc, cy_ins_abx(OP_EXPORT, (uint8_t)(first_reg + i), k), node->line);
                }
            }
            return; /* Keep newly allocated local registers */
        }

        case AST_FUNC_DECL: {
            if (node->as.func_decl.owner.len > 0) {
                /* Table method or field function: `function Vec2:len() {}` or `function Vec2.new() {}` */
                CyProto* child = compile_function_body(fc, node->as.func_decl.name,
                                                       node->as.func_decl.params,
                                                       node->as.func_decl.param_count,
                                                       node->as.func_decl.is_method,
                                                       node->as.func_decl.body, node->line);
                uint16_t pidx = cy_proto_add_proto(fc->state->vm, fc->proto, child);
                uint8_t r_owner = alloc_reg(fc, node->line);
                uint8_t r_fn    = alloc_reg(fc, node->line);

                CyAstNode owner_id = { .kind = AST_IDENT, .line = node->line,
                                       .as.str_lit.slice = node->as.func_decl.owner };
                compile_expr_into(fc, &owner_id, r_owner);
                emit(fc, cy_ins_abx(OP_CLOSURE, r_fn, pidx), node->line);

                uint16_t k = make_str_const(fc, node->as.func_decl.name);
                if (k <= 255) {
                    emit(fc, cy_ins_abc(OP_SETFIELD, r_owner, (uint8_t)k, r_fn), node->line);
                } else {
                    uint8_t rk = alloc_reg(fc, node->line);
                    emit(fc, cy_ins_abx(OP_LOADK, rk, k), node->line);
                    emit(fc, cy_ins_abc(OP_SETTABLE, r_owner, rk, r_fn), node->line);
                }
                fc->reg_top = saved_top;
            } else {
                /* Standalone function: bind local first so recursion works! */
                uint8_t reg = add_local(fc, node->as.func_decl.name, true, node->line);
                CyProto* child = compile_function_body(fc, node->as.func_decl.name,
                                                       node->as.func_decl.params,
                                                       node->as.func_decl.param_count,
                                                       false, node->as.func_decl.body, node->line);
                uint16_t pidx = cy_proto_add_proto(fc->state->vm, fc->proto, child);
                emit(fc, cy_ins_abx(OP_CLOSURE, reg, pidx), node->line);

                if (node->as.func_decl.is_public && fc->scope_depth == 0) {
                    uint16_t k = make_str_const(fc, node->as.func_decl.name);
                    emit(fc, cy_ins_abx(OP_EXPORT, reg, k), node->line);
                }
                return; /* Keep local register */
            }
            break;
        }

        case AST_ASSIGN: {
            const CyAstNode* lhs = node->as.assign.lhs;
            const CyAstNode* rhs = node->as.assign.rhs;
            bool is_compound = (node->as.assign.op != TOK_ASSIGN);

            if (lhs->kind == AST_IDENT) {
                CyStrSlice name = lhs->as.str_lit.slice;
                bool is_const = false;
                int loc = resolve_local(fc, name, &is_const);
                if (loc >= 0) {
                    if (is_const) {
                        compile_error(fc, node->line, "cannot reassign const variable '%.*s'",
                                      (int)name.len, name.ptr);
                        break;
                    }
                    if (!is_compound) {
                        compile_expr_into(fc, rhs, (uint8_t)loc);
                    } else {
                        uint8_t r_rhs = alloc_reg(fc, node->line);
                        compile_expr_into(fc, rhs, r_rhs);
                        emit(fc, cy_ins_abc(compound_to_binop(node->as.assign.op),
                                            (uint8_t)loc, (uint8_t)loc, r_rhs), node->line);
                    }
                } else {
                    int up = resolve_upvalue(fc, name, &is_const);
                    if (up >= 0) {
                        if (is_const) {
                            compile_error(fc, node->line, "cannot reassign const variable '%.*s'",
                                          (int)name.len, name.ptr);
                            break;
                        }
                        uint8_t r_val = alloc_reg(fc, node->line);
                        if (!is_compound) {
                            compile_expr_into(fc, rhs, r_val);
                        } else {
                            uint8_t r_rhs = alloc_reg(fc, node->line);
                            emit(fc, cy_ins_abc(OP_GETUPVAL, r_val, (uint8_t)up, 0), node->line);
                            compile_expr_into(fc, rhs, r_rhs);
                            emit(fc, cy_ins_abc(compound_to_binop(node->as.assign.op),
                                                r_val, r_val, r_rhs), node->line);
                        }
                        emit(fc, cy_ins_abc(OP_SETUPVAL, r_val, (uint8_t)up, 0), node->line);
                    } else {
                        uint16_t k = make_str_const(fc, name);
                        uint8_t r_val = alloc_reg(fc, node->line);
                        if (!is_compound) {
                            compile_expr_into(fc, rhs, r_val);
                        } else {
                            uint8_t r_rhs = alloc_reg(fc, node->line);
                            emit(fc, cy_ins_abx(OP_GETGLOBAL, r_val, k), node->line);
                            compile_expr_into(fc, rhs, r_rhs);
                            emit(fc, cy_ins_abc(compound_to_binop(node->as.assign.op),
                                                r_val, r_val, r_rhs), node->line);
                        }
                        emit(fc, cy_ins_abx(OP_SETGLOBAL, r_val, k), node->line);
                    }
                }
            } else if (lhs->kind == AST_FIELD) {
                /* Evaluate object ONCE for both plain and compound assignment */
                uint8_t r_obj = alloc_reg(fc, node->line);
                uint8_t r_val = alloc_reg(fc, node->line);
                compile_expr_into(fc, lhs->as.field_expr.object, r_obj);
                uint16_t k = make_str_const(fc, lhs->as.field_expr.field);

                if (!is_compound) {
                    compile_expr_into(fc, rhs, r_val);
                } else {
                    uint8_t r_rhs = alloc_reg(fc, node->line);
                    if (k <= 255) {
                        emit(fc, cy_ins_abc(OP_GETFIELD, r_val, r_obj, (uint8_t)k), node->line);
                    } else {
                        uint8_t rk = alloc_reg(fc, node->line);
                        emit(fc, cy_ins_abx(OP_LOADK, rk, k), node->line);
                        emit(fc, cy_ins_abc(OP_GETTABLE, r_val, r_obj, rk), node->line);
                    }
                    compile_expr_into(fc, rhs, r_rhs);
                    emit(fc, cy_ins_abc(compound_to_binop(node->as.assign.op),
                                        r_val, r_val, r_rhs), node->line);
                }
                if (k <= 255) {
                    emit(fc, cy_ins_abc(OP_SETFIELD, r_obj, (uint8_t)k, r_val), node->line);
                } else {
                    uint8_t rk = alloc_reg(fc, node->line);
                    emit(fc, cy_ins_abx(OP_LOADK, rk, k), node->line);
                    emit(fc, cy_ins_abc(OP_SETTABLE, r_obj, rk, r_val), node->line);
                }
            } else if (lhs->kind == AST_INDEX) {
                /* Evaluate object and index ONCE (Single LHS Evaluation!) */
                uint8_t r_obj = alloc_reg(fc, node->line);
                uint8_t r_idx = alloc_reg(fc, node->line);
                uint8_t r_val = alloc_reg(fc, node->line);
                compile_expr_into(fc, lhs->as.index_expr.object, r_obj);
                compile_expr_into(fc, lhs->as.index_expr.index, r_idx);

                if (!is_compound) {
                    compile_expr_into(fc, rhs, r_val);
                } else {
                    uint8_t r_rhs = alloc_reg(fc, node->line);
                    emit(fc, cy_ins_abc(OP_GETTABLE, r_val, r_obj, r_idx), node->line);
                    compile_expr_into(fc, rhs, r_rhs);
                    emit(fc, cy_ins_abc(compound_to_binop(node->as.assign.op),
                                        r_val, r_val, r_rhs), node->line);
                }
                emit(fc, cy_ins_abc(OP_SETTABLE, r_obj, r_idx, r_val), node->line);
            }
            break;
        }

        case AST_IF: {
            uint8_t r_cond = alloc_reg(fc, node->line);
            compile_expr_into(fc, node->as.if_stmt.cond, r_cond);
            uint32_t j_false = emit_jump(fc, OP_JMP_FALSE, r_cond, node->line);
            fc->reg_top = saved_top;

            compile_stmt(fc, node->as.if_stmt.then_branch);

            if (node->as.if_stmt.else_branch != nullptr) {
                uint32_t j_end = emit_jump(fc, OP_JMP, 0, node->line);
                patch_jump(fc, j_false);
                compile_stmt(fc, node->as.if_stmt.else_branch);
                patch_jump(fc, j_end);
            } else {
                patch_jump(fc, j_false);
            }
            break;
        }

        case AST_WHILE: {
            if (fc->loop_count >= CY_MAX_LOOPS) {
                compile_error(fc, node->line, "loops nested too deeply");
                break;
            }
            uint32_t loop_start = fc->proto->code_count;
            CyLoopCtx* loop = &fc->loops[fc->loop_count++];
            loop->start_pc    = loop_start;
            loop->scope_depth = fc->scope_depth;
            loop->break_count = 0;

            uint8_t r_cond = alloc_reg(fc, node->line);
            compile_expr_into(fc, node->as.while_stmt.cond, r_cond);
            uint32_t j_exit = emit_jump(fc, OP_JMP_FALSE, r_cond, node->line);
            fc->reg_top = saved_top;

            compile_stmt(fc, node->as.while_stmt.body);

            int32_t back = (int32_t)loop_start - (int32_t)fc->proto->code_count - 1;
            emit(fc, cy_ins_asbx(OP_JMP, 0, back), node->line);

            patch_jump(fc, j_exit);
            for (uint32_t i = 0; i < loop->break_count; i++) {
                patch_jump(fc, loop->break_pcs[i]);
            }
            fc->loop_count--;
            break;
        }

        case AST_FOR_IN: {
            /* Generic iterator protocol (works with ipairs, pairs, and custom iterators):
               iter_expr returns (iter_fn, state, control_var)
               loop:
                 k, v = iter_fn(state, control_var)
                 if (k == nil) break
                 control_var = k
                 body */
            if (fc->loop_count >= CY_MAX_LOOPS) {
                compile_error(fc, node->line, "loops nested too deeply");
                break;
            }
            begin_scope(fc);

            CyStrSlice s_fn = { "(iter_fn)", 9 };
            CyStrSlice s_st = { "(iter_st)", 9 };
            CyStrSlice s_ct = { "(iter_ct)", 9 };
            uint8_t r_fn = add_local(fc, s_fn, true, node->line);
            uint8_t r_st = add_local(fc, s_st, true, node->line);
            uint8_t r_ct = add_local(fc, s_ct, false, node->line);

            if (node->as.for_in.iter_expr->kind == AST_CALL ||
                node->as.for_in.iter_expr->kind == AST_METHOD_CALL) {
                compile_call_into(fc, node->as.for_in.iter_expr, r_fn, 3);
            } else {
                compile_expr_into(fc, node->as.for_in.iter_expr, r_fn);
                emit(fc, cy_ins_abc(OP_LOADNIL, r_st, 1, 0), node->line);
            }

            int iter_outer_depth = fc->scope_depth;
            begin_scope(fc);

            uint8_t r_v1 = add_local(fc, node->as.for_in.var1, false, node->line);
            uint8_t r_v2 = (node->as.for_in.var2.len > 0)
                ? add_local(fc, node->as.for_in.var2, false, node->line)
                : alloc_reg(fc, node->line);
            (void)r_v2;

            uint32_t loop_start = fc->proto->code_count;
            CyLoopCtx* loop = &fc->loops[fc->loop_count++];
            loop->start_pc    = loop_start;
            loop->scope_depth = iter_outer_depth;
            loop->break_count = 0;

            /* Call r_fn(r_st, r_ct) -> 2 results in r_v1, r_v2 */
            uint8_t call_base = alloc_reg(fc, node->line);
            uint8_t arg1      = alloc_reg(fc, node->line);
            uint8_t arg2      = alloc_reg(fc, node->line);
            emit(fc, cy_ins_abc(OP_MOVE, call_base, r_fn, 0), node->line);
            emit(fc, cy_ins_abc(OP_MOVE, arg1, r_st, 0), node->line);
            emit(fc, cy_ins_abc(OP_MOVE, arg2, r_ct, 0), node->line);
            emit(fc, cy_ins_abc(OP_CALL, call_base, 2, 2), node->line);
            emit(fc, cy_ins_abc(OP_MOVE, r_v1, call_base, 0), node->line);
            if (node->as.for_in.var2.len > 0) {
                emit(fc, cy_ins_abc(OP_MOVE, r_v2, (uint8_t)(call_base + 1u), 0), node->line);
            }

            /* Exit when r_v1 == nil */
            uint8_t r_nil = alloc_reg(fc, node->line);
            uint8_t r_eq  = alloc_reg(fc, node->line);
            emit(fc, cy_ins_abc(OP_LOADNIL, r_nil, 0, 0), node->line);
            emit(fc, cy_ins_abc(OP_EQ, r_eq, r_v1, r_nil), node->line);
            uint32_t j_exit = emit_jump(fc, OP_JMP_TRUE, r_eq, node->line);

            /* Advance control variable */
            emit(fc, cy_ins_abc(OP_MOVE, r_ct, r_v1, 0), node->line);

            /* Reset temp regs before body */
            fc->reg_top = (uint8_t)(fc->locals[fc->local_count - 1].reg + 1u);

            compile_stmt(fc, node->as.for_in.body);

            /* Close per-iteration loop variables (r_v1, r_v2) before next iteration */
            close_scope_upvalues(fc, iter_outer_depth, node->line);

            int32_t back = (int32_t)loop_start - (int32_t)fc->proto->code_count - 1;
            emit(fc, cy_ins_asbx(OP_JMP, 0, back), node->line);

            patch_jump(fc, j_exit);
            for (uint32_t i = 0; i < loop->break_count; i++) {
                patch_jump(fc, loop->break_pcs[i]);
            }
            fc->loop_count--;
            end_scope(fc, node->line);
            end_scope(fc, node->line);
            break;
        }

        case AST_BREAK: {
            if (fc->loop_count == 0) {
                compile_error(fc, node->line, "'break' outside of loop");
                break;
            }
            CyLoopCtx* loop = &fc->loops[fc->loop_count - 1];
            close_scope_upvalues(fc, loop->scope_depth, node->line);
            uint32_t j = emit_jump(fc, OP_JMP, 0, node->line);
            if (loop->break_count < CY_MAX_BREAKS) {
                loop->break_pcs[loop->break_count++] = j;
            }
            break;
        }

        case AST_CONTINUE: {
            if (fc->loop_count == 0) {
                compile_error(fc, node->line, "'continue' outside of loop");
                break;
            }
            CyLoopCtx* loop = &fc->loops[fc->loop_count - 1];
            close_scope_upvalues(fc, loop->scope_depth, node->line);
            int32_t back = (int32_t)loop->start_pc - (int32_t)fc->proto->code_count - 1;
            emit(fc, cy_ins_asbx(OP_JMP, 0, back), node->line);
            break;
        }

        case AST_RETURN: {
            uint32_t n = node->as.ret_stmt.count;
            uint8_t base = fc->reg_top;
            for (uint32_t i = 0; i < n; i++) {
                uint8_t r = alloc_reg(fc, node->line);
                compile_expr_into(fc, node->as.ret_stmt.values[i], r);
            }
            close_scope_upvalues(fc, 0, node->line);
            emit(fc, cy_ins_abc(OP_RETURN, base, (uint8_t)n, 0), node->line);
            break;
        }

        case AST_EXPR_STMT: {
            uint8_t r = alloc_reg(fc, node->line);
            compile_expr_into(fc, node->as.expr_stmt.expr, r);
            break;
        }

        default:
            compile_error(fc, node->line, "unexpected AST node in statement");
            break;
    }

    fc->reg_top = saved_top;
}

CyProto* cy_compile(CyVM* vm, const CyAstNode* program, const char* chunk_name,
                    char* err_buf, size_t err_buf_size) {
    CyCompilerState state = { .vm = vm, .had_error = false };
    CyString* name = cy_string_from_cstr(vm, chunk_name != nullptr ? chunk_name : "<main>");

    CyFuncCompiler top = { 0 };
    top.state = &state;
    top.proto = cy_proto_new(vm, name);

    cy_vm_push_root(vm, cy_obj_val((CyObj*)top.proto));

    for (uint32_t i = 0; i < program->as.block.count && !state.had_error; i++) {
        compile_stmt(&top, program->as.block.stmts[i]);
    }
    close_scope_upvalues(&top, -1, 1);
    emit(&top, cy_ins_abc(OP_RETURN, 0, 0, 0), 1);

    cy_vm_pop_root(vm);

    if (state.had_error) {
        if (err_buf != nullptr && err_buf_size > 0) {
            snprintf(err_buf, err_buf_size, "%s", state.error_msg);
        }
        return nullptr;
    }
    return top.proto;
}
