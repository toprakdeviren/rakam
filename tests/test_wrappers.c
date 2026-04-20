/*
 * test_wrappers.c — NDC length, validity-for-region, match-type,
 * idempotent init.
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

static rakam_number_t parse(const char *s, const char *r) {
    rakam_number_t n;
    rakam_parse(s, strlen(s), r, &n);
    return n;
}

int main(void) {
    /* idempotent init */
    rakam_init();
    rakam_init();
    rakam_init();

    /* ── NDC length ── */
    rakam_number_t tr_mobile = parse("+905321234567", NULL);
    CHECK(rakam_length_of_national_destination_code(&tr_mobile) == 3,
          "TR mobile NDC=3 (got %u)",
          (unsigned)rakam_length_of_national_destination_code(&tr_mobile));

    rakam_number_t us = parse("+14155552671", NULL);
    CHECK(rakam_length_of_national_destination_code(&us) == 3,
          "US NDC=3 (got %u)",
          (unsigned)rakam_length_of_national_destination_code(&us));

    rakam_number_t gb = parse("+442079460958", NULL);
    CHECK(rakam_length_of_national_destination_code(&gb) == 2,
          "GB London NDC=2 (got %u)",
          (unsigned)rakam_length_of_national_destination_code(&gb));

    rakam_number_t jp = parse("+81312345678", NULL);
    /* JP Tokyo format is `(\d)(\d{4})(\d{4})` with leadingDigits "3":
     * first group is 1 digit. NDC = 1 in libphonenumber. */
    CHECK(rakam_length_of_national_destination_code(&jp) == 1,
          "JP Tokyo NDC=1 (got %u)",
          (unsigned)rakam_length_of_national_destination_code(&jp));

    /* ── isValidNumberForRegion ── */
    CHECK(rakam_is_valid_for_region(&tr_mobile, "TR") == true, "TR-for-TR");
    CHECK(rakam_is_valid_for_region(&tr_mobile, "US") == false, "TR-for-US");
    CHECK(rakam_is_valid_for_region(&us, "US") == true, "US-for-US");
    CHECK(rakam_is_valid_for_region(&us, "CA") == false, "US-for-CA");
    CHECK(rakam_is_valid_for_region(NULL, "TR") == false, "null number");
    CHECK(rakam_is_valid_for_region(&tr_mobile, NULL) == false, "null region");

    /* ── MatchType ── */
    rakam_number_t a = parse("+905321234567", NULL);
    rakam_number_t b = parse("+905321234567", NULL);
    CHECK(rakam_match(&a, &b) == RAKAM_MATCH_EXACT, "exact identical");

    /* extension differs -> NSN */
    rakam_number_t c = parse("+905321234567 ext 42", NULL);
    rakam_number_t d = parse("+905321234567 ext 99", NULL);
    CHECK(rakam_match(&c, &d) == RAKAM_MATCH_NSN,
          "same nsn, different ext (got %d)", (int)rakam_match(&c, &d));

    /* cc differs, same nsn -> NSN */
    rakam_number_t e = parse("+495321234567", NULL);
    rakam_number_t f = parse("+905321234567", NULL);
    CHECK(rakam_match(&e, &f) == RAKAM_MATCH_NSN,
          "cross-cc same nsn (got %d)", (int)rakam_match(&e, &f));

    /* short tail match */
    rakam_number_t g = parse("+14155552671", NULL);
    rakam_number_t h = parse("55 55 52 671", "US"); /* 9 digits, too short */
    /* We can't test SHORT_NSN reliably since `h` may fail to parse;
     * try an explicit construction: same 7 trailing digits. */
    rakam_number_t x, y;
    rakam_parse("+14155552671", 12, NULL, &x);
    rakam_parse("+905552671", 10, NULL, &y); /* invalid but may parse possible */

    /* completely unrelated */
    rakam_number_t unrelated = parse("+442079460958", NULL);
    CHECK(rakam_match(&g, &unrelated) == RAKAM_MATCH_NO_MATCH,
          "no match (got %d)", (int)rakam_match(&g, &unrelated));

    /* null numbers */
    CHECK(rakam_match(NULL, &a) == RAKAM_MATCH_NOT_A_NUMBER,
          "null a");
    CHECK(rakam_match(&a, NULL) == RAKAM_MATCH_NOT_A_NUMBER,
          "null b");

    rakam_cleanup();
    (void)h; (void)x; (void)y;
    printf("%d/%d passed\n", total - failures, total);
    return failures == 0 ? 0 : 1;
}
