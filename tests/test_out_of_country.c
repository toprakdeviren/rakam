/*
 * test_out_of_country.c — rakam_format_out_of_country.
 *
 * Verifies the dial-out prefix of the caller's region gets prepended
 * when formatting a foreign number for dialing, and that same-region
 * calls fall back to NATIONAL and missing-region to INTERNATIONAL.
 */
#include "rakam.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;
static int total    = 0;

static void expect(const char *input, const char *calling_from,
                   const char *want) {
    ++total;
    rakam_number_t n;
    rakam_status_t s = rakam_parse(input, strlen(input), NULL, &n);
    if (s != RAKAM_OK) {
        fprintf(stderr, "[FAIL %-24s from=%-4s] parse: %s\n",
                input, calling_from ? calling_from : "-",
                rakam_status_string(s));
        ++failures;
        return;
    }
    char out[RAKAM_MAX_FORMATTED];
    size_t out_len = 0;
    rakam_status_t fs = rakam_format_out_of_country(
        &n, calling_from, out, sizeof(out), &out_len);
    if (fs != RAKAM_OK) {
        fprintf(stderr, "[FAIL %-24s from=%-4s] format: %s\n",
                input, calling_from ? calling_from : "-",
                rakam_status_string(fs));
        ++failures;
        return;
    }
    if (strcmp(out, want) != 0) {
        fprintf(stderr, "[FAIL %-24s from=%-4s] got=%-30s want=%s\n",
                input, calling_from ? calling_from : "-", out, want);
        ++failures;
    }
}

int main(void) {
    rakam_init();

    /* US→TR: 011 prefix */
    expect("+905321234567", "US", "011 90 532 123 45 67");
    /* DE→TR: 00 prefix */
    expect("+905321234567", "DE", "00 90 532 123 45 67");
    /* AU→US: 0011 prefix */
    expect("+14155552671",  "AU", "0011 1 415-555-2671");
    /* JP→US: 010 prefix */
    expect("+14155552671",  "JP", "010 1 415-555-2671");

    /* Same region -> NATIONAL */
    expect("+14155552671",  "US", "(415) 555-2671");
    expect("+905321234567", "TR", "0532 123 45 67");
    expect("+442079460958", "GB", "020 7946 0958");

    /* No calling_from -> INTERNATIONAL */
    expect("+905321234567", NULL, "+90 532 123 45 67");

    /* Unknown calling_from -> INTERNATIONAL fallback */
    expect("+905321234567", "ZZ", "+90 532 123 45 67");

    /* RU caller: preferredInternationalPrefix is "8~10" */
    expect("+905321234567", "RU", "8~10 90 532 123 45 67");
    /* BR caller: "00(?:...)" resolves to the leading literal run "00" */
    expect("+905321234567", "BR", "00 90 532 123 45 67");

    printf("%d/%d passed\n", total - failures, total);
    rakam_cleanup();
    return failures == 0 ? 0 : 1;
}
