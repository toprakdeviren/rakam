/*
 * format.c — output formatters.
 *
 *   RAKAM_FMT_E164           +<cc><national>                 (strict, ASCII only)
 *   RAKAM_FMT_INTERNATIONAL  +<cc> <intl-template expansion> or E.164 fallback
 *   RAKAM_FMT_NATIONAL       <national-template expansion>   (with $NP prefix)
 *   RAKAM_FMT_RFC3966        tel:+<cc>-<intl-template>        (hyphen separators)
 *
 * Template grammar (as stored in rakam_format_pool[]):
 *     $1..$5         emit that capture group's digits
 *     $NP            emit region.national_prefix
 *     any other char emitted verbatim (space, paren, hyphen, digit literals)
 *
 * Format selection: scan rakam_format_specs for the region in order; pick
 * the first spec whose leading_prefixes match AND whose group length range
 * accommodates the national number. Falls back to E.164 if nothing fits.
 */
#include "internal.h"
#include "metadata.h"

#include <stdio.h>
#include <string.h>

/* ── helpers ───────────────────────────────────────────────────────────── */

static bool append(char *out, size_t cap, size_t *pos,
                   const char *src, size_t n) {
    if (*pos + n > cap) return false;
    memcpy(out + *pos, src, n);
    *pos += n;
    return true;
}

static bool append_char(char *out, size_t cap, size_t *pos, char c) {
    return append(out, cap, pos, &c, 1);
}

static bool leading_match(const rakam_leading_prefix_t *lp,
                          const char *digits, size_t digits_len) {
    if (digits_len < lp->length) return false;
    for (uint8_t i = 0; i < lp->length; ++i) {
        char c = lp->chars[i];
        if (c == '.') continue;           /* \d wildcard */
        if (c != digits[i]) return false;
    }
    return true;
}

/*
 * Resolve per-group lengths given total digit count. Extra digits (over the
 * sum of minimums) spill into groups with a max > min, first-come-first-served.
 * Returns false if the total isn't representable by this spec.
 */
static bool resolve_groups(const rakam_format_spec_t *spec, size_t total,
                            uint8_t *out_sizes) {
    size_t min_total = 0, max_total = 0;
    for (uint8_t i = 0; i < spec->num_groups; ++i) {
        min_total += spec->group_min[i];
        max_total += spec->group_max[i];
    }
    if (total < min_total || total > max_total) return false;
    size_t slack = total - min_total;
    for (uint8_t i = 0; i < spec->num_groups; ++i) {
        uint8_t sz = spec->group_min[i];
        uint8_t room = (uint8_t)(spec->group_max[i] - spec->group_min[i]);
        if (slack && room) {
            uint8_t take = (slack < room) ? (uint8_t)slack : room;
            sz = (uint8_t)(sz + take);
            slack -= take;
        }
        out_sizes[i] = sz;
    }
    return slack == 0;
}

static const rakam_format_spec_t *
pick_format(const rakam_region_formats_t *slice,
            const char *national, size_t national_len,
            uint8_t *out_sizes) {
    for (uint8_t i = 0; i < slice->format_count; ++i) {
        const rakam_format_spec_t *spec = &rakam_format_specs[slice->format_idx + i];
        if (!resolve_groups(spec, national_len, out_sizes)) continue;
        if (spec->leading_count == 0) return spec;
        for (uint16_t k = 0; k < spec->leading_count; ++k) {
            if (leading_match(&rakam_leading_prefixes[spec->leading_idx + k],
                              national, national_len)) {
                return spec;
            }
        }
    }
    return NULL;
}

/*
 * Expand one template into the output buffer. The group-size array must be
 * resolved (resolve_groups) beforehand so $1..$N lines up with national[].
 */
