/* Pure C17 Unified RosieActionBus & 4-Way Deterministic Intent Router (`src/core/rosie_action_bus.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO OS-only headers.
 * Single unified execution spine tying together:
 *   - M63: Security-first RBAC, Rule-of-Two taint tracking & SHA-256 hash-chained audit log
 *   - M64: Decoupled Session-Owner + Turn-Speaker identity & co-presence ceiling
 *   - M65: Portable 3-Layer OS Actions/Deep-Links, Scoped Chat Store & Personal File Vault RAG
 *   - M20/M52: Existing Multi-Bridge Registry (Browser/IDE/PTY/MCP) & YAML Workflow Store
 *   - M67: Zero-Bloat Local IoT Hub (MQTT 3.1.1 / Home Assistant)
 *
 * Every entry point (Voice Chat, Desktop Agent, YAML Workflow, Mobile VWP1.2, CLI) dispatches
 * through this ONE bus so security checks, audit logging, and fastest-reliable-first routing
 * can NEVER be bypassed or duplicated.
 */
#ifndef ROSIE_CORE_ACTION_BUS_H
#define ROSIE_CORE_ACTION_BUS_H

#include "core/rosie_authz.h"
#include "core/rosie_base.h"
#include "core/rosie_chat_store.h"
#include "core/rosie_cu_bridges.h"
#include "core/rosie_iot.h"
#include "core/rosie_os_actions.h"
#include "core/rosie_os_control.h"
#include "core/rosie_vault_rag.h"
#include "core/rosie_workflow.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- 1. Deterministic 4-Way Intent Router ---------- */

typedef enum {
    ROSIE_ROUTE_CHAT = 0,      /* Conversational / general / past-chat answer */
    ROSIE_ROUTE_FAST_PATH,     /* Direct single-step OS/DeepLink/Vault/IoT verb (<50 ms, 0 Vision!) */
    ROSIE_ROUTE_WORKFLOW,      /* Matched saved deterministic YAML workflow trigger */
    ROSIE_ROUTE_AGENT          /* Multi-step interactive GUI / web / complex goal */
} RosieRouteKind;

typedef struct {
    RosieRouteKind kind;
    char           verb[48];       /* Populated for FAST_PATH (e.g. "os.deep_link", "vault.search") */
    char           arg1[256];      /* Primary extracted argument (e.g. "settings.bluetooth") */
    char           arg2[256];      /* Secondary argument (e.g. destination path or action) */
    char           wf_slug[64];    /* Matched workflow slug when kind == ROSIE_ROUTE_WORKFLOW */
    char           reason[96];
} RosieRouteDecision;

/* ---------- 2. Unified Action Request & Result ---------- */

typedef struct {
    char        verb[48];          /* "os.fs_copy", "os.fs_move", "os.fs_list", "os.fs_mkdir",
                                    * "os.fs_delete", "os.open_file", "os.open_terminal",
                                    * "os.run_argv", "os.deep_link", "sys.<domain>.<action>",
                                    * "vault.search", "chat.search", "chat.remember",
                                    * "chat.forget", "iot.execute", "bridge.tool" */
    char        arg1[512];         /* src / path / dir / semantic_id / query / device / tool_name */
    char        arg2[512];         /* dst / cmd / value / action / args_json */
    char        room[48];          /* Optional satellite/client room for IoT resolution */
    const char *const *argv;       /* Optional explicit argv[] for os.run_argv / os.open_terminal */
    size_t      argc;
    bool        flag_bool;         /* overwrite (copy/move), to_trash (delete), keep_open (term) */
    RosieScope  scope;             /* PRIVATE or EVERYONE (for chat.remember / chat.forget) */
    int         timeout_ms;        /* 0 -> sensible default */
} RosieActionReq;

typedef struct {
    bool               ok;
    RosieAuthzDecision authz;
    bool               needs_vision_fallback;
    char               layer[16];     /* "L1-OS", "L1-Vault", "L1-Chat", "L1-IoT", "L2-DeepLink", "L3-Bridge" */
    char               output[2048];
    char               error[256];
} RosieActionRes;

/* ---------- 3. Unified Action Bus Handle ---------- */

typedef struct {
    RosieOsActions       *os_actions;     /* Optional L1/L2 portable OS actions */
    RosieOsControl       *os_ctrl;        /* Optional L1 universal 10-domain OS control plane (M78) */
    RosieChatStore       *chat_store;     /* Optional L1 scoped chat & memory store */
    const RosieEmbedder  *embedder;       /* Optional 0-VRAM ONNX RAG embedder */
    const uint8_t        *vault_enc_key;  /* Optional 32B AES-256-GCM key for .enc vault files */
    RosieBridgeRegistry  *bridges;        /* Optional L3 Browser/IDE/PTY/MCP bridge registry */
    RosieWorkflowStore   *workflows;      /* Optional deterministic YAML workflow store */
    RosieIotHub          *iot;            /* Optional L1 zero-bloat local IoT hub */
    char                  audit_path[512];/* Optional SHA-256 hash-chained audit.jsonl path */
} RosieActionBus;

void rosie_action_bus_init(RosieActionBus *bus);

/* Deterministic 4-way router: given a natural utterance, picks WORKFLOW > FAST_PATH > AGENT > CHAT. */
void rosie_action_bus_route(const RosieActionBus *bus,
                            const char           *utterance,
                            RosieRouteDecision   *out);

/* Execute one unified verb through the single security/audit/4-layer dispatch pipeline. */
bool rosie_action_bus_dispatch(RosieActionBus      *bus,
                               const RosieAuthzCtx *authz,
                               const RosieActionReq *req,
                               RosieActionRes      *res);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_ACTION_BUS_H */
