/* test_utf8.c - tests unitarios de core/utf8.h (solo headers) */
#include "core/utf8.h"

#include <stdint.h>
#include <stdio.h>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

int main(void) {
    uint32_t cp = 0;
    char buf[4];

    /* Decodificación */
    CHECK(utf8_decode_cp("A", &cp) == 1 && cp == 'A');
    CHECK(utf8_decode_cp("\xC3\xB1", &cp) == 2 && cp == 0xF1);           /* ñ */
    CHECK(utf8_decode_cp("\xE2\x82\xAC", &cp) == 3 && cp == 0x20AC);     /* € */
    CHECK(utf8_decode_cp("\xF0\x9F\x98\x80", &cp) == 4 && cp == 0x1F600);/* 😀 */
    /* Overlong -> fallback Latin-1 (1 byte) */
    CHECK(utf8_decode_cp("\xC0\x80", &cp) == 1 && cp == 0xC0);
    /* Surrogate -> fallback */
    CHECK(utf8_decode_cp("\xED\xA0\x80", &cp) == 1 && cp == 0xED);
    /* Truncado -> fallback */
    CHECK(utf8_decode_cp("\xE2\x82", &cp) == 1 && cp == 0xE2);

    /* Codificación */
    CHECK(utf8_encode_cp('A', buf) == 1 && buf[0] == 'A');
    CHECK(utf8_encode_cp(0xF1, buf) == 2);
    CHECK(utf8_encode_cp(0x20AC, buf) == 3);
    CHECK(utf8_encode_cp(0x1F600, buf) == 4);

    /* len / next / advance */
    CHECK(utf8_len(NULL) == 0);
    CHECK(utf8_len("") == 0);
    CHECK(utf8_len("a\xC3\xB1\xE2\x82\xAC") == 3);

    {
        const char *s = "a\xC3\xB1z";    /* a ñ z */
        CHECK(utf8_advance(s, 0) == s);
        CHECK(utf8_advance(s, 1) == s + 1);
        CHECK(utf8_advance(s, 2) == s + 3);
        CHECK(utf8_advance(s, 3) == s + 4);
        CHECK(*utf8_advance(s, 100) == '\0');
        CHECK(utf8_next(s) == s + 1);
    }

    /* is_space */
    CHECK(utf8_is_space(' '));
    CHECK(utf8_is_space('\t'));
    CHECK(utf8_is_space(0xA0));
    CHECK(!utf8_is_space('A'));

    if (failures) { fprintf(stderr, "test_utf8: %d fallos\n", failures); return 1; }
    printf("test_utf8: OK\n");
    return 0;
}
