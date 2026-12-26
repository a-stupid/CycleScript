#include "checker.h"

#include <stdarg.h>

#define CY_CHK_MAX_SYMS 512

typedef struct CyChkSym {
    CyStrSlice      name;
    int             depth;
    enum CyTypeHint hint;
    bool            is_const;
    bool            is_func;
    uint32_t        param_count;
    enum CyTypeHint param_hints[16];
} CyChkSym;

typedef struct CyChecker {
    CyChkSym syms[CY_CHK_MAX_SYMS];
    uint32_t sym_count;
    int      depth;
    FILE*    out;
    size_t   warning_count;
} CyChecker;

static bool slice_eq(CyStrSlice a, CyStrSlice b) {
    return a.len == b.len && (a.len == 0 || memcmp(a.ptr, b.ptr, a.len) == 0);
}

static const char* hint_name(enum CyTypeHint h) {
    switch (h) {
        case CY_HINT_INT:     return "int";
        case CY_HINT_FLOAT:   return "float";
        case CY_HINT_STRING:  return "string";
        case CY_HINT_UNKNOWN: return "any";
    }
    return "any";
}

static bool hints_compatible(enum CyTypeHint expected, enum CyTypeHint actual) {
    if (expected == CY_HINT_UNKNOWN || actual == CY_HINT_UNKNOWN) return true;
    if (expected == actual) return true;
    /* Widening int -> float is allowed cleanly */
    if (expected == CY_HINT_FLOAT && actual == CY_HINT_INT) return true;
    return false;
}

static void warn(CyChecker* c, uint32_t line, const char* fmt, ...) {
    c->warning_count++;
    if (c->out == nullptr) return;
    fprintf(c->out, "[line %u] Warning: ", line);
    va_list args;
    va_start(args, fmt);
    vfprintf(c->out, fmt, args);
    va_end(args);
    fputc('\n', c->out);
}

static bool is_builtin_name(CyStrSlice s) {
    static const char* builtins[] = {
        "print", "tostring", "tonumber", "typeof",
        "setmetatable", "getmetatable", "ipairs", "pairs",
        "error", "assert", "pcall", "xpcall", "traceback",
        "import", "reload", "math",
    };
    for (size_t i = 0; i < sizeof(builtins) / sizeof(builtins[0]); i++) {
        size_t len = strlen(builtins[i]);
        if (s.len == len && memcmp(s.ptr, builtins[i], len) == 0) return true;
    }
    return false;
}

static const CyChkSym* lookup_sym(const CyChecker* c, CyStrSlice name) {
    for (int i = (int)c->sym_count - 1; i >= 0; i--) {
        if (slice_eq(c->syms[i].name, name)) return &c->syms[i];
    }
    return nullptr;
}

static void add_sym(CyChecker* c, CyStrSlice name, enum CyTypeHint hint, bool is_const) {
    if (c->sym_count >= CY_CHK_MAX_SYMS) return;
    CyChkSym* s = &c->syms[c->sym_count++];
    memset(s, 0, sizeof(*s));
    s->name     = name;
    s->depth    = c->depth;
    s->hint     = hint;
    s->is_const = is_const;
}

static void add_func_sym(CyChecker* c, CyStrSlice name,
                         const enum CyTypeHint* param_hints, uint32_t param_count) {
    if (c->sym_count >= CY_CHK_MAX_SYMS) return;
    CyChkSym* s = &c->syms[c->sym_count++];
    memset(s, 0, sizeof(*s));
    s->name        = name;
    s->depth       = c->depth;
    s->is_const    = true;
    s->is_func     = true;
    s->param_count = param_count;
    for (uint32_t i = 0; i < param_count && i < 16; i++) {
        s->param_hints[i] = param_hints != nullptr ? param_hints[i] : CY_HINT_UNKNOWN;
    }
}

