/*
 * parse.c — orchestration layer.
 *
 *   sanitize → country code → region → strip national prefix → length check
 *
 * This is the V1 "possible number" parse. Strict validation (leading-digit
 * trie per region) comes once metadata V2 is generated.
 */
#include "internal.h"
#include "metadata.h"

#include <string.h>

static void fill_region(rakam_number_t *out, int16_t region_idx) {
    if (region_idx < 0) {
        out->region[0] = out->region[1] = out->region[2] = '\0';
        out->country_code = 0;
        return;
    }
    const rakam_region_info_t *r = &rakam_regions[region_idx];
    out->country_code = r->country_code;
    out->region[0] = r->region[0];
    out->region[1] = r->region[1];
    out->region[2] = '\0';
}

static void copy_national(rakam_number_t *out, const char *digits, size_t len) {
    if (len > RAKAM_MAX_DIGITS) len = RAKAM_MAX_DIGITS;
    memcpy(out->national, digits, len);
    out->national[len] = '\0';
    out->national_len = (uint8_t)len;
    /* Italian-leading-zero bit: count the zeros at the start. Callers in
     * regions where '0' is a trunk prefix would have stripped it in the
     * np-rules pass already, so any leading zero here is semantic. */
    uint8_t zeros = 0;
    while (zeros < len && digits[zeros] == '0') ++zeros;
    out->number_of_leading_zeros = zeros;
    out->italian_leading_zero = zeros > 0;
}

/*
 * If the national prefix (e.g. "0" for TR) is present at the start of the
 * digits, consume it. libphonenumber has a more elaborate
 * nationalPrefixForParsing regex; V1 only handles the simple single-char case.
 */
/*
 * For shared country codes (+1 NANPA, +7 RU/KZ, +39 IT/VA, +44 GB/IM, +47
 * NO/SJ, +290 SH/TA, +358 FI/AX, +599 CW/BQ), walk the generated override
 * table. Entries are sorted by (cc, -prefix_len, prefix), so the first match
 * for a given cc is also the longest-prefix match. Returns an index into
 * rakam_regions[] or -1 when the default (main_for_code) should stand.
 *
 * Secondaries without leadingDigits (CA, CC, CX, BL, MF, EH, GG, JE, YT)
 * have no rows here and stay resolved to their main by design — matching
 * libphonenumber's behaviour when the optional NANPA geo data is absent.
 */
static int16_t disambiguate(uint16_t cc, const char *digits, size_t len) {
    for (size_t i = 0; i < rakam_cc_overrides_count; ++i) {
        const rakam_cc_override_t *o = &rakam_cc_overrides[i];
        if (o->country_code != cc) continue;
        if (len < o->prefix_len) continue;
        uint32_t acc = 0;
        for (uint8_t k = 0; k < o->prefix_len; ++k) {
            acc = acc * 10u + (uint32_t)(digits[k] - '0');
        }
        if (acc == o->prefix) return o->region_idx;
    }
    return -1;
}

/*
 * National-prefix handling (regex-free).
 *
 * Each region carries a slice of rakam_np_rules[] — concrete (match,
 * action) tuples compiled offline from the libphonenumber
 * nationalPrefixForParsing regex + nationalPrefixTransformRule. Rules are
 * sorted longest-match-first, so a linear scan with early return yields
 * the most specific rule.
 *
 * Falls back to a plain literal national_prefix strip when the region
 * has no np rules (simple single-char prefix case, e.g. TR).
 */
static bool apply_np_rule(const rakam_np_rule_t *rule,
                          const char *input, size_t in_len,
                          char *out, size_t cap, size_t *out_len) {
    if (rule->exact_length && in_len != rule->exact_length) return false;
    if (in_len < rule->match_len) return false;
    uint32_t m = rule->match_nibbles;
    for (uint8_t i = 0; i < rule->match_len; ++i) {
        uint8_t exp = (uint8_t)((m >> (4u * i)) & 0xFu);
        if (exp == 0xFu) continue;
        if (exp != (uint8_t)(input[i] - '0')) return false;
    }
    const char *prepend = rakam_string_pool + rule->prepend_off;
    size_t pos = 0;
    if (pos + rule->prepend_len > cap) return false;
    memcpy(out + pos, prepend, rule->prepend_len);
    pos += rule->prepend_len;
    if (pos + rule->copy_len > cap) return false;
    memcpy(out + pos, input + rule->copy_from, rule->copy_len);
    pos += rule->copy_len;
    size_t tail = in_len - rule->skip_len;
    if (pos + tail > cap) return false;
    memcpy(out + pos, input + rule->skip_len, tail);
    pos += tail;
    *out_len = pos;
    return true;
}