static bool expand_template(const char *tmpl,
                             const char *national,
                             const uint8_t *group_sizes, uint8_t num_groups,
                             const char *national_prefix,
                             char *out, size_t cap, size_t *pos) {
    const char *d = national;
    while (*tmpl) {
        if (tmpl[0] == '$') {
            if (tmpl[1] >= '1' && tmpl[1] <= '9') {
                uint8_t g = (uint8_t)(tmpl[1] - '1');
                if (g >= num_groups) return false;
                const uint8_t sz = group_sizes[g];
                if (!append(out, cap, pos, d, sz)) return false;
                /* Advance d by the cumulative length of groups 0..g. We
                 * re-walk rather than carry a cursor, so templates that
                 * reference groups out of order (or skip $1) still work. */
                d = national;
                for (uint8_t k = 0; k < num_groups && k <= g; ++k) d += group_sizes[k];
                tmpl += 2;
                continue;
            }
            if (tmpl[1] == 'N' && tmpl[2] == 'P') {
                size_t npl = national_prefix ? strlen(national_prefix) : 0;
                if (npl && !append(out, cap, pos, national_prefix, npl)) return false;
                tmpl += 3;
                continue;
            }
        }
        if (!append_char(out, cap, pos, *tmpl)) return false;
        ++tmpl;
    }
    return true;
}

/* ── format implementations ────────────────────────────────────────────── */

static rakam_status_t format_e164(const rakam_number_t *n,
                                   char *out, size_t cap, size_t *out_len) {
    char buf[RAKAM_MAX_FORMATTED];
    int w = snprintf(buf, sizeof(buf), "+%u%.*s",
                     (unsigned)n->country_code,
                     (int)n->national_len, n->national);
    if (w < 0 || (size_t)w >= sizeof(buf)) return RAKAM_ERR_BUFFER_TOO_SMALL;
    if ((size_t)w + 1 > cap) return RAKAM_ERR_BUFFER_TOO_SMALL;
    memcpy(out, buf, (size_t)w + 1);
    if (out_len) *out_len = (size_t)w;
    return RAKAM_OK;
}

static int16_t region_index_for(const rakam_number_t *n) {
    if (n->region[0] == '\0') return -1;
    for (size_t i = 0; i < rakam_regions_count; ++i) {
        if (rakam_regions[i].region[0] == n->region[0]
         && rakam_regions[i].region[1] == n->region[1]) {
            return (int16_t)i;
        }
    }
    return -1;
}

