/* Pure C17 UI-JIT Tracing Compiler + Topological UI SLAM Implementation (Block 5). */
#include "core/rosie_cu_uijit.h"
#include "core/rosie_cu_tiles.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UIJIT_MAGIC   0x544A4955u /* "UIJT" */
#define UIJIT_VERSION 1u

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t n_nodes;
    uint32_t n_edges;
    uint32_t next_edge_id;
    uint32_t crc32;
} UiJitFileHeader;

static uint32_t crc32_buf(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

static uint64_t fnv64_str(uint64_t h, const char *s) {
    if (!s) return h;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= (uint64_t)(*p);
        h *= 1099511628211ULL;
    }
    return h;
}

void rosie_uijit_init(RosieUiJitGraph *g) {
    if (!g) return;
    memset(g, 0, sizeof(*g));
    g->next_edge_id = 1u;
}

/* Dynamic-text-tolerant node fingerprint: hashes app_id + sorted interactive roles
 * (Buttons, Inputs, Tabs, Menus) so live clocks/logs/counters don't shatter node identity! */
uint64_t rosie_uijit_fingerprint_node(const RosieSceneGraph *scene) {
    if (!scene) return 0ULL;
    uint64_t h = 14695981039346656037ULL;
    h = fnv64_str(h, scene->app_id);
    for (uint32_t i = 0; i < scene->n_nodes; i++) {
        const RosieSceneNode *n = &scene->nodes[i];
        if (n->role == ROSIE_ROLE_BUTTON || n->role == ROSIE_ROLE_TAB ||
            n->role == ROSIE_ROLE_MENU_ITEM || n->role == ROSIE_ROLE_TEXT_INPUT) {
            h ^= (uint64_t)n->role;
            h *= 1099511628211ULL;
            if (n->label[0]) h = fnv64_str(h, n->label);
        }
    }
    return h;
}

static void upsert_node(RosieUiJitGraph *g, uint64_t nhash, const char *app_id, const char *hint) {
    if (nhash == 0ULL) return;
    for (uint32_t i = 0; i < g->n_nodes; i++) {
        if (g->nodes[i].node_hash == nhash) {
            g->nodes[i].visit_count++;
            return;
        }
    }
    if (g->n_nodes >= ROSIE_UIJIT_MAX_NODES) return;
    RosieUiJitNode *n = &g->nodes[g->n_nodes++];
    memset(n, 0, sizeof(*n));
    n->node_hash = nhash;
    n->visit_count = 1u;
    if (app_id) snprintf(n->app_id, sizeof(n->app_id), "%s", app_id);
    if (hint)   snprintf(n->label_hint, sizeof(n->label_hint), "%s", hint);
}

uint32_t rosie_uijit_observe_transition(RosieUiJitGraph *g,
                                        const char *workflow_key, uint32_t step_ordinal,
                                        uint64_t from_node, uint64_t to_node,
                                        const char *app_id,
                                        RosieCuActionKind kind, RosieUiRole role,
                                        const char *target_label, uint64_t target_dhash,
                                        const char *payload, uint32_t settle_ms, bool succeeded) {
    if (!g) return 0u;
    upsert_node(g, from_node, app_id, target_label);
    upsert_node(g, to_node, app_id, workflow_key);

    /* Look for existing matching edge to update stats & trigger hot-compilation */
    for (uint32_t i = 0; i < g->n_edges; i++) {
        RosieUiJitEdge *e = &g->edges[i];
        bool same_wf = workflow_key && strcmp(e->workflow_key, workflow_key) == 0 &&
                       e->step_ordinal == step_ordinal;
        bool same_top = (e->from_node == from_node && e->to_node == to_node &&
                         e->action_kind == kind &&
                         strcmp(e->target_label, target_label ? target_label : "") == 0);
        if (same_wf || same_top) {
            if (succeeded) e->success_cnt++;
            else           e->fail_cnt++;
            if (settle_ms > 0u) {
                e->median_settle_ms = e->median_settle_ms
                                      ? (e->median_settle_ms * 3u + settle_ms) / 4u
                                      : settle_ms;
            }
            /* Anti-unify automatically if same workflow step received a different literal payload! */
            if (succeeded && payload && payload[0] && e->payload_tpl[0] &&
                e->slot_name[0] == '\0' && strcmp(e->payload_tpl, payload) != 0) {
                char sname[32];
                snprintf(sname, sizeof(sname), "arg%u", step_ordinal);
                snprintf(e->slot_name, sizeof(e->slot_name), "%s", sname);
                snprintf(e->payload_tpl, sizeof(e->payload_tpl), "$%s", sname);
            }
            if (e->success_cnt >= 2u && e->success_cnt > e->fail_cnt * 2u) {
                e->compiled_hot = true;
            }
            return e->edge_id;
        }
    }

    if (g->n_edges >= ROSIE_UIJIT_MAX_EDGES) return 0u;
    RosieUiJitEdge *e = &g->edges[g->n_edges++];
    memset(e, 0, sizeof(*e));
    e->edge_id = g->next_edge_id++;
    e->from_node = from_node;
    e->to_node = to_node;
    if (workflow_key) snprintf(e->workflow_key, sizeof(e->workflow_key), "%s", workflow_key);
    e->step_ordinal = step_ordinal;
    e->action_kind = kind;
    e->target_role = role;
    if (target_label) snprintf(e->target_label, sizeof(e->target_label), "%s", target_label);
    e->target_dhash = target_dhash;
    if (payload) snprintf(e->payload_tpl, sizeof(e->payload_tpl), "%s", payload);
    e->success_cnt = succeeded ? 1u : 0u;
    e->fail_cnt = succeeded ? 0u : 1u;
    e->median_settle_ms = settle_ms ? settle_ms : 350u;
    e->compiled_hot = succeeded; /* hot-ready after first verified run */
    return e->edge_id;
}

