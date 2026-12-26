#ifndef CY_AST_H
#define CY_AST_H

#include "common.h"
#include "lexer.h"

typedef struct CyAstNode CyAstNode;

typedef struct CyAstArenaBlock {
    struct CyAstArenaBlock* next;
    size_t                  used;
    size_t                  cap;
    unsigned char           data[];
} CyAstArenaBlock;

typedef struct CyAstArena {
    CyAstArenaBlock* head;
} CyAstArena;

void  cy_ast_arena_init(CyAstArena* a);
void* cy_ast_arena_alloc(CyAstArena* a, size_t size);
void  cy_ast_arena_free(CyAstArena* a);

typedef struct CyStrSlice {
    const char* ptr;
    uint32_t    len;
} CyStrSlice;

enum CyTypeHint : uint8_t {
    CY_HINT_UNKNOWN = 0,
    CY_HINT_INT,
    CY_HINT_FLOAT,
    CY_HINT_STRING,
};

enum CyAstKind : uint8_t {
    /* Statements */
    AST_PROGRAM = 0,
    AST_BLOCK,
    AST_VAR_DECL,       /* [public] let/const [Type] a [, b...] [= expr] */
    AST_TYPE_DECL,      /* [public] type Name ... (erased at compile time) */
    AST_FUNC_DECL,      /* [public] function [Owner(.|:)]name(...) { ... } */
    AST_IF,
    AST_WHILE,
    AST_FOR_IN,
    AST_BREAK,
    AST_CONTINUE,
    AST_RETURN,
    AST_ASSIGN,         /* lhs = rhs or lhs <op>= rhs */
    AST_EXPR_STMT,

    /* Expressions */
    AST_NIL,
    AST_BOOL,
    AST_INT,
    AST_FLOAT,
    AST_STRING,
    AST_IDENT,
    AST_SELF,
    AST_ARRAY,
    AST_TABLE,
    AST_FUNC_EXPR,
    AST_UNARY,
    AST_BINARY,
    AST_INDEX,          /* obj[idx] */
    AST_FIELD,          /* obj.field */
    AST_CALL,           /* callee(args...) */
    AST_METHOD_CALL,    /* obj:method(args...) */
};

typedef struct CyTableFieldAst {
    CyAstNode* key;     /* AST_STRING for `name: val`, or arbitrary expr for `[expr]: val` */
    CyAstNode* value;
} CyTableFieldAst;

struct CyAstNode {
    enum CyAstKind kind;
    uint32_t       line;

    union {
        struct {
            CyAstNode** stmts;
            uint32_t    count;
        } block;

        struct {
            CyStrSlice*     names;
            uint32_t        name_count;
            CyAstNode*      init;       /* nullptr if uninitialized */
            enum CyTypeHint type_hint;
            bool            is_const;
            bool            is_public;
        } var_decl;

        struct {
            CyStrSlice name;
            bool       is_public;
        } type_decl;

        struct {
            CyStrSlice       owner;      /* len == 0 if standalone function */
            CyStrSlice       name;
            bool             is_method;  /* true for `Owner:name`, false for `Owner.name` */
            bool             is_public;
            CyStrSlice*      params;
            enum CyTypeHint* param_hints;
            uint32_t         param_count;
            CyAstNode*       body;       /* AST_BLOCK */
        } func_decl;

        struct {
            CyStrSlice*      params;
            enum CyTypeHint* param_hints;
            uint32_t         param_count;
            CyAstNode*       body;       /* AST_BLOCK */
        } func_expr;

        struct {
            CyAstNode* cond;
            CyAstNode* then_branch;
            CyAstNode* else_branch; /* nullptr, AST_BLOCK, or nested AST_IF */
        } if_stmt;

        struct {
            CyAstNode* cond;
            CyAstNode* body;
        } while_stmt;

        struct {
            CyStrSlice var1;
            CyStrSlice var2;        /* len == 0 if single variable */
            CyAstNode* iter_expr;
            CyAstNode* body;
        } for_in;

        struct {
            CyAstNode** values;
            uint32_t    count;
        } ret_stmt;

        struct {
            enum CyTokenType op;    /* TOK_ASSIGN or TOK_*_ASSIGN */
            CyAstNode*       lhs;
            CyAstNode*       rhs;
        } assign;

        struct {
            CyAstNode* expr;
        } expr_stmt;

        struct {
            bool value;
        } bool_lit;

        struct {
            int64_t value;
        } int_lit;

        struct {
            double value;
        } float_lit;

        struct {
            CyStrSlice slice;       /* Raw unquoted/unescaped string or ident */
        } str_lit;

        struct {
            CyAstNode** elements;
            uint32_t    count;
        } array;

        struct {
            CyTableFieldAst* fields;
            uint32_t         count;
        } table;

        struct {
            enum CyTokenType op;
            CyAstNode*       operand;
        } unary;

        struct {
            enum CyTokenType op;
            CyAstNode*       left;
            CyAstNode*       right;
        } binary;

        struct {
            CyAstNode* object;
            CyAstNode* index;
        } index_expr;

        struct {
            CyAstNode* object;
            CyStrSlice field;
        } field_expr;

        struct {
            CyAstNode*  callee;
            CyAstNode** args;
            uint32_t    arg_count;
        } call;

        struct {
            CyAstNode*  object;
            CyStrSlice  method;
            CyAstNode** args;
            uint32_t    arg_count;
        } method_call;
    } as;
};

#endif /* CY_AST_H */
