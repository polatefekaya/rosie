/* Pure C17 Unified Multi-Bridge Provider Registry Implementation (`RosieBridgeRegistry`). */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_cu_bridges.h"
#include "core/rosie_base.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *rosie_bridge_kind_name(RosieBridgeKind kind) {
    switch (kind) {
        case ROSIE_BR_KIND_MCP:     return "mcp";
        case ROSIE_BR_KIND_IDE:     return "ide";
        case ROSIE_BR_KIND_PTY:     return "pty";
        case ROSIE_BR_KIND_BROWSER: return "browser";
        case ROSIE_BR_KIND_CDP:     return "cdp";
        case ROSIE_BR_KIND_A11Y:    return "a11y";
        case ROSIE_BR_KIND_WATCHER: return "watcher";
        case ROSIE_BR_KIND_UNKNOWN:
        default:                    return "unknown";
    }
}

void rosie_bridges_init(RosieBridgeRegistry *reg) {
    if (!reg) return;
    memset(reg, 0, sizeof(*reg));
}

bool rosie_bridges_register(RosieBridgeRegistry *reg, const RosieBridgeProvider *prov) {
    if (!reg || !prov || !prov->name || !*prov->name) return false;

    /* Replace in-place if same provider name is re-registered */
    for (uint32_t i = 0u; i < reg->count; i++) {
        if (strcmp(reg->providers[i].name, prov->name) == 0) {
            reg->providers[i] = *prov;
            goto sort_pri;
        }
    }
    if (reg->count >= ROSIE_BRIDGES_MAX_PROVIDERS) return false;
    reg->providers[reg->count++] = *prov;

sort_pri:
    /* Stable insertion sort descending by priority (max 16 elements -> < 1 us) */
    for (uint32_t i = 1u; i < reg->count; i++) {
        RosieBridgeProvider key = reg->providers[i];
        uint32_t j = i;
        while (j > 0u && reg->providers[j - 1u].priority < key.priority) {
            reg->providers[j] = reg->providers[j - 1u];
            j--;
        }
        reg->providers[j] = key;
    }
    return true;
}

bool rosie_bridges_unregister(RosieBridgeRegistry *reg, const char *name) {
    if (!reg || !name || !*name) return false;
    for (uint32_t i = 0u; i < reg->count; i++) {
        if (strcmp(reg->providers[i].name, name) == 0) {
            if (i + 1u < reg->count) {
                memmove(&reg->providers[i], &reg->providers[i + 1u],
                        (reg->count - i - 1u) * sizeof(RosieBridgeProvider));
            }
            reg->count--;
            return true;
        }
    }
    return false;
}

static bool prov_ready(const RosieBridgeProvider *p) {
    return p && (!p->is_ready || p->is_ready(p->ctx));
}

uint32_t rosie_bridges_ready_count(const RosieBridgeRegistry *reg, RosieBridgeKind kind) {
    if (!reg) return 0u;
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < reg->count; i++) {
        const RosieBridgeProvider *p = &reg->providers[i];
        if (kind != ROSIE_BR_KIND_UNKNOWN && p->kind != kind) continue;
        if (prov_ready(p)) n++;
    }
    return n;
}

bool rosie_bridges_observe(RosieBridgeRegistry *reg, RosieSceneGraph *scene_io, int timeout_ms) {
    if (!reg || !scene_io) return false;
    for (uint32_t i = 0u; i < reg->count; i++) {
        RosieBridgeProvider *p = &reg->providers[i];
        if (!(p->caps & ROSIE_BR_CAP_OBSERVE) || !p->observe) continue;
        if (!prov_ready(p)) continue;
        if (p->observe(p->ctx, scene_io, timeout_ms)) return true;
    }
    return false;
}

bool rosie_bridges_read(RosieBridgeRegistry *reg, RosieBridgeKind preferred_kind,
                        char *out, size_t out_cap, int timeout_ms) {
    if (!reg || !out || out_cap == 0u) return false;
    out[0] = '\0';
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 0 && preferred_kind == ROSIE_BR_KIND_UNKNOWN) continue;
        for (uint32_t i = 0u; i < reg->count; i++) {
            RosieBridgeProvider *p = &reg->providers[i];
            if (!(p->caps & ROSIE_BR_CAP_READ) || !p->read_text) continue;
            if (pass == 0 && p->kind != preferred_kind) continue;
            if (pass == 1 && preferred_kind != ROSIE_BR_KIND_UNKNOWN && p->kind == preferred_kind) continue;
            if (!prov_ready(p)) continue;
            if (p->read_text(p->ctx, out, out_cap, timeout_ms) && out[0]) return true;
        }
    }
    return false;
}

