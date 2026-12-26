#include "parser.h"

#include <stdarg.h>

/* ===================== AST Arena ===================== */

static const size_t CY_ARENA_BLOCK_SIZE = 16 * 1024;

void cy_ast_arena_init(CyAstArena* a) {
    a->head = nullptr;
}

void* cy_ast_arena_alloc(CyAstArena* a, size_t size) {
    size = (size + 7u) & ~7u; /* 8-byte align */
    if (a->head == nullptr || a->head->used + size > a->head->cap) {
        size_t cap = size > CY_ARENA_BLOCK_SIZE ? size : CY_ARENA_BLOCK_SIZE;
        CyAstArenaBlock* b = (CyAstArenaBlock*)malloc(sizeof(CyAstArenaBlock) + cap);
        if (b == nullptr) abort();
        b->next = a->head;
        b->used = 0;
        b->cap  = cap;
        a->head = b;
    }
    void* ptr = a->head->data + a->head->used;
    a->head->used += size;
    memset(ptr, 0, size);
    return ptr;
}

void cy_ast_arena_free(CyAstArena* a) {
    CyAstArenaBlock* b = a->head;
    while (b != nullptr) {
        CyAstArenaBlock* next = b->next;
        free(b);
        b = next;
    }
    a->head = nullptr;
}

/* ===================== Parser Helpers ===================== */

static void parse_error(CyParser* p, uint32_t line, const char* fmt, ...) {
    if (p->had_error) return;
    p->had_error  = true;
    p->error_line = line;
    va_list args;
    va_start(args, fmt);
    int n = snprintf(p->error_msg, sizeof(p->error_msg), "[line %u] Syntax error: ", line);
    if (n > 0 && (size_t)n < sizeof(p->error_msg)) {
        vsnprintf(p->error_msg + n, sizeof(p->error_msg) - (size_t)n, fmt, args);
    }
    va_end(args);
}

static CyToken advance_tok(CyParser* p) {
    CyToken prev = p->cur;
    p->cur = p->nxt;
    p->nxt = cy_lexer_next(&p->lexer);
    if (p->cur.type == TOK_ERROR) {
        parse_error(p, p->cur.line, "%.*s", (int)p->cur.length, p->cur.start);
    }
    return prev;
}

static bool check(const CyParser* p, enum CyTokenType t) {
    return p->cur.type == t;
}

static bool match_tok(CyParser* p, enum CyTokenType t) {
    if (!check(p, t)) return false;
    advance_tok(p);
    return true;
}

static CyToken expect(CyParser* p, enum CyTokenType t, const char* msg) {
    if (check(p, t)) return advance_tok(p);
    parse_error(p, p->cur.line, "%s (got '%s')", msg, cy_token_type_name(p->cur.type));
    return p->cur;
}

static CyAstNode* new_node(CyParser* p, enum CyAstKind kind, uint32_t line) {
    CyAstNode* n = (CyAstNode*)cy_ast_arena_alloc(p->arena, sizeof(CyAstNode));
    n->kind = kind;
    n->line = line;
    return n;
}

static CyStrSlice tok_slice(CyToken t) {
    return (CyStrSlice){ .ptr = t.start, .len = t.length };
}

static CyStrSlice unescape_string(CyParser* p, CyToken t) {
    /* Strip surrounding quotes and decode escape sequences into arena */
    const char* src = t.start + 1;
    uint32_t    len = t.length >= 2 ? t.length - 2 : 0;
    char*       buf = (char*)cy_ast_arena_alloc(p->arena, len + 1u);
    uint32_t    out = 0;

    for (uint32_t i = 0; i < len; i++) {
        if (src[i] == '\\' && i + 1 < len) {
            i++;
            switch (src[i]) {
                case 'n':  buf[out++] = '\n'; break;
                case 'r':  buf[out++] = '\r'; break;
                case 't':  buf[out++] = '\t'; break;
                case '\\': buf[out++] = '\\'; break;
                case '"':  buf[out++] = '"';  break;
                case '\'': buf[out++] = '\''; break;
                case '0':  buf[out++] = '\0'; break;
                default:   buf[out++] = src[i]; break;
            }
        } else {
            buf[out++] = src[i];
        }
    }
    buf[out] = '\0';
    return (CyStrSlice){ .ptr = buf, .len = out };
}

