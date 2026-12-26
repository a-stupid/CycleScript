#ifndef CY_PARSER_H
#define CY_PARSER_H

#include "ast.h"

typedef struct CyParser {
    CyLexer     lexer;
    CyToken     cur;
    CyToken     nxt;
    CyAstArena* arena;
    bool        had_error;
    char        error_msg[256];
    uint32_t    error_line;
} CyParser;

CyAstNode* cy_parse(const char* source, CyAstArena* arena, char* err_buf, size_t err_buf_size);

#endif /* CY_PARSER_H */
