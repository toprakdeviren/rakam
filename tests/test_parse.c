/*
 * test_parse.c — golden cases for V1 parse + E.164 format.
 *
 * Exits 0 on success, prints failures to stderr.
 */
#include "rakam.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;
static int total    = 0;

static void expect_parse(const char *input, const char *default_region,
                          rakam_status_t want_status,
                          const char *want_region,
                          uint16_t want_cc,
                          const char *want_national,
                          const char *want_e164) {
    ++total;
    rakam_number_t n;
    rakam_status_t s = rakam_parse(input, strlen(input), default_region, &n);
    if (s != want_status) {
        fprintf(stderr, "[FAIL] %-32s region=%-3s: status=%s want=%s\n",
                input, default_region ? default_region : "-",
                rakam_status_string(s), rakam_status_string(want_status));
        ++failures;
        return;
    }
    if (s != RAKAM_OK) return;

    if (want_region && strcmp(n.region, want_region) != 0) {
        fprintf(stderr, "[FAIL] %-32s: region=%s want=%s\n",
                input, n.region, want_region);
        ++failures;
        return;
    }
    if (want_cc && n.country_code != want_cc) {
        fprintf(stderr, "[FAIL] %-32s: cc=%u want=%u\n",
                input, (unsigned)n.country_code, (unsigned)want_cc);
        ++failures;
        return;
    }
    if (want_national && strcmp(n.national, want_national) != 0) {
        fprintf(stderr, "[FAIL] %-32s: national=%s want=%s\n",
                input, n.national, want_national);
        ++failures;
        return;
    }
    if (want_e164) {
        char buf[RAKAM_MAX_FORMATTED];
        size_t out_len = 0;
        rakam_status_t fs = rakam_format(&n, RAKAM_FMT_E164,
                                            buf, sizeof(buf), &out_len);
        if (fs != RAKAM_OK || strcmp(buf, want_e164) != 0) {
            fprintf(stderr, "[FAIL] %-32s: e164=%s want=%s (status=%s)\n",
                    input, buf, want_e164, rakam_status_string(fs));
            ++failures;
            return;
        }
    }
}

/* ── tests ─────────────────────────────────────────────────────────────── */

static void t_turkey(void) {
    expect_parse("+90 532 123 45 67", NULL, RAKAM_OK, "TR", 90, "5321234567", "+905321234567");
    expect_parse("+905321234567",     NULL, RAKAM_OK, "TR", 90, "5321234567", "+905321234567");
    expect_parse("0532 123 45 67",    "TR", RAKAM_OK, "TR", 90, "5321234567", "+905321234567");
    expect_parse("(0532) 123-45.67",  "TR", RAKAM_OK, "TR", 90, "5321234567", "+905321234567");
    expect_parse("212 123 4567",      "TR", RAKAM_OK, "TR", 90, "2121234567", "+902121234567");
    expect_parse("+902121234567",     NULL, RAKAM_OK, "TR", 90, "2121234567", "+902121234567");
    expect_parse("+90 800 123 4567",  NULL, RAKAM_OK, "TR", 90, "8001234567", "+908001234567");
}

