/* Pure C17 ISO/IEC 18004 QR Code Generator (Versions 1..12, Byte Mode, EC Level L).
 *
 * ZERO external dependencies (no libqrencode, no GLib, no Win32):
 *  - Encodes up to 367 UTF-8 bytes (easily fits full `volly://host:port?t=<64>&fp=<64>` URIs!)
 *  - Full GF(256) Reed-Solomon multi-block interleaving + 15-bit BCH format + 18-bit Golay version
 *  - Evaluates all 8 ISO 18004 data masks and picks the lowest-penalty scannable symbol
 *  - Used identically by Linux Quick Settings (Cairo), Windows Quick Settings (Direct2D), and `volly pair` (UTF-8)
 */
#ifndef VOLLY_CORE_QR_H
#define VOLLY_CORE_QR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VOLLY_QR_MAX_VERSION 12
#define VOLLY_QR_MAX_SIZE    (VOLLY_QR_MAX_VERSION * 4 + 17) /* 65x65 modules */

typedef struct {
    int     version; /* 1..12 */
    int     size;    /* version * 4 + 17 (21..65) */
    uint8_t modules[VOLLY_QR_MAX_SIZE * VOLLY_QR_MAX_SIZE]; /* 1 = dark, 0 = light */
} VollyQr;

/* Encode arbitrary byte/UTF-8 payload into a valid ISO 18004 EC-L QR code.
 * Returns false if len == 0 or len > 367.
 */
bool volly_qr_encode(const uint8_t *data, size_t len, VollyQr *out);
bool volly_qr_encode_str(const char *utf8, VollyQr *out);

/* Read module (x, y) safely (returns false for out-of-bounds quiet zone). */
bool volly_qr_get(const VollyQr *qr, int x, int y);

/* Render QR code as compact UTF-8 half-block terminal art (`▀`, `▄`, `█`, ` `) with quiet zone.
 * Caller frees returned string with free().
 */
char *volly_qr_render_utf8(const VollyQr *qr, int quiet_zone);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_QR_H */
