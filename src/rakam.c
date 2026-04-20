#include "rakam.h"
#include "internal.h"

#include "core.h"   /* decoder_init / decoder_cleanup */

#include <pthread.h>

#define RAKAM_VERSION_STRING "0.1.0"

/*
 * rakam_init is multiple-call and multi-thread safe. pthread_once
 * guarantees exactly-one execution of the body across all callers,
 * covering the SIMD compaction LUT build AND decoder's own init.
 */
static pthread_once_t g_init_once = PTHREAD_ONCE_INIT;
static bool           g_initialized = false;

static void rakam_init_body(void) {
    rakam_simd_init();
    decoder_init();
    g_initialized = true;
}

void rakam_init(void) {
    pthread_once(&g_init_once, rakam_init_body);
}

void rakam_cleanup(void) {
    /* cleanup is caller's responsibility to serialise; libphonenumber's
     * own docs say not to mix it with live parse calls. */
    if (!g_initialized) return;
    decoder_cleanup();
    g_initialized = false;
    /* pthread_once has no portable re-arm; subsequent rakam_init() is
     * a no-op. Callers needing re-init can reset the flag explicitly. */
}

const char *rakam_version(void) {
    return RAKAM_VERSION_STRING;
}

const char *rakam_status_string(rakam_status_t s) {
    switch (s) {
        case RAKAM_OK:                   return "ok";
        case RAKAM_ERR_EMPTY:            return "empty input";
        case RAKAM_ERR_INVALID_UTF8:     return "invalid utf-8";
        case RAKAM_ERR_TOO_SHORT:        return "too short";
        case RAKAM_ERR_TOO_LONG:         return "too long";
        case RAKAM_ERR_UNKNOWN_COUNTRY:  return "unknown country";
        case RAKAM_ERR_INVALID_NUMBER:   return "invalid number";
        case RAKAM_ERR_BUFFER_TOO_SMALL: return "buffer too small";
        case RAKAM_ERR_NOT_INITIALIZED:  return "not initialized";
    }
    return "unknown";
}

bool rakam_is_valid(const rakam_number_t *n) {
    return n && n->is_valid;
}

bool rakam_is_possible(const rakam_number_t *n) {
    return n && n->is_possible;
}
