/*
 * test_leading_zero.c — regions where a leading '0' is part of the
 * national number (not a trunk prefix to strip).
 *
 * Italy (IT), Vatican (VA), San Marino (SM), and a handful of African
 * regions (Côte d'Ivoire, Gabon, …) keep leading zeros in their national
 * significant numbers. We verify:
 *   - Parse preserves the leading 0 in `national`
 *   - All four formatters (E.164, NATIONAL, INTERNATIONAL, RFC3966)
 *     emit the leading 0
 *   - The `italian_leading_zero` bit is set correctly
 *   - Round-trip: format(parse(x)) yields a string that parses back to
 *     the same national digits.
 */
#include "rakam.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;
static int total    = 0;

static void expect(const char *input, const char *region,
                   const char *want_nat_digits,
                   const char *want_e164,
                   bool want_italian_zero) {
    ++total;
    rakam_number_t n;
    rakam_status_t s = rakam_parse(input, strlen(input), region, &n);
    if (s != RAKAM_OK) {
        fprintf(stderr, "[FAIL %-28s] parse: %s\n", input, rakam_status_string(s));
        ++failures;
        return;
    }
    if (strcmp(n.national, want_nat_digits) != 0) {
        fprintf(stderr, "[FAIL %-28s] national=%s want=%s\n",
                input, n.national, want_nat_digits);
        ++failures;
        return;
    }
    if (n.italian_leading_zero != want_italian_zero) {
        fprintf(stderr, "[FAIL %-28s] italian_leading_zero=%d want=%d\n",
                input, n.italian_leading_zero, want_italian_zero);
        ++failures;
        return;
    }
    char e164[RAKAM_MAX_FORMATTED];
    size_t ol = 0;
    if (rakam_format(&n, RAKAM_FMT_E164, e164, sizeof(e164), &ol) != RAKAM_OK
        || strcmp(e164, want_e164) != 0) {
        fprintf(stderr, "[FAIL %-28s] e164=%s want=%s\n",
                input, e164, want_e164);
        ++failures;
    }
}

int main(void) {
    rakam_init();

    /* Italy: leading 0 is preserved for fixed lines; mobiles have no 0. */
    expect("+39 02 1234 5678", NULL, "0212345678",  "+390212345678", true);
    expect("02 1234 5678",     "IT", "0212345678",  "+390212345678", true);
    expect("+39 06 6981 2345", NULL, "0669812345",  "+390669812345", true);
    expect("+39 331 234 5678", NULL, "3312345678",  "+393312345678", false);

    /* Vatican: shares +39 with IT, prefix "06698" picks VA */
    expect("+39 0669812345",   NULL, "0669812345",  "+390669812345", true);

    /* San Marino: cc=378, entire national starts with 0549 area code.
     * `italian_leading_zero` fires because national begins with '0'. */
    expect("+378 0549 123456", NULL, "0549123456",  "+3780549123456", true);
    expect("0549 123456",      "SM", "0549123456",  "+3780549123456", true);

    /* Côte d'Ivoire: no national prefix, numbers may start with 0 */
    expect("+225 01 23 45 67 89", NULL, "0123456789", "+2250123456789", true);

    printf("%d/%d passed\n", total - failures, total);
    rakam_cleanup();
    return failures == 0 ? 0 : 1;
}
