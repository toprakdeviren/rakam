/*
 * matcher.c — free-text phone number finder.
 *
 * Walks the input byte-by-byte and isolates runs that look phone-
 * number-shaped, then hands each candidate to rakam_parse() to decide
 * whether it's actually a number. Candidates whose trimmed digit count
 * is below MIN_RUN_DIGITS, or whose parse fails, are silently dropped.
 *
 * Tight character set: no ASCII letters in continuations. Letterphone
 * mnemonics and 'ext 1234' style extensions are out of V1 scope —
 * callers who need those can invoke rakam_parse on the raw text
 * themselves.
 */
#include "rakam.h"

#include <string.h>

enum { MIN_RUN_DIGITS = 3 };

static inline bool is_digit(unsigned char c) {
    return c >= '0' && c <= '9';
}

static inline bool is_starter(unsigned char c) {
    return is_digit(c) || c == '+';
}

/*
 * Continuation chars. Anything parse()/sanitize() strips silently is
 * fair game: digits, '+', common separators, RFC 3966-ish punctuation.
 * Extension markers ('x' / 'ext') would require letter allowance,
 * which is a wider scope we defer.
 */
static inline bool is_continuation(unsigned char c) {
    if (is_digit(c) || c == '+') return true;
    switch (c) {
        case ' ': case '\t':
        case '(': case ')':
        case '-': case '.': case '/':
        case '#': case ';': case '=': case ',':
            return true;
        default:
            return false;
    }
}

size_t rakam_find_numbers(const char *text, size_t text_len,
                           const char *default_region,
                           rakam_find_cb cb, void *ctx) {
    if (!text || !cb) return 0;
    size_t matches = 0;
    size_t i = 0;

    while (i < text_len) {
        /* skip non-starter bytes */
        while (i < text_len && !is_starter((unsigned char)text[i])) ++i;
        if (i >= text_len) break;

        size_t start = i;
        size_t digits = 0;
        while (i < text_len && is_continuation((unsigned char)text[i])) {
            if (is_digit((unsigned char)text[i])) ++digits;
            ++i;
        }

        /* require a minimum digit count to rule out tiny noise */
        if (digits < MIN_RUN_DIGITS) continue;

        /*
         * Trim the run: the first byte must be a digit or '+'; the last
         * must be a digit. Everything in between can stay (parser will
         * drop it).
         */
        size_t ts = start;
        size_t te = i;
        while (ts < te) {
            unsigned char c = (unsigned char)text[ts];
            if (is_digit(c) || c == '+') break;
            ++ts;
        }
        while (te > ts) {
            unsigned char c = (unsigned char)text[te - 1];
            if (is_digit(c)) break;
            --te;
        }
        if (te <= ts) continue;

        rakam_match_result_t m;
        m.start  = ts;
        m.length = te - ts;
        rakam_status_t s = rakam_parse(text + ts, te - ts,
                                          default_region, &m.number);
        if (s != RAKAM_OK) continue;
        if (!m.number.is_possible) continue;

        cb(&m, ctx);
        ++matches;
    }
    return matches;
}
