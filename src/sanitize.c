/*
 * sanitize.c — strip input to digits + optional leading '+'.
 *
 * Pipeline:
 *   1. Pre-scan: find an ASCII extension separator (#/x/ext/;ext=).
 *   2. Main part: try the ASCII SIMD fast path first
 *      (rakam_sanitize_ascii — bails on any high-bit byte).
 *   3. If that bails, hand off to decoder: validate UTF-8, convert to
 *      UTF-32, walk codepoints with decoder_get_digit_value().
 *
 * All non-ASCII heavy lifting — UTF-8 validation and Unicode-aware digit
 * classification (Arabic-Indic, Persian, Devanagari, fullwidth, N'Ko,
 * Osmanya, Mathematical, Tibetan, …) — lives in the decoder library. This
 * file only wires it up.
 */
#include "internal.h"

#include "encoding.h"      /* decoder_is_valid_utf8, decoder_utf8_to_utf32 */

#include <string.h>

/* ── digit value lookup ────────────────────────────────────────────────
 *
 * Decoder's UTF-8 pipeline does validation + UTF-32 conversion for us.
 * It also exposes decoder_is_digit() which correctly classifies every
 * Unicode Nd code point via general category — however, its
 * decoder_get_digit_value() only has a value-table for ASCII and
 * Arabic-Indic, returning -1 for Devanagari, Bengali, fullwidth, …
 *
 * Rather than patch decoder, we keep a compact block table covering the
 * digit scripts people actually type into phone fields. Every listed
 * block's zero sits at `block_start` and digits run linearly to +9, which
 * is a property Unicode guarantees for all Nd decimal-digit blocks.
 */
static int digit_value(const uint32_t cp) {
    if (cp <= 0x7F) {
        return (cp >= '0' && cp <= '9') ? (int)(cp - '0') : -1;
    }
    /* ranges are [start, start+9] inclusive */
    static const uint32_t STARTS[] = {
        0x0660,   /* Arabic-Indic                 ٠–٩ */
        0x06F0,   /* Extended Arabic-Indic        ۰–۹ */
        0x07C0,   /* N'Ko                         ߀–߉ */
        0x0966,   /* Devanagari                   ०–९ */
        0x09E6,   /* Bengali                      ০–৯ */
        0x0A66,   /* Gurmukhi                     ੦–੯ */
        0x0AE6,   /* Gujarati                     ૦–૯ */
        0x0B66,   /* Oriya                        ୦–୯ */
        0x0BE6,   /* Tamil                        ௦–௯ */
        0x0C66,   /* Telugu                       ౦–౯ */
        0x0CE6,   /* Kannada                      ೦–೯ */
        0x0D66,   /* Malayalam                    ൦–൯ */
        0x0DE6,   /* Sinhala Lith                 ෦–෯ */
        0x0E50,   /* Thai                         ๐–๙ */
        0x0ED0,   /* Lao                          ໐–໙ */
        0x0F20,   /* Tibetan                      ༠–༩ */
        0x1040,   /* Myanmar                      ၀–၉ */
        0x17E0,   /* Khmer                        ០–៩ */
        0x1810,   /* Mongolian                    ᠐–᠙ */
        0xFF10,   /* Fullwidth ASCII              ０–９ */
        0x104A0,  /* Osmanya                      𐒠–𐒩 */
        0x1D7CE,  /* Math Bold                    𝟎–𝟗 */
        0x1D7D8,  /* Math Double-Struck           𝟘–𝟡 */
        0x1D7E2,  /* Math Sans                    𝟢–𝟫 */
    };
    for (size_t i = 0; i < sizeof(STARTS) / sizeof(STARTS[0]); ++i) {
        const uint32_t s = STARTS[i];
        if (cp >= s && cp <= s + 9) return (int)(cp - s);
    }
    return -1;
}

/* ── letterphone ─────────────────────────────────────────────────────── */

/*
 * Phone-keypad letter-to-digit map (E.161):
 *     ABC→2  DEF→3  GHI→4  JKL→5  MNO→6  PQRS→7  TUV→8  WXYZ→9
 *
 * Used for letterphone-style mnemonics like "1-800-FLOWERS".
 */
static const char LETTER_TO_DIGIT[26] = {
    '2','2','2', '3','3','3', '4','4','4', '5','5','5',
    '6','6','6', '7','7','7','7', '8','8','8', '9','9','9','9',
};

static inline int letter_to_digit(char c) {
    if (c >= 'A' && c <= 'Z') return LETTER_TO_DIGIT[c - 'A'];
    if (c >= 'a' && c <= 'z') return LETTER_TO_DIGIT[c - 'a'];
    return -1;
}

