/*
 * test_format.c — golden tests for national / international / RFC3966 output.
 *
 * Each case: parse a number, then format it in all requested styles and
 * check the produced string.
 */
#include "rakam.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;
static int total    = 0;

static void expect_fmt(const char *input, const char *default_region,
                       rakam_format_t style, const char *want) {
    ++total;
    rakam_number_t n;
    rakam_status_t s = rakam_parse(input, strlen(input), default_region, &n);
    if (s != RAKAM_OK) {
        fprintf(stderr, "[FAIL %-30s] parse failed: %s\n", input,
                rakam_status_string(s));
        ++failures;
        return;
    }
    char out[RAKAM_MAX_FORMATTED];
    size_t out_len = 0;
    rakam_status_t fs = rakam_format(&n, style, out, sizeof(out), &out_len);
    if (fs != RAKAM_OK) {
        fprintf(stderr, "[FAIL %-30s] format failed: %s\n", input,
                rakam_status_string(fs));
        ++failures;
        return;
    }
    if (strcmp(out, want) != 0) {
        fprintf(stderr, "[FAIL %-30s] got=%-24s want=%s\n", input, out, want);
        ++failures;
    }
}

int main(void) {
    rakam_init();

    /* Turkey mobile: "0 XXX XXX XX XX" national, "+90 XXX XXX XX XX" intl */
    expect_fmt("+905321234567", NULL, RAKAM_FMT_NATIONAL,       "0532 123 45 67");
    expect_fmt("+905321234567", NULL, RAKAM_FMT_INTERNATIONAL,  "+90 532 123 45 67");
    expect_fmt("+905321234567", NULL, RAKAM_FMT_E164,           "+905321234567");
    expect_fmt("+905321234567", NULL, RAKAM_FMT_RFC3966,        "tel:+90-532-123-45-67");

    /* Turkey fixed line: "(0212) 123 45 67" national */
    expect_fmt("+902121234567", NULL, RAKAM_FMT_NATIONAL,       "(0212) 123 45 67");
    expect_fmt("+902121234567", NULL, RAKAM_FMT_INTERNATIONAL,  "+90 212 123 45 67");

    /* US: "(XXX) XXX-XXXX" national */
    expect_fmt("+14155552671", NULL, RAKAM_FMT_NATIONAL,        "(415) 555-2671");
    expect_fmt("+14155552671", NULL, RAKAM_FMT_INTERNATIONAL,   "+1 415-555-2671");
    expect_fmt("+14155552671", NULL, RAKAM_FMT_RFC3966,         "tel:+1-415-555-2671");

    /* GB: "020 XXXX XXXX" national */
    expect_fmt("+442079460958", NULL, RAKAM_FMT_NATIONAL,       "020 7946 0958");
    expect_fmt("+442079460958", NULL, RAKAM_FMT_INTERNATIONAL,  "+44 20 7946 0958");

    /* DE mobile: 15[1279] prefix uses the 4+7 split recipe */
    expect_fmt("+4915123456789", NULL, RAKAM_FMT_NATIONAL,      "01512 3456789");
    expect_fmt("+4915123456789", NULL, RAKAM_FMT_INTERNATIONAL, "+49 1512 3456789");

    /* FR: "0X XX XX XX XX" national */
    expect_fmt("+33123456789", NULL, RAKAM_FMT_NATIONAL,        "01 23 45 67 89");
    expect_fmt("+33123456789", NULL, RAKAM_FMT_INTERNATIONAL,   "+33 1 23 45 67 89");

    /* Italy (no national prefix): fixed 10-digit starts with 0 */
    expect_fmt("+390212345678", NULL, RAKAM_FMT_NATIONAL,       "02 1234 5678");
    expect_fmt("+390212345678", NULL, RAKAM_FMT_INTERNATIONAL,  "+39 02 1234 5678");

    /* Japan: "0X-XXXX-XXXX" national */
    expect_fmt("+81312345678", NULL, RAKAM_FMT_NATIONAL,        "03-1234-5678");
    expect_fmt("+81312345678", NULL, RAKAM_FMT_INTERNATIONAL,   "+81 3-1234-5678");

    /* Russia: "8 (XXX) XXX-XX-XX" national typically */
    expect_fmt("+74951234567", NULL, RAKAM_FMT_NATIONAL,        "8 (495) 123-45-67");
    expect_fmt("+74951234567", NULL, RAKAM_FMT_INTERNATIONAL,   "+7 495 123-45-67");

    /* India mobile */
    expect_fmt("+918123456789", NULL, RAKAM_FMT_INTERNATIONAL,  "+91 81234 56789");

    /* Brazil: "(XX) XXXXX-XXXX" mobile national */
    expect_fmt("+5511961234567", NULL, RAKAM_FMT_NATIONAL,      "(11) 96123-4567");
    expect_fmt("+5511961234567", NULL, RAKAM_FMT_INTERNATIONAL, "+55 11 96123-4567");

    printf("%d/%d passed\n", total - failures, total);
    rakam_cleanup();
    return failures == 0 ? 0 : 1;
}
