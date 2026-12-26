#include "lexer.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void test_number_bases(void) {
    const char* src = "42 1_000_000 0xFF 0x1A_2B 0b1010_0101 0o755 3.14 1.5e-2";
    CyLexer l;
    cy_lexer_init(&l, src);

    CyToken t = cy_lexer_next(&l);
    assert(t.type == TOK_INT && t.literal.integer == 42);

    t = cy_lexer_next(&l);
    assert(t.type == TOK_INT && t.literal.integer == 1000000);

    t = cy_lexer_next(&l);
    assert(t.type == TOK_INT && t.literal.integer == 0xFF);

    t = cy_lexer_next(&l);
    assert(t.type == TOK_INT && t.literal.integer == 0x1A2B);

    t = cy_lexer_next(&l);
    assert(t.type == TOK_INT && t.literal.integer == 0b10100101);

    t = cy_lexer_next(&l);
    assert(t.type == TOK_INT && t.literal.integer == 0755);

    t = cy_lexer_next(&l);
    assert(t.type == TOK_FLOAT && fabs(t.literal.number - 3.14) < 1e-9);

    t = cy_lexer_next(&l);
    assert(t.type == TOK_FLOAT && fabs(t.literal.number - 0.015) < 1e-9);

    assert(cy_lexer_next(&l).type == TOK_EOF);
    printf("[PASS] test_number_bases\n");
}

static void test_invalid_underscores(void) {
    const char* bad_cases[] = { "0x_FF", "100_", "1__0", "0b102" };
    for (size_t i = 0; i < sizeof(bad_cases) / sizeof(bad_cases[0]); i++) {
        CyLexer l;
        cy_lexer_init(&l, bad_cases[i]);
        CyToken t = cy_lexer_next(&l);
        assert(t.type == TOK_ERROR);
    }
    printf("[PASS] test_invalid_underscores\n");
}

static void test_bitwise_and_compound(void) {
    const char* src =
        "-- single line comment\n"
        "--[ multi\n arr[0] line ]--\n"
        "** // & | ^ ~ << >> >>> += -= *= **= /= //= %= &= |= ^= <<= >>= >>>=";
    enum CyTokenType expected[] = {
        TOK_STAR_STAR, TOK_SLASH_SLASH,
        TOK_AMP, TOK_PIPE, TOK_CARET, TOK_TILDE, TOK_LSHIFT, TOK_RSHIFT, TOK_URSHIFT,
        TOK_PLUS_ASSIGN, TOK_MINUS_ASSIGN, TOK_STAR_ASSIGN, TOK_POW_ASSIGN,
        TOK_SLASH_ASSIGN, TOK_FLOOR_DIV_ASSIGN, TOK_PERCENT_ASSIGN, TOK_AMP_ASSIGN,
        TOK_PIPE_ASSIGN, TOK_CARET_ASSIGN, TOK_LSHIFT_ASSIGN, TOK_RSHIFT_ASSIGN,
        TOK_URSHIFT_ASSIGN, TOK_EOF
    };

    CyLexer l;
    cy_lexer_init(&l, src);
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        CyToken t = cy_lexer_next(&l);
        assert(t.type == expected[i]);
    }
    printf("[PASS] test_bitwise_and_compound\n");
}

static void test_cyclescript_snippet(void) {
    const char* src =
        "public const string VER = \"0.1\"\n"
        "let int count = 0\n"
        "function Vec2:__len() int {\n"
        "    return 1\n"
        "}\n"
        "for i, v in ipairs(arr) {\n"
        "    if (v == nil) { break }\n"
        "    continue\n"
        "}\n";

    CyLexer l;
    cy_lexer_init(&l, src);

    assert(cy_lexer_next(&l).type == TOK_PUBLIC);
    assert(cy_lexer_next(&l).type == TOK_CONST);
    assert(cy_lexer_next(&l).type == TOK_IDENT); /* string */
    assert(cy_lexer_next(&l).type == TOK_IDENT); /* VER */
    assert(cy_lexer_next(&l).type == TOK_ASSIGN);
    assert(cy_lexer_next(&l).type == TOK_STRING);

    CyToken let_tok = cy_lexer_next(&l);
    assert(let_tok.type == TOK_LET && let_tok.preceded_by_newline);
    assert(cy_lexer_next(&l).type == TOK_IDENT); /* int */
    assert(cy_lexer_next(&l).type == TOK_IDENT); /* count */
    assert(cy_lexer_next(&l).type == TOK_ASSIGN);
    assert(cy_lexer_next(&l).type == TOK_INT);

    assert(cy_lexer_next(&l).type == TOK_FUNCTION);
    assert(cy_lexer_next(&l).type == TOK_IDENT); /* Vec2 */
    assert(cy_lexer_next(&l).type == TOK_COLON);
    assert(cy_lexer_next(&l).type == TOK_IDENT); /* __len */
    assert(cy_lexer_next(&l).type == TOK_LPAREN);
    assert(cy_lexer_next(&l).type == TOK_RPAREN);
    assert(cy_lexer_next(&l).type == TOK_IDENT); /* int */
    assert(cy_lexer_next(&l).type == TOK_LBRACE);
    assert(cy_lexer_next(&l).type == TOK_RETURN);
    assert(cy_lexer_next(&l).type == TOK_INT);
    assert(cy_lexer_next(&l).type == TOK_RBRACE);

    /* Consume remaining tokens and ensure no TOK_ERROR */
    for (;;) {
        CyToken t = cy_lexer_next(&l);
        assert(t.type != TOK_ERROR);
        if (t.type == TOK_EOF) break;
    }

    printf("[PASS] test_cyclescript_snippet\n");
}

int main(void) {
    test_number_bases();
    test_invalid_underscores();
    test_bitwise_and_compound();
    test_cyclescript_snippet();
    return 0;
}
