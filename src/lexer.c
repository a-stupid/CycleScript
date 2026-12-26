#include "lexer.h"

#include <ctype.h>

void cy_lexer_init(CyLexer* lexer, const char* source) {
    lexer->source      = source;
    lexer->current     = source;
    lexer->line_start  = source;
    lexer->line        = 1;
    lexer->saw_newline = false;
}

static inline bool is_at_end(const CyLexer* l) {
    return *l->current == '\0';
}

static inline char peek(const CyLexer* l) {
    return *l->current;
}

static inline char peek_next(const CyLexer* l) {
    if (is_at_end(l)) return '\0';
    return l->current[1];
}

static inline char advance(CyLexer* l) {
    char c = *l->current++;
    if (c == '\n') {
        l->line++;
        l->line_start = l->current;
        l->saw_newline = true;
    }
    return c;
}

static inline bool match(CyLexer* l, char expected) {
    if (is_at_end(l) || *l->current != expected) return false;
    advance(l);
    return true;
}

static CyToken make_token(CyLexer* l, enum CyTokenType type, const char* start,
                          uint32_t line, uint32_t col, bool nl) {
    CyToken tok = {
        .type                = type,
        .start               = start,
        .length              = (uint32_t)(l->current - start),
        .line                = line,
        .column              = col,
        .preceded_by_newline = nl,
        .literal.integer     = 0,
    };
    return tok;
}

static CyToken error_token(const char* message, uint32_t line, uint32_t col, bool nl) {
    CyToken tok = {
        .type                = TOK_ERROR,
        .start               = message,
        .length              = (uint32_t)strlen(message),
        .line                = line,
        .column              = col,
        .preceded_by_newline = nl,
        .literal.integer     = 0,
    };
    return tok;
}

static void skip_whitespace_and_comments(CyLexer* l) {
    for (;;) {
        char c = peek(l);
        switch (c) {
            case ' ':
            case '\r':
            case '\t':
            case '\n':
                advance(l);
                break;
            case '-':
                if (peek_next(l) == '-') {
                    advance(l); /* first '-' */
                    advance(l); /* second '-' */
                    if (!is_at_end(l) && peek(l) == '[') {
                        /* Multi-line comment: --[ ... ]-- */
                        advance(l); /* consume '[' */
                        while (!is_at_end(l)) {
                            if (peek(l) == ']' &&
                                l->current[1] == '-' &&
                                l->current[2] == '-') {
                                advance(l);
                                advance(l);
                                advance(l);
                                break;
                            }
                            advance(l);
                        }
                    } else {
                        /* Single-line comment: -- ... */
                        while (!is_at_end(l) && peek(l) != '\n') {
                            advance(l);
                        }
                    }
                } else {
                    return;
                }
                break;
            default:
                return;
        }
    }
}

static bool is_ident_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool is_ident_char(char c) {
    return is_ident_start(c) || (c >= '0' && c <= '9');
}

static int digit_value(char c, int base) {
    int v = -1;
    if (c >= '0' && c <= '9')      v = c - '0';
    else if (c >= 'a' && c <= 'f') v = 10 + (c - 'a');
    else if (c >= 'A' && c <= 'F') v = 10 + (c - 'A');
    return (v >= 0 && v < base) ? v : -1;
}

static enum CyTokenType check_keyword(const char* start, uint32_t len) {
    typedef struct {
        const char*      word;
        uint32_t         len;
        enum CyTokenType type;
    } KwEntry;

    static const KwEntry keywords[] = {
        { "break",    5, TOK_BREAK },
        { "const",    5, TOK_CONST },
        { "continue", 8, TOK_CONTINUE },
        { "else",     4, TOK_ELSE },
        { "false",    5, TOK_FALSE },
        { "for",      3, TOK_FOR },
        { "function", 8, TOK_FUNCTION },
        { "if",       2, TOK_IF },
        { "import",   6, TOK_IMPORT },
        { "in",       2, TOK_IN },
        { "let",      3, TOK_LET },
        { "nil",      3, TOK_NIL },
        { "public",   6, TOK_PUBLIC },
        { "return",   6, TOK_RETURN },
        { "self",     4, TOK_SELF },
        { "true",     4, TOK_TRUE },
        { "type",     4, TOK_TYPE },
        { "while",    5, TOK_WHILE },
    };

    for (size_t i = 0; i < sizeof(keywords) / sizeof(keywords[0]); i++) {
        if (keywords[i].len == len && memcmp(start, keywords[i].word, len) == 0) {
            return keywords[i].type;
        }
    }
    return TOK_IDENT;
}