bool rosie_bridges_act(RosieBridgeRegistry *reg, RosieBridgeKind preferred_kind,
                       const char *op, uint32_t elem_id,
                       const char *arg1, const char *arg2, bool submit,
                       char *out, size_t out_cap, int timeout_ms) {
    if (!reg || !op || !*op) return false;
    if (out && out_cap > 0u) out[0] = '\0';
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 0 && preferred_kind == ROSIE_BR_KIND_UNKNOWN) continue;
        for (uint32_t i = 0u; i < reg->count; i++) {
            RosieBridgeProvider *p = &reg->providers[i];
            if (!(p->caps & ROSIE_BR_CAP_ACT) || !p->act) continue;
            if (pass == 0 && p->kind != preferred_kind) continue;
            if (pass == 1 && preferred_kind != ROSIE_BR_KIND_UNKNOWN && p->kind == preferred_kind) continue;
            if (!prov_ready(p)) continue;
            if (p->act(p->ctx, op, elem_id, arg1, arg2, submit, out, out_cap, timeout_ms)) {
                return true;
            }
        }
    }
    return false;
}

size_t rosie_bridges_format_tools(const RosieBridgeRegistry *reg, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!reg || reg->count == 0u) return 0u;

    RosieStr s;
    rosie_str_init(&s, out_cap < 1024u ? out_cap : 1024u);
    for (uint32_t i = 0u; i < reg->count; i++) {
        const RosieBridgeProvider *p = &reg->providers[i];
        if (!(p->caps & ROSIE_BR_CAP_TOOLS) || !p->format_tools) continue;
        if (!prov_ready(p)) continue;
        char chunk[768] = "";
        size_t n = p->format_tools(p->ctx, chunk, sizeof(chunk));
        if (n > 0u && chunk[0]) {
            if (s.len + n + 4u >= out_cap) break;
            rosie_str_append(&s, chunk);
            if (chunk[n - 1u] != '\n') rosie_str_append_char(&s, '\n');
        }
    }
    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    size_t written = strlen(out);
    rosie_str_clear(&s);
    return written;
}

bool rosie_bridges_call_tool(RosieBridgeRegistry *reg, const char *tool_name,
                             const char *args_json, char *out, size_t out_cap, int timeout_ms) {
    if (!reg || !tool_name || !*tool_name || !out || out_cap == 0u) return false;
    out[0] = '\0';

    /* Optional `provider.tool` explicit prefix routing */
    const char *dot = strchr(tool_name, '.');
    char pfx[48] = "";
    const char *bare_tool = tool_name;
    if (dot && (size_t)(dot - tool_name) < sizeof(pfx)) {
        memcpy(pfx, tool_name, (size_t)(dot - tool_name));
        pfx[dot - tool_name] = '\0';
        bare_tool = dot + 1;
    }

    for (uint32_t i = 0u; i < reg->count; i++) {
        RosieBridgeProvider *p = &reg->providers[i];
        if (!(p->caps & ROSIE_BR_CAP_TOOLS) || !p->call_tool) continue;
        if (!prov_ready(p)) continue;
        if (pfx[0] && !rosie_str_ieq(p->name, pfx)) continue;
        if (p->call_tool(p->ctx, pfx[0] ? bare_tool : tool_name,
                         (args_json && *args_json) ? args_json : "{}",
                         out, out_cap, timeout_ms)) {
            return true;
        }
    }
    /* Fallback: if prefix wasn't a provider name (e.g. MCP tool named `git.status`), try full name */
    if (pfx[0]) {
        for (uint32_t i = 0u; i < reg->count; i++) {
            RosieBridgeProvider *p = &reg->providers[i];
            if (!(p->caps & ROSIE_BR_CAP_TOOLS) || !p->call_tool) continue;
            if (!prov_ready(p)) continue;
            if (p->call_tool(p->ctx, tool_name, (args_json && *args_json) ? args_json : "{}",
                             out, out_cap, timeout_ms)) {
                return true;
            }
        }
    }
    return false;
}

bool rosie_bridges_poll_event(RosieBridgeRegistry *reg, RosieBridgeEvent *ev_out) {
    if (!reg || !ev_out) return false;
    memset(ev_out, 0, sizeof(*ev_out));
    for (uint32_t i = 0u; i < reg->count; i++) {
        RosieBridgeProvider *p = &reg->providers[i];
        if (!(p->caps & ROSIE_BR_CAP_EVENTS) || !p->poll_event) continue;
        if (p->poll_event(p->ctx, ev_out) && ev_out->kind != ROSIE_BR_EV_NONE) {
            if (!ev_out->provider[0]) rosie_strlcpy(ev_out->provider, p->name, sizeof(ev_out->provider));
            if (ev_out->source_kind == ROSIE_BR_KIND_UNKNOWN) ev_out->source_kind = p->kind;
            return true;
        }
    }
    return false;
}