bool rosie_uijit_anti_unify(RosieUiJitGraph *g, const char *workflow_key,
                            uint32_t step_ordinal, const char *new_payload) {
    if (!g || !workflow_key || !new_payload) return false;
    for (uint32_t i = 0; i < g->n_edges; i++) {
        RosieUiJitEdge *e = &g->edges[i];
        if (strcmp(e->workflow_key, workflow_key) == 0 && e->step_ordinal == step_ordinal) {
            if (e->payload_tpl[0] && strcmp(e->payload_tpl, new_payload) != 0) {
                char sname[32];
                snprintf(sname, sizeof(sname), "arg%u", step_ordinal);
                snprintf(e->slot_name, sizeof(e->slot_name), "%s", sname);
                snprintf(e->payload_tpl, sizeof(e->payload_tpl), "$%s", sname);
                return true;
            }
        }
    }
    return false;
}

static void resolve_slot_payload(const RosieUiJitEdge *e,
                                 const RosieUiJitSlotBinding *slots, size_t n_slots,
                                 char *out, size_t cap) {
    if (e->slot_name[0] != '\0' && slots) {
        for (size_t i = 0; i < n_slots; i++) {
            if (strcmp(slots[i].key, e->slot_name) == 0) {
                snprintf(out, cap, "%s", slots[i].value);
                return;
            }
        }
    }
    snprintf(out, cap, "%s", e->payload_tpl);
}