/* ===================== Type Annotation Parser (Erased at Compile Time) ===================== */

static void skip_type_expr(CyParser* p);

static void skip_type_atom(CyParser* p) {
    if (p->had_error) return;

    if (match_tok(p, TOK_NIL)) {
        /* nil type */
    } else if (match_tok(p, TOK_STRING)) {
        /* string literal type e.g. "idle" */
    } else if (match_tok(p, TOK_FUNCTION)) {
        expect(p, TOK_LPAREN, "expected '(' in function type");
        while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF) && !p->had_error) {
            skip_type_expr(p);
            /* Optional parameter name after type: function(Enemy target, int amount) */
            if (check(p, TOK_IDENT)) {
                advance_tok(p);
            }
            if (!match_tok(p, TOK_COMMA)) break;
        }
        expect(p, TOK_RPAREN, "expected ')' in function type");
        /* Optional return type if next token starts a type atom and isn't delimiter */
        if (check(p, TOK_IDENT) || check(p, TOK_NIL) || check(p, TOK_LBRACE)) {
            if (!p->cur.preceded_by_newline) {
                skip_type_expr(p);
            }
        }
    } else if (match_tok(p, TOK_LBRACE)) {
        /* Inline structural type: { int phase, function castUlt() } */
        while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF) && !p->had_error) {
            if (match_tok(p, TOK_FUNCTION)) {
                expect(p, TOK_IDENT, "expected method name in type");
                expect(p, TOK_LPAREN, "expected '(' in method type");
                while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF) && !p->had_error) {
                    skip_type_expr(p);
                    if (check(p, TOK_IDENT)) advance_tok(p);
                    if (!match_tok(p, TOK_COMMA)) break;
                }
                expect(p, TOK_RPAREN, "expected ')'");
                if (!check(p, TOK_RBRACE) && !check(p, TOK_COMMA) &&
                    !check(p, TOK_SEMICOLON) && !p->cur.preceded_by_newline) {
                    skip_type_expr(p);
                }
            } else {
                skip_type_expr(p);
                expect(p, TOK_IDENT, "expected field name in type body");
            }
            match_tok(p, TOK_COMMA);
            match_tok(p, TOK_SEMICOLON);
        }
        expect(p, TOK_RBRACE, "expected '}' to close type body");
    } else if (check(p, TOK_IDENT)) {
        advance_tok(p);
        /* Optional array suffix `int[]` */
        while (check(p, TOK_LBRACKET) && p->nxt.type == TOK_RBRACKET) {
            advance_tok(p);
            advance_tok(p);
        }
    } else {
        parse_error(p, p->cur.line, "expected type name");
    }
}

static enum CyTypeHint parse_type_hint_expr(CyParser* p) {
    enum CyTypeHint hint = CY_HINT_UNKNOWN;
    if (check(p, TOK_IDENT) && p->nxt.type != TOK_LBRACKET &&
        p->nxt.type != TOK_PIPE && p->nxt.type != TOK_AMP) {
        if (p->cur.length == 3 && memcmp(p->cur.start, "int", 3) == 0) {
            hint = CY_HINT_INT;
        } else if (p->cur.length == 5 && memcmp(p->cur.start, "float", 5) == 0) {
            hint = CY_HINT_FLOAT;
        } else if (p->cur.length == 6 && memcmp(p->cur.start, "string", 6) == 0) {
            hint = CY_HINT_STRING;
        }
    }
    skip_type_atom(p);
    while (!p->had_error && (match_tok(p, TOK_PIPE) || match_tok(p, TOK_AMP))) {
        hint = CY_HINT_UNKNOWN;
        skip_type_atom(p);
    }
    return hint;
}

static void skip_type_expr(CyParser* p) {
    (void)parse_type_hint_expr(p);
}

