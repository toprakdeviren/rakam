/*
 * parser — regex-free, SIMD-accelerated phone number parser
 * C11, no runtime allocation, thread-safe
 */
#ifndef RAKAM_RAKAM_H
#define RAKAM_RAKAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RAKAM_MAX_DIGITS        17
#define RAKAM_MAX_EXTENSION     8
#define RAKAM_MAX_FORMATTED     48
#define RAKAM_MAX_RAW           64
#define RAKAM_REGION_LEN        2

typedef enum {
    RAKAM_OK = 0,
    RAKAM_ERR_EMPTY,
    RAKAM_ERR_INVALID_UTF8,
    RAKAM_ERR_TOO_SHORT,
    RAKAM_ERR_TOO_LONG,
    RAKAM_ERR_UNKNOWN_COUNTRY,
    RAKAM_ERR_INVALID_NUMBER,
    RAKAM_ERR_BUFFER_TOO_SMALL,
    RAKAM_ERR_NOT_INITIALIZED,
} rakam_status_t;

typedef enum {
    RAKAM_TYPE_UNKNOWN = 0,
    RAKAM_TYPE_FIXED_LINE,
    RAKAM_TYPE_MOBILE,
    RAKAM_TYPE_FIXED_OR_MOBILE,
    RAKAM_TYPE_TOLL_FREE,
    RAKAM_TYPE_PREMIUM_RATE,
    RAKAM_TYPE_SHARED_COST,
    RAKAM_TYPE_VOIP,
    RAKAM_TYPE_PERSONAL,
    RAKAM_TYPE_PAGER,
    RAKAM_TYPE_UAN,
    RAKAM_TYPE_VOICEMAIL,
} rakam_type_t;

typedef enum {
    RAKAM_FMT_E164,
    RAKAM_FMT_INTERNATIONAL,
    RAKAM_FMT_NATIONAL,
    RAKAM_FMT_RFC3966,
} rakam_format_t;

typedef struct {
    uint16_t      country_code;
    char          region[RAKAM_REGION_LEN + 1];
    uint8_t       national_len;
    char          national[RAKAM_MAX_DIGITS + 1];
    uint8_t       extension_len;        /* 0 = no extension */
    char          extension[RAKAM_MAX_EXTENSION + 1];
    rakam_type_t type;
    bool          is_valid;
    bool          is_possible;
    bool          has_plus;
    /*
     * Set iff the national number (after all stripping) begins with at
     * least one '0'. In regions like IT, VA, CI, CG, CD, CI, GA these
     * leading zeros are part of the number; libphonenumber exposes the
     * same bit so downstream code can avoid losing them on round-trip.
     */
    bool          italian_leading_zero;
    uint8_t       number_of_leading_zeros;
    /*
     * Populated only by rakam_parse_and_keep_raw(). Empty string
     * otherwise. Truncated at RAKAM_MAX_RAW bytes.
     */
    uint8_t       raw_input_len;
    char          raw_input[RAKAM_MAX_RAW + 1];
} rakam_number_t;

void           rakam_init(void);
void           rakam_cleanup(void);
const char    *rakam_version(void);
const char    *rakam_status_string(rakam_status_t s);

rakam_status_t rakam_parse(const char     *input,
                             size_t          input_len,
                             const char     *default_region,
                             rakam_number_t *out);

rakam_status_t rakam_format(const rakam_number_t *n,
                              rakam_format_t        style,
                              char                  *out,
                              size_t                 cap,
                              size_t                *out_len);

/*
 * Format the number as a caller would dial it from `calling_from_region`.
 * Examples:
 *     number=+905321234567 + calling_from="US" -> "011 90 532 123 45 67"
 *     number=+14155552671  + calling_from="DE" -> "00 1 415-555-2671"
 *     number=+14155552671  + calling_from="US" -> national format
 *                                                  (domestic call)
 *
 *   - When calling_from equals the number's own region, emits NATIONAL.
 *   - When calling_from is NULL / unknown / a non-geographical area,
 *     emits INTERNATIONAL (with '+').
 *   - Otherwise prepends calling_from's dial-out prefix (e.g. "011",
 *     "00", "0011", "8~10"), then cc and INTERNATIONAL-style grouping.
 */