static void strip_national_prefix(const rakam_region_info_t *r,
                                  int16_t region_idx,
                                  const char **digits, size_t *len,
                                  char scratch[RAKAM_MAX_DIGITS + 8]) {
    const rakam_region_np_t *slice = &rakam_region_np[region_idx];
    for (uint16_t i = 0; i < slice->rule_count; ++i) {
        const rakam_np_rule_t *rule = &rakam_np_rules[slice->rule_idx + i];
        size_t out_len = 0;
        if (apply_np_rule(rule, *digits, *len,
                          scratch, RAKAM_MAX_DIGITS + 8, &out_len)) {
            scratch[out_len] = '\0';
            *digits = scratch;
            *len    = out_len;
            return;
        }
    }
    /* fallback for regions without an np-for-parsing rule */
    if (!r->has_national_prefix) return;
    size_t np_len = strlen(r->national_prefix);
    if (np_len == 0 || *len <= np_len) return;
    if (memcmp(*digits, r->national_prefix, np_len) == 0) {
        *digits += np_len;
        *len    -= np_len;
    }
}

rakam_status_t rakam_parse(const char *input, size_t input_len,
                             const char *default_region,
                             rakam_number_t *out) {
    if (!out) return RAKAM_ERR_INVALID_NUMBER;
    memset(out, 0, sizeof(*out));

    rakam_sanitized_t san;
    rakam_status_t s = rakam_sanitize(input, input_len, &san);
    if (s != RAKAM_OK) return s;

    out->has_plus = san.has_plus;
    if (san.extension_len) {
        out->extension_len = san.extension_len;
        memcpy(out->extension, san.extension, san.extension_len + 1);
    }

    const char *digits = san.digits;
    size_t      len    = san.len;

    int16_t  region_idx = -1;
    uint16_t cc         = 0;
    char     np_scratch[RAKAM_MAX_DIGITS + 8];

    if (san.has_plus) {
        uint8_t cc_len = 0;
        cc = rakam_extract_country_code(digits, len, &cc_len);
        if (cc == 0 || cc_len == 0) return RAKAM_ERR_UNKNOWN_COUNTRY;
        digits += cc_len;
        len    -= cc_len;
        region_idx = rakam_cc_to_region[cc];
        int16_t override = disambiguate(cc, digits, len);
        if (override >= 0) region_idx = override;
    } else {
        region_idx = rakam_region_index(default_region);
        if (region_idx < 0) return RAKAM_ERR_UNKNOWN_COUNTRY;
        cc = rakam_regions[region_idx].country_code;
        strip_national_prefix(&rakam_regions[region_idx], region_idx,
                              &digits, &len, np_scratch);
    }

    fill_region(out, region_idx);
    out->country_code = cc;   /* ensure set even if region_idx < 0 */

    if (region_idx >= 0) {
        const rakam_region_info_t *r = &rakam_regions[region_idx];
        if (len < r->min_len) return RAKAM_ERR_TOO_SHORT;
        if (len > r->max_len) return RAKAM_ERR_TOO_LONG;
        out->is_possible = true;
        rakam_validate(region_idx, digits, len, &out->is_valid, &out->type);
    } else {
        /* non-geo entity (e.g. cc=800 toll-free): keep the number, skip bounds */
        if (len < 2 || len > RAKAM_MAX_DIGITS) return RAKAM_ERR_INVALID_NUMBER;
        out->is_possible = true;
    }

    copy_national(out, digits, len);
    return RAKAM_OK;
}
