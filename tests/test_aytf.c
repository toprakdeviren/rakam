/*
 * test_aytf.c — AsYouTypeFormatter: feed digits one by one and assert
 * the display string after each keystroke.
 */
#include "rakam.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;
static int total    = 0;

static void trace(const char *region, const char *keys,
                  const char *const *want, size_t want_n) {
    rakam_aytf_t f;
    rakam_aytf_init(&f, region);
    for (size_t i = 0; i < want_n; ++i) {
        ++total;
        const char *out = rakam_aytf_input(&f, keys[i]);
        if (strcmp(out, want[i]) != 0) {
            fprintf(stderr,
                    "[FAIL %-3s after '%.*s'] got=%-24s want=%s\n",
                    region, (int)(i + 1), keys,
                    out, want[i]);
            ++failures;
        }
    }
}

int main(void) {
    rakam_init();

    /* US: "4155552671" → "(415) 555-2671" */
    {
        const char *keys = "4155552671";
        const char *want[] = {
            "4", "41", "415",
            "(415) 5", "(415) 55", "(415) 555",
            "(415) 555-2", "(415) 555-26", "(415) 555-267", "(415) 555-2671",
        };
        trace("US", keys, want, sizeof(want) / sizeof(want[0]));
    }

    /* TR mobile: user types "0 5 3 2 1 2 3 4 5 6 7" — '0' is national prefix,
     * formatter strips it and mobile format kicks in: "0532 123 45 67". */
    {
        const char *keys = "05321234567";
        const char *want[] = {
            "",                   /* '0' stripped as national prefix */
            "5", "53", "532",
            "0532 1", "0532 12", "0532 123",
            "0532 123 4", "0532 123 45",
            "0532 123 45 6", "0532 123 45 67",
        };
        trace("TR", keys, want, sizeof(want) / sizeof(want[0]));
    }

    /* GB London: 020 7946 0958 */
    {
        const char *keys = "02079460958";
        const char *want[] = {
            "",                          /* '0' is national prefix */
            "2", "20",
            "020 7", "020 79", "020 794", "020 7946",
            "020 7946 0", "020 7946 09", "020 7946 095", "020 7946 0958",
        };
        trace("GB", keys, want, sizeof(want) / sizeof(want[0]));
    }

    /* '+' first -> international mode (raw echo with leading '+') */
    {
        rakam_aytf_t f;
        rakam_aytf_init(&f, "US");
        const char *outs[] = { "+", "+9", "+90", "+905" };
        const char *keys = "+905";
        for (size_t i = 0; i < 4; ++i) {
            ++total;
            const char *got = rakam_aytf_input(&f, keys[i]);
            if (strcmp(got, outs[i]) != 0) {
                fprintf(stderr, "[FAIL intl after '%.*s'] got=%s want=%s\n",
                        (int)(i + 1), keys, got, outs[i]);
                ++failures;
            }
        }
    }

    /* clear resets state */
    {
        rakam_aytf_t f;
        rakam_aytf_init(&f, "US");
        rakam_aytf_input(&f, '4');
        rakam_aytf_input(&f, '1');
        rakam_aytf_input(&f, '5');
        rakam_aytf_clear(&f);
        ++total;
        if (strcmp(rakam_aytf_current(&f), "") != 0) {
            fprintf(stderr, "[FAIL] clear: got=%s\n", rakam_aytf_current(&f));
            ++failures;
        }
        ++total;
        const char *out = rakam_aytf_input(&f, '2');
        if (strcmp(out, "2") != 0) {
            fprintf(stderr, "[FAIL] post-clear input: got=%s\n", out);
            ++failures;
        }
    }

    /* punctuation is ignored */
    {
        rakam_aytf_t f;
        rakam_aytf_init(&f, "US");
        const char *in = "(415) 555-2671";
        const char *last = "";
        for (size_t i = 0; in[i]; ++i) {
            last = rakam_aytf_input(&f, in[i]);
        }
        ++total;
        if (strcmp(last, "(415) 555-2671") != 0) {
            fprintf(stderr, "[FAIL] punct-ignored final: got=%s\n", last);
            ++failures;
        }
    }

    printf("%d/%d passed\n", total - failures, total);
    rakam_cleanup();
    return failures == 0 ? 0 : 1;
}
