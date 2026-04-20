/*
 * test_matcher.c — rakam_find_numbers over free-form text.
 */
#include "rakam.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static int failures = 0;
static int total    = 0;

#define MAX_HITS 8

typedef struct {
    size_t     count;
    size_t     start [MAX_HITS];
    size_t     length[MAX_HITS];
    char       e164  [MAX_HITS][RAKAM_MAX_FORMATTED];
} hits_t;

static void collect(const rakam_match_result_t *m, void *ctx) {
    hits_t *h = (hits_t *)ctx;
    if (h->count >= MAX_HITS) return;
    h->start [h->count] = m->start;
    h->length[h->count] = m->length;
    size_t out_len = 0;
    rakam_format(&m->number, RAKAM_FMT_E164,
                  h->e164[h->count], RAKAM_MAX_FORMATTED, &out_len);
    ++h->count;
}

static void expect(const char *text, const char *region,
                   size_t want_count, ...) {
    ++total;
    hits_t h = {0};
    rakam_find_numbers(text, strlen(text), region, collect, &h);
    if (h.count != want_count) {
        fprintf(stderr, "[FAIL %-60s] count=%zu want=%zu\n",
                text, h.count, want_count);
        ++failures;
        return;
    }
    va_list ap;
    va_start(ap, want_count);
    for (size_t i = 0; i < want_count; ++i) {
        const char *want_e164 = va_arg(ap, const char *);
        if (strcmp(h.e164[i], want_e164) != 0) {
            fprintf(stderr, "[FAIL %-60s] hit[%zu].e164=%s want=%s\n",
                    text, i, h.e164[i], want_e164);
            ++failures;
            va_end(ap); return;
        }
    }
    va_end(ap);
}

int main(void) {
    rakam_init();

    /* single number at end */
    expect("Call me at +1 415 555 2671.", NULL, 1, "+14155552671");
    /* single number with default region, no '+' */
    expect("Call 415-555-2671 today.", "US", 1, "+14155552671");

    /* two numbers in one sentence */
    expect("Either +1 415 555 2671 or +44 20 7946 0958 works.",
           NULL, 2, "+14155552671", "+442079460958");

    /* mixed text with short noise */
    expect("Order #12 then call +905321234567 before 5pm.",
           NULL, 1, "+905321234567");

    /* number with punctuation-heavy formatting */
    expect("Office: (415) 555-2671. Fax: (415) 555-9999.",
           "US", 2, "+14155552671", "+14155559999");

    /* no numbers */
    expect("No digits here, just words.", NULL, 0);

    /* short run rejected (<3 digits) */
    expect("Code 12. Nothing else.", NULL, 0);

    /* positions: verify start/length on a known input */
    {
        const char *text = "Call +905321234567 today.";
        hits_t h = {0};
        rakam_find_numbers(text, strlen(text), NULL, collect, &h);
        ++total;
        if (h.count != 1 || h.start[0] != 5 || h.length[0] != 13) {
            fprintf(stderr, "[FAIL position] count=%zu start=%zu length=%zu\n",
                    h.count, h.start[0], h.length[0]);
            ++failures;
        }
    }

    /* trimming: leading non-digits and trailing non-digits get shaved */
    {
        const char *text = "...  +90 532 123 45 67 ...";
        hits_t h = {0};
        rakam_find_numbers(text, strlen(text), NULL, collect, &h);
        ++total;
        if (h.count != 1) {
            fprintf(stderr, "[FAIL trim] count=%zu\n", h.count);
            ++failures;
        }
        ++total;
        if (h.count == 1 && text[h.start[0]] != '+') {
            fprintf(stderr, "[FAIL trim] start byte = %c want '+'\n",
                    text[h.start[0]]);
            ++failures;
        }
        ++total;
        if (h.count == 1) {
            char last = text[h.start[0] + h.length[0] - 1];
            if (last < '0' || last > '9') {
                fprintf(stderr, "[FAIL trim] end byte = '%c' not digit\n", last);
                ++failures;
            }
        }
    }

    printf("%d/%d passed\n", total - failures, total);
    rakam_cleanup();
    return failures == 0 ? 0 : 1;
}