static void pop_scope(CyChecker* c) {
    while (c->sym_count > 0 && c->syms[c->sym_count - 1].depth == c->depth) {
        c->sym_count--;
    }
    c->depth--;
}

static void check_stmt(CyChecker* c, const CyAstNode* node);

static enum CyTypeHint check_expr(CyChecker* c, const CyAstNode* node) {
    if (node == nullptr) return CY_HINT_UNKNOWN;

    switch (node->kind) {
        case AST_NIL:    return CY_HINT_UNKNOWN;
        case AST_BOOL:   return CY_HINT_UNKNOWN;
        case AST_INT:    return CY_HINT_INT;
        case AST_FLOAT:  return CY_HINT_FLOAT;
        case AST_STRING: return CY_HINT_STRING;
        case AST_SELF:   return CY_HINT_UNKNOWN;

        case AST_IDENT: {
            const CyChkSym* sym = lookup_sym(c, node->as.str_lit.slice);
            if (sym != nullptr) return sym->hint;
            if (!is_builtin_name(node->as.str_lit.slice)) {
                warn(c, node->line, "undeclared identifier '%.*s'",
                     (int)node->as.str_lit.slice.len, node->as.str_lit.slice.ptr);
            }
            return CY_HINT_UNKNOWN;
        }

        case AST_ARRAY:
            for (uint32_t i = 0; i < node->as.array.count; i++) {
                check_expr(c, node->as.array.elements[i]);
            }
            return CY_HINT_UNKNOWN;

        case AST_TABLE:
            for (uint32_t i = 0; i < node->as.table.count; i++) {
                check_expr(c, node->as.table.fields[i].key);
                check_expr(c, node->as.table.fields[i].value);
            }
            return CY_HINT_UNKNOWN;

        case AST_FUNC_EXPR: {
            c->depth++;
            for (uint32_t i = 0; i < node->as.func_expr.param_count; i++) {
                enum CyTypeHint ph = node->as.func_expr.param_hints != nullptr
                    ? node->as.func_expr.param_hints[i] : CY_HINT_UNKNOWN;
                add_sym(c, node->as.func_expr.params[i], ph, false);
            }
            for (uint32_t i = 0; i < node->as.func_expr.body->as.block.count; i++) {
                check_stmt(c, node->as.func_expr.body->as.block.stmts[i]);
            }
            pop_scope(c);
            return CY_HINT_UNKNOWN;
        }

        case AST_UNARY: {
            enum CyTypeHint op_h = check_expr(c, node->as.unary.operand);
            if (node->as.unary.op == TOK_MINUS) return op_h;
            if (node->as.unary.op == TOK_TILDE || node->as.unary.op == TOK_HASH) return CY_HINT_INT;
            return CY_HINT_UNKNOWN;
        }

        case AST_BINARY: {
            enum CyTypeHint lh = check_expr(c, node->as.binary.left);
            enum CyTypeHint rh = check_expr(c, node->as.binary.right);
            enum CyTokenType op = node->as.binary.op;
            if (op == TOK_PLUS && (lh == CY_HINT_STRING || rh == CY_HINT_STRING)) {
                return CY_HINT_STRING;
            }
            if (op == TOK_PLUS || op == TOK_MINUS || op == TOK_STAR ||
                op == TOK_SLASH_SLASH || op == TOK_PERCENT || op == TOK_STAR_STAR) {
                if (lh == CY_HINT_INT && rh == CY_HINT_INT) return CY_HINT_INT;
                if (lh == CY_HINT_FLOAT || rh == CY_HINT_FLOAT) return CY_HINT_FLOAT;
            }
            if (op == TOK_SLASH) return CY_HINT_FLOAT;
            if (op == TOK_AMP || op == TOK_PIPE || op == TOK_CARET ||
                op == TOK_LSHIFT || op == TOK_RSHIFT || op == TOK_URSHIFT) {
                return CY_HINT_INT;
            }
            return CY_HINT_UNKNOWN;
        }

        case AST_FIELD:
            check_expr(c, node->as.field_expr.object);
            return CY_HINT_UNKNOWN;

        case AST_INDEX:
            check_expr(c, node->as.index_expr.object);
            check_expr(c, node->as.index_expr.index);
            return CY_HINT_UNKNOWN;

        case AST_CALL: {
            const CyChkSym* fn_sym = nullptr;
            if (node->as.call.callee->kind == AST_IDENT) {
                fn_sym = lookup_sym(c, node->as.call.callee->as.str_lit.slice);
            }
            check_expr(c, node->as.call.callee);

            if (fn_sym != nullptr && fn_sym->is_func) {
                if (node->as.call.arg_count != fn_sym->param_count) {
                    warn(c, node->line, "function '%.*s' expects %u argument(s), got %u",
                         (int)fn_sym->name.len, fn_sym->name.ptr,
                         fn_sym->param_count, node->as.call.arg_count);
                }
            }
            for (uint32_t i = 0; i < node->as.call.arg_count; i++) {
                enum CyTypeHint ah = check_expr(c, node->as.call.args[i]);
                if (fn_sym != nullptr && fn_sym->is_func && i < fn_sym->param_count && i < 16) {
                    enum CyTypeHint expected = fn_sym->param_hints[i];
                    if (!hints_compatible(expected, ah)) {
                        warn(c, node->line,
                             "argument %u of '%.*s' expects '%s', got '%s'",
                             i + 1u, (int)fn_sym->name.len, fn_sym->name.ptr,
                             hint_name(expected), hint_name(ah));
                    }
                }
            }
            return CY_HINT_UNKNOWN;
        }

        case AST_METHOD_CALL:
            check_expr(c, node->as.method_call.object);
            for (uint32_t i = 0; i < node->as.method_call.arg_count; i++) {
                check_expr(c, node->as.method_call.args[i]);
            }
            return CY_HINT_UNKNOWN;

        default:
            return CY_HINT_UNKNOWN;
    }
}

