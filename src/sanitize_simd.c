/*
 * sanitize_simd.c — SIMD fast path for ASCII-only input.
 *
 *   Algorithm (per 8-byte chunk, since our compaction LUT is 8-wide):
 *     1. Load 8 bytes.
 *     2. High-bit scan: if any byte has bit 7 set, bail to the scalar
 *        UTF-8 path. Phone input above 0x7F (Arabic-Indic, Persian, …)
 *        is real and must stay correct — so we never misclassify it.
 *     3. Vector compare: byte in ['0','9'] -> digit mask.
 *        Vector compare: byte == '+' -> plus mask.
 *     4. Reduce digit mask to an 8-bit index; compact digits using a
 *        precomputed shuffle LUT (pshufb / vqtbl1q_u8).
 *     5. Emit popcount(mask) digits into out->digits.
 *     6. First '+' in input with no digit before it sets has_plus.
 *
 *   The 8-byte chunk size keeps the LUT at 256 entries × 8 bytes = 2 KiB
 *   (L1-resident) instead of the 1 MiB 16-bit variant.
 */
#include "internal.h"

#include <stdbool.h>
#include <string.h>

/* ── platform select ────────────────────────────────────────────────────── */

#if defined(__ARM_NEON) || defined(__aarch64__)
#  include <arm_neon.h>
#  define RAKAM_SIMD_NEON 1
#elif defined(__SSSE3__)
#  include <tmmintrin.h>
#  define RAKAM_SIMD_SSSE3 1
#else
#  define RAKAM_SIMD_SCALAR 1
#endif

/* ── compaction LUT ────────────────────────────────────────────────────────
 *
 * Given an 8-bit mask where bit i is 1 iff byte i of a 8-byte block should
 * be kept, lut[mask][k] gives the source index of the k-th kept byte, or a
 * sentinel (0xFF / 0x80) that makes pshufb/vtbl output a zero byte.
 *
 * We fill it during rakam_simd_init(); the computation is trivial and we'd
 * rather not pollute the source with a 2 KiB literal.
 */
static uint8_t g_compact_lut[256][8];
static bool    g_lut_ready = false;

#if defined(RAKAM_SIMD_NEON)
#  define RAKAM_SIMD_SENTINEL 0xFFu  /* out-of-range -> vqtbl1 emits 0 */
#else
#  define RAKAM_SIMD_SENTINEL 0x80u  /* high bit set -> pshufb emits 0 */
#endif

void rakam_simd_init(void) {
    if (g_lut_ready) return;
    for (int m = 0; m < 256; ++m) {
        int out = 0;
        for (int i = 0; i < 8; ++i) {
            if (m & (1 << i)) g_compact_lut[m][out++] = (uint8_t)i;
        }
        for (; out < 8; ++out) g_compact_lut[m][out] = RAKAM_SIMD_SENTINEL;
    }
    g_lut_ready = true;
}

const char *rakam_simd_backend(void) {
#if defined(RAKAM_SIMD_NEON)
    return "neon";
#elif defined(RAKAM_SIMD_SSSE3)
    return "ssse3";
#else
    return "scalar";
#endif
}

/* ── per-backend 8-byte chunk processor ───────────────────────────────────
 *
 * chunk_process:
 *   inputs : 8 source bytes
 *   outputs: up to 8 compacted digit bytes, their count, and the positions
 *            (within this chunk) of the first '+' and first digit (or 8 if
 *            none). Returns false if a high-bit byte was seen.
 */

typedef struct {
    uint8_t digits[8];
    uint8_t count;
    uint8_t first_plus;   /* 0..8, 8 = none */
    uint8_t first_digit;  /* 0..8, 8 = none */
} chunk_result_t;

#if defined(RAKAM_SIMD_NEON)

/*
 * NEON per-chunk. We load 16 bytes for efficiency but only act on the low 8
 * when the caller asked for 8-byte processing.
 *
 * vshrn_n_u16 + vget_lane_u64 is the standard "narrow every lane to a
 * nibble" trick; we then sample one bit per byte out of it.
 */
static bool chunk_neon(const uint8_t *src, chunk_result_t *r) {
    uint8x8_t v = vld1_u8(src);

    /* high-bit check on 8 lanes */
    uint8x8_t high = vtst_u8(v, vdup_n_u8(0x80));
    if (vget_lane_u64(vreinterpret_u64_u8(high), 0) != 0) return false;

    uint8x8_t ge0 = vcge_u8(v, vdup_n_u8('0'));
    uint8x8_t le9 = vcle_u8(v, vdup_n_u8('9'));
    uint8x8_t digit_mask = vand_u8(ge0, le9);
    uint8x8_t plus_mask  = vceq_u8(v, vdup_n_u8('+'));

    /* movemask on 8 lanes via weight-and-sum */
    static const uint8_t WEIGHTS[8] = {1, 2, 4, 8, 16, 32, 64, 128};
    uint8x8_t w = vld1_u8(WEIGHTS);
    uint8_t dmask = vaddv_u8(vand_u8(digit_mask, w));
    uint8_t pmask = vaddv_u8(vand_u8(plus_mask,  w));

    uint8x8_t shuffle = vld1_u8(g_compact_lut[dmask]);
    uint8x8_t compacted = vtbl1_u8(v, shuffle);
    vst1_u8(r->digits, compacted);
    r->count = (uint8_t)__builtin_popcount(dmask);
    r->first_plus  = pmask ? (uint8_t)__builtin_ctz(pmask) : 8;
    r->first_digit = dmask ? (uint8_t)__builtin_ctz(dmask) : 8;
    return true;
}

