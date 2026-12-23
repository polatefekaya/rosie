/* Pure C17 ISO/IEC 18004 QR Code Generator (Versions 1..12, Byte Mode, EC Level L).
 *
 * ZERO external dependencies (no libqrencode, no GLib, no Win32):
 *  - Encodes up to 367 UTF-8 bytes (easily fits full `rosie://host:port?t=<64>&fp=<64>` URIs!)
 *  - Full GF(256) Reed-Solomon multi-block interleaving + 15-bit BCH format + 18-bit Golay version
 *  - Evaluates all 8 ISO 18004 data masks and picks the lowest-penalty scannable symbol
 *  - Used identically by Linux Quick Settings (Cairo), Windows Quick Settings (Direct2D), and `rosie pair` (UTF-8)
 */
#ifndef ROSIE_CORE_QR_H
#define ROSIE_CORE_QR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_QR_MAX_VERSION 12
#define ROSIE_QR_MAX_SIZE    (ROSIE_QR_MAX_VERSION * 4 + 17) /* 65x65 modules */

typedef struct {
    int     version; /* 1..12 */
    int     size;    /* version * 4 + 17 (21..65) */
    uint8_t modules[ROSIE_QR_MAX_SIZE * ROSIE_QR_MAX_SIZE]; /* 1 = dark, 0 = light */
} RosieQr;

/* Encode arbitrary byte/UTF-8 payload into a valid ISO 18004 EC-L QR code.
 * Returns false if len == 0 or len > 367.
 */
bool rosie_qr_encode(const uint8_t *data, size_t len, RosieQr *out);
bool rosie_qr_encode_str(const char *utf8, RosieQr *out);

/* Read module (x, y) safely (returns false for out-of-bounds quiet zone). */
bool rosie_qr_get(const RosieQr *qr, int x, int y);

/* Render QR code as compact UTF-8 half-block terminal art (`▀`, `▄`, `█`, ` `) with quiet zone.
 * Caller frees returned string with free().
 */
char *rosie_qr_render_utf8(const RosieQr *qr, int quiet_zone);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_QR_H */
