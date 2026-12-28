/* Pure C17 Unified RosieActionBus & 4-Way Deterministic Intent Router implementation. */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_action_bus.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void rosie_action_bus_init(RosieActionBus *bus) {
    if (!bus) return;
    memset(bus, 0, sizeof(*bus));
}

static bool str_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    char *hl = rosie_utf8_tolower(hay);
    char *nl = rosie_utf8_tolower(needle);
    bool found = (hl && nl && strstr(hl, nl) != NULL);
    free(hl);
    free(nl);
    return found;
}

static void record_bus_audit(const RosieActionBus *bus,
                             const RosieAuthzCtx  *authz,
                             const RosieActionReq *req,
                             const RosieActionRes *res) {
    if (!bus || !bus->audit_path[0] || !authz || !req || !res) return;
    const char *detail = res->ok ? res->layer : (res->error[0] ? res->error : "failed");
    (void)rosie_audit_append(bus->audit_path, authz, req->verb,
                             req->arg1[0] ? req->arg1 : "(none)",
                             res->authz, detail);
}

void rosie_action_bus_route(const RosieActionBus *bus,
                            const char           *utterance,
                            RosieRouteDecision   *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->kind = ROSIE_ROUTE_CHAT;
    rosie_strlcpy(out->reason, "default chat", sizeof(out->reason));
    if (!utterance || !*utterance) return;

    char *low = rosie_utf8_tolower(utterance);
    if (!low) return;

    /* 1. Saved deterministic YAML workflow trigger match (highest priority, 0 GPU tokens!) */
    if (bus && bus->workflows) {
        for (uint32_t i = 0u; i < bus->workflows->count; i++) {
            const RosieWorkflow *wf = &bus->workflows->items[i];
            if (!wf->enabled) continue;
            for (uint32_t t = 0u; t < wf->n_triggers; t++) {
                if (wf->triggers[t][0] && str_contains_ci(low, wf->triggers[t])) {
                    out->kind = ROSIE_ROUTE_WORKFLOW;
                    rosie_strlcpy(out->wf_slug, wf->slug, sizeof(out->wf_slug));
                    rosie_strlcpy(out->reason, "matched workflow trigger", sizeof(out->reason));
                    free(low);
                    return;
                }
            }
        }
    }

    /* 2. Deterministic Fast-Path OS Settings Deep Links (<50 ms, 0 Vision!) */
    bool wants_settings = (strstr(low, "settings") != NULL || strstr(low, "ayarlar") != NULL ||
                           strstr(low, "open ") != NULL || strstr(low, "aç") != NULL);
    if (wants_settings) {
        const char *dl = NULL;
        if (strstr(low, "bluetooth") != NULL) dl = "settings.bluetooth";
        else if (strstr(low, "wifi") != NULL || strstr(low, "wi-fi") != NULL) dl = "settings.wifi";
        else if (strstr(low, "sound") != NULL || strstr(low, "audio") != NULL || strstr(low, "ses ayar") != NULL) dl = "settings.sound";
        else if (strstr(low, "display") != NULL || strstr(low, "monitor") != NULL || strstr(low, "ekran ayar") != NULL) dl = "settings.display";
        else if (strstr(low, "storage") != NULL || strstr(low, "depolama") != NULL) dl = "settings.storage";
        else if (strstr(low, "privacy") != NULL || strstr(low, "gizlilik") != NULL) dl = "settings.privacy";
        else if (strstr(low, "keyboard") != NULL || strstr(low, "klavye ayar") != NULL) dl = "settings.keyboard";
        else if (strstr(low, "update") != NULL || strstr(low, "güncelleme") != NULL) dl = "settings.updates";
        if (dl && (strstr(low, "settings") != NULL || strstr(low, "ayarlar") != NULL ||
                   strstr(low, "open bluetooth") != NULL || strstr(low, "open wifi") != NULL)) {
            out->kind = ROSIE_ROUTE_FAST_PATH;
            rosie_strlcpy(out->verb, "os.deep_link", sizeof(out->verb));
            rosie_strlcpy(out->arg1, dl, sizeof(out->arg1));
            rosie_strlcpy(out->reason, "direct OS settings deep link", sizeof(out->reason));
            free(low);
            return;
        }
    }

    /* 3. Fast-Path Personal File Vault RAG or Past-Chat Search */
    if (strstr(low, "my notes") != NULL || strstr(low, "my files") != NULL ||
        strstr(low, "in my vault") != NULL || strstr(low, "notlarım") != NULL ||
        strstr(low, "dosyalarım") != NULL) {
        out->kind = ROSIE_ROUTE_FAST_PATH;
        rosie_strlcpy(out->verb, "vault.search", sizeof(out->verb));
        rosie_strlcpy(out->arg1, utterance, sizeof(out->arg1));
        rosie_strlcpy(out->reason, "scoped personal vault RAG", sizeof(out->reason));
        free(low);
        return;
    }
    if (strstr(low, "did we talk about") != NULL || strstr(low, "last time we discussed") != NULL ||
        strstr(low, "past chat") != NULL || strstr(low, "geçen konuş") != NULL) {
        out->kind = ROSIE_ROUTE_FAST_PATH;
        rosie_strlcpy(out->verb, "chat.search", sizeof(out->verb));
        rosie_strlcpy(out->arg1, utterance, sizeof(out->arg1));
        rosie_strlcpy(out->reason, "scoped past-chat search", sizeof(out->reason));
        free(low);
        return;
    }

    /* 4. Fast-Path Local IoT Control (ONLY when IoT hub is enabled and a device matches!) */
    if (bus && bus->iot && bus->iot->enabled) {
        bool iot_verb = (strstr(low, "turn on") != NULL || strstr(low, "turn off") != NULL ||
                         strstr(low, "toggle") != NULL || strstr(low, "unlock") != NULL ||
                         strstr(low, "lock ") != NULL || strstr(low, "aç") != NULL ||
                         strstr(low, "kapat") != NULL);
        if (iot_verb && rosie_iot_resolve(bus->iot, low, NULL) != NULL) {
            out->kind = ROSIE_ROUTE_FAST_PATH;
            rosie_strlcpy(out->verb, "iot.execute", sizeof(out->verb));
            rosie_strlcpy(out->arg1, utterance, sizeof(out->arg1));
            if (strstr(low, "turn off") != NULL || strstr(low, "kapat") != NULL) {
                rosie_strlcpy(out->arg2, "turn_off", sizeof(out->arg2));
            } else if (strstr(low, "unlock") != NULL) {
                rosie_strlcpy(out->arg2, "unlock", sizeof(out->arg2));
            } else if (strstr(low, "lock ") != NULL) {
                rosie_strlcpy(out->arg2, "lock", sizeof(out->arg2));
            } else if (strstr(low, "toggle") != NULL) {
                rosie_strlcpy(out->arg2, "toggle", sizeof(out->arg2));
            } else {
                rosie_strlcpy(out->arg2, "turn_on", sizeof(out->arg2));
            }
            rosie_strlcpy(out->reason, "direct local IoT control", sizeof(out->reason));
            free(low);
            return;
        }
    }

    /* 5. Multi-step interactive desktop / browser goals -> RosieAgent */
    if (strstr(low, "click ") != NULL || strstr(low, "scroll ") != NULL ||
        strstr(low, "go to ") != NULL || strstr(low, "search google") != NULL ||
        strstr(low, "open terminal") != NULL || strstr(low, "copy ") != NULL ||
        strstr(low, "move ") != NULL || strstr(low, "tıkla") != NULL) {
        out->kind = ROSIE_ROUTE_AGENT;
        rosie_strlcpy(out->reason, "multi-step desktop/OS task", sizeof(out->reason));
        free(low);
        return;
    }

    free(low);
}