/*
 * LL(2) check: does the current position start with an optional Hybrid Type
 * followed by a variable/parameter identifier?
 *
 * Examples WITH type:
 *   int count          -> IDENT followed by IDENT
 *   int[] items        -> IDENT followed by '['
 *   Enemy | nil target -> IDENT followed by '|'
 *   Enemy & {..} boss  -> IDENT followed by '&'
 *   function(...) cb   -> FUNCTION
 *
 * Examples WITHOUT type:
 *   count = 0          -> IDENT followed by '='
 *   count, other       -> IDENT followed by ','
 *   count)             -> IDENT followed by ')'
 *   count \n           -> IDENT followed by newline/EOF
 */
static bool looks_like_typed_binding(const CyParser* p) {
    if (p->cur.type == TOK_FUNCTION || p->cur.type == TOK_LBRACE || p->cur.type == TOK_STRING) {
        return true;
    }
    if (p->cur.type == TOK_IDENT) {
        enum CyTokenType n = p->nxt.type;
        if (n == TOK_IDENT || n == TOK_PIPE || n == TOK_AMP || n == TOK_LBRACKET) {
            return !p->nxt.preceded_by_newline;
        }
    }
    return false;
}

/* ===================== Forward Declarations ===================== */

static CyAstNode* parse_stmt(CyParser* p);
static CyAstNode* parse_block(CyParser* p);
static CyAstNode* parse_expr(CyParser* p);
static CyAstNode* parse_precedence(CyParser* p, int min_prec);

/* ===================== Expressions (Pratt Parser) ===================== */

static int binary_precedence(enum CyTokenType t) {
    switch (t) {
        case TOK_OR:          return 1;
        case TOK_AND:         return 2;
        case TOK_EQ:
        case TOK_NEQ:         return 3;
        case TOK_LT:
        case TOK_LE:
        case TOK_GT:
        case TOK_GE:          return 4;
        case TOK_PIPE:        return 5;
        case TOK_CARET:       return 6;
        case TOK_AMP:         return 7;
        case TOK_LSHIFT:
        case TOK_RSHIFT:
        case TOK_URSHIFT:     return 8;
        case TOK_PLUS:
        case TOK_MINUS:       return 9;
        case TOK_STAR:
        case TOK_SLASH:
        case TOK_SLASH_SLASH:
        case TOK_PERCENT:     return 10;
        case TOK_STAR_STAR:   return 11; /* Right-associative */
        default:              return 0;
    }
}

static bool is_assign_op(enum CyTokenType t) {
    switch (t) {
        case TOK_ASSIGN:
        case TOK_PLUS_ASSIGN:
        case TOK_MINUS_ASSIGN:
        case TOK_STAR_ASSIGN:
        case TOK_POW_ASSIGN:
        case TOK_SLASH_ASSIGN:
        case TOK_FLOOR_DIV_ASSIGN:
        case TOK_PERCENT_ASSIGN:
        case TOK_AMP_ASSIGN:
        case TOK_PIPE_ASSIGN:
        case TOK_CARET_ASSIGN:
        case TOK_LSHIFT_ASSIGN:
        case TOK_RSHIFT_ASSIGN:
        case TOK_URSHIFT_ASSIGN:
            return true;
        default:
            return false;
    }
}

static void parse_param_list(CyParser* p, CyStrSlice** out_params,
                             enum CyTypeHint** out_hints, uint32_t* out_count) {
    expect(p, TOK_LPAREN, "expected '(' for parameter list");
    CyStrSlice buf[64];
    enum CyTypeHint hbuf[64];
    uint32_t count = 0;

    while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF) && !p->had_error) {
        enum CyTypeHint hint = CY_HINT_UNKNOWN;
        if (looks_like_typed_binding(p)) {
            hint = parse_type_hint_expr(p);
        }
        CyToken name = check(p, TOK_SELF)
            ? advance_tok(p)
            : expect(p, TOK_IDENT, "expected parameter name");
        if (count < 64) {
            buf[count]  = tok_slice(name);
            hbuf[count] = hint;
            count++;
        }
        if (!match_tok(p, TOK_COMMA)) break;
    }
    expect(p, TOK_RPAREN, "expected ')' after parameters");

    /* Optional return type before '{' */
    if (!check(p, TOK_LBRACE) && !check(p, TOK_EOF) && !p->had_error) {
        skip_type_expr(p);
    }

    if (count > 0) {
        CyStrSlice* arr = (CyStrSlice*)cy_ast_arena_alloc(p->arena, sizeof(CyStrSlice) * count);
        memcpy(arr, buf, sizeof(CyStrSlice) * count);
        enum CyTypeHint* harr = (enum CyTypeHint*)cy_ast_arena_alloc(p->arena, sizeof(enum CyTypeHint) * count);
        memcpy(harr, hbuf, sizeof(enum CyTypeHint) * count);
        *out_params = arr;
        *out_hints  = harr;
    } else {
        *out_params = nullptr;
        *out_hints  = nullptr;
    }
    *out_count = count;
}