static rakam_status_t format_with_template(const rakam_number_t *n,
                                            bool intl, bool rfc3966,
                                            char *out, size_t cap, size_t *out_len) {
    if (!n || !out || cap == 0) return RAKAM_ERR_BUFFER_TOO_SMALL;

    int16_t ridx = region_index_for(n);
    if (ridx < 0) return format_e164(n, out, cap, out_len);

    const rakam_region_info_t   *r     = &rakam_regions[ridx];
    const rakam_region_formats_t *slice = &rakam_region_formats[ridx];

    uint8_t group_sizes[RAKAM_FORMAT_MAX_GROUPS] = {0};
    const rakam_format_spec_t *spec =
        pick_format(slice, n->national, n->national_len, group_sizes);
    if (!spec) return format_e164(n, out, cap, out_len);

    size_t pos = 0;

    if (rfc3966) {
        if (!append(out, cap, &pos, "tel:+", 5)) return RAKAM_ERR_BUFFER_TOO_SMALL;
        char cc[8];
        int ccw = snprintf(cc, sizeof(cc), "%u", (unsigned)n->country_code);
        if (ccw < 0 || !append(out, cap, &pos, cc, (size_t)ccw))
            return RAKAM_ERR_BUFFER_TOO_SMALL;
        if (!append_char(out, cap, &pos, '-')) return RAKAM_ERR_BUFFER_TOO_SMALL;
    } else if (intl) {
        if (spec->intl_disabled) return format_e164(n, out, cap, out_len);
        if (!append_char(out, cap, &pos, '+')) return RAKAM_ERR_BUFFER_TOO_SMALL;
        char cc[8];
        int ccw = snprintf(cc, sizeof(cc), "%u", (unsigned)n->country_code);
        if (ccw < 0 || !append(out, cap, &pos, cc, (size_t)ccw))
            return RAKAM_ERR_BUFFER_TOO_SMALL;
        if (!append_char(out, cap, &pos, ' ')) return RAKAM_ERR_BUFFER_TOO_SMALL;
    }

    uint16_t tmpl_off = intl ? spec->intl_template_off : spec->nat_template_off;
    if (intl && tmpl_off == 0) tmpl_off = spec->nat_template_off;
    if (tmpl_off == 0) return format_e164(n, out, cap, out_len);
    const char *tmpl = rakam_format_pool + tmpl_off;

    const char *np = (intl || rfc3966) ? "" : r->national_prefix;
    if (!expand_template(tmpl, n->national, group_sizes, spec->num_groups,
                         np, out, cap, &pos)) {
        return RAKAM_ERR_BUFFER_TOO_SMALL;
    }

    if (rfc3966) {
        /* RFC 3966 uses '-' throughout; convert spaces and parens to '-' */
        for (size_t i = 0; i < pos; ++i) {
            char c = out[i];
            if (c == ' ' || c == '(' || c == ')') out[i] = '-';
        }
        /* collapse repeated '-' */
        size_t w = 0;
        for (size_t i = 0; i < pos; ++i) {
            if (i > 0 && out[i] == '-' && out[w - 1] == '-') continue;
            out[w++] = out[i];
        }
        pos = w;
        while (pos > 0 && out[pos - 1] == '-') --pos;
    }

    if (n->extension_len > 0) {
        if (rfc3966) {
            if (!append(out, cap, &pos, ";ext=", 5)) return RAKAM_ERR_BUFFER_TOO_SMALL;
        } else {
            if (!append(out, cap, &pos, " ext. ", 6)) return RAKAM_ERR_BUFFER_TOO_SMALL;
        }
        if (!append(out, cap, &pos, n->extension, n->extension_len))
            return RAKAM_ERR_BUFFER_TOO_SMALL;
    }

    if (pos + 1 > cap) return RAKAM_ERR_BUFFER_TOO_SMALL;
    out[pos] = '\0';
    if (out_len) *out_len = pos;
    return RAKAM_OK;
}

rakam_status_t rakam_format(const rakam_number_t *n,
                              rakam_format_t style,
                              char *out, size_t cap, size_t *out_len) {
    if (!n) return RAKAM_ERR_INVALID_NUMBER;
    switch (style) {
        case RAKAM_FMT_E164:          return format_e164(n, out, cap, out_len);
        case RAKAM_FMT_NATIONAL:      return format_with_template(n, false, false, out, cap, out_len);
        case RAKAM_FMT_INTERNATIONAL: return format_with_template(n, true,  false, out, cap, out_len);
        case RAKAM_FMT_RFC3966:       return format_with_template(n, true,  true,  out, cap, out_len);
    }
    return RAKAM_ERR_INVALID_NUMBER;
}

