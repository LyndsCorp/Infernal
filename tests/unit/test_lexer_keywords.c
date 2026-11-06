/* test_lexer_keywords.c - lookup_keyword() de lexer/keywords.c */
#include "lexer/keywords.h"
#include "core/types.h"

#include <stdio.h>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

int main(void) {
    CHECK(lookup_keyword("if") == TOK_IF);
    CHECK(lookup_keyword("then") == TOK_THEN);
    CHECK(lookup_keyword("fi") == TOK_FI);
    CHECK(lookup_keyword("elif") == TOK_ELSEIF);
    CHECK(lookup_keyword("elseif") == TOK_ELSEIF);
    CHECK(lookup_keyword("function") == TOK_FUNCTION);
    CHECK(lookup_keyword("func") == TOK_FUNCTION);
    CHECK(lookup_keyword("fn") == TOK_FUNCTION);
    CHECK(lookup_keyword("def") == TOK_FUNCTION);
    CHECK(lookup_keyword("int") == TOK_INT);
    CHECK(lookup_keyword("uint") == TOK_UINT);
    CHECK(lookup_keyword("float") == TOK_FLOAT);
    CHECK(lookup_keyword("bool") == TOK_BOOL);
    CHECK(lookup_keyword("string") == TOK_STRING);
    CHECK(lookup_keyword("list") == TOK_LIST);
    CHECK(lookup_keyword("map") == TOK_MAP);
    CHECK(lookup_keyword("define") == TOK_DEFINE);
    CHECK(lookup_keyword("local") == TOK_LOCAL);
    CHECK(lookup_keyword("global") == TOK_GLOBAL);
    CHECK(lookup_keyword("true") == TOK_TRUE);
    CHECK(lookup_keyword("TRUE") == TOK_TRUE);
    CHECK(lookup_keyword("False") == TOK_FALSE);

    /* Nombres que no son keywords */
    CHECK(lookup_keyword("notakeyword") == TOK_IDENT);
    CHECK(lookup_keyword("iff") == TOK_IDENT);
    CHECK(lookup_keyword("i") == TOK_IDENT);
    CHECK(lookup_keyword("") == TOK_IDENT);

    if (failures) { fprintf(stderr, "test_lexer_keywords: %d fallos\n", failures); return 1; }
    printf("test_lexer_keywords: OK\n");
    return 0;
}