static CyAstNode* parse_primary(CyParser* p) {
    CyToken t = p->cur;

    if (match_tok(p, TOK_NIL)) {
        return new_node(p, AST_NIL, t.line);
    }
    if (match_tok(p, TOK_TRUE) || match_tok(p, TOK_FALSE)) {
        CyAstNode* n = new_node(p, AST_BOOL, t.line);
        n->as.bool_lit.value = (t.type == TOK_TRUE);
        return n;
    }
    if (match_tok(p, TOK_INT)) {
        CyAstNode* n = new_node(p, AST_INT, t.line);
        n->as.int_lit.value = t.literal.integer;
        return n;
    }
    if (match_tok(p, TOK_FLOAT)) {
        CyAstNode* n = new_node(p, AST_FLOAT, t.line);
        n->as.float_lit.value = t.literal.number;
        return n;
    }
    if (match_tok(p, TOK_STRING)) {
        CyAstNode* n = new_node(p, AST_STRING, t.line);
        n->as.str_lit.slice = unescape_string(p, t);
        return n;
    }
    if (match_tok(p, TOK_SELF)) {
        return new_node(p, AST_SELF, t.line);
    }
    if (match_tok(p, TOK_IDENT) || match_tok(p, TOK_IMPORT)) {
        CyAstNode* n = new_node(p, AST_IDENT, t.line);
        n->as.str_lit.slice = tok_slice(t);
        return n;
    }
    if (match_tok(p, TOK_LPAREN)) {
        CyAstNode* inner = parse_expr(p);
        expect(p, TOK_RPAREN, "expected ')' after expression");
        return inner;
    }
    if (match_tok(p, TOK_LBRACKET)) {
        /* Array literal [e0, e1, ...] */
        CyAstNode* elems[256];
        uint32_t count = 0;
        while (!check(p, TOK_RBRACKET) && !check(p, TOK_EOF) && !p->had_error) {
            CyAstNode* e = parse_expr(p);
            if (count < 256) elems[count++] = e;
            if (!match_tok(p, TOK_COMMA)) break;
        }
        expect(p, TOK_RBRACKET, "expected ']' to close array literal");
        CyAstNode* n = new_node(p, AST_ARRAY, t.line);
        n->as.array.count = count;
        if (count > 0) {
            n->as.array.elements = (CyAstNode**)cy_ast_arena_alloc(p->arena, sizeof(CyAstNode*) * count);
            memcpy(n->as.array.elements, elems, sizeof(CyAstNode*) * count);
        }
        return n;
    }
    if (match_tok(p, TOK_LBRACE)) {
        /* Table literal { key: val, [expr]: val } */
        CyTableFieldAst fields[256];
        uint32_t count = 0;
        while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF) && !p->had_error) {
            CyAstNode* key = nullptr;
            if (match_tok(p, TOK_LBRACKET)) {
                key = parse_expr(p);
                expect(p, TOK_RBRACKET, "expected ']' after computed table key");
                expect(p, TOK_COLON, "expected ':' after computed table key");
            } else if (check(p, TOK_IDENT)) {
                CyToken kt = advance_tok(p);
                key = new_node(p, AST_STRING, kt.line);
                key->as.str_lit.slice = tok_slice(kt);
                expect(p, TOK_COLON, "expected ':' after table field name");
            } else if (check(p, TOK_STRING)) {
                CyToken kt = advance_tok(p);
                key = new_node(p, AST_STRING, kt.line);
                key->as.str_lit.slice = unescape_string(p, kt);
                expect(p, TOK_COLON, "expected ':' after table string key");
            } else {
                parse_error(p, p->cur.line, "expected table field key");
                break;
            }
            CyAstNode* val = parse_expr(p);
            if (count < 256) {
                fields[count].key   = key;
                fields[count].value = val;
                count++;
            }
            if (!match_tok(p, TOK_COMMA)) break;
        }
        expect(p, TOK_RBRACE, "expected '}' to close table literal");
        CyAstNode* n = new_node(p, AST_TABLE, t.line);
        n->as.table.count = count;
        if (count > 0) {
            n->as.table.fields = (CyTableFieldAst*)cy_ast_arena_alloc(p->arena, sizeof(CyTableFieldAst) * count);
            memcpy(n->as.table.fields, fields, sizeof(CyTableFieldAst) * count);
        }
        return n;
    }
    if (match_tok(p, TOK_FUNCTION)) {
        CyAstNode* n = new_node(p, AST_FUNC_EXPR, t.line);
        parse_param_list(p, &n->as.func_expr.params, &n->as.func_expr.param_hints,
                         &n->as.func_expr.param_count);
        n->as.func_expr.body = parse_block(p);
        return n;
    }

    parse_error(p, t.line, "unexpected token '%s' in expression", cy_token_type_name(t.type));
    advance_tok(p);
    return new_node(p, AST_NIL, t.line);
}