static CyToken lex_base_integer(CyLexer* l, const char* start, uint32_t line, uint32_t col,
                                bool nl, int base) {
    uint64_t val = 0;
    size_t digits = 0;
    bool prev_underscore = false;

    if (peek(l) == '_') {
        return error_token("underscore cannot immediately follow base prefix", line, col, nl);
    }

    while (!is_at_end(l)) {
        char c = peek(l);
        if (c == '_') {
            if (prev_underscore) {
                return error_token("consecutive underscores in number literal", line, col, nl);
            }
            prev_underscore = true;
            advance(l);
            continue;
        }
        int d = digit_value(c, base);
        if (d < 0) {
            if (isalnum((unsigned char)c)) {
                return error_token("invalid digit for number base", line, col, nl);
            }
            break;
        }
        prev_underscore = false;
        val = val * (uint64_t)base + (uint64_t)d;
        digits++;
        advance(l);
    }

    if (digits == 0) {
        return error_token("expected digits after base prefix", line, col, nl);
    }
    if (prev_underscore) {
        return error_token("trailing underscore in number literal", line, col, nl);
    }

    CyToken tok = make_token(l, TOK_INT, start, line, col, nl);
    tok.literal.integer = (int64_t)val;
    return tok;
}

static CyToken lex_number(CyLexer* l, const char* start, uint32_t line, uint32_t col, bool nl) {
    /* Check for 0x / 0b / 0o base prefixes */
    if (*start == '0') {
        char p = peek(l);
        if (p == 'x' || p == 'X') {
            advance(l);
            return lex_base_integer(l, start, line, col, nl, 16);
        }
        if (p == 'b' || p == 'B') {
            advance(l);
            return lex_base_integer(l, start, line, col, nl, 2);
        }
        if (p == 'o' || p == 'O') {
            advance(l);
            return lex_base_integer(l, start, line, col, nl, 8);
        }
    }

    bool is_float = false;
    bool prev_underscore = false;

    while (!is_at_end(l)) {
        char c = peek(l);
        if (c == '_') {
            if (prev_underscore) {
                return error_token("consecutive underscores in number literal", line, col, nl);
            }
            prev_underscore = true;
            advance(l);
        } else if (isdigit((unsigned char)c)) {
            prev_underscore = false;
            advance(l);
        } else {
            break;
        }
    }

    if (prev_underscore) {
        return error_token("trailing underscore in number literal", line, col, nl);
    }

    /* Fractional part */
    if (peek(l) == '.' && isdigit((unsigned char)peek_next(l))) {
        is_float = true;
        advance(l); /* consume '.' */
        prev_underscore = false;
        while (!is_at_end(l)) {
            char c = peek(l);
            if (c == '_') {
                if (prev_underscore) {
                    return error_token("consecutive underscores in float literal", line, col, nl);
                }
                prev_underscore = true;
                advance(l);
            } else if (isdigit((unsigned char)c)) {
                prev_underscore = false;
                advance(l);
            } else {
                break;
            }
        }
        if (prev_underscore) {
            return error_token("trailing underscore in float literal", line, col, nl);
        }
    }

    /* Scientific exponent part */
    if (peek(l) == 'e' || peek(l) == 'E') {
        is_float = true;
        advance(l);
        if (peek(l) == '+' || peek(l) == '-') {
            advance(l);
        }
        if (!isdigit((unsigned char)peek(l))) {
            return error_token("expected digits in float exponent", line, col, nl);
        }
        prev_underscore = false;
        while (!is_at_end(l)) {
            char c = peek(l);
            if (c == '_') {
                if (prev_underscore) {
                    return error_token("consecutive underscores in exponent", line, col, nl);
                }
                prev_underscore = true;
                advance(l);
            } else if (isdigit((unsigned char)c)) {
                prev_underscore = false;
                advance(l);
            } else {
                break;
            }
        }
        if (prev_underscore) {
            return error_token("trailing underscore in exponent", line, col, nl);
        }
    }

    /* Copy stripped of '_' into small buffer to parse cleanly */
    char buf[128];
    size_t out_len = 0;
    for (const char* p = start; p < l->current; p++) {
        if (*p == '_') continue;
        if (out_len + 1 >= sizeof(buf)) {
            return error_token("number literal too long", line, col, nl);
        }
        buf[out_len++] = *p;
    }
    buf[out_len] = '\0';

    if (is_float) {
        CyToken tok = make_token(l, TOK_FLOAT, start, line, col, nl);
        tok.literal.number = strtod(buf, nullptr);
        return tok;
    } else {
        CyToken tok = make_token(l, TOK_INT, start, line, col, nl);
        tok.literal.integer = strtoll(buf, nullptr, 10);
        return tok;
    }
}

