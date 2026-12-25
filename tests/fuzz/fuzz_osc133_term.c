/* Clang libFuzzer + ASan/UBSan harness for OSC 133 + ANSI terminal engine. */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_cu_pty.h"
#include "core/rosie_cu_term.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!data || size == 0u || size > 65536u) return 0;

    /* 1. Chunked OSC 133 feed (byte-split by first byte mod 7 + 1) */
    RosieOsc133Parser osc;
    rosie_osc133_init(&osc);
    size_t step = (size_t)(data[0] % 7u) + 1u;
    for (size_t off = 0u; off < size; off += step) {
        size_t n = (size - off < step) ? (size - off) : step;
        rosie_osc133_feed(&osc, (const char *)(data + off), n);
    }

    /* 2. ANSI/CR stripper + spinner/prompt/delta tracker */
    char *nul_in = (char *)malloc(size + 1u);
    if (!nul_in) return 0;
    memcpy(nul_in, data, size);
    nul_in[size] = '\0';

    char stripped[4096];
    (void)rosie_cu_term_strip_ansi(nul_in, stripped, sizeof(stripped));
    (void)rosie_cu_term_line_is_spinner(stripped);
    (void)rosie_cu_term_is_prompt_ready(stripped);

    RosieCuTermTracker trk;
    rosie_cu_term_init(&trk);
    char delta[2048];
    (void)rosie_cu_term_update(&trk, nul_in, delta, sizeof(delta));
    if (size > 4u) {
        (void)rosie_cu_term_update(&trk, nul_in + (size / 2u), delta, sizeof(delta));
    }
    (void)rosie_cu_term_tail(&trk, 12u, delta, sizeof(delta));

    free(nul_in);
    return 0;
}
