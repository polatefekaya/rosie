/* Pure C17 Universal Local Semantic UI Bridge (`RosieCuBridge`).
 *
 * ONE localhost RFC 6455 JSON WebSocket server (`ws://127.0.0.1:7879`) speaking a minimal
 * 9-verb Universal Semantic UI Protocol v2 (`observe`, `click`, `type`, `scroll`,
 * `navigate`, `read`, `back`, `wait`, `fill_form`).
 *
 * Zero per-browser / per-editor adapter sprawl in C:
 *   - ONE standard Manifest V3 WebExtension (`extensions/rosie-browser-bridge/`) connects
 *     identically from Firefox, Zen, Chrome, Brave, Edge, and Helium (including Shadow DOM
 *     and same-origin iframes).
 *   - Any future Electron app, IDE plugin, or custom tool can speak the exact same verbs.
 *   - Gracefully returns false when no client is connected so Rosie falls back seamlessly
 *     to AT-SPI2 -> PP-OCRv4 -> Vision without breaking anything.
 *
 * Reuses `rosie_ws_*` RFC 6455 framing/handshake + `rosie_sock_*` portable sockets.
 * ZERO GLib / GTK / Wayland dependencies (Linux, Windows, macOS).
 */
#ifndef ROSIE_CORE_CU_BRIDGE_H
#define ROSIE_CORE_CU_BRIDGE_H

#include "core/rosie_cu_scene.h"
#include "core/rosie_workflow_anchor.h"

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

/* Copy the bridge's active 64-char lowercase hex auth token into `out_hex`.
 * Returns false if `b` is NULL or no token is initialized. */
bool rosie_cu_bridge_get_token(const RosieCuBridge *b, char out_hex[65]);

/* Resolve default path for the 0600 bridge auth token file (`<data_dir>/rosie/bridge.token`,
 * or `ROSIE_BRIDGE_TOKEN_PATH` if set). Caller frees with free(). */
char *rosie_cu_bridge_default_token_path(void);

/* Configure an explicit comma-separated allowlist of pinned extension origins
 * (e.g. "moz-extension://<uuid>,chrome-extension://<32-char-id>").
 * Pass NULL or "" to clear the override and restore default origin rules. */
bool rosie_cu_bridge_set_allowed_origins(RosieCuBridge *b, const char *csv_origins);

/* True when at least one authenticated local Semantic UI Bridge client is connected. */
bool     rosie_cu_bridge_connected(const RosieCuBridge *b);
uint32_t rosie_cu_bridge_client_count(const RosieCuBridge *b);

/* Query the host application token reported by the active bridge client (e.g. "firefox",
 * "chromium", "vscode"). Returns false if none is connected or no host was advertised. */
bool rosie_cu_bridge_active_host(const RosieCuBridge *b, char *out, size_t out_cap);

/* Universal window-identity correlation guard: returns true if a bridge `observe` payload
 * (`bridge_host`, `bridge_title`, `bridge_url`) matches the currently focused OS window
 * (`win_app_id`, `win_title`). Prevents cross-app scene poisoning when another browser or app
 * is focused. Returns true when OS window metadata is empty (e.g. headless/unit tests). */
bool rosie_cu_bridge_matches_window(const char *win_app_id,
                                    const char *win_title,
                                    const char *bridge_host,
                                    const char *bridge_title,
                                    const char *bridge_url);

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

/* Verb 7 (`back`): Navigate active tab/view back in session history (deterministic drift recovery). */
bool rosie_cu_bridge_back(RosieCuBridge *b, int timeout_ms);

/* Verb 8 (`wait`): Wait via MutationObserver until `needle` appears in visible DOM (or DOM settles if empty). */
bool rosie_cu_bridge_wait_text(RosieCuBridge *b, const char *needle, int timeout_ms);

/* Verb 9 (`fill_form`): Atomically fill N form fields + optional submit click in ONE RPC round-trip. */
typedef struct {
    uint32_t    elem_id;
    const char *label;
    const char *text;
} RosieBridgeFormField;

bool rosie_cu_bridge_fill_form(RosieCuBridge *b,
                               const RosieBridgeFormField *fields, size_t n_fields,
                               uint32_t submit_elem_id, const char *submit_label,
                               int timeout_ms);

/* Verb 10 (`switch_tab`): Focus an existing browser tab by 1-based index, title, or URL substring. */
bool rosie_cu_bridge_switch_tab(RosieCuBridge *b, const char *query, int timeout_ms);

/* Verb 11 (`new_tab`): Open a new browser tab (optionally navigating to `url`). */
bool rosie_cu_bridge_new_tab(RosieCuBridge *b, const char *url, int timeout_ms);

