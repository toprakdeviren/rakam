/*
 * test_short_numbers.c — emergency + short-code lookups.
 */
#include "rakam.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;
static int total    = 0;

static void expect_short(const char *digits, const char *region,
                         bool want_valid, bool want_emergency) {
    ++total;
    size_t n = strlen(digits);
    bool v = rakam_is_valid_short_number(digits, n, region);
    bool e = rakam_is_emergency_number(digits, n, region);
    if (v != want_valid || e != want_emergency) {
        fprintf(stderr, "[FAIL %-4s %-8s] valid=%d want=%d emerg=%d want=%d\n",
                region, digits, v, want_valid, e, want_emergency);
        ++failures;
    }
}

int main(void) {
    rakam_init();

    /* US: 911 is emergency, 411 is directory assist */
    expect_short("911",  "US", true,  true);
    expect_short("411",  "US", true,  false);
    expect_short("311",  "US", true,  false);  /* non-emerg government */
    expect_short("1234", "US", false, false);

    /* UK: 999 is emergency, 112 is universal EU emergency */
    expect_short("999",  "GB", true,  true);
    expect_short("112",  "GB", true,  true);
    expect_short("101",  "GB", true,  false);  /* police non-urgent */

    /* DE: 110 police, 112 universal */
    expect_short("110",  "DE", true,  true);
    expect_short("112",  "DE", true,  true);

    /* TR: 112 merged emergency number */
    expect_short("112",  "TR", true,  true);

    /* JP: 110 police, 119 fire/ambulance */
    expect_short("110",  "JP", true,  true);
    expect_short("119",  "JP", true,  true);

    /* Australia: 000 emergency, 112 alt */
    expect_short("000",  "AU", true,  true);
    expect_short("112",  "AU", true,  true);

    /* Not a short number */
    expect_short("55512345", "US", false, false);

    /* Unknown region */
    expect_short("911",   "ZZ", false, false);

    /* Bad inputs */
    expect_short("",      "US", false, false);
    expect_short("9aa",   "US", false, false);

    printf("%d/%d passed\n", total - failures, total);
    rakam_cleanup();
    return failures == 0 ? 0 : 1;
}