#elif defined(RAKAM_SIMD_SSSE3)

static bool chunk_ssse3(const uint8_t *src, chunk_result_t *r) {
    /* Load 8 bytes; upper 8 of the register are don't-care. */
    __m128i v = _mm_loadl_epi64((const __m128i *)src);

    int hi_mask = _mm_movemask_epi8(v) & 0xFF;
    if (hi_mask) return false;

    __m128i ge0 = _mm_cmpgt_epi8(v, _mm_set1_epi8('0' - 1));
    __m128i le9 = _mm_cmpgt_epi8(_mm_set1_epi8('9' + 1), v);
    __m128i digit = _mm_and_si128(ge0, le9);
    __m128i plus  = _mm_cmpeq_epi8(v, _mm_set1_epi8('+'));

    int dmask = _mm_movemask_epi8(digit) & 0xFF;
    int pmask = _mm_movemask_epi8(plus)  & 0xFF;

    __m128i shuffle = _mm_loadl_epi64((const __m128i *)g_compact_lut[dmask]);
    __m128i compacted = _mm_shuffle_epi8(v, shuffle);
    _mm_storel_epi64((__m128i *)r->digits, compacted);
    r->count = (uint8_t)__builtin_popcount((unsigned)dmask);
    r->first_plus  = pmask ? (uint8_t)__builtin_ctz(pmask) : 8;
    r->first_digit = dmask ? (uint8_t)__builtin_ctz(dmask) : 8;
    return true;
}

#else

static bool chunk_scalar(const uint8_t *src, chunk_result_t *r) {
    r->count = 0;
    r->first_plus = r->first_digit = 8;
    for (int i = 0; i < 8; ++i) {
        uint8_t b = src[i];
        if (b & 0x80) return false;
        if (b >= '0' && b <= '9') {
            if (r->first_digit == 8) r->first_digit = (uint8_t)i;
            r->digits[r->count++] = b;
        } else if (b == '+') {
            if (r->first_plus == 8) r->first_plus = (uint8_t)i;
        }
    }
    return true;
}

#endif

static bool chunk(const uint8_t *src, chunk_result_t *r) {
#if defined(RAKAM_SIMD_NEON)
    return chunk_neon(src, r);
#elif defined(RAKAM_SIMD_SSSE3)
    return chunk_ssse3(src, r);
#else
    return chunk_scalar(src, r);
#endif
}

/* ── public entry ──────────────────────────────────────────────────────── */

bool rakam_sanitize_ascii(const char *input, size_t len,
                           rakam_sanitized_t *out) {
    if (!g_lut_ready) rakam_simd_init();

    memset(out, 0, sizeof(*out));

    bool   seen_digit = false;
    bool   has_plus   = false;
    size_t i = 0;

    while (len - i >= 8) {
        chunk_result_t r;
        if (!chunk((const uint8_t *)input + i, &r)) return false;

        /* '+' handling: only the very first '+' before any digit counts. */
        if (!has_plus && !seen_digit && r.first_plus < r.first_digit) {
            has_plus = true;
        }
        if (r.first_digit < 8) seen_digit = true;

        if (r.count > 0) {
            size_t space = (size_t)(RAKAM_MAX_DIGITS - out->len);
            if (r.count > space) {
                /* record overflow but keep consuming to report TOO_LONG */
                memcpy(out->digits + out->len, r.digits, space);
                out->len = (uint8_t)RAKAM_MAX_DIGITS;
                out->overflow = true;
            } else {
                memcpy(out->digits + out->len, r.digits, r.count);
                out->len = (uint8_t)(out->len + r.count);
            }
        }
        i += 8;
    }

    /* tail (0..7 bytes) — scalar */
    while (i < len) {
        uint8_t b = (uint8_t)input[i];
        if (b & 0x80) return false;
        if (b >= '0' && b <= '9') {
            if (out->len < RAKAM_MAX_DIGITS) {
                out->digits[out->len++] = (char)b;
            } else {
                out->overflow = true;
            }
            seen_digit = true;
        } else if (b == '+' && !seen_digit && !has_plus) {
            has_plus = true;
        }
        ++i;
    }

    out->digits[out->len] = '\0';
    out->has_plus = has_plus;
    return true;
}