static CyAstNode* parse_postfix(CyParser* p) {
    CyAstNode* expr = parse_primary(p);

    while (!p->had_error) {
        if (match_tok(p, TOK_DOT)) {
            CyToken field = expect(p, TOK_IDENT, "expected field name after '.'");
            CyAstNode* n = new_node(p, AST_FIELD, field.line);
            n->as.field_expr.object = expr;
            n->as.field_expr.field  = tok_slice(field);
            expr = n;
        } else if (match_tok(p, TOK_COLON)) {
            CyToken method = expect(p, TOK_IDENT, "expected method name after ':'");
            expect(p, TOK_LPAREN, "expected '(' after method name");
            CyAstNode* args[64];
            uint32_t argc = 0;
            while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF) && !p->had_error) {
                CyAstNode* a = parse_expr(p);
                if (argc < 64) args[argc++] = a;
                if (!match_tok(p, TOK_COMMA)) break;
            }
            expect(p, TOK_RPAREN, "expected ')' after method arguments");
            CyAstNode* n = new_node(p, AST_METHOD_CALL, method.line);
            n->as.method_call.object    = expr;
            n->as.method_call.method    = tok_slice(method);
            n->as.method_call.arg_count = argc;
            if (argc > 0) {
                n->as.method_call.args = (CyAstNode**)cy_ast_arena_alloc(p->arena, sizeof(CyAstNode*) * argc);
                memcpy(n->as.method_call.args, args, sizeof(CyAstNode*) * argc);
            }
            expr = n;
        } else if (!p->cur.preceded_by_newline && match_tok(p, TOK_LBRACKET)) {
            uint32_t line = p->cur.line;
            CyAstNode* idx = parse_expr(p);
            expect(p, TOK_RBRACKET, "expected ']' after index expression");
            CyAstNode* n = new_node(p, AST_INDEX, line);
            n->as.index_expr.object = expr;
            n->as.index_expr.index  = idx;
            expr = n;
        } else if (!p->cur.preceded_by_newline && match_tok(p, TOK_LPAREN)) {
            uint32_t line = p->cur.line;
            CyAstNode* args[64];
            uint32_t argc = 0;
            while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF) && !p->had_error) {
                CyAstNode* a = parse_expr(p);
                if (argc < 64) args[argc++] = a;
                if (!match_tok(p, TOK_COMMA)) break;
            }
            expect(p, TOK_RPAREN, "expected ')' after call arguments");
            CyAstNode* n = new_node(p, AST_CALL, line);
            n->as.call.callee    = expr;
            n->as.call.arg_count = argc;
            if (argc > 0) {
                n->as.call.args = (CyAstNode**)cy_ast_arena_alloc(p->arena, sizeof(CyAstNode*) * argc);
                memcpy(n->as.call.args, args, sizeof(CyAstNode*) * argc);
            }
            expr = n;
        } else {
            break;
        }
    }
    return expr;
}

