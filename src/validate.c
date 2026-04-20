/*
 * validate.c — regex-free national number validation.
 *
 * Each region's nationalNumberPattern was compiled offline into a set of
 * (prefix, min_len, max_len, type_tag) tuples. A number is valid iff the
 * length fits and the prefix matches (with '.' wildcards) some rule. The
 * first type rule that matches sets the number's type.
 *
 * Scan complexity is O(rules_for_region). Most regions have <100 rules;
 * pathological ones (CN/IR/... with deep leadingDigits-style regexes) can
 * hit a few thousand. The inner loop is cache-friendly — rule entries are
 * contiguous and each check is a short memcmp.
 */
#include "internal.h"
#include "metadata.h"

#include <string.h>

static bool match_prefix(const rakam_validate_rule_t *rule,
                         const char *digits, const size_t digits_len) {
    if (digits_len < rule->prefix_len) return false;
    uint32_t pfx = rule->prefix_nibbles;
    for (uint8_t i = 0; i < rule->prefix_len; ++i) {
        const uint8_t exp = (uint8_t)((pfx >> (4u * i)) & 0xFu);
        if (exp == 0xFu) continue;                         /* wildcard */
        if (exp != (uint8_t)(digits[i] - '0')) return false;
    }
    return true;
}

void rakam_validate(const int16_t region_idx,
                     const char *national, const size_t national_len,
                     bool *is_valid, rakam_type_t *type) {
    if (is_valid) *is_valid = false;
    if (type)     *type     = RAKAM_TYPE_UNKNOWN;

    if (region_idx < 0 || (size_t)region_idx >= rakam_regions_count) return;

    const rakam_region_validate_t *slice = &rakam_region_validate[region_idx];
    const uint16_t *indices = &rakam_region_rule_idx[slice->rule_idx];

    bool     valid = false;
    uint32_t matched_types_mask = 0;  /* bit k = type_tag k matched */

    for (uint32_t i = 0; i < slice->rule_count; ++i) {
        const rakam_validate_rule_t *rule = &rakam_validate_rules[indices[i]];
        if (national_len < rule->min_len || national_len > rule->max_len) continue;
        if (!match_prefix(rule, national, national_len)) continue;

        valid = true;
        if (rule->type_tag != 0 && rule->type_tag < 32) {
            matched_types_mask |= (1u << rule->type_tag);
        }
    }

    rakam_type_t detected = RAKAM_TYPE_UNKNOWN;
    if (matched_types_mask) {
        const bool hit_fixed  = (matched_types_mask & (1u << RAKAM_TYPE_FIXED_LINE)) != 0;
        const bool hit_mobile = (matched_types_mask & (1u << RAKAM_TYPE_MOBILE))     != 0;
        if (hit_fixed && hit_mobile) {
            detected = RAKAM_TYPE_FIXED_OR_MOBILE;
        } else {
            /* Pick the lowest-numbered matched type; ordering matches libphonenumber's
             * priority (FIXED_LINE > MOBILE > TOLL_FREE > PREMIUM_RATE > ...). */
            for (uint8_t t = 1; t < 32; ++t) {
                if (matched_types_mask & (1u << t)) {
                    detected = (rakam_type_t)t;
                    break;
                }
            }
        }
    }

    if (is_valid) *is_valid = valid;
    if (type)     *type     = detected;
}