static void check_stmt(CyChecker* c, const CyAstNode* node) {
    if (node == nullptr) return;

    switch (node->kind) {
        case AST_TYPE_DECL:
            break;

        case AST_BLOCK:
            c->depth++;
            for (uint32_t i = 0; i < node->as.block.count; i++) {
                check_stmt(c, node->as.block.stmts[i]);
            }
            pop_scope(c);
            break;

        case AST_VAR_DECL: {
            enum CyTypeHint init_h = CY_HINT_UNKNOWN;
            if (node->as.var_decl.init != nullptr) {
                init_h = check_expr(c, node->as.var_decl.init);
            }
            enum CyTypeHint decl_h = node->as.var_decl.type_hint;
            if (node->as.var_decl.name_count == 1 && !hints_compatible(decl_h, init_h)) {
                warn(c, node->line, "variable '%.*s' annotated as '%s', initialized with '%s'",
                     (int)node->as.var_decl.names[0].len, node->as.var_decl.names[0].ptr,
                     hint_name(decl_h), hint_name(init_h));
            }
            for (uint32_t i = 0; i < node->as.var_decl.name_count; i++) {
                add_sym(c, node->as.var_decl.names[i],
                        (i == 0 ? decl_h : CY_HINT_UNKNOWN),
                        node->as.var_decl.is_const);
            }
            break;
        }

        case AST_FUNC_DECL: {
            if (node->as.func_decl.owner.len > 0) {
                if (lookup_sym(c, node->as.func_decl.owner) == nullptr &&
                    !is_builtin_name(node->as.func_decl.owner)) {
                    warn(c, node->line, "undeclared table '%.*s' in function declaration",
                         (int)node->as.func_decl.owner.len, node->as.func_decl.owner.ptr);
                }
            } else {
                add_func_sym(c, node->as.func_decl.name,
                             node->as.func_decl.param_hints, node->as.func_decl.param_count);
            }
            c->depth++;
            for (uint32_t i = 0; i < node->as.func_decl.param_count; i++) {
                enum CyTypeHint ph = node->as.func_decl.param_hints != nullptr
                    ? node->as.func_decl.param_hints[i] : CY_HINT_UNKNOWN;
                add_sym(c, node->as.func_decl.params[i], ph, false);
            }
            for (uint32_t i = 0; i < node->as.func_decl.body->as.block.count; i++) {
                check_stmt(c, node->as.func_decl.body->as.block.stmts[i]);
            }
            pop_scope(c);
            break;
        }

        case AST_ASSIGN: {
            enum CyTypeHint rh = check_expr(c, node->as.assign.rhs);
            if (node->as.assign.lhs->kind == AST_IDENT) {
                CyStrSlice name = node->as.assign.lhs->as.str_lit.slice;
                const CyChkSym* sym = lookup_sym(c, name);
                if (sym == nullptr && !is_builtin_name(name)) {
                    warn(c, node->line, "assignment to undeclared identifier '%.*s'",
                         (int)name.len, name.ptr);
                } else if (sym != nullptr) {
                    if (sym->is_const) {
                        warn(c, node->line, "cannot reassign const variable '%.*s'",
                             (int)name.len, name.ptr);
                    } else if (node->as.assign.op == TOK_ASSIGN && !hints_compatible(sym->hint, rh)) {
                        warn(c, node->line, "assigning '%s' to variable '%.*s' annotated as '%s'",
                             hint_name(rh), (int)name.len, name.ptr, hint_name(sym->hint));
                    }
                }
            } else {
                check_expr(c, node->as.assign.lhs);
            }
            break;
        }

        case AST_IF:
            check_expr(c, node->as.if_stmt.cond);
            check_stmt(c, node->as.if_stmt.then_branch);
            check_stmt(c, node->as.if_stmt.else_branch);
            break;

        case AST_WHILE:
            check_expr(c, node->as.while_stmt.cond);
            check_stmt(c, node->as.while_stmt.body);
            break;

        case AST_FOR_IN:
            check_expr(c, node->as.for_in.iter_expr);
            c->depth++;
            add_sym(c, node->as.for_in.var1, CY_HINT_UNKNOWN, false);
            if (node->as.for_in.var2.len > 0) {
                add_sym(c, node->as.for_in.var2, CY_HINT_UNKNOWN, false);
            }
            check_stmt(c, node->as.for_in.body);
            pop_scope(c);
            break;

        case AST_RETURN:
            for (uint32_t i = 0; i < node->as.ret_stmt.count; i++) {
                check_expr(c, node->as.ret_stmt.values[i]);
            }
            break;

        case AST_EXPR_STMT:
            check_expr(c, node->as.expr_stmt.expr);
            break;

        case AST_BREAK:
        case AST_CONTINUE:
        default:
            break;
    }
}

enum CyStatus cy_check_ast(const CyAstNode* program, FILE* out, size_t* out_warning_count) {
    CyChecker c = { .sym_count = 0, .depth = 0, .out = out, .warning_count = 0 };
    for (uint32_t i = 0; i < program->as.block.count; i++) {
        check_stmt(&c, program->as.block.stmts[i]);
    }
    if (out_warning_count != nullptr) {
        *out_warning_count = c.warning_count;
    }
    return CY_OK;
}

enum CyStatus cy_check_source(const char* source, FILE* out, size_t* out_warning_count) {
    CyAstArena arena;
    cy_ast_arena_init(&arena);
    char err[256] = { 0 };
    CyAstNode* ast = cy_parse(source, &arena, err, sizeof(err));
    if (ast == nullptr) {
        if (out != nullptr) fprintf(out, "%s\n", err);
        cy_ast_arena_free(&arena);
        return CY_ERR_SYNTAX;
    }
    enum CyStatus st = cy_check_ast(ast, out, out_warning_count);
    cy_ast_arena_free(&arena);
    return st;
}
