/* Clang libFuzzer + ASan/UBSan harness for RFC 6455 WebSocket framing (`src/core/rosie_ws.c`). */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_ws.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!data || size < 2u) return 0;

    uint8_t flags = data[0];
    bool expect_masked = (flags & 1u) != 0u;
    bool allow_text    = (flags & 2u) != 0u;
    size_t chunk       = (size_t)((flags >> 2) & 0x0Fu) + 1u;

    RosieWsReader r;
    rosie_ws_reader_init(&r, expect_masked);
    r.allow_text = allow_text;

    const uint8_t *p = data + 1;
    size_t rem = size - 1u;
    while (rem > 0u) {
        size_t n = rem < chunk ? rem : chunk;
        if (!rosie_ws_reader_push(&r, p, n)) break;
        p += n;
        rem -= n;
        for (int iter = 0; iter < 64; iter++) {
            RosieWsEvent ev = rosie_ws_reader_next(&r);
            if (ev == ROSIE_WS_MSG_NONE || ev == ROSIE_WS_MSG_ERR || ev == ROSIE_WS_MSG_CLOSE) break;
        }
    }
    rosie_ws_reader_clear(&r);

    /* Also fuzz Sec-WebSocket-Accept key computation */
    if (size < 256u) {
        char key[256];
        memcpy(key, data, size);
        key[size] = '\0';
        char acc[64] = "";
        (void)rosie_ws_compute_accept(key, acc, sizeof(acc));
    }
    return 0;
}