/* Verb 12 (`close_tab`): Close the active browser tab (or tab matching `query`). */
bool rosie_cu_bridge_close_tab(RosieCuBridge *b, const char *query, int timeout_ms);

/* ---------- Protocol v3: Silent Background Browser Lane & Semantic Anchor Picker ---------- */

/* Open or reuse a background browser tab WITHOUT activating or stealing window focus!
 * Writes the browser's numeric `tab_id` into `*tab_id_out` (> 0). */
bool rosie_cu_bridge_bg_tab(RosieCuBridge *b, const char *url, bool reuse,
                            int32_t *tab_id_out, int timeout_ms);

/* Observe a specific background `tab_id` (0 = active tab) into `scene_io` without focusing it. */
bool rosie_cu_bridge_observe_tab(RosieCuBridge *b, int32_t tab_id,
                                 RosieSceneGraph *scene_io, int timeout_ms);

/* Click an element resolved by `RosieSemanticAnchor` inside `tab_id` (0 = active tab). */
bool rosie_cu_bridge_anchor_click(RosieCuBridge *b, int32_t tab_id,
                                  const RosieSemanticAnchor *anchor, int timeout_ms);

/* Focus and set/type text into an element resolved by `RosieSemanticAnchor` in `tab_id`. */
bool rosie_cu_bridge_anchor_type(RosieCuBridge *b, int32_t tab_id,
                                 const RosieSemanticAnchor *anchor,
                                 const char *text, bool submit, int timeout_ms);

/* Dispatch a semantic keyboard key/combo (e.g. "Enter", "Escape", "Ctrl+Enter") in `tab_id`. */
bool rosie_cu_bridge_anchor_key(RosieCuBridge *b, int32_t tab_id,
                                const RosieSemanticAnchor *anchor_opt,
                                const char *key, int timeout_ms);

/* Extract visible text directly from the element matched by `anchor` (or main page if NULL). */
bool rosie_cu_bridge_anchor_extract(RosieCuBridge *b, int32_t tab_id,
                                    const RosieSemanticAnchor *anchor_opt,
                                    char *out, size_t out_cap, int timeout_ms);

/* Scroll `tab_id` vertically (`dy > 0` down, `dy < 0` up) without focusing the tab. */
bool rosie_cu_bridge_scroll_tab(RosieCuBridge *b, int32_t tab_id, int32_t dy, int timeout_ms);

/* Navigate a specific background `tab_id` to `url` without focusing the tab. */
bool rosie_cu_bridge_navigate_tab(RosieCuBridge *b, int32_t tab_id, const char *url, int timeout_ms);

/* Close a specific background `tab_id` cleanly (RAII tab handle cleanup). */
bool rosie_cu_bridge_close_tab_id(RosieCuBridge *b, int32_t tab_id, int timeout_ms);

/* Wait via MutationObserver on `tab_id` until `needle_opt` appears (if non-empty) OR DOM stays
 * quiet for `quiet_ms` (e.g. waiting for streaming LLM replies to finish!). */
bool rosie_cu_bridge_wait_calm(RosieCuBridge *b, int32_t tab_id,
                               const char *needle_opt, int quiet_ms, int timeout_ms);

/* Activate the Wild-Rose in-page "Show Me" element picker inside the active browser tab.
 * Blocks until the user clicks an element (populating `anchor_out` & optional `page_url_out`)
 * or presses Escape / times out (returns false). */
bool rosie_cu_bridge_pick_element(RosieCuBridge *b, const char *prompt,
                                  RosieSemanticAnchor *anchor_out,
                                  char *page_url_out, size_t url_cap,
                                  int timeout_ms);

/* Pure JSON helper (unit-tested directly without sockets!): parse a semantic anchor object. */
bool rosie_cu_bridge_parse_anchor_json(const char *json, RosieSemanticAnchor *out);

/* Pure JSON helper (unit-tested directly without sockets!): parse a bridge `observe` response
 * into `scene_io` with `ROSIE_SRC_BRIDGE` nodes, `url`, `title`, `tabs[]`, `page_restricted`,
 * and `active_editable`.
 */
bool rosie_cu_bridge_parse_observe_json(const char *json, RosieSceneGraph *scene_io);

/* Native Messaging stdio <-> local ws://127.0.0.1:<port>/bridge proxy.
 * Allows Firefox (162+ HTTPS-First / Mixed-Content strict) and Chromium MV3 extensions to
 * connect via `browser.runtime.connectNative("rosie_bridge")` with zero TLS/cert friction.
 * Returns 0 on clean EOF from browser.
 */
int rosie_cu_bridge_run_stdio_proxy(uint16_t port);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_BRIDGE_H */