/*
 * Copy input into out, rewriting ASCII letters to their keypad digit.
 * Non-letters pass through untouched. Both buffers may be the same length
 * (byte-for-byte copy; no length change).
 */
static void letterphone_map(const char *in, size_t len, char *out) {
    for (size_t i = 0; i < len; ++i) {
        const int mapped = letter_to_digit(in[i]);
        out[i] = (mapped >= 0) ? (char)mapped : in[i];
    }
}

/* ── extension splitter ────────────────────────────────────────────────── */

/*
 * Returns true if [start, end) contains no ASCII letters. Used to
 * disambiguate extension-candidate `x` / `ext` from letterphone chars
 * mid-number (e.g. "415-HELP-X" must be treated as one letterphone
 * string, not "415-HELP" + extension).
 */
static bool tail_is_letter_free(const char *input, const size_t start, const size_t end) {
    for (size_t i = start; i < end; ++i) {
        const char c = input[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) return false;
    }
    return true;
}

/*
 * Scan the raw input for the first byte that introduces an extension
 * separator. Conservative ASCII subset that covers the bulk of real
 * input:
 *
 *   #                               (after digits)
 *   x  / X                          (standalone letter after digits)
 *   ext / Ext / EXT  + optional '.' ':' '=' ' ' '\t' '-' (case-insensitive)
 *   ;ext=   (RFC 3966)
 *
 * A candidate fires only when the remaining tail contains no more ASCII
 * letters; otherwise the `x`/`ext`/`#` is left in place for letterphone
 * conversion as part of the main number.
 *
 * On detection *sep_after receives the byte offset where extension digits
 * start. The main-number range is input[0..sep_byte].
 */
static bool find_extension(const char *input, const size_t len,
                           size_t *sep_byte, size_t *sep_after) {
    bool seen_digit = false;
    for (size_t i = 0; i < len; ++i) {
        const unsigned char c = (unsigned char)input[i];
        if (c >= '0' && c <= '9') {
            seen_digit = true;
            continue;
        }

        if (!seen_digit) continue;

        size_t cand_byte = 0, cand_after = 0;
        if (c == '#') {
            cand_byte = i;
            cand_after = i + 1;
        } else if (c == ';' && i + 4 < len
                   && (input[i + 1] == 'e' || input[i + 1] == 'E')
                   && (input[i + 2] == 'x' || input[i + 2] == 'X')
                   && (input[i + 3] == 't' || input[i + 3] == 'T')
                   && input[i + 4] == '=') {
            cand_byte = i;
            cand_after = i + 5;
        } else if ((c == 'e' || c == 'E')
                   && i + 2 < len
                   && (input[i + 1] == 'x' || input[i + 1] == 'X')
                   && (input[i + 2] == 't' || input[i + 2] == 'T')) {
            size_t j = i + 3;
            while (j < len) {
                char ch = input[j];
                if (ch == '.' || ch == ':' || ch == '=' || ch == ' '
                    || ch == '\t' || ch == '-') { ++j; continue; }
                break;
            }
            cand_byte = i;
            cand_after = j;
        } else if ((c == 'x' || c == 'X')
                   && i + 1 < len
                   && (input[i + 1] == 't' || input[i + 1] == 'T')) {
            /* "xt" / "XT" abbreviated form (libphonenumber's e?xt). */
            size_t j = i + 2;
            while (j < len) {
                char ch = input[j];
                if (ch == '.' || ch == ':' || ch == '=' || ch == ' '
                    || ch == '\t' || ch == '-') { ++j; continue; }
                break;
            }
            cand_byte = i;
            cand_after = j;
        } else if (c == 'x' || c == 'X') {
            cand_byte = i;
            cand_after = i + 1;
        } else {
            continue;
        }

        if (tail_is_letter_free(input, cand_after, len)) {
            *sep_byte = cand_byte;
            *sep_after = cand_after;
            return true;
        }
        /* otherwise this candidate is a letterphone char; keep scanning */
    }
    return false;
}

static void sanitize_digits_only(const char *input, const size_t len,
                                 char *out, size_t cap, uint8_t *out_len) {
    /* Drop everything except ASCII digits; used for the extension tail. */
    *out_len = 0;
    for (size_t i = 0; i < len && *out_len < cap; ++i) {
        const char c = input[i];
        if (c >= '0' && c <= '9') out[(*out_len)++] = c;
    }
    out[*out_len] = '\0';
}

/* ── unicode fallback (decoder) ───────────────────────────────────────── */