static CyAstNode* parse_unary(CyParser* p) {
    CyToken t = p->cur;
    if (t.type == TOK_MINUS || t.type == TOK_BANG || t.type == TOK_TILDE || t.type == TOK_HASH) {
        advance_tok(p);
        CyAstNode* n = new_node(p, AST_UNARY, t.line);
        n->as.unary.op      = t.type;
        n->as.unary.operand = parse_unary(p);
        return n;
    }
    return parse_postfix(p);
}

static CyAstNode* parse_precedence(CyParser* p, int min_prec) {
    CyAstNode* left = parse_unary(p);

    while (!p->had_error) {
        int prec = binary_precedence(p->cur.type);
        if (prec < min_prec) break;
        /* Avoid accidentally continuing across newline if unary minus starts next statement */
        if (p->cur.preceded_by_newline && p->cur.type == TOK_MINUS) break;

        CyToken op = advance_tok(p);
        int next_min = (op.type == TOK_STAR_STAR) ? prec : (prec + 1);
        CyAstNode* right = parse_precedence(p, next_min);

        CyAstNode* bin = new_node(p, AST_BINARY, op.line);
        bin->as.binary.op    = op.type;
        bin->as.binary.left  = left;
        bin->as.binary.right = right;
        left = bin;
    }
    return left;
}

static CyAstNode* parse_expr(CyParser* p) {
    return parse_precedence(p, 1);
}

/* ===================== Statements ===================== */

static CyAstNode* parse_block(CyParser* p) {
    CyToken open = expect(p, TOK_LBRACE, "expected '{'");
    CyAstNode* buf[512];
    uint32_t count = 0;

    while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF) && !p->had_error) {
        if (match_tok(p, TOK_SEMICOLON)) continue;
        CyAstNode* s = parse_stmt(p);
        if (s != nullptr && count < 512) {
            buf[count++] = s;
        }
    }
    expect(p, TOK_RBRACE, "expected '}'");

    CyAstNode* blk = new_node(p, AST_BLOCK, open.line);
    blk->as.block.count = count;
    if (count > 0) {
        blk->as.block.stmts = (CyAstNode**)cy_ast_arena_alloc(p->arena, sizeof(CyAstNode*) * count);
        memcpy(blk->as.block.stmts, buf, sizeof(CyAstNode*) * count);
    }
    return blk;
}

static CyAstNode* parse_var_decl(CyParser* p, bool is_const, bool is_public, uint32_t line) {
    enum CyTypeHint hint = CY_HINT_UNKNOWN;
    if (looks_like_typed_binding(p)) {
        hint = parse_type_hint_expr(p);
    }

    CyStrSlice names[32];
    uint32_t count = 0;
    do {
        CyToken name = expect(p, TOK_IDENT, "expected variable name");
        if (count < 32) names[count++] = tok_slice(name);
    } while (match_tok(p, TOK_COMMA));

    CyAstNode* init = nullptr;
    if (match_tok(p, TOK_ASSIGN)) {
        init = parse_expr(p);
    } else if (is_const) {
        parse_error(p, line, "const declaration must have an initializer");
    }

    match_tok(p, TOK_SEMICOLON);

    CyAstNode* n = new_node(p, AST_VAR_DECL, line);
    n->as.var_decl.name_count = count;
    n->as.var_decl.names = (CyStrSlice*)cy_ast_arena_alloc(p->arena, sizeof(CyStrSlice) * count);
    memcpy(n->as.var_decl.names, names, sizeof(CyStrSlice) * count);
    n->as.var_decl.init      = init;
    n->as.var_decl.type_hint = hint;
    n->as.var_decl.is_const  = is_const;
    n->as.var_decl.is_public = is_public;
    return n;
}

