/*
 * test_validate.c — is_valid + type detection.
 *
 * Invalid numbers that still have the right length are the interesting
 * case: they pass the "possible" check but the leading-digit rules reject
 * them. V1 marked these valid; V2 must reject.
 */
#include "rakam.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;
static int total    = 0;

static const char *type_name(rakam_type_t t) {
    switch (t) {
        case RAKAM_TYPE_FIXED_LINE:      return "fixed";
        case RAKAM_TYPE_MOBILE:          return "mobile";
        case RAKAM_TYPE_FIXED_OR_MOBILE: return "fixed/mobile";
        case RAKAM_TYPE_TOLL_FREE:       return "tollFree";
        case RAKAM_TYPE_PREMIUM_RATE:    return "premium";
        case RAKAM_TYPE_SHARED_COST:     return "shared";
        case RAKAM_TYPE_VOIP:            return "voip";
        case RAKAM_TYPE_PERSONAL:        return "personal";
        case RAKAM_TYPE_PAGER:           return "pager";
        case RAKAM_TYPE_UAN:             return "uan";
        case RAKAM_TYPE_VOICEMAIL:       return "voicemail";
        default:                          return "unknown";
    }
}

static void expect_valid(const char *input, const char *region,
                         bool want_valid, rakam_type_t want_type) {
    ++total;
    rakam_number_t n;
    rakam_status_t s = rakam_parse(input, strlen(input), region, &n);
    if (s != RAKAM_OK) {
        fprintf(stderr, "[FAIL %-28s] parse: %s\n", input,
                rakam_status_string(s));
        ++failures;
        return;
    }
    if (n.is_valid != want_valid) {
        fprintf(stderr, "[FAIL %-28s] is_valid=%d want=%d (type=%s)\n",
                input, n.is_valid, want_valid, type_name(n.type));
        ++failures;
        return;
    }
    if (want_valid && want_type != RAKAM_TYPE_UNKNOWN && n.type != want_type) {
        fprintf(stderr, "[FAIL %-28s] type=%s want=%s\n",
                input, type_name(n.type), type_name(want_type));
        ++failures;
        return;
    }
}

int main(void) {
    rakam_init();

    /* TR — valid mobile + fixed, invalid prefix in same length window */
    expect_valid("+905321234567",  NULL, true,  RAKAM_TYPE_MOBILE);
    expect_valid("+902121234567",  NULL, true,  RAKAM_TYPE_FIXED_LINE);
    expect_valid("+908001234567",  NULL, true,  RAKAM_TYPE_TOLL_FREE);
    /* length OK (10) but prefix 1xx not in TR's pattern -> invalid */
    expect_valid("+901121234567",  NULL, false, RAKAM_TYPE_UNKNOWN);
    /* length OK (10) but starts with 0 -> invalid */
    expect_valid("+900000000000",  NULL, false, RAKAM_TYPE_UNKNOWN);

    /* US — valid landline/mobile; invalid with bad area code 0xx/1xx */
    expect_valid("+14155552671",   NULL, true,  RAKAM_TYPE_FIXED_OR_MOBILE);
    expect_valid("+18002345678",   NULL, true,  RAKAM_TYPE_TOLL_FREE);
    expect_valid("+10155552671",   NULL, false, RAKAM_TYPE_UNKNOWN);
    expect_valid("+11155552671",   NULL, false, RAKAM_TYPE_UNKNOWN);

    /* GB */
    expect_valid("+442079460958",  NULL, true,  RAKAM_TYPE_FIXED_LINE);
    expect_valid("+447400123456",  NULL, true,  RAKAM_TYPE_MOBILE);
    expect_valid("+448001234567",  NULL, true,  RAKAM_TYPE_TOLL_FREE);

    /* DE mobile vs fixed */
    expect_valid("+4915123456789", NULL, true,  RAKAM_TYPE_MOBILE);
    expect_valid("+4930123456",    NULL, true,  RAKAM_TYPE_FIXED_LINE);

    /* JP */
    expect_valid("+81312345678",   NULL, true,  RAKAM_TYPE_FIXED_LINE);
    expect_valid("+819012345678",  NULL, true,  RAKAM_TYPE_MOBILE);

    /* Brazil */
    expect_valid("+5511961234567", NULL, true,  RAKAM_TYPE_MOBILE);
    expect_valid("+551123456789",  NULL, true,  RAKAM_TYPE_FIXED_LINE);

    /* AT-length but clearly invalid digit pattern for the region */
    expect_valid("+905555555555",  NULL, true,  RAKAM_TYPE_MOBILE);  /* '555' still mobile */

    printf("%d/%d passed\n", total - failures, total);
    rakam_cleanup();
    return failures == 0 ? 0 : 1;
}
