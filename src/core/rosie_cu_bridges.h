/* Pure C17 Unified Multi-Bridge Provider Registry (`RosieBridgeRegistry`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO Win32 dependencies.
 * Unifies EVERY semantic integration behind ONE clean protocol contract so RosieAgent
 * and RosieChat never hardcode per-app adapters:
 *   - Browser Bridge v2 (MV3 WebExtension -> Firefox/Chrome/Brave/Edge/Helium)
 *   - Universal PTY / Terminal Bridge (POSIX PTY / Win32 ConPTY + OSC 133 + Job Watcher)
 *   - Thin IDE Bridge (VS Code / Cursor / Windsurf / VSCodium / Antigravity / Neovim)
 *   - Universal CDP Bridge (Electron / WebView2 / Chromium remote debugging)
 *   - Actionable Native OS A11y Bridge (Linux AT-SPI2 / Windows UIA + COM)
 *   - Native MCP Client Bridge (JSON-RPC 2.0 stdio -> thousands of external tools)
 */
#ifndef ROSIE_CORE_CU_BRIDGES_H
#define ROSIE_CORE_CU_BRIDGES_H

#include "core/rosie_cu_bridge.h"
#include "core/rosie_cu_scene.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_BRIDGES_MAX_PROVIDERS 16

typedef enum {
    ROSIE_BR_KIND_UNKNOWN = 0,
    ROSIE_BR_KIND_MCP,      /* External MCP servers (typed tools & APIs) */
    ROSIE_BR_KIND_IDE,      /* Editor/IDE bridge (files, LSP diagnostics, tasks) */
    ROSIE_BR_KIND_PTY,      /* Universal PTY/ConPTY terminal & CLI wrapper */
    ROSIE_BR_KIND_BROWSER,  /* MV3 Browser Bridge v2 (DOM / Shadow DOM / iframes) */
    ROSIE_BR_KIND_CDP,      /* Chromium DevTools Protocol (Electron / WebView2) */
    ROSIE_BR_KIND_A11Y,     /* Actionable OS Accessibility (AT-SPI2 / Win32 UIA) */
    ROSIE_BR_KIND_WATCHER   /* Background process / log / event supervisor */
} RosieBridgeKind;

enum {
    ROSIE_BR_CAP_OBSERVE    = (1u << 0), /* populates RosieSceneGraph */
    ROSIE_BR_CAP_ACT        = (1u << 1), /* click / type / scroll / navigate / back */
    ROSIE_BR_CAP_READ       = (1u << 2), /* lossless text / diagnostics read */
    ROSIE_BR_CAP_TOOLS      = (1u << 3), /* exposes named structured tools (MCP/PTY/IDE) */
    ROSIE_BR_CAP_EVENTS     = (1u << 4), /* emits async lifecycle events (0% GPU polling) */
    ROSIE_BR_CAP_BACKGROUND = (1u << 5)  /* operates without stealing focus or cursor */
};

typedef enum {
    ROSIE_BR_EV_NONE = 0,
    ROSIE_BR_EV_CMD_DONE,      /* PTY/OSC-133 command finished with exit_code */
    ROSIE_BR_EV_PROCESS_EXIT,  /* Watched process / job exited */
    ROSIE_BR_EV_PROMPT_READY,  /* Interactive CLI/REPL settled back at prompt */
    ROSIE_BR_EV_ERROR_DETECTED,/* Diagnostic / stderr error pattern detected */
    ROSIE_BR_EV_CUSTOM
} RosieBridgeEventKind;

typedef struct {
    RosieBridgeEventKind kind;
    RosieBridgeKind      source_kind;
    char                 provider[48];
    char                 session[64];
    int                  exit_code;
    char                 summary[256];
    uint64_t             ts_us;
} RosieBridgeEvent;

