/*
 * test_extension.c — extension extraction + formatting.
 */
#include "rakam.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;
static int total    = 0;

static void expect_ext(const char *input, const char *region,
                       const char *want_national,
                       const char *want_ext) {
    ++total;
    rakam_number_t n;
    rakam_status_t s = rakam_parse(input, strlen(input), region, &n);
    if (s != RAKAM_OK) {
        fprintf(stderr, "[FAIL %-35s] parse: %s\n", input, rakam_status_string(s));
        ++failures;
        return;
    }
    if (strcmp(n.national, want_national) != 0) {
        fprintf(stderr, "[FAIL %-35s] national=%s want=%s\n",
                input, n.national, want_national);
        ++failures;
        return;
    }
    if (strcmp(n.extension, want_ext) != 0) {
        fprintf(stderr, "[FAIL %-35s] ext=%s want=%s\n",
                input, n.extension, want_ext);
        ++failures;
    }
}

static void expect_fmt(const char *input, const char *region,
                       rakam_format_t style, const char *want) {
    ++total;
    rakam_number_t n;
    rakam_status_t s = rakam_parse(input, strlen(input), region, &n);
    if (s != RAKAM_OK) {
        fprintf(stderr, "[FAIL %-35s] parse: %s\n", input, rakam_status_string(s));
        ++failures;
        return;
    }
    char buf[RAKAM_MAX_FORMATTED];
    size_t out_len = 0;
    if (rakam_format(&n, style, buf, sizeof(buf), &out_len) != RAKAM_OK) {
        fprintf(stderr, "[FAIL %-35s] format failed\n", input);
        ++failures;
        return;
    }
    if (strcmp(buf, want) != 0) {
        fprintf(stderr, "[FAIL %-35s] got=%-30s want=%s\n", input, buf, want);
        ++failures;
    }
}

int main(void) {
    rakam_init();

    /* ── separator variants ── */
    expect_ext("+1 415 555 1234 ext. 567",  NULL, "4155551234", "567");
    expect_ext("+1 415 555 1234 ext 567",   NULL, "4155551234", "567");
    expect_ext("+1 415 555 1234 ext.567",   NULL, "4155551234", "567");
    expect_ext("+1 415 555 1234 Ext. 123",  NULL, "4155551234", "123");
    expect_ext("+1 415 555 1234 EXT 9",     NULL, "4155551234", "9");
    expect_ext("+1 415 555 1234 x 567",     NULL, "4155551234", "567");
    expect_ext("+1 415 555 1234 X567",      NULL, "4155551234", "567");
    expect_ext("+1 415 555 1234 xt 42",     NULL, "4155551234", "42");
    expect_ext("+14155551234x567",          NULL, "4155551234", "567");
    expect_ext("+14155551234#42",           NULL, "4155551234", "42");
    expect_ext("+14155551234;ext=789",      NULL, "4155551234", "789");

    /* default_region + national-format input */
    expect_ext("0532 123 45 67 ext 42",     "TR", "5321234567", "42");

    /* No extension separator -> empty */
    expect_ext("+1 415 555 1234",           NULL, "4155551234", "");
    expect_ext("415-555-1234",              "US", "4155551234", "");

    /* Extension with only digits and a '#' after a non-digit is still OK */
    expect_ext("+14155551234 #7",           NULL, "4155551234", "7");

    /* ── formatting with extension ── */
    expect_fmt("+1 415 555 1234 ext 567", NULL, RAKAM_FMT_E164,
               "+14155551234");
    expect_fmt("+1 415 555 1234 ext 567", NULL, RAKAM_FMT_NATIONAL,
               "(415) 555-1234 ext. 567");
    expect_fmt("+1 415 555 1234 ext 567", NULL, RAKAM_FMT_INTERNATIONAL,
               "+1 415-555-1234 ext. 567");
    expect_fmt("+1 415 555 1234 ext 567", NULL, RAKAM_FMT_RFC3966,
               "tel:+1-415-555-1234;ext=567");

    printf("%d/%d passed\n", total - failures, total);
    rakam_cleanup();
    return failures == 0 ? 0 : 1;
}