static CyAstNode* parse_type_decl(CyParser* p, bool is_public, uint32_t line) {
    CyToken name = expect(p, TOK_IDENT, "expected type name");
    if (match_tok(p, TOK_ASSIGN)) {
        skip_type_expr(p);
    } else if (check(p, TOK_LBRACE)) {
        skip_type_atom(p);
    } else {
        parse_error(p, p->cur.line, "expected '=' or '{' in type declaration");
    }
    match_tok(p, TOK_SEMICOLON);

    CyAstNode* n = new_node(p, AST_TYPE_DECL, line);
    n->as.type_decl.name      = tok_slice(name);
    n->as.type_decl.is_public = is_public;
    return n;
}

static CyAstNode* parse_func_decl(CyParser* p, bool is_public, uint32_t line) {
    CyToken first = expect(p, TOK_IDENT, "expected function name");
    CyStrSlice owner = { nullptr, 0 };
    CyStrSlice name  = tok_slice(first);
    bool is_method   = false;

    if (match_tok(p, TOK_COLON)) {
        owner     = name;
        name      = tok_slice(expect(p, TOK_IDENT, "expected method name after ':'"));
        is_method = true;
    } else if (match_tok(p, TOK_DOT)) {
        owner     = name;
        name      = tok_slice(expect(p, TOK_IDENT, "expected function name after '.'"));
        is_method = false;
    }

    CyAstNode* n = new_node(p, AST_FUNC_DECL, line);
    n->as.func_decl.owner     = owner;
    n->as.func_decl.name      = name;
    n->as.func_decl.is_method = is_method;
    n->as.func_decl.is_public = is_public;
    parse_param_list(p, &n->as.func_decl.params, &n->as.func_decl.param_hints,
                     &n->as.func_decl.param_count);
    n->as.func_decl.body = parse_block(p);
    return n;
}

static CyAstNode* parse_if_stmt(CyParser* p, uint32_t line) {
    bool has_paren = match_tok(p, TOK_LPAREN);
    CyAstNode* cond = parse_expr(p);
    if (has_paren) expect(p, TOK_RPAREN, "expected ')' after if condition");

    CyAstNode* then_b = parse_block(p);
    CyAstNode* else_b = nullptr;

    if (match_tok(p, TOK_ELSE)) {
        if (match_tok(p, TOK_IF)) {
            else_b = parse_if_stmt(p, p->cur.line);
        } else {
            else_b = parse_block(p);
        }
    }

    CyAstNode* n = new_node(p, AST_IF, line);
    n->as.if_stmt.cond        = cond;
    n->as.if_stmt.then_branch = then_b;
    n->as.if_stmt.else_branch = else_b;
    return n;
}