static CyToken lex_string(CyLexer* l, char quote, const char* start, uint32_t line, uint32_t col,
                          bool nl) {
    while (!is_at_end(l) && peek(l) != quote) {
        if (peek(l) == '\n') {
            return error_token("unterminated string literal", line, col, nl);
        }
        if (peek(l) == '\\') {
            advance(l);
            if (is_at_end(l)) {
                return error_token("unterminated escape sequence", line, col, nl);
            }
        }
        advance(l);
    }

    if (is_at_end(l)) {
        return error_token("unterminated string literal", line, col, nl);
    }
    advance(l); /* closing quote */
    return make_token(l, TOK_STRING, start, line, col, nl);
}

CyToken cy_lexer_next(CyLexer* l) {
    skip_whitespace_and_comments(l);

    bool nl = l->saw_newline;
    l->saw_newline = false;

    const char* start = l->current;
    uint32_t line = l->line;
    uint32_t col  = (uint32_t)(start - l->line_start) + 1u;

    if (is_at_end(l)) {
        return make_token(l, TOK_EOF, start, line, col, nl);
    }

    char c = advance(l);

    if (is_ident_start(c)) {
        while (is_ident_char(peek(l))) {
            advance(l);
        }
        uint32_t len = (uint32_t)(l->current - start);
        return make_token(l, check_keyword(start, len), start, line, col, nl);
    }

    if (isdigit((unsigned char)c)) {
        return lex_number(l, start, line, col, nl);
    }

    if (c == '"' || c == '\'') {
        return lex_string(l, c, start, line, col, nl);
    }

    switch (c) {
        case '(': return make_token(l, TOK_LPAREN, start, line, col, nl);
        case ')': return make_token(l, TOK_RPAREN, start, line, col, nl);
        case '{': return make_token(l, TOK_LBRACE, start, line, col, nl);
        case '}': return make_token(l, TOK_RBRACE, start, line, col, nl);
        case '[': return make_token(l, TOK_LBRACKET, start, line, col, nl);
        case ']': return make_token(l, TOK_RBRACKET, start, line, col, nl);
        case ',': return make_token(l, TOK_COMMA, start, line, col, nl);
        case '.': return make_token(l, TOK_DOT, start, line, col, nl);
        case ':': return make_token(l, TOK_COLON, start, line, col, nl);
        case ';': return make_token(l, TOK_SEMICOLON, start, line, col, nl);
        case '#': return make_token(l, TOK_HASH, start, line, col, nl);
        case '~': return make_token(l, TOK_TILDE, start, line, col, nl);

        case '+':
            return make_token(l, match(l, '=') ? TOK_PLUS_ASSIGN : TOK_PLUS, start, line, col, nl);
        case '-':
            return make_token(l, match(l, '=') ? TOK_MINUS_ASSIGN : TOK_MINUS, start, line, col, nl);
        case '/':
            if (match(l, '/')) {
                return make_token(l, match(l, '=') ? TOK_FLOOR_DIV_ASSIGN : TOK_SLASH_SLASH,
                                  start, line, col, nl);
            }
            return make_token(l, match(l, '=') ? TOK_SLASH_ASSIGN : TOK_SLASH, start, line, col, nl);
        case '%':
            return make_token(l, match(l, '=') ? TOK_PERCENT_ASSIGN : TOK_PERCENT, start, line, col, nl);
        case '^':
            return make_token(l, match(l, '=') ? TOK_CARET_ASSIGN : TOK_CARET, start, line, col, nl);
        case '=':
            return make_token(l, match(l, '=') ? TOK_EQ : TOK_ASSIGN, start, line, col, nl);
        case '!':
            return make_token(l, match(l, '=') ? TOK_NEQ : TOK_BANG, start, line, col, nl);

        case '*':
            if (match(l, '*')) {
                return make_token(l, match(l, '=') ? TOK_POW_ASSIGN : TOK_STAR_STAR,
                                  start, line, col, nl);
            }
            return make_token(l, match(l, '=') ? TOK_STAR_ASSIGN : TOK_STAR, start, line, col, nl);

        case '&':
            if (match(l, '&')) return make_token(l, TOK_AND, start, line, col, nl);
            return make_token(l, match(l, '=') ? TOK_AMP_ASSIGN : TOK_AMP, start, line, col, nl);

        case '|':
            if (match(l, '|')) return make_token(l, TOK_OR, start, line, col, nl);
            return make_token(l, match(l, '=') ? TOK_PIPE_ASSIGN : TOK_PIPE, start, line, col, nl);

        case '<':
            if (match(l, '<')) {
                return make_token(l, match(l, '=') ? TOK_LSHIFT_ASSIGN : TOK_LSHIFT,
                                  start, line, col, nl);
            }
            return make_token(l, match(l, '=') ? TOK_LE : TOK_LT, start, line, col, nl);

        case '>':
            if (match(l, '>')) {
                if (match(l, '>')) {
                    return make_token(l, match(l, '=') ? TOK_URSHIFT_ASSIGN : TOK_URSHIFT,
                                      start, line, col, nl);
                }
                return make_token(l, match(l, '=') ? TOK_RSHIFT_ASSIGN : TOK_RSHIFT,
                                  start, line, col, nl);
            }
            return make_token(l, match(l, '=') ? TOK_GE : TOK_GT, start, line, col, nl);

        default:
            return error_token("unexpected character", line, col, nl);
    }
}

