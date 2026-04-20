/*
 * test_api.c — metadata queries + raw-input + carrier-code + original
 * format. A smoke test per new public entry point.
 */
#include "rakam.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;
static int total    = 0;

#define CHECK(cond, fmt, ...) do {                                      \
    ++total;                                                             \
    if (!(cond)) {                                                       \
        fprintf(stderr, "[FAIL] " fmt "\n", ##__VA_ARGS__);              \
        ++failures;                                                      \
    }                                                                    \
} while (0)

static void iter_cb(const char *region, uint16_t cc, void *ctx) {
    size_t *counter = (size_t *)ctx;
    (void)region; (void)cc;
    ++*counter;
}

int main(void) {
    rakam_init();

    /* country_code_for_region + main_region_for_country_code */
    CHECK(rakam_country_code_for_region("TR") == 90, "TR cc");
    CHECK(rakam_country_code_for_region("US") == 1,  "US cc");
    CHECK(rakam_country_code_for_region("GB") == 44, "GB cc");
    CHECK(rakam_country_code_for_region("ZZ") == 0,  "unknown region");
    CHECK(rakam_country_code_for_region(NULL) == 0,  "null region");

    CHECK(rakam_main_region_for_country_code(90)
          && strcmp(rakam_main_region_for_country_code(90), "TR") == 0,
          "cc=90 -> TR");
    CHECK(rakam_main_region_for_country_code(1)
          && strcmp(rakam_main_region_for_country_code(1), "US") == 0,
          "cc=1 -> US");
    CHECK(rakam_main_region_for_country_code(7)
          && strcmp(rakam_main_region_for_country_code(7), "RU") == 0,
          "cc=7 -> RU");
    CHECK(rakam_main_region_for_country_code(999) == NULL, "cc=999 NULL");

    /* iteration + count */
    size_t n = rakam_supported_regions_count();
    CHECK(n > 200 && n < 300, "region count ~254 (got %zu)", n);
    size_t iter = 0;
    rakam_iterate_regions(iter_cb, &iter);
    CHECK(iter == n, "iteration visited all (%zu vs %zu)", iter, n);

    /* getExampleNumber */
    rakam_number_t ex;
    CHECK(rakam_get_example_number("TR", RAKAM_TYPE_MOBILE, &ex) == RAKAM_OK,
          "example TR mobile");
    CHECK(ex.country_code == 90 && strcmp(ex.region, "TR") == 0,
          "example TR shape");
    CHECK(ex.national_len > 0, "example TR national non-empty: %s", ex.national);

    CHECK(rakam_get_example_number("US", RAKAM_TYPE_FIXED_LINE, &ex) == RAKAM_OK,
          "example US fixed");
    CHECK(ex.country_code == 1, "US fixed cc");

    CHECK(rakam_get_example_number("ZZ", RAKAM_TYPE_UNKNOWN, &ex)
          == RAKAM_ERR_UNKNOWN_COUNTRY, "unknown region example");

    /* Example can be formatted back */
    rakam_get_example_number("TR", RAKAM_TYPE_MOBILE, &ex);
    char buf[RAKAM_MAX_FORMATTED];
    size_t ol = 0;
    CHECK(rakam_format(&ex, RAKAM_FMT_E164, buf, sizeof(buf), &ol) == RAKAM_OK,
          "format TR example E.164");
    CHECK(buf[0] == '+' && strstr(buf, "90") == buf + 1,
          "TR example E.164 starts with +90 (got %s)", buf);

    /* parseAndKeepRawInput */
    const char *raw = "+90 (532) 123-45.67";
    rakam_number_t n2;
    CHECK(rakam_parse_and_keep_raw(raw, strlen(raw), NULL, &n2) == RAKAM_OK,
          "parse_and_keep_raw");
    CHECK(n2.raw_input_len == strlen(raw)
          && strcmp(n2.raw_input, raw) == 0, "raw preserved");
    CHECK(strcmp(n2.national, "5321234567") == 0, "still parsed correctly");

    /* formatInOriginalFormat with raw -> echoes raw */
    CHECK(rakam_format_in_original(&n2, buf, sizeof(buf), &ol) == RAKAM_OK,
          "format_in_original with raw");
    CHECK(strcmp(buf, raw) == 0, "raw echoed back: got=%s want=%s", buf, raw);

    /* formatInOriginalFormat without raw -> NATIONAL or INTL */
    rakam_number_t n3;
    rakam_parse("+905321234567", 13, NULL, &n3);
    CHECK(n3.raw_input_len == 0, "no raw when using plain parse");
    CHECK(rakam_format_in_original(&n3, buf, sizeof(buf), &ol) == RAKAM_OK,
          "format_in_original fallback");
    /* had a '+' -> INTERNATIONAL */
    CHECK(strcmp(buf, "+90 532 123 45 67") == 0,
          "fallback INTL: got=%s", buf);

    /* carrier code */
    rakam_number_t br;
    rakam_parse("+5511961234567", 14, NULL, &br);
    CHECK(rakam_format_with_carrier_code(&br, "15", buf, sizeof(buf), &ol)
          == RAKAM_OK, "carrier code BR");
    CHECK(strstr(buf, "15") != NULL, "carrier 15 present: %s", buf);
    CHECK(strstr(buf, "96123") != NULL, "national body present: %s", buf);

    /* carrier code with empty string behaves like INTL minus '+<cc> ' */
    CHECK(rakam_format_with_carrier_code(&br, "", buf, sizeof(buf), &ol)
          == RAKAM_OK, "carrier empty");

    printf("%d/%d passed\n", total - failures, total);
    rakam_cleanup();
    return failures == 0 ? 0 : 1;
}
