/*
 * aytf.c — AsYouTypeFormatter.
 *
 * Each inputDigit call:
 *   1. accumulate the digit (ignore non-digits except the leading '+')
 *   2. optionally strip a national-prefix digit once (first keystroke)
 *   3. pick the best-matching format spec for the current buffer
 *      using the same leading-digits + length window logic as format.c,
 *      but allowing PARTIAL matches (buffer shorter than the spec's
 *      minimum total length)
 *   4. emit a display string by walking the spec's national template,
 *      expanding `$N` with up to group_min[N] digits from the buffer,
 *      stopping at the first group that would produce zero digits
 *
 * Trailing literals left over from partial templates get trimmed back
 * to the last digit character so we never display stray separators
 * like "(415) ".
 */
#include "rakam.h"
#include "metadata.h"

#include <string.h>

/* ── helpers ──────────────────────────────────────────────────────── */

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

/*
 * Allow a shorter buffer than the spec's leading-digits prefix: the
 * characters we DO have must match; the rest is "not yet confirmed".
 */
static bool partial_leading_match(const rakam_leading_prefix_t *lp,
                                   const char *digits, size_t len) {
    size_t check = len < lp->length ? len : lp->length;
    for (size_t i = 0; i < check; ++i) {
        if (lp->chars[i] == '.') continue;
        if (lp->chars[i] != digits[i]) return false;
    }
    return true;
}

/*
 * Pick a format spec that could accept the current digit buffer. Among
 * candidates whose leading prefix matches so far and whose max_total
 * still accommodates `len`, we take the one with the LARGEST max_total
 * (biasing toward the longest / most complete pattern, which is almost
 * always the user's intent while typing). Ties favour the earliest
 * spec in metadata order.
 */
static const rakam_format_spec_t *
pick_partial(const rakam_region_formats_t *slice,
              const char *digits, size_t len) {
    const rakam_format_spec_t *best = NULL;
    size_t best_max = 0;

    for (uint8_t i = 0; i < slice->format_count; ++i) {
        const rakam_format_spec_t *spec = &rakam_format_specs[slice->format_idx + i];
        if (spec->num_groups == 0) continue;

        size_t min_total = 0, max_total = 0;
        for (uint8_t g = 0; g < spec->num_groups; ++g) {
            min_total += spec->group_min[g];
            max_total += spec->group_max[g];
        }
        (void)min_total;
        if (len > max_total) continue;

        bool leading_ok = (spec->leading_count == 0);
        for (uint16_t k = 0; k < spec->leading_count && !leading_ok; ++k) {
            const rakam_leading_prefix_t *lp =
                &rakam_leading_prefixes[spec->leading_idx + k];
            if (partial_leading_match(lp, digits, len)) leading_ok = true;
        }
        if (!leading_ok) continue;

        if (max_total > best_max) {
            best = spec;
            best_max = max_total;
        }
    }
    return best;
}

/*
 * Partial template expansion. Walks the national template, emitting
 * up to group_min[N] digits from the buffer for each `$N`. Stops the
 * moment a group would emit zero digits (no more buffered input).
 *
 * $NP in the template expands to the region's national_prefix if the
 * user has already typed it (np_stripped) — we re-introduce the '0'
 * or '1' they dialed for display purposes.
 */
static size_t expand_partial(const char *tmpl,
                              const char *digits, size_t len,
                              const rakam_format_spec_t *spec,
                              const char *np, bool np_seen,
                              char *out, size_t cap) {
    size_t pos = 0;
    size_t cursor = 0;

    while (*tmpl) {
        if (tmpl[0] == '$' && tmpl[1] >= '1' && tmpl[1] <= '9') {
            uint8_t g = (uint8_t)(tmpl[1] - '1');
            if (g >= spec->num_groups) break;
            size_t available = len - cursor;
            if (available == 0) break;
            uint8_t want = spec->group_min[g];
            size_t take = available < want ? available : want;
            if (pos + take >= cap) return pos;
            memcpy(out + pos, digits + cursor, take);
            pos += take;
            cursor += take;
            if (take < want) break;           /* partial group -> stop */
            tmpl += 2;
            continue;
        }
        if (tmpl[0] == '$' && tmpl[1] == 'N' && tmpl[2] == 'P') {
            if (np_seen && np && np[0]) {
                size_t npl = strlen(np);
                if (pos + npl >= cap) return pos;
                memcpy(out + pos, np, npl);
                pos += npl;
            }
            tmpl += 3;
            continue;
        }
        if (pos + 1 >= cap) return pos;
        out[pos++] = *tmpl++;
    }
    /* Trim trailing non-digits (stray "(", " ", "-" …). */
    while (pos > 0) {
        char c = out[pos - 1];
        if (c >= '0' && c <= '9') break;
        --pos;
    }
    return pos;
}

