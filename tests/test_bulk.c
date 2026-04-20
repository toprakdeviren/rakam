/*
 * test_bulk.c — sanity run over every region's exampleNumber.
 *
 * For each example from PhoneNumberMetadata.xml we feed "+<cc><national>"
 * through parse() and check:
 *   - status is OK
 *   - country_code round-trips
 *   - E.164 output matches "+<cc><national>" byte-for-byte
 *
 * We don't assert region.id because NANPA (+1...) always resolves to US in
 * V1; fine-grained region disambiguation lands with the leading-digit trie.
 */
#include "rakam.h"
#include "metadata.h"

#include <stdio.h>
#include <string.h>

#include "examples.inc"

static bool example_is_resolvable(const rakam_example_t *e) {
    /*
     * Bulk tests only care about examples V1 can actually resolve to the
     * correct region:
     *   - main_for_code examples (always resolvable)
     *   - secondaries whose leadingDigits literally match this example's
     *     national digits (NANPA NPAs, VA's 06698, IM's 1624, ...)
     *
     * Skips:
     *   - secondaries with NO leadingDigits at all (CA, GG, JE, CC, CX,
     *     BL, MF, EH, YT) — can't distinguish without external geo data.
     *   - secondaries WITH leadingDigits whose current example happens to
     *     not start with any of them. E.g. Svalbard's leadingDigits="79"
     *     disambiguates fixed lines; its mobile example uses Norwegian
     *     ranges and is legitimately indistinguishable from NO mobile.
     * Both mirror libphonenumber's fallback behaviour.
     */
    if (e->country_code >= RAKAM_CC_TABLE_SIZE) return true;
    int16_t main_idx = rakam_cc_to_region[e->country_code];
    if (main_idx < 0) return true;
    if (strcmp(rakam_regions[main_idx].region, e->region) == 0) return true;

    for (size_t i = 0; i < rakam_cc_overrides_count; ++i) {
        const rakam_cc_override_t *o = &rakam_cc_overrides[i];
        if (o->country_code != e->country_code) continue;
        if (o->region_idx < 0) continue;
        if (strcmp(rakam_regions[o->region_idx].region, e->region) != 0) continue;
        size_t nlen = strlen(e->national);
        if (nlen < o->prefix_len) continue;
        uint32_t acc = 0;
        for (uint8_t k = 0; k < o->prefix_len; ++k) {
            acc = acc * 10u + (uint32_t)(e->national[k] - '0');
        }
        if (acc == o->prefix) return true;
    }
    return false;
}

int main(void) {
    rakam_init();

    size_t fails = 0, skipped = 0;
    for (size_t i = 0; i < RAKAM_EXAMPLES_COUNT; ++i) {
        const rakam_example_t *e = &RAKAM_EXAMPLES[i];
        if (!example_is_resolvable(e)) { ++skipped; continue; }

        char input[RAKAM_MAX_FORMATTED];
        int  n = snprintf(input, sizeof(input), "+%u%s",
                          (unsigned)e->country_code, e->national);
        if (n < 0 || (size_t)n >= sizeof(input)) {
            fprintf(stderr, "[FAIL %s %s] input too long\n", e->region, e->type);
            ++fails;
            continue;
        }

        rakam_number_t num;
        rakam_status_t s = rakam_parse(input, (size_t)n, NULL, &num);
        if (s != RAKAM_OK) {
            fprintf(stderr, "[FAIL %s %s] parse(%s) -> %s\n",
                    e->region, e->type, input, rakam_status_string(s));
            ++fails;
            continue;
        }
        if (num.country_code != e->country_code) {
            fprintf(stderr, "[FAIL %s %s] cc=%u want=%u\n",
                    e->region, e->type,
                    (unsigned)num.country_code, (unsigned)e->country_code);
            ++fails;
            continue;
        }
        if (strcmp(num.region, e->region) != 0) {
            fprintf(stderr, "[FAIL %s %s] region=%s want=%s (input=%s)\n",
                    e->region, e->type, num.region, e->region, input);
            ++fails;
            continue;
        }
        if (!num.is_valid) {
            fprintf(stderr, "[FAIL %s %s] is_valid=false (input=%s type=%d)\n",
                    e->region, e->type, input, (int)num.type);
            ++fails;
            continue;
        }

        /*
         * Expect the detected type to match the example's type, OR resolve
         * to FIXED_OR_MOBILE when the example was specifically fixedLine or
         * mobile and the region's patterns are identical for both (NANPA).
         */
        rakam_type_t expected = RAKAM_TYPE_UNKNOWN;
        if      (strcmp(e->type, "fixedLine")      == 0) expected = RAKAM_TYPE_FIXED_LINE;
        else if (strcmp(e->type, "mobile")         == 0) expected = RAKAM_TYPE_MOBILE;
        else if (strcmp(e->type, "tollFree")       == 0) expected = RAKAM_TYPE_TOLL_FREE;
        else if (strcmp(e->type, "premiumRate")    == 0) expected = RAKAM_TYPE_PREMIUM_RATE;
        else if (strcmp(e->type, "sharedCost")     == 0) expected = RAKAM_TYPE_SHARED_COST;
        else if (strcmp(e->type, "personalNumber") == 0) expected = RAKAM_TYPE_PERSONAL;
        else if (strcmp(e->type, "voip")           == 0) expected = RAKAM_TYPE_VOIP;
        else if (strcmp(e->type, "pager")          == 0) expected = RAKAM_TYPE_PAGER;
        else if (strcmp(e->type, "uan")            == 0) expected = RAKAM_TYPE_UAN;
        else if (strcmp(e->type, "voicemail")      == 0) expected = RAKAM_TYPE_VOICEMAIL;

        bool type_ok = (num.type == expected);
        if (!type_ok
            && num.type == RAKAM_TYPE_FIXED_OR_MOBILE
            && (expected == RAKAM_TYPE_FIXED_LINE || expected == RAKAM_TYPE_MOBILE)) {
            type_ok = true;
        }
        if (!type_ok) {
            fprintf(stderr, "[FAIL %s %s] type=%d want=%d (input=%s)\n",
                    e->region, e->type, (int)num.type, (int)expected, input);
            ++fails;
            continue;
        }

        char e164[RAKAM_MAX_FORMATTED];
        size_t e164_len = 0;
        rakam_status_t fs = rakam_format(&num, RAKAM_FMT_E164,
                                            e164, sizeof(e164), &e164_len);
        if (fs != RAKAM_OK || strcmp(e164, input) != 0) {
            fprintf(stderr, "[FAIL %s %s] e164=%s want=%s\n",
                    e->region, e->type, e164, input);
            ++fails;
            continue;
        }
    }

    size_t run = RAKAM_EXAMPLES_COUNT - skipped;
    printf("%zu/%zu examples round-tripped (%zu skipped: shared-cc secondary region)\n",
           run - fails, run, skipped);
    rakam_cleanup();
    return fails == 0 ? 0 : 1;
}
