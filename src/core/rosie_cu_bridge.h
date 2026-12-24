/* Pure C17 Universal Local Semantic UI Bridge (`RosieCuBridge`).
 *
 * ONE localhost RFC 6455 JSON WebSocket server (`ws://127.0.0.1:7879`) speaking a minimal
 * 6-verb Universal Semantic UI Protocol (`observe`, `click`, `type`, `scroll`, `navigate`, `read`).
 *
 * Zero per-browser / per-editor adapter sprawl in C:
 *   - ONE standard Manifest V3 WebExtension (`extensions/rosie-browser-bridge/`) connects
 *     identically from Firefox, Zen, Chrome, Brave, Edge, and Helium.
 *   - Any future Electron app, IDE plugin, or custom tool can speak the exact same 6 verbs.
 *   - Gracefully returns false when no client is connected so Rosie falls back seamlessly
 *     to AT-SPI2 -> PP-OCRv4 -> Vision without breaking anything.
 *
 * Reuses `rosie_ws_*` RFC 6455 framing/handshake + `rosie_sock_*` portable sockets.
 * ZERO GLib / GTK / Wayland dependencies (Linux, Windows, macOS).
 */
#ifndef ROSIE_CORE_CU_BRIDGE_H
#define ROSIE_CORE_CU_BRIDGE_H

#include "core/rosie_cu_scene.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_CU_BRIDGE_DEFAULT_PORT 7879
#define ROSIE_CU_BRIDGE_MAX_CLIENTS  4

typedef struct RosieCuBridge RosieCuBridge;

/* Start localhost-only (`127.0.0.1`) Universal Semantic UI Bridge WebSocket server.
 * Pass `port == 0` to let the OS assign an ephemeral free port (ideal for unit tests).
 * Returns NULL if bind/listen fails.
 */
RosieCuBridge *rosie_cu_bridge_start(uint16_t port);

/* Cleanly stop server thread, disconnect clients, and free all resources. */
void rosie_cu_bridge_stop(RosieCuBridge *b);

/* Actual bound TCP port (useful when started with port == 0). */
uint16_t rosie_cu_bridge_port(const RosieCuBridge *b);

/* True when at least one local Semantic UI Bridge client is currently connected & upgraded. */
bool     rosie_cu_bridge_connected(const RosieCuBridge *b);
uint32_t rosie_cu_bridge_client_count(const RosieCuBridge *b);

/* Verb 1 (`observe`): Fetch live DOM/UI interactive elements, URL, title, and `active_editable`,
 * upserting them directly into `scene_io` with `ROSIE_SRC_BRIDGE` and stable `bridge_elem_id`s.
 */
bool rosie_cu_bridge_observe(RosieCuBridge *b, RosieSceneGraph *scene_io, int timeout_ms);

/* Verb 2 (`click`): Deterministically click element by `bridge_elem_id` (or optional `label_hint`). */
bool rosie_cu_bridge_click(RosieCuBridge *b, uint32_t bridge_elem_id, const char *label_hint, int timeout_ms);

/* Verb 3 (`type`): Deterministically focus + set/type text into `bridge_elem_id` (0 = active element)
 * with optional `submit` (Enter / form submit).
 */
bool rosie_cu_bridge_type(RosieCuBridge *b, uint32_t bridge_elem_id, const char *text,
                          bool submit, int timeout_ms);

/* Verb 4 (`scroll`): Scroll active viewport vertically (`dy > 0` down, `dy < 0` up). */
bool rosie_cu_bridge_scroll(RosieCuBridge *b, int32_t dy, int timeout_ms);

/* Verb 5 (`navigate`): Navigate active tab/view to `url` cleanly without spawning duplicate browsers. */
bool rosie_cu_bridge_navigate(RosieCuBridge *b, const char *url, int timeout_ms);

/* Verb 6 (`read`): Extract clean visible text from the active document/viewport. */
bool rosie_cu_bridge_read_text(RosieCuBridge *b, char *out, size_t out_cap, int timeout_ms);

/* Pure JSON helper (unit-tested directly without sockets!): parse a bridge `observe` response
 * into `scene_io` with `ROSIE_SRC_BRIDGE` nodes, `url`, `title`, and `active_editable`.
 */
bool rosie_cu_bridge_parse_observe_json(const char *json, RosieSceneGraph *scene_io);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_BRIDGE_H */