rakam_status_t rakam_format_out_of_country(
        const rakam_number_t *n,
        const char            *calling_from_region,
        char                  *out,
        size_t                 cap,
        size_t                *out_len);

/*
 * Format the number prepending a carrier code. Used for BR / AR / …
 * where carrier-select dialing is common:
 *   number=+5511961234567 + carrier="15" + region=BR
 *       -> "0 15 11 96123-4567"
 * If the region has no carrierCodeFormattingRule, falls back to
 * NATIONAL with the carrier-code injected immediately after the
 * national prefix.
 */
rakam_status_t rakam_format_with_carrier_code(
        const rakam_number_t *n,
        const char            *carrier_code,
        char                  *out,
        size_t                 cap,
        size_t                *out_len);

/*
 * parseAndKeepRawInput — identical to rakam_parse() but stores the
 * raw user input on rakam_number_t so formatInOriginalFormat() can
 * round-trip it later.
 */
rakam_status_t rakam_parse_and_keep_raw(const char      *input,
                                          size_t           input_len,
                                          const char      *default_region,
                                          rakam_number_t *out);

/*
 * formatInOriginalFormat — returns the raw input when available,
 * otherwise falls back to NATIONAL (or INTERNATIONAL if the number
 * originally had a '+').
 */
rakam_status_t rakam_format_in_original(const rakam_number_t *n,
                                          char *out, size_t cap,
                                          size_t *out_len);

/* ── metadata queries ──────────────────────────────────────────────── */

/*
 * Copy an example number for `region` (and optionally `type`) into
 * *out. Pass RAKAM_TYPE_UNKNOWN to get any example for that region.
 * Returns RAKAM_ERR_UNKNOWN_COUNTRY when no example is available.
 */
rakam_status_t rakam_get_example_number(const char      *region,
                                          rakam_type_t    type,
                                          rakam_number_t *out);

/*
 * Returns the ITU country calling code for region (e.g. "TR" -> 90),
 * or 0 when the region is not supported.
 */
uint16_t rakam_country_code_for_region(const char *region);

/*
 * Returns the ISO region id of the main-for-code region of `cc` (e.g.
 * 1 -> "US", 44 -> "GB"), or NULL when the code is not recognised.
 * The returned pointer is valid for the lifetime of the process.
 */
const char *rakam_main_region_for_country_code(uint16_t cc);

/* Total number of supported regions (including non-geographical). */
size_t rakam_supported_regions_count(void);

/*
 * Iterate all supported regions. `cb` is invoked once per region in
 * table order with (region_id, country_code, ctx).
 */
typedef void (*rakam_region_cb)(const char *region, uint16_t cc, void *ctx);
void rakam_iterate_regions(rakam_region_cb cb, void *ctx);

/*
 * Length of the National Destination Code (NDC) — typically the area
 * code or mobile operator prefix. Returns 0 if no format matches or
 * the region has no multi-group format. Example:
 *   +14155552671 -> 3 (area code 415)
 *   +442079460958 -> 2 (area code 20)
 *   +905321234567 -> 3 (mobile operator 532)
 */
uint8_t rakam_length_of_national_destination_code(const rakam_number_t *n);

/*
 * Is the number valid specifically for `region`? Stronger than
 * rakam_is_valid() — returns true only when the number's parsed region
 * matches the hint AND the number is valid there. Useful when a caller
 * has a region expectation and wants to reject cross-region matches.
 */
bool rakam_is_valid_for_region(const rakam_number_t *n, const char *region);

/* Match types returned by rakam_match(). */
typedef enum {
    RAKAM_MATCH_NOT_A_NUMBER  = -1,
    RAKAM_MATCH_NO_MATCH      =  0,
    RAKAM_MATCH_SHORT_NSN     =  1,  /* one is a shorter trailing match */
    RAKAM_MATCH_NSN           =  2,  /* national significant digits equal */
    RAKAM_MATCH_EXACT         =  3,  /* cc + nsn + ext all equal */
} rakam_match_t;

