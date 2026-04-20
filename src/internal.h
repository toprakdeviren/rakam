/* internal helpers, not part of the public API */
#ifndef RAKAM_INTERNAL_H
#define RAKAM_INTERNAL_H

#include "rakam.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Sanitizer result: digits-only buffer + plus flag + optional extension. */
typedef struct {
    char     digits[RAKAM_MAX_DIGITS + 8]; /* slack for overflow detection */
    uint8_t  len;
    bool     has_plus;
    bool     overflow;                      /* >RAKAM_MAX_DIGITS input digits */
    char     extension[RAKAM_MAX_EXTENSION + 1];
    uint8_t  extension_len;
} rakam_sanitized_t;

/*
 * Strip everything except digits and a leading '+'.
 *
 *  - ASCII digits and '+' recognised directly.
 *  - Unicode digit characters (Arabic-Indic, Devanagari, fullwidth, ...) are
 *    folded to their ASCII form via a small property lookup. (V1 table is
 *    ASCII-only; Unicode table lands in V2.)
 *  - Everything else is discarded: spaces, parens, dashes, dots, letters, etc.
 *  - A '+' is only honoured before any digit. Later '+'s are dropped.
 */
rakam_status_t rakam_sanitize(const char *input, size_t len,
                                rakam_sanitized_t *out);

/*
 * ASCII-only SIMD fast path. Returns true if the entire input was ASCII and
 * out has been populated. Returns false when any non-ASCII byte was hit
 * (caller should fall back to the scalar UTF-8 path). The output shape
 * matches rakam_sanitize() exactly.
 *
 * Implemented with NEON vqtbl1q_u8 on AArch64 and SSSE3 pshufb on x86;
 * other architectures get a tight scalar loop that the compiler will
 * autovectorize where possible.
 */
bool rakam_sanitize_ascii(const char *input, size_t len,
                           rakam_sanitized_t *out);

/* Build the 256-entry compaction LUT used by the SIMD fast paths. */
void rakam_simd_init(void);
const char *rakam_simd_backend(void);

/*
 * Regex-free validator. Walks rakam_region_validate[region_idx] rules and:
 *   - *is_valid receives true iff any rule (general or typed) matches the
 *     national digits given their length.
 *   - *type receives the rakam_type_t of the first per-type rule matched,
 *     in order of appearance in the generated table (fixedLine/mobile/...).
 *     Stays at RAKAM_TYPE_UNKNOWN if only the generalDesc rule matched.
 */
void rakam_validate(int16_t region_idx,
                     const char *national, size_t national_len,
                     bool *is_valid, rakam_type_t *type);

/*
 * Extract the ITU country calling code from a digit string that has a
 * leading '+'. Walks 1..3 digit prefixes, picks the longest that maps to a
 * known region. Returns 0 if no prefix matches.
 *
 *   *cc_len receives the number of digits consumed.
 */
uint16_t rakam_extract_country_code(const char *digits, size_t len,
                                     uint8_t *cc_len);

/*
 * Given a 2-letter region id ("TR"), returns the index into rakam_regions[]
 * or -1 if unknown.
 */
int16_t rakam_region_index(const char *region2);

#ifdef __cplusplus
}
#endif

#endif
