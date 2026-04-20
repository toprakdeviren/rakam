/*
 * region.c — country-code and region-id lookup over the generated tables.
 */
#include "internal.h"
#include "metadata.h"

#include <string.h>

uint16_t rakam_extract_country_code(const char *digits, size_t len,
                                     uint8_t *cc_len) {
    if (cc_len) *cc_len = 0;
    if (!digits || len == 0) return 0;

    /*
     * ITU calling codes are 1..3 digits. Longest-prefix wins: a number
     * starting with "1..." is US/CA (cc=1, 10 national digits), while
     * "1876..." could also be Jamaica, but Jamaica's cc is 1 with a 3-digit
     * area code, not a distinct cc of 1876. So the flat cc table is
     * enough; NANPA disambiguation is a region-level concern handled later.
     */
    uint16_t best = 0;
    uint8_t  best_len = 0;
    uint16_t acc = 0;
    for (size_t i = 0; i < len && i < 3; ++i) {
        char c = digits[i];
        if (c < '0' || c > '9') break;
        acc = (uint16_t)(acc * 10 + (uint16_t)(c - '0'));
        if (acc < RAKAM_CC_TABLE_SIZE && rakam_cc_to_region[acc] >= 0) {
            best = acc;
            best_len = (uint8_t)(i + 1);
        }
    }
    if (cc_len) *cc_len = best_len;
    return best;
}

int16_t rakam_region_index(const char *region2) {
    if (!region2 || region2[0] == '\0' || region2[1] == '\0') return -1;
    for (size_t i = 0; i < rakam_regions_count; ++i) {
        if (rakam_regions[i].region[0] == region2[0]
         && rakam_regions[i].region[1] == region2[1]) {
            return (int16_t)i;
        }
    }
    return -1;
}