size_t rosie_bridges_format_status(const RosieBridgeRegistry *reg, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!reg || reg->count == 0u) {
        rosie_strlcpy(out, "No bridges registered.\n", out_cap);
        return strlen(out);
    }

    RosieStr s;
    rosie_str_init(&s, 1024u);
    rosie_str_append_fmt(&s, "Rosie Universal Bridges (%u registered, %u ready):\n",
                         reg->count, rosie_bridges_ready_count(reg, ROSIE_BR_KIND_UNKNOWN));
    for (uint32_t i = 0u; i < reg->count; i++) {
        const RosieBridgeProvider *p = &reg->providers[i];
        bool rdy = prov_ready(p);
        rosie_str_append_fmt(&s, "  [%s] %-16s kind=%-7s pri=%2d caps=%s%s%s%s%s%s\n",
                             rdy ? "READY" : "IDLE ",
                             p->name,
                             rosie_bridge_kind_name(p->kind),
                             p->priority,
                             (p->caps & ROSIE_BR_CAP_OBSERVE)    ? "obs " : "",
                             (p->caps & ROSIE_BR_CAP_ACT)        ? "act " : "",
                             (p->caps & ROSIE_BR_CAP_READ)       ? "read " : "",
                             (p->caps & ROSIE_BR_CAP_TOOLS)      ? "tools " : "",
                             (p->caps & ROSIE_BR_CAP_EVENTS)     ? "events " : "",
                             (p->caps & ROSIE_BR_CAP_BACKGROUND) ? "bg" : "");
    }
    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    size_t written = strlen(out);
    rosie_str_clear(&s);
    return written;
}

/* ---------- Built-In Adapter for Existing WebSocket Semantic Bridge v2 ---------- */

static bool ws_br_is_ready(void *ctx) {
    return rosie_cu_bridge_connected((const RosieCuBridge *)ctx);
}

static bool ws_br_observe(void *ctx, RosieSceneGraph *scene_io, int timeout_ms) {
    return rosie_cu_bridge_observe((RosieCuBridge *)ctx, scene_io, timeout_ms);
}

static bool ws_br_read(void *ctx, char *out, size_t out_cap, int timeout_ms) {
    return rosie_cu_bridge_read_text((RosieCuBridge *)ctx, out, out_cap, timeout_ms);
}

static bool ws_br_act(void *ctx, const char *op, uint32_t elem_id,
                      const char *arg1, const char *arg2, bool submit,
                      char *out, size_t out_cap, int timeout_ms) {
    (void)arg2; (void)out; (void)out_cap;
    RosieCuBridge *b = (RosieCuBridge *)ctx;
    if (rosie_str_ieq(op, "click"))    return rosie_cu_bridge_click(b, elem_id, arg1, timeout_ms);
    if (rosie_str_ieq(op, "type"))     return rosie_cu_bridge_type(b, elem_id, arg1, submit, timeout_ms);
    if (rosie_str_ieq(op, "scroll"))   return rosie_cu_bridge_scroll(b, arg1 ? atoi(arg1) : 3, timeout_ms);
    if (rosie_str_ieq(op, "navigate")) return rosie_cu_bridge_navigate(b, arg1, timeout_ms);
    if (rosie_str_ieq(op, "back"))     return rosie_cu_bridge_back(b, timeout_ms);
    if (rosie_str_ieq(op, "wait"))     return rosie_cu_bridge_wait_text(b, arg1, timeout_ms);
    return false;
}

bool rosie_bridges_attach_ws_bridge(RosieBridgeRegistry *reg, RosieCuBridge *bridge,
                                    const char *name, RosieBridgeKind kind, int priority) {
    if (!reg || !bridge) return false;
    RosieBridgeProvider prov;
    memset(&prov, 0, sizeof(prov));
    prov.name      = (name && *name) ? name : "ws-bridge";
    prov.kind      = (kind != ROSIE_BR_KIND_UNKNOWN) ? kind : ROSIE_BR_KIND_BROWSER;
    prov.caps      = ROSIE_BR_CAP_OBSERVE | ROSIE_BR_CAP_ACT | ROSIE_BR_CAP_READ | ROSIE_BR_CAP_BACKGROUND;
    prov.priority  = priority;
    prov.ctx       = bridge;
    prov.is_ready  = ws_br_is_ready;
    prov.observe   = ws_br_observe;
    prov.read_text = ws_br_read;
    prov.act       = ws_br_act;
    return rosie_bridges_register(reg, &prov);
}