const char* cy_token_type_name(enum CyTokenType type) {
    switch (type) {
        case TOK_EOF:            return "EOF";
        case TOK_ERROR:          return "ERROR";
        case TOK_IDENT:          return "IDENT";
        case TOK_INT:            return "INT";
        case TOK_FLOAT:          return "FLOAT";
        case TOK_STRING:         return "STRING";
        case TOK_PUBLIC:         return "PUBLIC";
        case TOK_LET:            return "LET";
        case TOK_CONST:          return "CONST";
        case TOK_FUNCTION:       return "FUNCTION";
        case TOK_TYPE:           return "TYPE";
        case TOK_NIL:            return "NIL";
        case TOK_TRUE:           return "TRUE";
        case TOK_FALSE:          return "FALSE";
        case TOK_SELF:           return "SELF";
        case TOK_IF:             return "IF";
        case TOK_ELSE:           return "ELSE";
        case TOK_WHILE:          return "WHILE";
        case TOK_FOR:            return "FOR";
        case TOK_IN:             return "IN";
        case TOK_BREAK:          return "BREAK";
        case TOK_CONTINUE:       return "CONTINUE";
        case TOK_RETURN:         return "RETURN";
        case TOK_IMPORT:         return "IMPORT";
        case TOK_LPAREN:         return "(";
        case TOK_RPAREN:         return ")";
        case TOK_LBRACE:         return "{";
        case TOK_RBRACE:         return "}";
        case TOK_LBRACKET:       return "[";
        case TOK_RBRACKET:       return "]";
        case TOK_COMMA:          return ",";
        case TOK_DOT:            return ".";
        case TOK_COLON:          return ":";
        case TOK_SEMICOLON:      return ";";
        case TOK_PLUS:           return "+";
        case TOK_MINUS:          return "-";
        case TOK_STAR:           return "*";
        case TOK_STAR_STAR:      return "**";
        case TOK_SLASH:            return "/";
        case TOK_SLASH_SLASH:      return "//";
        case TOK_PERCENT:          return "%";
        case TOK_HASH:             return "#";
        case TOK_AMP:              return "&";
        case TOK_PIPE:             return "|";
        case TOK_CARET:            return "^";
        case TOK_TILDE:            return "~";
        case TOK_LSHIFT:           return "<<";
        case TOK_RSHIFT:           return ">>";
        case TOK_URSHIFT:          return ">>>";
        case TOK_ASSIGN:           return "=";
        case TOK_PLUS_ASSIGN:      return "+=";
        case TOK_MINUS_ASSIGN:     return "-=";
        case TOK_STAR_ASSIGN:      return "*=";
        case TOK_POW_ASSIGN:       return "**=";
        case TOK_SLASH_ASSIGN:     return "/=";
        case TOK_FLOOR_DIV_ASSIGN: return "//=";
        case TOK_PERCENT_ASSIGN: return "%=";
        case TOK_AMP_ASSIGN:     return "&=";
        case TOK_PIPE_ASSIGN:    return "|=";
        case TOK_CARET_ASSIGN:   return "^=";
        case TOK_LSHIFT_ASSIGN:  return "<<=";
        case TOK_RSHIFT_ASSIGN:  return ">>=";
        case TOK_URSHIFT_ASSIGN: return ">>>=";
        case TOK_EQ:             return "==";
        case TOK_NEQ:            return "!=";
        case TOK_LT:             return "<";
        case TOK_LE:             return "<=";
        case TOK_GT:             return ">";
        case TOK_GE:             return ">=";
        case TOK_AND:            return "&&";
        case TOK_OR:             return "||";
        case TOK_BANG:           return "!";
    }
    return "UNKNOWN";
}