/*
 * Called when rakam_sanitize_ascii() bails on a non-ASCII byte. Hands
 * the main part to decoder:
 *   - decoder_is_valid_utf8 for SIMD validation
 *   - decoder_utf8_to_utf32 for conversion
 *   - decoder_get_digit_value for Unicode-aware digit lookup
 *
 * CP_MAX caps the UTF-32 buffer. Phone-number-shaped input never comes
 * close; we return TOO_LONG rather than truncate silently if someone
 * hands us a pathological blob.
 */
static rakam_status_t sanitize_unicode(const char *input, const size_t len,
                                        rakam_sanitized_t *out) {
    memset(out, 0, sizeof(*out));
    if (!decoder_is_valid_utf8((const uint8_t *)input, len)) {
        return RAKAM_ERR_INVALID_UTF8;
    }

    enum { CP_MAX = 256 };
    uint32_t cps[CP_MAX];
    size_t   cp_count = 0;
    int rc = decoder_utf8_to_utf32((const uint8_t *)input, len,
                                    cps, CP_MAX, &cp_count);
    if (rc != 0) return RAKAM_ERR_INVALID_UTF8;

    bool seen_digit = false;
    for (size_t i = 0; i < cp_count; ++i) {
        const uint32_t cp = cps[i];
        const int dv = digit_value(cp);
        if (dv >= 0) {
            if (out->len >= RAKAM_MAX_DIGITS) {
                out->overflow = true;
                continue;
            }
            out->digits[out->len++] = (char)('0' + dv);
            seen_digit = true;
            continue;
        }
        if (cp == '+' && !seen_digit && !out->has_plus) {
            out->has_plus = true;
            continue;
        }
        /* otherwise: silently discard (space, paren, dash, letters, …) */
    }
    out->digits[out->len] = '\0';
    if (out->len == 0) return RAKAM_ERR_EMPTY;
    if (out->overflow)  return RAKAM_ERR_TOO_LONG;
    return RAKAM_OK;
}

/* ── public ───────────────────────────────────────────────────────────── */

static rakam_status_t sanitize_main(const char *input, const size_t len,
                                     rakam_sanitized_t *out) {
    if (rakam_sanitize_ascii(input, len, out)) {
        if (out->len == 0) return RAKAM_ERR_EMPTY;
        if (out->overflow) return RAKAM_ERR_TOO_LONG;
        return RAKAM_OK;
    }
    return sanitize_unicode(input, len, out);
}

rakam_status_t rakam_sanitize(const char *input, size_t len,
                                rakam_sanitized_t *out) {
    if (!out) return RAKAM_ERR_INVALID_NUMBER;
    if (!input || len == 0) {
        memset(out, 0, sizeof(*out));
        return RAKAM_ERR_EMPTY;
    }

    /*
     * Strip a leading RFC 3966 `tel:` scheme so its letters don't get
     * mapped into digits by letterphone. Case-insensitive. No other URI
     * parameters (;phone-context=,isub=, …) are recognized in V1.
     */
    if (len >= 4
        && (input[0] == 't' || input[0] == 'T')
        && (input[1] == 'e' || input[1] == 'E')
        && (input[2] == 'l' || input[2] == 'L')
        && input[3] == ':') {
        input += 4;
        len   -= 4;
    }

    size_t sep_byte = 0, sep_after = 0;
    const bool has_ext = find_extension(input, len, &sep_byte, &sep_after);

    /*
     * Letter phone: ASCII letters in either half of the input get folded
     * to their keypad digit (ABC→2, DEF→3, …). Buffer sized for any
     * plausible phone-shaped input; anything past the cap falls back
     * straight to the original pointer (the UTF-8 fallback path handles
     * long/complex input without needing the ASCII rewrite anyway).
     */
    enum { COOKED_CAP = 256 };
    char cooked[COOKED_CAP];

    const size_t main_len = has_ext ? sep_byte : len;
    const char *main_src = input;

    if (main_len <= COOKED_CAP) {
        letterphone_map(input, main_len, cooked);
        main_src = cooked;
    }

    rakam_status_t s = sanitize_main(main_src, main_len, out);
    if (s != RAKAM_OK) return s;

    if (has_ext && sep_after < len) {
        const size_t ext_len = len - sep_after;
        char ext_cooked[32];
        const char *ext_src = input + sep_after;

        if (ext_len <= sizeof(ext_cooked)) {
            letterphone_map(input + sep_after, ext_len, ext_cooked);
            ext_src = ext_cooked;
        }

        sanitize_digits_only(ext_src, ext_len,
                              out->extension, RAKAM_MAX_EXTENSION,
                              &out->extension_len);
    }
    return RAKAM_OK;
}
