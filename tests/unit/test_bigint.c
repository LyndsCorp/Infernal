/* test_bigint.c - tests unitarios de core/bigint.c */
#include "core/bigint.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static void test_parse_and_print(void) {
    InfernalBigInt n;
    char *s;

    CHECK(bigint_parse("0", &n));
    CHECK(bigint_is_zero(n));

    CHECK(bigint_parse("12345", &n));
    s = bigint_to_string(n);
    CHECK(s && strcmp(s, "12345") == 0);
    free(s);

    CHECK(bigint_parse("-98765", &n));
    s = bigint_to_string(n);
    CHECK(s && strcmp(s, "-98765") == 0);
    free(s);

    CHECK(bigint_parse_radix("0xFF", 16, &n));
    s = bigint_to_string(n);
    CHECK(s && strcmp(s, "255") == 0);
    free(s);

    CHECK(bigint_parse_radix("0b1010", 2, &n));
    s = bigint_to_string(n);
    CHECK(s && strcmp(s, "10") == 0);
    free(s);

    CHECK(bigint_parse_radix("0o777", 8, &n));
    s = bigint_to_string(n);
    CHECK(s && strcmp(s, "511") == 0);
    free(s);

    CHECK(!bigint_parse("abc", &n));
    CHECK(!bigint_parse("0x10", &n));       /* sin base, "0x10" no vale */
    CHECK(!bigint_parse("", &n));
    CHECK(!bigint_parse("1_0_0", &n) == 0);  /* '_' es separador visual */
}

static void test_arithmetic(void) {
    InfernalBigInt a, b, r, q;
    char *s;

    bigint_parse("100000000000000000000", &a);
    bigint_parse("1", &b);

    CHECK(bigint_add(a, b, &r));
    s = bigint_to_string(r);
    CHECK(s && strcmp(s, "100000000000000000001") == 0);
    free(s);

    CHECK(bigint_sub(a, b, &r));
    s = bigint_to_string(r);
    CHECK(s && strcmp(s, "99999999999999999999") == 0);
    free(s);

    bigint_parse("12345678901234567890", &a);
    bigint_parse("2", &b);

    CHECK(bigint_mul(a, b, &r));
    s = bigint_to_string(r);
    CHECK(s && strcmp(s, "24691357802469135780") == 0);
    free(s);

    CHECK(bigint_divmod(a, b, &q, &r));
    s = bigint_to_string(q);
    CHECK(s && strcmp(s, "6172839450617283945") == 0);
    free(s);
    s = bigint_to_string(r);
    CHECK(s && strcmp(s, "0") == 0);
    free(s);

    CHECK(bigint_pow(b, 10, &r));
    s = bigint_to_string(r);
    CHECK(s && strcmp(s, "1024") == 0);
    free(s);

    bigint_parse("0", &b);
    CHECK(!bigint_divmod(a, b, &q, &r));    /* división por cero */
}

static void test_compare_and_width(void) {
    InfernalBigInt a, b;

    bigint_parse("100", &a); bigint_parse("99", &b);
    CHECK(bigint_compare_ref(&a, &b) > 0);

    bigint_parse("-100", &a); bigint_parse("-99", &b);
    CHECK(bigint_compare_ref(&a, &b) < 0);

    /* int32 */
    bigint_parse("127", &a);
    CHECK(bigint_fits_width(a, 4, true));
    bigint_parse("128", &a);
    CHECK(bigint_fits_width(a, 4, true));
    bigint_parse("2147483647", &a);
    CHECK(bigint_fits_width(a, 4, true));
    bigint_parse("2147483648", &a);          /* 2^31 */
    CHECK(!bigint_fits_width(a, 4, true));
    CHECK(bigint_min_width(a, true) == 8);
    bigint_parse("-2147483648", &a);
    CHECK(bigint_fits_width(a, 4, true));
    bigint_parse("-2147483649", &a);
    CHECK(!bigint_fits_width(a, 4, true));

    /* uint32 */
    bigint_parse("255", &a);
    CHECK(bigint_fits_width(a, 4, false));
    bigint_parse("4294967295", &a);
    CHECK(bigint_fits_width(a, 4, false));
    bigint_parse("4294967296", &a);
    CHECK(!bigint_fits_width(a, 4, false));
    CHECK(bigint_min_width(a, false) == 8);
}

static void test_to_primitive(void) {
    InfernalBigInt a;
    int64_t i64 = 0;
    uint64_t u64 = 0;

    bigint_parse("42", &a);
    CHECK(bigint_to_i64(a, &i64) && i64 == 42);
    CHECK(bigint_to_u64(a, &u64) && u64 == 42);

    bigint_parse("-1", &a);
    CHECK(bigint_to_i64(a, &i64) && i64 == -1);
    CHECK(!bigint_to_u64(a, &u64));
    CHECK(bigint_to_double(a) == -1.0);
}

int main(void) {
    test_parse_and_print();
    test_arithmetic();
    test_compare_and_width();
    test_to_primitive();
    if (failures) { fprintf(stderr, "test_bigint: %d fallos\n", failures); return 1; }
    printf("test_bigint: OK\n");
    return 0;
}
