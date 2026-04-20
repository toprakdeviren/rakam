/*
 * api.c — metadata-query public API: example numbers, region <-> country
 * code mapping, region iteration, length-of-NDC, MatchType. These are
 * thin wrappers over the generated tables; no allocation, no parsing.
 */
#include "rakam.h"
#include "metadata.h"
#include "internal.h"

#include <stdlib.h>
#include <string.h>

uint16_t rakam_country_code_for_region(const char *region) {
    if (!region || region[0] == '\0' || region[1] == '\0') return 0;
    for (size_t i = 0; i < rakam_regions_count; ++i) {
        if (rakam_regions[i].region[0] == region[0]
         && rakam_regions[i].region[1] == region[1]) {
            return rakam_regions[i].country_code;
        }
    }
    return 0;
}

const char *rakam_main_region_for_country_code(uint16_t cc) {
    if (cc >= RAKAM_CC_TABLE_SIZE) return NULL;
    int16_t idx = rakam_cc_to_region[cc];
    if (idx < 0) return NULL;
    return rakam_regions[idx].region;
}

size_t rakam_supported_regions_count(void) {
    return rakam_regions_count;
}

void rakam_iterate_regions(rakam_region_cb cb, void *ctx) {
    if (!cb) return;
    for (size_t i = 0; i < rakam_regions_count; ++i) {
        cb(rakam_regions[i].region, rakam_regions[i].country_code, ctx);
    }
}

rakam_status_t rakam_get_example_number(const char *region,
                                          rakam_type_t type,
                                          rakam_number_t *out) {
    if (!out) return RAKAM_ERR_INVALID_NUMBER;
    memset(out, 0, sizeof(*out));
    if (!region || region[0] == '\0' || region[1] == '\0') {
        return RAKAM_ERR_UNKNOWN_COUNTRY;
    }

    const rakam_example_entry_t *chosen = NULL;
    for (size_t i = 0; i < rakam_examples_count; ++i) {
        const rakam_example_entry_t *e = &rakam_examples[i];
        if (e->region[0] != region[0] || e->region[1] != region[1]) continue;
        if (type == RAKAM_TYPE_UNKNOWN) {
            chosen = e;
            break;                             /* first example wins */
        }
        if (e->type == (uint8_t)type) {
            chosen = e;
            break;
        }
        /* FIXED_OR_MOBILE matches either fixedLine or mobile */
        if (type == RAKAM_TYPE_FIXED_OR_MOBILE
            && (e->type == RAKAM_TYPE_FIXED_LINE
                || e->type == RAKAM_TYPE_MOBILE)) {
            chosen = e;
            break;
        }
    }
    if (!chosen) return RAKAM_ERR_UNKNOWN_COUNTRY;

    out->country_code = chosen->country_code;
    out->region[0] = chosen->region[0];
    out->region[1] = chosen->region[1];
    out->region[2] = '\0';
    size_t nlen = strlen(chosen->national);
    if (nlen > RAKAM_MAX_DIGITS) nlen = RAKAM_MAX_DIGITS;
    memcpy(out->national, chosen->national, nlen);
    out->national[nlen] = '\0';
    out->national_len = (uint8_t)nlen;
    out->type = (rakam_type_t)chosen->type;
    out->is_valid = true;
    out->is_possible = true;
    out->has_plus = true;
    uint8_t zeros = 0;
    while (zeros < nlen && out->national[zeros] == '0') ++zeros;
    out->number_of_leading_zeros = zeros;
    out->italian_leading_zero = zeros > 0;
    return RAKAM_OK;
}

/* ── parseAndKeepRawInput ───────────────────────────────────────────── */

rakam_status_t rakam_parse_and_keep_raw(const char *input, size_t input_len,
                                          const char *default_region,
                                          rakam_number_t *out) {
    rakam_status_t s = rakam_parse(input, input_len, default_region, out);
    if (s != RAKAM_OK) return s;
    if (input && input_len) {
        size_t n = input_len > RAKAM_MAX_RAW ? RAKAM_MAX_RAW : input_len;
        memcpy(out->raw_input, input, n);
        out->raw_input[n] = '\0';
        out->raw_input_len = (uint8_t)n;
    }
    return RAKAM_OK;
}

/* ── formatInOriginalFormat ─────────────────────────────────────────── */

rakam_status_t rakam_format_in_original(const rakam_number_t *n,
                                          char *out, size_t cap,
                                          size_t *out_len) {
    if (!n || !out || cap == 0) return RAKAM_ERR_BUFFER_TOO_SMALL;
    if (n->raw_input_len > 0) {
        if ((size_t)n->raw_input_len + 1 > cap) return RAKAM_ERR_BUFFER_TOO_SMALL;
        memcpy(out, n->raw_input, n->raw_input_len);
        out[n->raw_input_len] = '\0';
        if (out_len) *out_len = n->raw_input_len;
        return RAKAM_OK;
    }
    /* no raw input recorded -> choose NATIONAL, or INTERNATIONAL if the
     * user typed '+' (we preserve that bit even without raw input) */
    rakam_format_t style = n->has_plus ? RAKAM_FMT_INTERNATIONAL
                                        : RAKAM_FMT_NATIONAL;
    return rakam_format(n, style, out, cap, out_len);
}

/* ── NDC length ─────────────────────────────────────────────────────── */