/*
 * Compare two parsed numbers at increasing strength. Semantics mirror
 * libphonenumber's isNumberMatch.
 */
rakam_match_t rakam_match(const rakam_number_t *a,
                            const rakam_number_t *b);

/* ── short numbers (911 / 112 / …) ─────────────────────────────────── */

/*
 * Is the ASCII digit string `digits` (length `len`, no '+' or spaces)
 * a valid short code in `region`? Returns false for unknown regions.
 */
bool rakam_is_valid_short_number(const char *digits, size_t len,
                                  const char *region);

/*
 * Is `digits` an emergency number in `region` (police / fire / etc.)?
 * A superset-qualifier of rakam_is_valid_short_number.
 */
bool rakam_is_emergency_number(const char *digits, size_t len,
                                const char *region);

/* ── AsYouTypeFormatter ────────────────────────────────────────────── */

/*
 * Progressive formatter: call once per user keystroke. The formatter
 * keeps its own digit buffer and re-picks the matching format on every
 * input, producing a display string that mirrors final NATIONAL format
 * as digits accumulate.
 *
 * Scope (V1):
 *   - Single region: the default_region passed to init().
 *   - '+' as the first char switches the formatter into "international"
 *     mode where it just echoes digits and inserts a leading '+'.
 *   - Ignores separators (spaces/dashes/parens) the user types — they
 *     don't contribute digits but don't reset state either.
 *   - Handles a typed national prefix (e.g. '0' for TR, '1' for US)
 *     by stripping it once and remembering the fact.
 *
 * The struct is meant to live on the caller's stack. All state is
 * byte-plain; no heap allocation.
 */
typedef struct {
    int16_t  region_idx;
    uint8_t  len;                                 /* digits buffered */
    char     digits[RAKAM_MAX_DIGITS + 2];
    uint8_t  display_len;
    char     display[RAKAM_MAX_FORMATTED + 1];
    bool     starts_with_plus;
    bool     np_stripped;
    uint8_t  _pad;
} rakam_aytf_t;

/* Initialise the formatter for `default_region` (e.g. "US", "TR"). */
void rakam_aytf_init(rakam_aytf_t *f, const char *default_region);

/* Reset to empty state; keeps the chosen region. */
void rakam_aytf_clear(rakam_aytf_t *f);

/*
 * Feed one character. Digits and '+' shape the output; anything else
 * is ignored. Returns a pointer to the current formatted string
 * (owned by the formatter; valid until the next call or clear).
 */
const char *rakam_aytf_input(rakam_aytf_t *f, char c);

/* Return the current formatted string without changing state. */
const char *rakam_aytf_current(const rakam_aytf_t *f);

/* ── PhoneNumberMatcher ────────────────────────────────────────────── */

/*
 * Free-text number extraction. rakam_find_numbers scans `text` for
 * substrings that look phone-number-shaped and tries to parse each
 * candidate; the callback fires once per successful parse.
 *
 * Algorithm (regex-free):
 *   - A run starts at a digit or '+'.
 *   - It extends through digits, '+', spaces, '(', ')', '-', '.', '/',
 *     '#', ';', '=', ',' — everything parse()/sanitize() can digest.
 *   - Any other byte (letter, newline, etc.) terminates the run.
 *   - If the run contains ≥ 3 digits, it's passed to rakam_parse().
 *   - Leading/trailing non-digit boundary chars get trimmed before the
 *     match is reported.
 *
 * Returns the number of matches found.
 */
typedef struct {
    size_t          start;       /* byte offset of first digit/'+' in text */
    size_t          length;      /* matched span length */
    rakam_number_t number;
} rakam_match_result_t;

typedef void (*rakam_find_cb)(const rakam_match_result_t *m, void *ctx);

size_t rakam_find_numbers(const char *text, size_t text_len,
                           const char *default_region,
                           rakam_find_cb cb, void *ctx);

bool rakam_is_valid(const rakam_number_t *n);
bool rakam_is_possible(const rakam_number_t *n);

#ifdef __cplusplus
}
#endif

#endif