RosieJitStepResult rosie_uijit_step_compiled(RosieUiJitGraph *g,
                                             const char *workflow_key, uint32_t step_ordinal,
                                             const RosieSceneGraph *scene,
                                             const RosieUiJitSlotBinding *slots, size_t n_slots) {
    RosieJitStepResult res;
    memset(&res, 0, sizeof(res));
    if (!g || !workflow_key || !scene) {
        res.status = ROSIE_JIT_COLD_MISS;
        res.reason = "invalid-args";
        return res;
    }

    const RosieUiJitEdge *edge = NULL;
    bool has_any_for_wf = false;
    uint32_t max_step = 0u;
    for (uint32_t i = 0; i < g->n_edges; i++) {
        if (strcmp(g->edges[i].workflow_key, workflow_key) == 0) {
            has_any_for_wf = true;
            if (g->edges[i].step_ordinal >= max_step) max_step = g->edges[i].step_ordinal + 1u;
            if (g->edges[i].step_ordinal == step_ordinal && g->edges[i].compiled_hot) {
                edge = &g->edges[i];
            }
        }
    }

    if (!has_any_for_wf) {
        res.status = ROSIE_JIT_COLD_MISS;
        res.reason = "workflow-not-compiled";
        return res;
    }
    if (!edge) {
        res.status = (step_ordinal >= max_step) ? ROSIE_JIT_WORKFLOW_DONE : ROSIE_JIT_COLD_MISS;
        res.reason = (res.status == ROSIE_JIT_WORKFLOW_DONE) ? "workflow-complete" : "step-missing";
        return res;
    }

    res.edge_id = edge->edge_id;
    res.action_out.kind = edge->action_kind;
    res.action_out.win_id = scene->win_id;
    snprintf(res.action_out.app_id, sizeof(res.action_out.app_id), "%s", scene->app_id);
    res.action_out.settle_budget_ms = edge->median_settle_ms ? edge->median_settle_ms : 450u;

    /* Pointer actions MUST pass either A11y/OCR label guard OR visual dHash patch guard! */
    bool needs_target = (edge->action_kind == ROSIE_ACT_CLICK ||
                         edge->action_kind == ROSIE_ACT_DOUBLE_CLICK ||
                         edge->action_kind == ROSIE_ACT_RIGHT_CLICK);
    if (needs_target) {
        const RosieSceneNode *match = NULL;
        if (edge->target_label[0]) {
            match = rosie_scene_find_label(scene, edge->target_label, edge->target_role);
        }
        /* Visual dHash fallback guard if label changed slightly or A11y dropped */
        if (!match && edge->target_dhash != 0ULL) {
            uint32_t best_d = 6u;
            for (uint32_t i = 0; i < scene->n_nodes; i++) {
                if (scene->nodes[i].dhash64 == 0ULL) continue;
                if (edge->target_role != ROSIE_ROLE_UNKNOWN &&
                    scene->nodes[i].role != edge->target_role) continue;
                uint32_t d = rosie_cu_hamming64(scene->nodes[i].dhash64, edge->target_dhash);
                if (d < best_d) {
                    best_d = d;
                    match = &scene->nodes[i];
                }
            }
        }
        if (!match || (match->state_flags & ROSIE_UI_STATE_OCCLUDED)) {
            /* SINGLE-STEP DEOPTIMIZATION! App UI changed -> wake Cortex ONLY for this step! */
            res.status = ROSIE_JIT_DEOPT_SINGLE_STEP;
            res.reason = match ? "target-occluded-deopt" : "ui-guard-failed-deopt";
            return res;
        }
        res.action_out.som_id = match->som_id;
        res.action_out.pending.track_id = match->track_id;
        res.action_out.pending.t_obs_us = scene->timestamp_us;
        res.action_out.pending.orig_x = (float)match->rect.x + (float)match->rect.w * 0.5f;
        res.action_out.pending.orig_y = (float)match->rect.y + (float)match->rect.h * 0.5f;
        res.action_out.pending.orig_dhash = match->dhash64;
    }

    resolve_slot_payload(edge, slots, n_slots, res.action_out.text, sizeof(res.action_out.text));
    g->compiled_hits++;
    res.status = ROSIE_JIT_STEP_READY;
    res.reason = "compiled-hot-guard-passed";
    return res;
}

bool rosie_uijit_patch_edge(RosieUiJitGraph *g, uint32_t edge_id,
                            const char *new_target_label, uint64_t new_target_dhash,
                            uint64_t new_to_node) {
    if (!g || edge_id == 0u) return false;
    for (uint32_t i = 0; i < g->n_edges; i++) {
        if (g->edges[i].edge_id == edge_id) {
            if (new_target_label && new_target_label[0]) {
                snprintf(g->edges[i].target_label, sizeof(g->edges[i].target_label),
                         "%s", new_target_label);
            }
            if (new_target_dhash != 0ULL) g->edges[i].target_dhash = new_target_dhash;
            if (new_to_node != 0ULL) g->edges[i].to_node = new_to_node;
            g->edges[i].compiled_hot = true;
            g->deopt_recoveries++;
            return true;
        }
    }
    return false;
}