static void t_nanpa(void) {
    /* +1 falls back to US for unrecognised area codes. */
    expect_parse("+1 (415) 555-2671", NULL, RAKAM_OK, "US", 1, "4155552671", "+14155552671");
    expect_parse("1-415-555-2671",    "US", RAKAM_OK, "US", 1, "4155552671", "+14155552671");
    expect_parse("(415) 555-2671",    "US", RAKAM_OK, "US", 1, "4155552671", "+14155552671");
    expect_parse("+18002345678",      NULL, RAKAM_OK, "US", 1, "8002345678", "+18002345678");
    /* Canadian area codes now resolve to CA (mined from geocoding data). */
    expect_parse("+15062345678",      NULL, RAKAM_OK, "CA", 1, "5062345678", "+15062345678"); /* NB */
    expect_parse("+14161234567",      NULL, RAKAM_OK, "CA", 1, "4161234567", "+14161234567"); /* Toronto */
    expect_parse("+16042345678",      NULL, RAKAM_OK, "CA", 1, "6042345678", "+16042345678"); /* Vancouver */
    expect_parse("+15141234567",      NULL, RAKAM_OK, "CA", 1, "5141234567", "+15141234567"); /* Montréal */
    expect_parse("+12041234567",      NULL, RAKAM_OK, "CA", 1, "2041234567", "+12041234567"); /* Manitoba */

    /* Guernsey / Jersey fixed lines via their 4-digit prefixes on +44 */
    expect_parse("+441481256789",     NULL, RAKAM_OK, "GG", 44, "1481256789", "+441481256789");
    expect_parse("+441534456789",     NULL, RAKAM_OK, "JE", 44, "1534456789", "+441534456789");

    /* Area-code disambiguation against rakam_cc_overrides[] */
    expect_parse("+18765230123",      NULL, RAKAM_OK, "JM", 1, "8765230123", "+18765230123");
    expect_parse("+16585551234",      NULL, RAKAM_OK, "JM", 1, "6585551234", "+16585551234");
    expect_parse("+18095551234",      NULL, RAKAM_OK, "DO", 1, "8095551234", "+18095551234");
    expect_parse("+18295551234",      NULL, RAKAM_OK, "DO", 1, "8295551234", "+18295551234");
    expect_parse("+17875551234",      NULL, RAKAM_OK, "PR", 1, "7875551234", "+17875551234");
    expect_parse("+16711234567",      NULL, RAKAM_OK, "GU", 1, "6711234567", "+16711234567");
    expect_parse("+12421234567",      NULL, RAKAM_OK, "BS", 1, "2421234567", "+12421234567");
    expect_parse("+12462345678",      NULL, RAKAM_OK, "BB", 1, "2462345678", "+12462345678");
    expect_parse("+13401234567",      NULL, RAKAM_OK, "VI", 1, "3401234567", "+13401234567");

    /* Non-NANPA shared ccs */
    expect_parse("+77012345678",      NULL, RAKAM_OK, "KZ", 7,  "7012345678", "+77012345678");
    expect_parse("+74951234567",      NULL, RAKAM_OK, "RU", 7,  "4951234567", "+74951234567");
    expect_parse("+390669812345",     NULL, RAKAM_OK, "VA", 39, "0669812345", "+390669812345");
}

static void t_europe(void) {
    expect_parse("+44 20 7946 0958",  NULL, RAKAM_OK, "GB", 44, "2079460958", "+442079460958");
    expect_parse("020 7946 0958",     "GB", RAKAM_OK, "GB", 44, "2079460958", "+442079460958");
    expect_parse("+49 30 12345678",   NULL, RAKAM_OK, "DE", 49, "3012345678", "+493012345678");
    expect_parse("+33 1 23 45 67 89", NULL, RAKAM_OK, "FR", 33, "123456789",  "+33123456789");
    expect_parse("01 23 45 67 89",    "FR", RAKAM_OK, "FR", 33, "123456789",  "+33123456789");
    /* IT: no national prefix; 10-digit numbers keep leading 0 */
    expect_parse("+39 02 1234 5678",  NULL, RAKAM_OK, "IT", 39, "0212345678", "+390212345678");
    expect_parse("02 1234 5678",      "IT", RAKAM_OK, "IT", 39, "0212345678", "+390212345678");
    expect_parse("+34 612 345 678",   NULL, RAKAM_OK, "ES", 34, "612345678",  "+34612345678");
    expect_parse("+31 10 123 4567",   NULL, RAKAM_OK, "NL", 31, "101234567",  "+31101234567");
    expect_parse("+41 21 234 56 78",  NULL, RAKAM_OK, "CH", 41, "212345678",  "+41212345678");
    /* RU is main for cc=7 (shared with KZ) */
    expect_parse("+7 495 123 45 67",  NULL, RAKAM_OK, "RU", 7,  "4951234567", "+74951234567");
}

static void t_asia_oceania(void) {
    expect_parse("+81 3-1234-5678",   NULL, RAKAM_OK, "JP", 81, "312345678",  "+81312345678");
    expect_parse("03-1234-5678",      "JP", RAKAM_OK, "JP", 81, "312345678",  "+81312345678");
    expect_parse("+82 2 2123 4567",   NULL, RAKAM_OK, "KR", 82, "221234567",  "+82221234567");
    expect_parse("+86 10 1234 5678",  NULL, RAKAM_OK, "CN", 86, "1012345678", "+861012345678");
    expect_parse("+91 74104 10123",   NULL, RAKAM_OK, "IN", 91, "7410410123", "+917410410123");
    expect_parse("+65 6123 4567",     NULL, RAKAM_OK, "SG", 65, "61234567",   "+6561234567");
    expect_parse("+61 2 1234 5678",   NULL, RAKAM_OK, "AU", 61, "212345678",  "+61212345678");
}