/* ── display updater ──────────────────────────────────────────────── */

static void rebuild_display(rakam_aytf_t *f) {
    f->display_len = 0;
    f->display[0] = '\0';

    if (f->starts_with_plus) {
        /* Simple international mode: echo digits with '+<group1> <rest>'. */
        f->display[f->display_len++] = '+';
        memcpy(f->display + f->display_len, f->digits, f->len);
        f->display_len = (uint8_t)(f->display_len + f->len);
        f->display[f->display_len] = '\0';
        return;
    }

    if (f->region_idx < 0 || f->len == 0) {
        memcpy(f->display, f->digits, f->len);
        f->display_len = f->len;
        f->display[f->display_len] = '\0';
        return;
    }

    const rakam_region_info_t    *r     = &rakam_regions[f->region_idx];
    const rakam_region_formats_t *slice = &rakam_region_formats[f->region_idx];
    const rakam_format_spec_t    *spec  =
        pick_partial(slice, f->digits, f->len);

    /*
     * Before the user has crossed group 1 we emit the raw digit buffer
     * without any template decoration. That keeps early keystrokes
     * clean: "5", "53", "532" rather than "0532" with an eager NP or
     * "(415" with a stray open paren.
     */
    if (!spec || f->len <= spec->group_min[0]) {
        memcpy(f->display, f->digits, f->len);
        f->display_len = f->len;
        f->display[f->display_len] = '\0';
        return;
    }

    const char *tmpl = rakam_format_pool + spec->nat_template_off;
    size_t written = expand_partial(tmpl, f->digits, f->len, spec,
                                     r->national_prefix, f->np_stripped,
                                     f->display, sizeof(f->display) - 1);
    f->display_len = (uint8_t)written;
    f->display[f->display_len] = '\0';
}

/* ── public ───────────────────────────────────────────────────────── */

void rakam_aytf_init(rakam_aytf_t *f, const char *default_region) {
    memset(f, 0, sizeof(*f));
    f->region_idx = region_idx_by_id(default_region);
}

void rakam_aytf_clear(rakam_aytf_t *f) {
    if (!f) return;
    int16_t idx = f->region_idx;
    memset(f, 0, sizeof(*f));
    f->region_idx = idx;
}

const char *rakam_aytf_input(rakam_aytf_t *f, char c) {
    if (!f) return "";

    if (c == '+' && f->len == 0 && !f->starts_with_plus) {
        f->starts_with_plus = true;
        rebuild_display(f);
        return f->display;
    }
    if (c < '0' || c > '9') {
        /* ignore whitespace/punctuation the user types */
        return f->display;
    }

    /* If no '+' prefix and we have a national prefix, strip it once. */
    if (!f->starts_with_plus && f->region_idx >= 0
        && f->len == 0 && !f->np_stripped) {
        const rakam_region_info_t *r = &rakam_regions[f->region_idx];
        if (r->has_national_prefix
            && r->national_prefix[0] == c
            && r->national_prefix[1] == '\0') {
            f->np_stripped = true;
            rebuild_display(f);
            return f->display;
        }
    }

    if (f->len < RAKAM_MAX_DIGITS) {
        f->digits[f->len++] = c;
        f->digits[f->len] = '\0';
    }
    rebuild_display(f);
    return f->display;
}

const char *rakam_aytf_current(const rakam_aytf_t *f) {
    return f ? f->display : "";
}
