/* Pure C17 Universal Chromium DevTools Protocol (CDP) Bridge (`RosieCuCdp`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO external WS/HTTP libraries.
 * Connects directly to any Electron, WebView2, or Chromium app exposing a local
 * `--remote-debugging-port` (VS Code, Discord, Slack, Obsidian, Notion, Spotify, Figma,
 * Edge WebView2 apps — identically on Linux, Windows, and macOS):
 *   1. Discovers active page target via HTTP `GET /json/list` on `127.0.0.1:<port>`
 *   2. Upgrades to `webSocketDebuggerUrl` using Rosie's pure-C17 RFC 6455 engine
 *   3. Executes unified semantic DOM `observe`, `click`, `type`, `scroll`, `navigate`,
 *      `back`, `read` over standard CDP `Runtime.evaluate` + `Page.navigate`
 *   4. Registers into `RosieBridgeRegistry` as `ROSIE_BR_KIND_CDP`
 */
#ifndef ROSIE_CORE_CU_CDP_H
#define ROSIE_CORE_CU_CDP_H

#include "core/rosie_base.h"
#include "core/rosie_cu_bridges.h"
#include "core/rosie_cu_scene.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RosieCuCdp RosieCuCdp;

/* Discover active page target on `127.0.0.1:<port>/json/list` and connect via CDP WebSocket. */
RosieCuCdp *rosie_cu_cdp_connect(uint16_t debug_port, int timeout_ms);
void        rosie_cu_cdp_close(RosieCuCdp *cdp);
bool        rosie_cu_cdp_connected(const RosieCuCdp *cdp);

/* Low-level CDP `Runtime.evaluate` returning string result into `out`. */
bool rosie_cu_cdp_eval(RosieCuCdp *cdp, const char *js_expr,
                       char *out, size_t out_cap, int timeout_ms);

/* Unified semantic verbs matching Rosie Browser Bridge v2! */
bool rosie_cu_cdp_observe(RosieCuCdp *cdp, RosieSceneGraph *scene_io, int timeout_ms);
bool rosie_cu_cdp_click(RosieCuCdp *cdp, uint32_t elem_id, const char *label_hint, int timeout_ms);
bool rosie_cu_cdp_type(RosieCuCdp *cdp, uint32_t elem_id, const char *text, bool submit, int timeout_ms);
bool rosie_cu_cdp_scroll(RosieCuCdp *cdp, int32_t dy, int timeout_ms);
bool rosie_cu_cdp_navigate(RosieCuCdp *cdp, const char *url, int timeout_ms);
bool rosie_cu_cdp_back(RosieCuCdp *cdp, int timeout_ms);
bool rosie_cu_cdp_read_text(RosieCuCdp *cdp, char *out, size_t out_cap, int timeout_ms);

/* Pure JSON helper: parse `webSocketDebuggerUrl` path from `/json/list` HTTP body. */
bool rosie_cu_cdp_parse_ws_path(const char *json_list, char *path_out, size_t path_cap);

/* Register `RosieCuCdp` into `RosieBridgeRegistry` as a `ROSIE_BR_KIND_CDP` provider. */
bool rosie_cu_cdp_attach(RosieBridgeRegistry *reg, RosieCuCdp *cdp, const char *name, int priority);

/* Shared DRY DOM JS helpers reused identically by both Chromium CDP and Firefox WebDriver BiDi. */
const char *rosie_cu_dom_observe_js(void);
const char *rosie_cu_dom_read_js(void);
void        rosie_cu_dom_build_click_js(RosieStr *out, uint32_t elem_id, const char *label_hint);
void        rosie_cu_dom_build_type_js(RosieStr *out, uint32_t elem_id, const char *text, bool submit);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_CDP_H */
