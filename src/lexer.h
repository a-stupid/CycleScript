#ifndef CY_LEXER_H
#define CY_LEXER_H

#include "common.h"

enum CyTokenType : uint8_t {
    /* Special */
    TOK_EOF = 0,
    TOK_ERROR,

    /* Literals & Identifiers */
    TOK_IDENT,
    TOK_INT,
    TOK_FLOAT,
    TOK_STRING,

    /* Keywords */
    TOK_PUBLIC,
    TOK_LET,
    TOK_CONST,
    TOK_FUNCTION,
    TOK_TYPE,
    TOK_NIL,
    TOK_TRUE,
    TOK_FALSE,
    TOK_SELF,
    TOK_IF,
    TOK_ELSE,
    TOK_WHILE,
    TOK_FOR,
    TOK_IN,
    TOK_BREAK,
    TOK_CONTINUE,
    TOK_RETURN,
    TOK_IMPORT,

    /* Delimiters */
    TOK_LPAREN,     /* ( */
    TOK_RPAREN,     /* ) */
    TOK_LBRACE,     /* { */
    TOK_RBRACE,     /* } */
    TOK_LBRACKET,   /* [ */
    TOK_RBRACKET,   /* ] */
    TOK_COMMA,      /* , */
    TOK_DOT,        /* . */
    TOK_COLON,      /* : */
    TOK_SEMICOLON,  /* ; */

    /* Arithmetic & Length */
    TOK_PLUS,        /* + */
    TOK_MINUS,       /* - */
    TOK_STAR,        /* * */
    TOK_STAR_STAR,   /* ** */
    TOK_SLASH,       /* / */
    TOK_SLASH_SLASH, /* // */
    TOK_PERCENT,     /* % */
    TOK_HASH,        /* # */

    /* Bitwise */
    TOK_AMP,        /* & */
    TOK_PIPE,       /* | */
    TOK_CARET,      /* ^ */
    TOK_TILDE,      /* ~ */
    TOK_LSHIFT,     /* << */
    TOK_RSHIFT,     /* >> */
    TOK_URSHIFT,    /* >>> */

    /* Assignment & Compound Assignment */
    TOK_ASSIGN,           /* = */
    TOK_PLUS_ASSIGN,      /* += */
    TOK_MINUS_ASSIGN,     /* -= */
    TOK_STAR_ASSIGN,      /* *= */
    TOK_POW_ASSIGN,       /* **= */
    TOK_SLASH_ASSIGN,     /* /= */
    TOK_FLOOR_DIV_ASSIGN, /* //= */
    TOK_PERCENT_ASSIGN,   /* %= */
    TOK_AMP_ASSIGN,     /* &= */
    TOK_PIPE_ASSIGN,    /* |= */
    TOK_CARET_ASSIGN,   /* ^= */
    TOK_LSHIFT_ASSIGN,  /* <<= */
    TOK_RSHIFT_ASSIGN,  /* >>= */
    TOK_URSHIFT_ASSIGN, /* >>>= */

    /* Comparison & Logical */
    TOK_EQ,         /* == */
    TOK_NEQ,        /* != */
    TOK_LT,         /* < */
    TOK_LE,         /* <= */
    TOK_GT,         /* > */
    TOK_GE,         /* >= */
    TOK_AND,        /* && */
    TOK_OR,         /* || */
    TOK_BANG,       /* ! */
};

typedef struct CyToken {
    enum CyTokenType type;
    const char*      start;
    uint32_t         length;
    uint32_t         line;
    uint32_t         column;
    bool             preceded_by_newline;
    union {
        int64_t integer;
        double  number;
    } literal;
} CyToken;

typedef struct CyLexer {
    const char* source;
    const char* current;
    const char* line_start;
    uint32_t    line;
    bool        saw_newline;
} CyLexer;

void        cy_lexer_init(CyLexer* lexer, const char* source);
CyToken     cy_lexer_next(CyLexer* lexer);
const char* cy_token_type_name(enum CyTokenType type);

#endif /* CY_LEXER_H */