/* Dijkstra over topological UI graph weighted by reliability + latency. */
uint32_t rosie_uijit_plan_path(const RosieUiJitGraph *g, uint64_t start_node, uint64_t goal_node,
                               uint32_t *edges_out, uint32_t max_edges) {
    if (!g || !edges_out || max_edges == 0u || start_node == goal_node || g->n_nodes == 0u) return 0u;

    int start_i = -1, goal_i = -1;
    for (uint32_t i = 0; i < g->n_nodes; i++) {
        if (g->nodes[i].node_hash == start_node) start_i = (int)i;
        if (g->nodes[i].node_hash == goal_node)  goal_i = (int)i;
    }
    if (start_i < 0 || goal_i < 0) return 0u;

    float dist[ROSIE_UIJIT_MAX_NODES];
    int   prev_node[ROSIE_UIJIT_MAX_NODES];
    uint32_t prev_edge[ROSIE_UIJIT_MAX_NODES];
    bool  vis[ROSIE_UIJIT_MAX_NODES];
    for (uint32_t i = 0; i < g->n_nodes; i++) {
        dist[i] = 1e30f; prev_node[i] = -1; prev_edge[i] = 0u; vis[i] = false;
    }
    dist[start_i] = 0.0f;

    for (uint32_t iter = 0; iter < g->n_nodes; iter++) {
        int u = -1;
        for (uint32_t i = 0; i < g->n_nodes; i++) {
            if (!vis[i] && (u < 0 || dist[i] < dist[u])) u = (int)i;
        }
        if (u < 0 || dist[u] > 1e20f || u == goal_i) break;
        vis[u] = true;

        uint64_t u_hash = g->nodes[u].node_hash;
        for (uint32_t e = 0; e < g->n_edges; e++) {
            if (g->edges[e].from_node != u_hash) continue;
            int v = -1;
            for (uint32_t k = 0; k < g->n_nodes; k++) {
                if (g->nodes[k].node_hash == g->edges[e].to_node) { v = (int)k; break; }
            }
            if (v < 0 || vis[v]) continue;
            float rel = (float)(g->edges[e].success_cnt + 1u) /
                        (float)(g->edges[e].success_cnt + g->edges[e].fail_cnt + 2u);
            float w = -logf(rel) + 0.001f * (float)g->edges[e].median_settle_ms + 0.1f;
            if (dist[u] + w < dist[v]) {
                dist[v] = dist[u] + w;
                prev_node[v] = u;
                prev_edge[v] = g->edges[e].edge_id;
            }
        }
    }

    if (prev_node[goal_i] < 0) return 0u;
    uint32_t rev[ROSIE_UIJIT_MAX_PATH];
    uint32_t len = 0u;
    for (int cur = goal_i; cur != start_i && cur >= 0 && len < ROSIE_UIJIT_MAX_PATH; cur = prev_node[cur]) {
        rev[len++] = prev_edge[cur];
    }
    if (len > max_edges) len = max_edges;
    for (uint32_t i = 0; i < len; i++) {
        edges_out[i] = rev[len - 1u - i];
    }
    return len;
}

bool rosie_uijit_save(const RosieUiJitGraph *g, const char *path) {
    if (!g || !path || !*path) return false;
    FILE *f = fopen(path, "wb");
    if (!f) return false;

    size_t nodes_sz = (size_t)g->n_nodes * sizeof(RosieUiJitNode);
    size_t edges_sz = (size_t)g->n_edges * sizeof(RosieUiJitEdge);
    uint8_t *payload = (uint8_t *)malloc(nodes_sz + edges_sz + 1u);
    if (!payload) { fclose(f); return false; }
    if (nodes_sz) memcpy(payload, g->nodes, nodes_sz);
    if (edges_sz) memcpy(payload + nodes_sz, g->edges, edges_sz);

    UiJitFileHeader hdr = {
        .magic = UIJIT_MAGIC,
        .version = UIJIT_VERSION,
        .n_nodes = g->n_nodes,
        .n_edges = g->n_edges,
        .next_edge_id = g->next_edge_id,
        .crc32 = crc32_buf(payload, nodes_sz + edges_sz)
    };
    bool ok = (fwrite(&hdr, sizeof(hdr), 1u, f) == 1u) &&
              ((nodes_sz + edges_sz) == 0u || fwrite(payload, 1u, nodes_sz + edges_sz, f) == (nodes_sz + edges_sz));
    free(payload);
    fclose(f);
    return ok;
}

bool rosie_uijit_load(RosieUiJitGraph *g, const char *path) {
    if (!g || !path || !*path) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;

    UiJitFileHeader hdr;
    if (fread(&hdr, sizeof(hdr), 1u, f) != 1u ||
        hdr.magic != UIJIT_MAGIC || hdr.version != UIJIT_VERSION ||
        hdr.n_nodes > ROSIE_UIJIT_MAX_NODES || hdr.n_edges > ROSIE_UIJIT_MAX_EDGES) {
        fclose(f);
        return false;
    }

    size_t nodes_sz = (size_t)hdr.n_nodes * sizeof(RosieUiJitNode);
    size_t edges_sz = (size_t)hdr.n_edges * sizeof(RosieUiJitEdge);
    uint8_t *payload = (uint8_t *)malloc(nodes_sz + edges_sz + 1u);
    if (!payload) { fclose(f); return false; }
    bool rd_ok = ((nodes_sz + edges_sz) == 0u) ||
                 (fread(payload, 1u, nodes_sz + edges_sz, f) == (nodes_sz + edges_sz));
    fclose(f);
    if (!rd_ok || crc32_buf(payload, nodes_sz + edges_sz) != hdr.crc32) {
        free(payload);
        return false;
    }

    rosie_uijit_init(g);
    g->n_nodes = hdr.n_nodes;
    g->n_edges = hdr.n_edges;
    g->next_edge_id = hdr.next_edge_id ? hdr.next_edge_id : 1u;
    if (nodes_sz) memcpy(g->nodes, payload, nodes_sz);
    if (edges_sz) memcpy(g->edges, payload + nodes_sz, edges_sz);
    free(payload);
    return true;
}
