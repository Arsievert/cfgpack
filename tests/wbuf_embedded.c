/* Embedded-mode float formatter tests.
 *
 * The test binaries link the hosted library, whose wbuf_put_double() uses
 * snprintf.  To exercise the stdio-free formatter that ships in libcfgpack.a,
 * this file compiles src/wbuf.c a second time with CFGPACK_HOSTED undefined
 * and its functions renamed so they do not clash with the library's.
 */

#include "test.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#undef CFGPACK_HOSTED
#define wbuf_init emb_wbuf_init
#define wbuf_append emb_wbuf_append
#define wbuf_puts emb_wbuf_puts
#define wbuf_putc emb_wbuf_putc
#define wbuf_put_uint emb_wbuf_put_uint
#define wbuf_put_int emb_wbuf_put_int
#define wbuf_put_double emb_wbuf_put_double
#define wbuf_put_float emb_wbuf_put_float
#define wbuf_try_append emb_wbuf_try_append
#include "../src/wbuf.c"

/* Format @p val with the embedded formatter into @p out (NUL-terminated). */
static void format_double(double val, char *out, size_t cap) {
    wbuf_t w;

    wbuf_init(&w, out, cap - 1);
    wbuf_put_double(&w, val);
    out[w.len < cap ? w.len : cap - 1] = '\0';
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Values outside the fixed-point range keep their magnitude.
 *
 * Regression: anything >= 2^64 was written as "inf" and anything below
 * 5e-10 as "0", so cfgpack_schema_write_json() lost (or made unparseable)
 * large and small float values on embedded builds.
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_embedded_double_magnitudes) {
    LOG_SECTION("Embedded formatter round-trips large and small magnitudes");

    static const double cases[] = {0.0,      1.0,      -2.5,    0.001,
                                   123456.5, 1e18,     1e20,    -3.5e30,
                                   1.5e-12,  -7.25e-9, 1.7e308, 2.5e-300};
    char text[64];

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        double back;
        char *endp;

        format_double(cases[i], text, sizeof(text));
        back = strtod(text, &endp);
        LOG("%g -> \"%s\"", cases[i], text);
        CHECK(*endp == '\0');
        CHECK(strstr(text, "inf") == NULL && strstr(text, "nan") == NULL);
        CHECK(fabs(back - cases[i]) <= fabs(cases[i]) * 1e-9);
    }

    format_double(1e20, text, sizeof(text));
    CHECK(strchr(text, 'e') != NULL);
    format_double(123456.5, text, sizeof(text));
    CHECK(strcmp(text, "123456.5") == 0);
    LOG("In-range values keep plain fixed-point output");

    return TEST_OK;
}

int main(void) {
    test_result_t overall = TEST_OK;

    overall |= (test_case_result("embedded_double_magnitudes",
                                 test_embedded_double_magnitudes()) != TEST_OK);

    if (overall == TEST_OK) {
        printf(COLOR_GREEN "ALL PASS" COLOR_RESET "\n");
    } else {
        printf(COLOR_RED "SOME FAIL" COLOR_RESET "\n");
    }
    return (overall);
}
