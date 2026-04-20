/*
 * test_letterphone.c — E.161 keypad letter-to-digit folding.
 *
 *   ABC→2  DEF→3  GHI→4  JKL→5  MNO→6  PQRS→7  TUV→8  WXYZ→9
 *
 * Both upper- and lower-case must fold. Ambiguous separators (x / xt /
 * ext / #) that look like they might be extension markers only fire as
 * extensions when the remaining tail is letter-free; otherwise they are
 * treated as letterphone chars and folded to digits alongside the rest.
 */
#include "rakam.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;
static int total    = 0;

static void expect(const char *input, const char *region,
                   const char *want_national, const char *want_ext) {
    ++total;
    rakam_number_t n;
    rakam_status_t s = rakam_parse(input, strlen(input), region, &n);
    if (s != RAKAM_OK) {
        fprintf(stderr, "[FAIL %-30s] parse: %s\n", input, rakam_status_string(s));
        ++failures;
        return;
    }
    if (strcmp(n.national, want_national) != 0) {
        fprintf(stderr, "[FAIL %-30s] national=%s want=%s\n",
                input, n.national, want_national);
        ++failures;
        return;
    }
    if (strcmp(n.extension, want_ext) != 0) {
        fprintf(stderr, "[FAIL %-30s] ext=%s want=%s\n",
                input, n.extension, want_ext);
        ++failures;
    }
}

int main(void) {
    rakam_init();

    /* Classic toll-free mnemonics */
    expect("1-800-FLOWERS",    "US", "8003569377", "");   /* FLOWERS = 3569377 */
    expect("1-800-GOT-MILK",   "US", "8004686455", "");   /* GOT-MILK = 468-6455 */
    expect("+1 800 COLLECT",   NULL, "8002655328", "");   /* COLLECT = 2655328 */

    /* Mixed letters and digits */
    expect("415-555-MILK",     "US", "4155556455", "");

    /* Lowercase should fold the same way */
    expect("1-800-flowers",    "US", "8003569377", "");

    /* Letterphone + real extension: letters in main, digits after ext marker */
    expect("+1-800-FLOWERS ext 42",     NULL, "8003569377", "42");
    expect("+1-800-FLOWERS x 42",       NULL, "8003569377", "42");

    /* Ambiguous 'X' mid-number: trailing letters keep the X as letterphone
     * (→ 9), not an extension marker. */
    expect("+1 415-XYZ-5555",  NULL, "4159995555", "");
    /* "xt" abbreviation + digits tail still fires as extension. */
    expect("+1 415 555 1234 xt 42", NULL, "4155551234", "42");

    printf("%d/%d passed\n", total - failures, total);
    rakam_cleanup();
    return failures == 0 ? 0 : 1;
}