rakam_status_t rakam_format_with_carrier_code(const rakam_number_t *n,
                                                 const char *carrier_code,
                                                 char *out, size_t cap,
                                                 size_t *out_len) {
    if (!n || !out || cap == 0) return RAKAM_ERR_BUFFER_TOO_SMALL;

    /*
     * Build "<national_prefix> <carrier_code> <national-grouping>" by
     * taking the INTERNATIONAL format (which omits the national prefix)
     * and stripping the leading "+<cc> ". V2 can honour per-region
     * carrierCodeFormattingRule templates ($NP$CC $FG); V1 stays simple
     * and matches the most common Brazilian/Argentine convention.
     */
    char intl[RAKAM_MAX_FORMATTED];
    size_t intl_len = 0;
    rakam_status_t s = format_with_template(n, true, false,
                                              intl, sizeof(intl), &intl_len);
    if (s != RAKAM_OK) return s;

    const char *body = intl;
    size_t body_len = intl_len;
    if (body_len && body[0] == '+') {
        const char *sp = memchr(body, ' ', body_len);
        if (sp) {
            body_len -= (size_t)(sp - body) + 1;
            body = sp + 1;
        }
    }

    int16_t ridx = region_index_for(n);
    const char *np = (ridx >= 0) ? rakam_regions[ridx].national_prefix : "";
    size_t np_len = np ? strlen(np) : 0;
    size_t cc_len = (carrier_code && *carrier_code) ? strlen(carrier_code) : 0;

    size_t pos = 0;
    if (np_len) {
        if (pos + np_len + 1 > cap) return RAKAM_ERR_BUFFER_TOO_SMALL;
        memcpy(out + pos, np, np_len); pos += np_len;
        out[pos++] = ' ';
    }
    if (cc_len) {
        if (pos + cc_len + 1 > cap) return RAKAM_ERR_BUFFER_TOO_SMALL;
        memcpy(out + pos, carrier_code, cc_len); pos += cc_len;
        out[pos++] = ' ';
    }
    if (pos + body_len + 1 > cap) return RAKAM_ERR_BUFFER_TOO_SMALL;
    memcpy(out + pos, body, body_len); pos += body_len;
    out[pos] = '\0';
    if (out_len) *out_len = pos;
    return RAKAM_OK;
}

rakam_status_t rakam_format_out_of_country(const rakam_number_t *n,
                                             const char *calling_from_region,
                                             char *out, size_t cap,
                                             size_t *out_len) {
    if (!n || !out || cap == 0) return RAKAM_ERR_BUFFER_TOO_SMALL;

    /* No region info -> fall back to INTERNATIONAL (prepends '+'). */
    if (!calling_from_region || !calling_from_region[0] || !calling_from_region[1]) {
        return format_with_template(n, true, false, out, cap, out_len);
    }

    int16_t from_idx = -1;
    for (size_t i = 0; i < rakam_regions_count; ++i) {
        if (rakam_regions[i].region[0] == calling_from_region[0]
         && rakam_regions[i].region[1] == calling_from_region[1]) {
            from_idx = (int16_t)i;
            break;
        }
    }
    if (from_idx < 0) {
        return format_with_template(n, true, false, out, cap, out_len);
    }

    /* Same region -> domestic call, use NATIONAL */
    if (n->region[0] == calling_from_region[0]
     && n->region[1] == calling_from_region[1]) {
        return format_with_template(n, false, false, out, cap, out_len);
    }

    const rakam_region_info_t *from = &rakam_regions[from_idx];
    if (from->dial_out_prefix[0] == '\0') {
        /* non-geographical or regex-only intl prefix -> '+' form */
        return format_with_template(n, true, false, out, cap, out_len);
    }

    /*
     * Produce the INTERNATIONAL form into a scratch buffer, strip the
     * leading '+', and prepend the caller's dial-out prefix + space.
     * We reuse format_with_template for per-region digit grouping + the
     * embedded country code; the only substitution is the '+'→prefix.
     */
    char scratch[RAKAM_MAX_FORMATTED];
    size_t s_len = 0;
    rakam_status_t s = format_with_template(n, true, false,
                                              scratch, sizeof(scratch), &s_len);
    if (s != RAKAM_OK) return s;

    /* scratch looks like "+<cc> <national…>"; skip the '+' */
    const char *tail = (s_len && scratch[0] == '+') ? scratch + 1 : scratch;
    size_t tail_len = (s_len && scratch[0] == '+') ? s_len - 1 : s_len;

    size_t pos = 0;
    size_t dop_len = strlen(from->dial_out_prefix);
    if (pos + dop_len + 1 + tail_len + 1 > cap) {
        return RAKAM_ERR_BUFFER_TOO_SMALL;
    }
    memcpy(out + pos, from->dial_out_prefix, dop_len);
    pos += dop_len;
    out[pos++] = ' ';
    memcpy(out + pos, tail, tail_len);
    pos += tail_len;
    out[pos] = '\0';
    if (out_len) *out_len = pos;
    return RAKAM_OK;
}