uint8_t rakam_length_of_national_destination_code(const rakam_number_t *n) {
    if (!n || n->region[0] == '\0') return 0;
    /*
     * The NDC is the first capture group of the format spec that matches
     * the national number. We replicate the spec-picking walk from
     * format.c rather than expose it publicly. Libphonenumber has a
     * dedicated routine but it falls out naturally here.
     */
    int16_t ridx = -1;
    for (size_t i = 0; i < rakam_regions_count; ++i) {
        if (rakam_regions[i].region[0] == n->region[0]
         && rakam_regions[i].region[1] == n->region[1]) {
            ridx = (int16_t)i;
            break;
        }
    }
    if (ridx < 0) return 0;
    const rakam_region_formats_t *slice = &rakam_region_formats[ridx];
    for (uint8_t i = 0; i < slice->format_count; ++i) {
        const rakam_format_spec_t *spec = &rakam_format_specs[slice->format_idx + i];
        /* Length fit (min/max sum) */
        size_t min_total = 0, max_total = 0;
        for (uint8_t g = 0; g < spec->num_groups; ++g) {
            min_total += spec->group_min[g];
            max_total += spec->group_max[g];
        }
        if (n->national_len < min_total || n->national_len > max_total) continue;
        /* Leading-digits check */
        bool ld_ok = (spec->leading_count == 0);
        for (uint16_t k = 0; k < spec->leading_count && !ld_ok; ++k) {
            const rakam_leading_prefix_t *lp = &rakam_leading_prefixes[spec->leading_idx + k];
            if (n->national_len < lp->length) continue;
            bool match = true;
            for (uint8_t j = 0; j < lp->length; ++j) {
                if (lp->chars[j] == '.') continue;
                if (lp->chars[j] != n->national[j]) { match = false; break; }
            }
            if (match) ld_ok = true;
        }
        if (!ld_ok) continue;
        /* First group size is the NDC length */
        if (spec->num_groups == 0) return 0;
        return spec->group_min[0];
    }
    return 0;
}

/* ── isValidNumberForRegion ─────────────────────────────────────────── */

bool rakam_is_valid_for_region(const rakam_number_t *n, const char *region) {
    if (!n || !region || region[0] == '\0' || region[1] == '\0') return false;
    if (n->region[0] != region[0] || n->region[1] != region[1]) return false;
    return n->is_valid;
}

/* ── MatchType ──────────────────────────────────────────────────────── */

static bool ext_equal(const rakam_number_t *a, const rakam_number_t *b) {
    if (a->extension_len != b->extension_len) return false;
    return memcmp(a->extension, b->extension, a->extension_len) == 0;
}

rakam_match_t rakam_match(const rakam_number_t *a, const rakam_number_t *b) {
    if (!a || !b) return RAKAM_MATCH_NOT_A_NUMBER;
    if (a->country_code == 0 || b->country_code == 0
        || a->national_len == 0 || b->national_len == 0) {
        return RAKAM_MATCH_NOT_A_NUMBER;
    }

    bool cc_same = (a->country_code == b->country_code);
    bool nsn_same = (a->national_len == b->national_len)
                 && (memcmp(a->national, b->national, a->national_len) == 0);

    if (cc_same && nsn_same) {
        return ext_equal(a, b) ? RAKAM_MATCH_EXACT : RAKAM_MATCH_NSN;
    }
    if (nsn_same) {
        /* NSN matches but CC differs — NSN_MATCH per libphonenumber docs */
        return RAKAM_MATCH_NSN;
    }
    /* Short-NSN: one is a trailing substring of the other, length diff > 0. */
    const rakam_number_t *longer  = a->national_len >= b->national_len ? a : b;
    const rakam_number_t *shorter = (longer == a) ? b : a;
    if (shorter->national_len >= 7
        && longer->national_len > shorter->national_len
        && memcmp(longer->national + (longer->national_len - shorter->national_len),
                  shorter->national, shorter->national_len) == 0) {
        return RAKAM_MATCH_SHORT_NSN;
    }
    return RAKAM_MATCH_NO_MATCH;
}

/* ── short numbers ──────────────────────────────────────────────────── */

static int16_t region_idx_by_id(const char *region) {
    if (!region || region[0] == '\0' || region[1] == '\0') return -1;
    for (size_t i = 0; i < rakam_regions_count; ++i) {
        if (rakam_regions[i].region[0] == region[0]
         && rakam_regions[i].region[1] == region[1]) {
            return (int16_t)i;
        }
    }
    return -1;
}

static bool short_prefix_match(const rakam_short_rule_t *rule,
                               const char *digits, size_t len) {
    if (len < rule->min_len || len > rule->max_len) return false;
    if (len < rule->prefix_len) return false;
    uint32_t pfx = rule->prefix_nibbles;
    for (uint8_t i = 0; i < rule->prefix_len; ++i) {
        uint8_t exp = (uint8_t)((pfx >> (4u * i)) & 0xFu);
        if (exp == 0xFu) continue;
        if (exp != (uint8_t)(digits[i] - '0')) return false;
    }
    return true;
}

static bool short_number_lookup(const char *digits, size_t len,
                                const char *region, bool emergency_only) {
    int16_t idx = region_idx_by_id(region);
    if (idx < 0 || !digits) return false;
    /* strip anything non-digit up front: short numbers are ASCII-only in
     * practice. Keep it defensive for cases like "911". */
    for (size_t i = 0; i < len; ++i) {
        if (digits[i] < '0' || digits[i] > '9') return false;
    }
    if (len == 0) return false;
    const rakam_region_short_t *slice = &rakam_region_short[idx];
    for (uint16_t i = 0; i < slice->rule_count; ++i) {
        const rakam_short_rule_t *rule = &rakam_short_rules[slice->rule_idx + i];
        if (!short_prefix_match(rule, digits, len)) continue;
        if (emergency_only && !rule->is_emergency) continue;
        return true;
    }
    return false;
}

bool rakam_is_valid_short_number(const char *digits, size_t len,
                                  const char *region) {
    return short_number_lookup(digits, len, region, false);
}

bool rakam_is_emergency_number(const char *digits, size_t len,
                                const char *region) {
    return short_number_lookup(digits, len, region, true);
}