static void t_middle_east_africa(void) {
    expect_parse("+971 2 234 5678",   NULL, RAKAM_OK, "AE", 971, "22345678",   "+97122345678");
    expect_parse("+966 11 234 5678",  NULL, RAKAM_OK, "SA", 966, "112345678",  "+966112345678");
    expect_parse("+972 2 123 4567",   NULL, RAKAM_OK, "IL", 972, "21234567",   "+97221234567");
    expect_parse("+20 2 3456 7890",   NULL, RAKAM_OK, "EG", 20,  "234567890",  "+20234567890");
    expect_parse("+234 203 312 3456", NULL, RAKAM_OK, "NG", 234, "2033123456", "+2342033123456");
    expect_parse("+27 10 123 4567",   NULL, RAKAM_OK, "ZA", 27,  "101234567",  "+27101234567");
}

static void t_latam(void) {
    expect_parse("+55 11 2345 6789",  NULL, RAKAM_OK, "BR", 55,  "1123456789", "+551123456789");
    expect_parse("+55 11 96123 4567", NULL, RAKAM_OK, "BR", 55,  "11961234567","+5511961234567");
    expect_parse("+52 222 123 4567",  NULL, RAKAM_OK, "MX", 52,  "2221234567", "+522221234567");
    expect_parse("+54 11 2345 6789",  NULL, RAKAM_OK, "AR", 54,  "1123456789", "+541123456789");
}

static void t_national_prefix_transforms(void) {
    /* AR: user types local mobile as 0 + area + 15 + 8 digits.
     * Must transform to "9 + area + 8 digits" per E.164 convention. */
    expect_parse("01115 4321 2345", "AR", RAKAM_OK,
                 "AR", 54, "91143212345", "+5491143212345");
    /* AR landline: just strip leading 0 */
    expect_parse("011 4321 2345",   "AR", RAKAM_OK,
                 "AR", 54, "1143212345",  "+541143212345");

    /* BB: 7-digit local number should get "246" prepended */
    expect_parse("2462345",         "BB", RAKAM_OK,
                 "BB", 1,  "2462462345",  "+12462462345");
    /* BB: full NANPA form with leading "1" strips to 10-digit national */
    expect_parse("12462345678",     "BB", RAKAM_OK,
                 "BB", 1,  "2462345678",  "+12462345678");

    /* GB: '180020' is an alternate national prefix; stripping it leaves
     * the full 10-digit national number (area code + local). */
    expect_parse("180020 20 7946 0958", "GB", RAKAM_OK,
                 "GB", 44, "2079460958",  "+442079460958");

    /* MG: 7-digit local, transform '20$1' prepends country fixed prefix */
    expect_parse("2345678",          "MG", RAKAM_OK,
                 "MG", 261, "202345678",  "+261202345678");
}

static void t_unicode_digits(void) {
    /* Arabic-Indic ٠٥٣٢ ١٢٣ ٤٥٦٧ == 0532 123 4567 */
    expect_parse("\xd9\xa0\xd9\xa5\xd9\xa3\xd9\xa2"
                 "\xd9\xa1\xd9\xa2\xd9\xa3"
                 "\xd9\xa4\xd9\xa5\xd9\xa6\xd9\xa7",
                 "TR", RAKAM_OK, "TR", 90, "5321234567", "+905321234567");
    /* Bengali ০৫৩২ ১২৩ ৪৫৬৭ */
    expect_parse("\xe0\xa7\xa6\xe0\xa7\xab\xe0\xa7\xa9\xe0\xa7\xa8"
                 "\xe0\xa7\xa7\xe0\xa7\xa8\xe0\xa7\xa9"
                 "\xe0\xa7\xaa\xe0\xa7\xab\xe0\xa7\xac\xe0\xa7\xad",
                 "TR", RAKAM_OK, "TR", 90, "5321234567", "+905321234567");
    /* Thai ๐๕๓๒ ๑๒๓ ๔๕๖๗ */
    expect_parse("\xe0\xb9\x90\xe0\xb9\x95\xe0\xb9\x93\xe0\xb9\x92"
                 "\xe0\xb9\x91\xe0\xb9\x92\xe0\xb9\x93"
                 "\xe0\xb9\x94\xe0\xb9\x95\xe0\xb9\x96\xe0\xb9\x97",
                 "TR", RAKAM_OK, "TR", 90, "5321234567", "+905321234567");
    /* Extended Arabic-Indic (Persian) ۰۵۳۲... */
    expect_parse("\xdb\xb0\xdb\xb5\xdb\xb3\xdb\xb2"
                 "\xdb\xb1\xdb\xb2\xdb\xb3"
                 "\xdb\xb4\xdb\xb5\xdb\xb6\xdb\xb7",
                 "TR", RAKAM_OK, "TR", 90, "5321234567", "+905321234567");
    /* Fullwidth: ０５３２... */
    expect_parse("\xef\xbc\x90\xef\xbc\x95\xef\xbc\x93\xef\xbc\x92"
                 "\xef\xbc\x91\xef\xbc\x92\xef\xbc\x93"
                 "\xef\xbc\x94\xef\xbc\x95\xef\xbc\x96\xef\xbc\x97",
                 "TR", RAKAM_OK, "TR", 90, "5321234567", "+905321234567");
    /* Devanagari: ०५३२... */
    expect_parse("\xe0\xa5\xa6\xe0\xa5\xab\xe0\xa5\xa9\xe0\xa5\xa8"
                 "\xe0\xa5\xa7\xe0\xa5\xa8\xe0\xa5\xa9"
                 "\xe0\xa5\xaa\xe0\xa5\xab\xe0\xa5\xac\xe0\xa5\xad",
                 "TR", RAKAM_OK, "TR", 90, "5321234567", "+905321234567");
}