bool rosie_action_bus_dispatch(RosieActionBus       *bus,
                               const RosieAuthzCtx  *authz,
                               const RosieActionReq *req,
                               RosieActionRes       *res) {
    if (!res) return false;
    memset(res, 0, sizeof(*res));
    res->authz = ROSIE_AUTHZ_DENY;
    if (!bus || !authz || !req || !req->verb[0]) {
        rosie_strlcpy(res->error, "invalid action bus request", sizeof(res->error));
        return false;
    }

    /* ---------- L1 / L2: Portable OS Actions & Verified Semantic Deep Links ---------- */
    if (strncmp(req->verb, "os.", 3) == 0) {
        if (!bus->os_actions) {
            rosie_strlcpy(res->error, "os_actions backend not attached", sizeof(res->error));
            record_bus_audit(bus, authz, req, res);
            return false;
        }
        RosieOsActionResult osr = {0};
        bool ok = false;
        rosie_strlcpy(res->layer, "L1-OS", sizeof(res->layer));

        if (rosie_str_ieq(req->verb, "os.fs_list")) {
            ok = rosie_os_fs_list(bus->os_actions, authz, req->arg1, res->output, sizeof(res->output), &osr);
        } else if (rosie_str_ieq(req->verb, "os.fs_copy")) {
            ok = rosie_os_fs_copy(bus->os_actions, authz, req->arg1, req->arg2, req->flag_bool, &osr);
        } else if (rosie_str_ieq(req->verb, "os.fs_move")) {
            ok = rosie_os_fs_move(bus->os_actions, authz, req->arg1, req->arg2, req->flag_bool, &osr);
        } else if (rosie_str_ieq(req->verb, "os.fs_mkdir")) {
            ok = rosie_os_fs_mkdir(bus->os_actions, authz, req->arg1, &osr);
        } else if (rosie_str_ieq(req->verb, "os.fs_delete")) {
            ok = rosie_os_fs_delete(bus->os_actions, authz, req->arg1, req->flag_bool, &osr);
        } else if (rosie_str_ieq(req->verb, "os.open_file")) {
            ok = rosie_os_open_file(bus->os_actions, authz, req->arg1, &osr);
        } else if (rosie_str_ieq(req->verb, "os.open_terminal")) {
            ok = rosie_os_open_terminal(bus->os_actions, authz, req->arg1, req->argv, req->argc, req->flag_bool, &osr);
        } else if (rosie_str_ieq(req->verb, "os.run_argv")) {
            ok = rosie_os_run_argv(bus->os_actions, authz, req->arg1, req->argv,
                                   req->timeout_ms > 0 ? req->timeout_ms : 10000, &osr);
        } else if (rosie_str_ieq(req->verb, "os.deep_link")) {
            rosie_strlcpy(res->layer, "L2-DeepLink", sizeof(res->layer));
            RosieDeepLinkId dl = rosie_os_parse_deeplink(req->arg1);
            ok = rosie_os_open_deeplink(bus->os_actions, authz, dl,
                                        req->arg2[0] ? req->arg2 : NULL, &osr);
        } else {
            rosie_strlcpy(osr.error, "unknown os.* verb", sizeof(osr.error));
            osr.authz = ROSIE_AUTHZ_DENY;
        }

        res->ok                    = ok;
        res->authz                 = osr.authz;
        res->needs_vision_fallback = osr.needs_vision_fallback;
        if (!res->output[0] && osr.output[0]) {
            rosie_strlcpy(res->output, osr.output, sizeof(res->output));
        } else if (!res->output[0] && osr.resolved_target[0]) {
            rosie_strlcpy(res->output, osr.resolved_target, sizeof(res->output));
        }
        if (osr.error[0]) rosie_strlcpy(res->error, osr.error, sizeof(res->error));
        record_bus_audit(bus, authz, req, res);
        return ok;
    }

    /* ---------- L1: Scoped Personal File Vault Hybrid RAG ---------- */
    if (rosie_str_ieq(req->verb, "vault.search")) {
        rosie_strlcpy(res->layer, "L1-Vault", sizeof(res->layer));
        RosieAuthzDecision d_priv = rosie_authz_check_cap(authz, ROSIE_CAP_FILES_PRIVATE, false, NULL, 0u);
        RosieAuthzDecision d_ev   = rosie_authz_check_cap(authz, ROSIE_CAP_FILES_EVERYONE, false, NULL, 0u);
        if (d_priv == ROSIE_AUTHZ_DENY && d_ev == ROSIE_AUTHZ_DENY) {
            res->authz = ROSIE_AUTHZ_DENY;
            rosie_strlcpy(res->error, "identity lacks vault read capability", sizeof(res->error));
            record_bus_audit(bus, authz, req, res);
            return false;
        }
        RosieRagHit hits[6];
        size_t n = rosie_vault_rag_search(authz, bus->embedder, bus->vault_enc_key, req->arg1, hits, 6u);
        (void)rosie_vault_rag_format_prompt(hits, n, res->output, sizeof(res->output));
        res->ok    = true;
        res->authz = ROSIE_AUTHZ_ALLOW;
        record_bus_audit(bus, authz, req, res);
        return true;
    }

    /* ---------- L1: Scoped Cross-Chat Search & Memory ---------- */
    if (strncmp(req->verb, "chat.", 5) == 0) {
        rosie_strlcpy(res->layer, "L1-Chat", sizeof(res->layer));
        if (!bus->chat_store) {
            rosie_strlcpy(res->error, "chat_store not attached", sizeof(res->error));
            record_bus_audit(bus, authz, req, res);
            return false;
        }
        if (rosie_str_ieq(req->verb, "chat.search")) {
            res->authz = rosie_authz_check_cap(authz, ROSIE_CAP_CHAT, false, res->error, sizeof(res->error));
            if (res->authz != ROSIE_AUTHZ_ALLOW) { record_bus_audit(bus, authz, req, res); return false; }
            RosieChatSearchHit hits[5];
            size_t n = rosie_chat_store_search(bus->chat_store, authz, req->arg1, hits, 5u);
            RosieStr sb;
            rosie_str_init(&sb, 512u);
            for (size_t i = 0u; i < n; i++) {
                rosie_str_append_fmt(&sb, "[%s | %s]: %s\n", hits[i].title, hits[i].speaker, hits[i].snippet);
            }
            if (sb.data) rosie_strlcpy(res->output, sb.data, sizeof(res->output));
            rosie_str_clear(&sb);
            res->ok = true;
            record_bus_audit(bus, authz, req, res);
            return true;
        }
        if (rosie_str_ieq(req->verb, "chat.remember")) {
            uint32_t cap = (req->scope == ROSIE_SCOPE_EVERYONE) ? ROSIE_CAP_MEMORY_EVERYONE : ROSIE_CAP_MEMORY_PRIVATE;
            res->authz = rosie_authz_check_cap(authz, cap, false, res->error, sizeof(res->error));
            if (res->authz != ROSIE_AUTHZ_ALLOW) { record_bus_audit(bus, authz, req, res); return false; }
            res->ok = rosie_chat_store_mem_remember(bus->chat_store, authz, req->scope, req->arg1, req->arg2);
            record_bus_audit(bus, authz, req, res);
            return res->ok;
        }
        if (rosie_str_ieq(req->verb, "chat.forget")) {
            uint32_t cap = (req->scope == ROSIE_SCOPE_EVERYONE) ? ROSIE_CAP_MEMORY_EVERYONE : ROSIE_CAP_MEMORY_PRIVATE;
            res->authz = rosie_authz_check_cap(authz, cap, false, res->error, sizeof(res->error));
            if (res->authz != ROSIE_AUTHZ_ALLOW) { record_bus_audit(bus, authz, req, res); return false; }
            size_t rem = rosie_chat_store_mem_forget(bus->chat_store, authz, req->scope, req->arg1);
            snprintf(res->output, sizeof(res->output), "removed=%zu", rem);
            res->ok = true;
            record_bus_audit(bus, authz, req, res);
            return true;
        }
    }

    /* ---------- L1: Zero-Bloat Local IoT Control ---------- */
    if (rosie_str_ieq(req->verb, "iot.execute")) {
        rosie_strlcpy(res->layer, "L1-IoT", sizeof(res->layer));
        if (!bus->iot || !bus->iot->enabled) {
            rosie_strlcpy(res->error, "iot hub not enabled", sizeof(res->error));
            record_bus_audit(bus, authz, req, res);
            return false;
        }
        RosieIotResult ir = {0};
        bool ok = rosie_iot_execute(bus->iot, authz, req->arg1,
                                    req->room[0] ? req->room : NULL,
                                    req->arg2[0] ? req->arg2 : "toggle",
                                    NULL, &ir);
        res->ok    = ok;
        res->authz = ir.authz;
        if (ir.detail[0]) {
            if (ok) rosie_strlcpy(res->output, ir.detail, sizeof(res->output));
            else    rosie_strlcpy(res->error,  ir.detail, sizeof(res->error));
        }
        record_bus_audit(bus, authz, req, res);
        return ok;
    }

    /* ---------- L3: Unified Multi-Bridge / PTY / Schedule Tool Call ---------- */
    if (rosie_str_ieq(req->verb, "bridge.tool") ||
        strncmp(req->verb, "pty.", 4) == 0 ||
        strncmp(req->verb, "schedule.", 9) == 0) {
        rosie_strlcpy(res->layer, "L3-Bridge", sizeof(res->layer));
        /* Always require ROSIE_CAP_OS_EXEC + destructive Tier-2 gate for bridge.tool / pty.* / schedule.* */
        res->authz = rosie_authz_check_cap(authz, ROSIE_CAP_OS_EXEC, true, res->error, sizeof(res->error));
        if (res->authz != ROSIE_AUTHZ_ALLOW) { record_bus_audit(bus, authz, req, res); return false; }
        if (strncmp(req->verb, "schedule.", 9) == 0) {
            rosie_strlcpy(res->error, "schedule.* dispatch not attached on bus", sizeof(res->error));
            record_bus_audit(bus, authz, req, res);
            return false;
        }
        if (!bus->bridges) {
            rosie_strlcpy(res->error, "bridge registry not attached", sizeof(res->error));
            record_bus_audit(bus, authz, req, res);
            return false;
        }
        const char *tool_name = (strncmp(req->verb, "pty.", 4) == 0) ? req->verb : req->arg1;
        res->ok = rosie_bridges_call_tool(bus->bridges, tool_name, req->arg2,
                                          res->output, sizeof(res->output),
                                          req->timeout_ms > 0 ? req->timeout_ms : 5000);
        if (!res->ok && !res->error[0]) rosie_strlcpy(res->error, "bridge tool failed", sizeof(res->error));
        record_bus_audit(bus, authz, req, res);
        return res->ok;
    }

    rosie_strlcpy(res->error, "unknown action bus verb", sizeof(res->error));
    record_bus_audit(bus, authz, req, res);
    return false;
}