/* Unified provider vtable implemented by every bridge (all hooks optional / NULL-safe). */
typedef struct {
    const char     *name;
    RosieBridgeKind kind;
    uint32_t        caps;
    int             priority; /* higher = preferred when multiple providers match */
    void           *ctx;

    bool (*is_ready)(void *ctx);
    bool (*observe)(void *ctx, RosieSceneGraph *scene_io, int timeout_ms);
    bool (*read_text)(void *ctx, char *out, size_t out_cap, int timeout_ms);
    bool (*act)(void *ctx, const char *op, uint32_t elem_id,
                const char *arg1, const char *arg2, bool submit,
                char *out, size_t out_cap, int timeout_ms);
    size_t (*format_tools)(void *ctx, char *out, size_t out_cap);
    bool (*call_tool)(void *ctx, const char *tool_name, const char *args_json,
                      char *out, size_t out_cap, int timeout_ms);
    bool (*poll_event)(void *ctx, RosieBridgeEvent *ev_out);
} RosieBridgeProvider;

typedef struct {
    RosieBridgeProvider providers[ROSIE_BRIDGES_MAX_PROVIDERS];
    uint32_t            count;
} RosieBridgeRegistry;

const char *rosie_bridge_kind_name(RosieBridgeKind kind);

void rosie_bridges_init(RosieBridgeRegistry *reg);
bool rosie_bridges_register(RosieBridgeRegistry *reg, const RosieBridgeProvider *prov);
bool rosie_bridges_unregister(RosieBridgeRegistry *reg, const char *name);

/* Count active/ready providers (or providers matching `kind` if != ROSIE_BR_KIND_UNKNOWN). */
uint32_t rosie_bridges_ready_count(const RosieBridgeRegistry *reg, RosieBridgeKind kind);

/* Observe the highest-priority ready OBSERVE provider into `scene_io`. */
bool rosie_bridges_observe(RosieBridgeRegistry *reg, RosieSceneGraph *scene_io, int timeout_ms);

/* Lossless text/diagnostics read from highest-priority ready READ provider (or specific kind). */
bool rosie_bridges_read(RosieBridgeRegistry *reg, RosieBridgeKind preferred_kind,
                        char *out, size_t out_cap, int timeout_ms);

/* Dispatch a semantic UI action (`click`, `type`, `scroll`, `navigate`, `back`, `wait`) to the
 * highest-priority ready ACT provider (falling through if a provider declines). */
bool rosie_bridges_act(RosieBridgeRegistry *reg, RosieBridgeKind preferred_kind,
                       const char *op, uint32_t elem_id,
                       const char *arg1, const char *arg2, bool submit,
                       char *out, size_t out_cap, int timeout_ms);

/* Format a compact, token-budgeted catalog of all tools exposed by ready TOOLS providers.
 * Returns number of bytes written (0 when no tools are registered/ready). */
size_t rosie_bridges_format_tools(const RosieBridgeRegistry *reg, char *out, size_t out_cap);

/* Invoke a named tool across registered TOOLS providers (supports exact `tool` or `provider.tool`). */
bool rosie_bridges_call_tool(RosieBridgeRegistry *reg, const char *tool_name,
                             const char *args_json, char *out, size_t out_cap, int timeout_ms);

/* Non-blocking poll for any pending background bridge event (OSC-133 finish, job exit, error). */
bool rosie_bridges_poll_event(RosieBridgeRegistry *reg, RosieBridgeEvent *ev_out);

/* Human-readable multi-line status summary for `rosie agent bridges` CLI & diagnostics. */
size_t rosie_bridges_format_status(const RosieBridgeRegistry *reg, char *out, size_t out_cap);

/* Built-in adapter: register an existing `RosieCuBridge` (Browser/IDE WebSocket v2) into `reg`. */
bool rosie_bridges_attach_ws_bridge(RosieBridgeRegistry *reg, RosieCuBridge *bridge,
                                    const char *name, RosieBridgeKind kind, int priority);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_BRIDGES_H */