static CyAstNode* parse_stmt(CyParser* p) {
    CyToken t = p->cur;

    bool is_public = false;
    if (match_tok(p, TOK_PUBLIC)) {
        is_public = true;
        t = p->cur;
    }

    if (match_tok(p, TOK_LET))      return parse_var_decl(p, false, is_public, t.line);
    if (match_tok(p, TOK_CONST))    return parse_var_decl(p, true,  is_public, t.line);
    if (match_tok(p, TOK_TYPE))     return parse_type_decl(p, is_public, t.line);
    if (match_tok(p, TOK_FUNCTION)) return parse_func_decl(p, is_public, t.line);

    if (is_public) {
        parse_error(p, t.line, "'public' can only precede let, const, function, or type");
        return nullptr;
    }

    if (match_tok(p, TOK_IF)) {
        return parse_if_stmt(p, t.line);
    }

    if (match_tok(p, TOK_WHILE)) {
        bool has_paren = match_tok(p, TOK_LPAREN);
        CyAstNode* cond = parse_expr(p);
        if (has_paren) expect(p, TOK_RPAREN, "expected ')' after while condition");
        CyAstNode* body = parse_block(p);
        CyAstNode* n = new_node(p, AST_WHILE, t.line);
        n->as.while_stmt.cond = cond;
        n->as.while_stmt.body = body;
        return n;
    }

    if (match_tok(p, TOK_FOR)) {
        CyToken v1 = expect(p, TOK_IDENT, "expected loop variable");
        CyStrSlice v2 = { nullptr, 0 };
        if (match_tok(p, TOK_COMMA)) {
            v2 = tok_slice(expect(p, TOK_IDENT, "expected second loop variable"));
        }
        expect(p, TOK_IN, "expected 'in' in for loop");
        CyAstNode* iter = parse_expr(p);
        CyAstNode* body = parse_block(p);
        CyAstNode* n = new_node(p, AST_FOR_IN, t.line);
        n->as.for_in.var1      = tok_slice(v1);
        n->as.for_in.var2      = v2;
        n->as.for_in.iter_expr = iter;
        n->as.for_in.body      = body;
        return n;
    }

    if (match_tok(p, TOK_BREAK)) {
        match_tok(p, TOK_SEMICOLON);
        return new_node(p, AST_BREAK, t.line);
    }

    if (match_tok(p, TOK_CONTINUE)) {
        match_tok(p, TOK_SEMICOLON);
        return new_node(p, AST_CONTINUE, t.line);
    }

    if (match_tok(p, TOK_RETURN)) {
        CyAstNode* vals[32];
        uint32_t count = 0;
        if (!check(p, TOK_RBRACE) && !check(p, TOK_EOF) &&
            !check(p, TOK_SEMICOLON) && !p->cur.preceded_by_newline) {
            do {
                CyAstNode* v = parse_expr(p);
                if (count < 32) vals[count++] = v;
            } while (match_tok(p, TOK_COMMA));
        }
        match_tok(p, TOK_SEMICOLON);
        CyAstNode* n = new_node(p, AST_RETURN, t.line);
        n->as.ret_stmt.count = count;
        if (count > 0) {
            n->as.ret_stmt.values = (CyAstNode**)cy_ast_arena_alloc(p->arena, sizeof(CyAstNode*) * count);
            memcpy(n->as.ret_stmt.values, vals, sizeof(CyAstNode*) * count);
        }
        return n;
    }

    if (check(p, TOK_LBRACE)) {
        return parse_block(p);
    }

    /* Expression statement or Assignment / Compound Assignment */
    CyAstNode* expr = parse_expr(p);
    if (is_assign_op(p->cur.type)) {
        CyToken op = advance_tok(p);
        if (expr->kind != AST_IDENT && expr->kind != AST_FIELD && expr->kind != AST_INDEX) {
            parse_error(p, op.line, "invalid assignment target");
        }
        CyAstNode* rhs = parse_expr(p);
        match_tok(p, TOK_SEMICOLON);
        CyAstNode* n = new_node(p, AST_ASSIGN, op.line);
        n->as.assign.op  = op.type;
        n->as.assign.lhs = expr;
        n->as.assign.rhs = rhs;
        return n;
    }

    match_tok(p, TOK_SEMICOLON);
    CyAstNode* n = new_node(p, AST_EXPR_STMT, t.line);
    n->as.expr_stmt.expr = expr;
    return n;
}

CyAstNode* cy_parse(const char* source, CyAstArena* arena, char* err_buf, size_t err_buf_size) {
    CyParser p = { 0 };
    cy_lexer_init(&p.lexer, source);
    p.arena = arena;
    p.cur   = cy_lexer_next(&p.lexer);
    p.nxt   = cy_lexer_next(&p.lexer);
    if (p.cur.type == TOK_ERROR) {
        parse_error(&p, p.cur.line, "%.*s", (int)p.cur.length, p.cur.start);
    }

    CyAstNode* buf[1024];
    uint32_t count = 0;

    while (!check(&p, TOK_EOF) && !p.had_error) {
        if (match_tok(&p, TOK_SEMICOLON)) continue;
        CyAstNode* s = parse_stmt(&p);
        if (s != nullptr && count < 1024) {
            buf[count++] = s;
        }
    }

    if (p.had_error) {
        if (err_buf != nullptr && err_buf_size > 0) {
            snprintf(err_buf, err_buf_size, "%s", p.error_msg);
        }
        return nullptr;
    }

    CyAstNode* prog = new_node(&p, AST_PROGRAM, 1);
    prog->as.block.count = count;
    if (count > 0) {
        prog->as.block.stmts = (CyAstNode**)cy_ast_arena_alloc(arena, sizeof(CyAstNode*) * count);
        memcpy(prog->as.block.stmts, buf, sizeof(CyAstNode*) * count);
    }
    return prog;
}
