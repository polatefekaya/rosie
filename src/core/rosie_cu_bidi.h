/* Pure C17 W3C WebDriver BiDi Browser Bridge (`RosieCuBidi`) — Native Firefox / Zen / LibreWolf.
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO geckodriver / ZERO extensions required!
 * Connects directly to Firefox's built-in Remote Agent (`firefox --remote-debugging-port=<port>`)
 * over pure RFC 6455 WebSocket (`ws://127.0.0.1:<port>/session`):
 *   1. `session.new` -> `browsingContext.getTree` (or `browsingContext.create` tab)
 *   2. Executes unified semantic DOM `observe`, `click`, `type`, `scroll`, `navigate`,
 *      `back`, `read` via W3C `script.evaluate`, `browsingContext.navigate`, `traverseHistory`
 *   3. Reuses the exact shared DOM JS helpers from `rosie_cu_cdp.h` (DRY)
 *   4. Registers cleanly into `RosieBridgeRegistry`
 */
#ifndef ROSIE_CORE_CU_BIDI_H
#define ROSIE_CORE_CU_BIDI_H

#include "core/rosie_cu_bridges.h"
#include "core/rosie_cu_scene.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RosieCuBidi RosieCuBidi;

/* Connect to a W3C WebDriver BiDi endpoint on `127.0.0.1:<debug_port>/session`. */
RosieCuBidi *rosie_cu_bidi_connect(uint16_t debug_port, int timeout_ms);
void         rosie_cu_bidi_close(RosieCuBidi *bidi);
bool         rosie_cu_bidi_connected(const RosieCuBidi *bidi);
const char  *rosie_cu_bidi_context_id(const RosieCuBidi *bidi);

/* Low-level W3C `script.evaluate` returning string result into `out`. */
bool rosie_cu_bidi_eval(RosieCuBidi *bidi, const char *js_expr,
                        char *out, size_t out_cap, int timeout_ms);

/* Unified semantic verbs matching Rosie Browser Bridge & CDP! */
bool rosie_cu_bidi_observe(RosieCuBidi *bidi, RosieSceneGraph *scene_io, int timeout_ms);
bool rosie_cu_bidi_click(RosieCuBidi *bidi, uint32_t elem_id, const char *label_hint, int timeout_ms);
bool rosie_cu_bidi_type(RosieCuBidi *bidi, uint32_t elem_id, const char *text, bool submit, int timeout_ms);
bool rosie_cu_bidi_scroll(RosieCuBidi *bidi, int32_t dy, int timeout_ms);
bool rosie_cu_bidi_navigate(RosieCuBidi *bidi, const char *url, int timeout_ms);
bool rosie_cu_bidi_back(RosieCuBidi *bidi, int timeout_ms);
bool rosie_cu_bidi_read_text(RosieCuBidi *bidi, char *out, size_t out_cap, int timeout_ms);

/* Pure JSON parsers for unit testing & fuzzing (no network required). */
bool rosie_cu_bidi_parse_context_id(const char *json, char *ctx_out, size_t ctx_cap);
bool rosie_cu_bidi_extract_eval_value(const char *resp_json, char *out, size_t cap);

/* Register `RosieCuBidi` into `RosieBridgeRegistry`. */
bool rosie_cu_bidi_attach(RosieBridgeRegistry *reg, RosieCuBidi *bidi, const char *name, int priority);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_BIDI_H */
