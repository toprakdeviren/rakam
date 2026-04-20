/*
 * bench_sanitize.c — micro-benchmark for the sanitize fast path.
 *
 * We compare three workloads:
 *   1. SIMD ASCII path  (rakam_sanitize_ascii directly)
 *   2. Scalar UTF-8 path (rakam_sanitize with an input that defeats ASCII,
 *      i.e. one trailing non-ASCII byte that makes ascii fast path bail)
 *   3. Whole parse() call
 */
#include "rakam.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* we reach into internal.h for the direct SIMD entry */
#include "../src/internal.h"

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + ts.tv_nsec * 1e-9;
}

int main(int argc, char **argv) {
    rakam_init();
    printf("simd backend: %s\n", rakam_simd_backend());

    const char *ascii = "+90 (532) 123-45.67 ext. 42";
    /* same number, but with a trailing Arabic-Indic digit to force scalar */
    const char *mixed = "+90 (532) 123-45.67\xd9\xa1";

    size_t iters = 5000000;
    if (argc > 1) iters = (size_t)strtoull(argv[1], NULL, 10);

    rakam_sanitized_t san;

    /* warm up */
    for (int i = 0; i < 1024; ++i) rakam_sanitize_ascii(ascii, strlen(ascii), &san);

    double t0 = now_sec();
    size_t ok = 0;
    for (size_t i = 0; i < iters; ++i) {
        ok += rakam_sanitize_ascii(ascii, strlen(ascii), &san) ? 1 : 0;
    }
    double t1 = now_sec();
    printf("ascii simd : %zu iter in %.3fs -> %.1f Mops/s, %.1f ns/op  (ok=%zu)\n",
           iters, t1 - t0, iters / (t1 - t0) / 1e6,
           (t1 - t0) * 1e9 / (double)iters, ok);

    for (int i = 0; i < 1024; ++i) rakam_sanitize(mixed, strlen(mixed), &san);

    t0 = now_sec();
    size_t fail_to_scalar = 0;
    for (size_t i = 0; i < iters; ++i) {
        fail_to_scalar += rakam_sanitize(mixed, strlen(mixed), &san) == RAKAM_OK;
    }
    t1 = now_sec();
    printf("utf8 scalar: %zu iter in %.3fs -> %.1f Mops/s, %.1f ns/op  (ok=%zu)\n",
           iters, t1 - t0, iters / (t1 - t0) / 1e6,
           (t1 - t0) * 1e9 / (double)iters, fail_to_scalar);

    rakam_number_t num;
    for (int i = 0; i < 1024; ++i) rakam_parse(ascii, strlen(ascii), NULL, &num);

    t0 = now_sec();
    size_t parsed = 0;
    for (size_t i = 0; i < iters; ++i) {
        parsed += rakam_parse(ascii, strlen(ascii), NULL, &num) == RAKAM_OK;
    }
    t1 = now_sec();
    printf("full parse : %zu iter in %.3fs -> %.1f Mops/s, %.1f ns/op  (ok=%zu)\n",
           iters, t1 - t0, iters / (t1 - t0) / 1e6,
           (t1 - t0) * 1e9 / (double)iters, parsed);

    rakam_cleanup();
    return 0;
}