static void t_errors(void) {
    expect_parse("",                  "TR", RAKAM_ERR_EMPTY,            NULL, 0, NULL, NULL);
    expect_parse("+",                 NULL, RAKAM_ERR_EMPTY,            NULL, 0, NULL, NULL);
    expect_parse("   ",               "TR", RAKAM_ERR_EMPTY,            NULL, 0, NULL, NULL);
    /* letterphone: "abcdef" -> "222333" (6 digits, too short for TR) */
    expect_parse("abcdef",            "TR", RAKAM_ERR_TOO_SHORT,        NULL, 0, NULL, NULL);
    expect_parse("1",                 NULL, RAKAM_ERR_UNKNOWN_COUNTRY,  NULL, 0, NULL, NULL);
    expect_parse("+999 12345",        NULL, RAKAM_ERR_UNKNOWN_COUNTRY,  NULL, 0, NULL, NULL);
    expect_parse("123",               "TR", RAKAM_ERR_TOO_SHORT,        NULL, 0, NULL, NULL);
    expect_parse("0123",              "TR", RAKAM_ERR_TOO_SHORT,        NULL, 0, NULL, NULL);
    expect_parse("12345678901234567890", "TR", RAKAM_ERR_TOO_LONG,      NULL, 0, NULL, NULL);
    expect_parse("+90 1234567890123456", NULL, RAKAM_ERR_TOO_LONG,      NULL, 0, NULL, NULL);
    /* invalid utf-8 */
    expect_parse("\xff\xfe",          "TR", RAKAM_ERR_INVALID_UTF8,     NULL, 0, NULL, NULL);
    expect_parse("\xc0\xaf",          "TR", RAKAM_ERR_INVALID_UTF8,     NULL, 0, NULL, NULL); /* overlong */
    expect_parse("\xed\xa0\x80",      "TR", RAKAM_ERR_INVALID_UTF8,     NULL, 0, NULL, NULL); /* surrogate */
}

static void t_leading_noise(void) {
    /* A '+' after digits should be dropped, not re-interpreted */
    expect_parse("532++1234567",      "TR", RAKAM_OK, "TR", 90, "5321234567", "+905321234567");
    /* Multiple plus signs */
    expect_parse("++90 532 1234567",  NULL, RAKAM_OK, "TR", 90, "5321234567", "+905321234567");
    /* Leading national prefix with extra garbage */
    expect_parse("tel:0532-123-4567", "TR", RAKAM_OK, "TR", 90, "5321234567", "+905321234567");
}

int main(void) {
    rakam_init();

    t_turkey();
    t_nanpa();
    t_europe();
    t_asia_oceania();
    t_middle_east_africa();
    t_latam();
    t_national_prefix_transforms();
    t_unicode_digits();
    t_errors();
    t_leading_noise();

    printf("%d/%d passed\n", total - failures, total);
    rakam_cleanup();
    return failures == 0 ? 0 : 1;
}
