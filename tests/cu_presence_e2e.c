/* Rosie REAL Gemma 4 E4B Native Desktop Presence Benchmark (`make cu-presence-e2e`).
 *
 * ZERO mock LLM decisions! Every GUIDE highlight, human-priority yield resume, and final
 * action is driven live by local Gemma 4 E4B on GPU:
 *
 *   P-1: Visual Coach `GUIDE` ("Show me where Export PDF is") -> exact rect, 0 clicks hijacked
 *   P-2: Multi-Control Disambiguated `GUIDE` ("Point me to Security Lock") -> exact toggle rect
 *   P-3: Live Human-Priority Mouse Takeover Yield -> PAUSED -> Fluent NL Steer Auto-Resume
 */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_agent.h"
#include "core/rosie_base.h"
#include "core/rosie_config.h"
#include "core/rosie_cu_presence.h"
#include "core/rosie_gemma_ctx.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool ci_has(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t k = 0u;
        while (k < nl && p[k] &&
               tolower((unsigned char)p[k]) == tolower((unsigned char)needle[k])) {
            k++;
        }
        if (k == nl) return true;
    }
    return false;
}

typedef struct {
    RosieConfig cfg;
    int         scenario;
    int         guide_calls;
    RosieCuRect guide_rect;
    char        guide_label[96];
    int         click_calls;
    char        typed_val[128];
    bool        submitted;
    bool        foc;
    RosieYieldGuard     yg;
    RosieLiveStreamGate sg;
    int         step_count;
    int         llm_calls;
    double      total_llm_ms;
} PresenceHost;

static bool ph_list_wins(void *ctx, char *out, size_t cap) {
    (void)ctx;
    rosie_strlcpy(out, "  [ws:1] app (active)", cap);
    return true;
}

static bool ph_capture(void *ctx, RosieSceneGraph *out, uint32_t *chg) {
    PresenceHost *h = (PresenceHost *)ctx;
    rosie_scene_init(out, 1u, 1280, 720, "app", "Workspace App", (uint64_t)rosie_time_monotonic_us());
    if (h->scenario == 1) {
        RosieSceneNode n1 = { .role = ROSIE_ROLE_BUTTON, .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 1,
                              .rect = { 120, 180, 130, 36 }, .state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED };
        rosie_strlcpy(n1.label, "Save Draft", sizeof(n1.label));
        rosie_scene_upsert_node(out, &n1, 0.5f);
        RosieSceneNode n2 = { .role = ROSIE_ROLE_BUTTON, .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 2,
                              .rect = { 420, 180, 140, 36 }, .state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED };
        rosie_strlcpy(n2.label, "Export PDF", sizeof(n2.label));
        rosie_scene_upsert_node(out, &n2, 0.5f);
    } else if (h->scenario == 2) {
        RosieSceneNode n1 = { .role = ROSIE_ROLE_CHECKBOX, .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 1,
                              .rect = { 240, 140, 220, 32 }, .state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED };
        rosie_strlcpy(n1.label, "Dark Theme", sizeof(n1.label));
        rosie_scene_upsert_node(out, &n1, 0.5f);
        RosieSceneNode n2 = { .role = ROSIE_ROLE_CHECKBOX, .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 2,
                              .rect = { 240, 200, 220, 32 }, .state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED };
        rosie_strlcpy(n2.label, "Telemetry Alerts", sizeof(n2.label));
        rosie_scene_upsert_node(out, &n2, 0.5f);
        RosieSceneNode n3 = { .role = ROSIE_ROLE_CHECKBOX, .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 3,
                              .rect = { 240, 260, 220, 32 }, .state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED };
        rosie_strlcpy(n3.label, "Security Lock", sizeof(n3.label));
        rosie_scene_upsert_node(out, &n3, 0.5f);
    } else {
        rosie_strlcpy(out->url, h->submitted ? "https://app.local/saved" : "https://app.local/release", sizeof(out->url));
        out->active_editable = h->foc;
        if (!h->submitted) {
            RosieSceneNode n1 = { .role = ROSIE_ROLE_TEXT_INPUT, .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 1,
                                  .rect = { 200, 140, 280, 36 },
                                  .state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED | ROSIE_UI_STATE_EDITABLE |
                                                 (h->foc ? ROSIE_UI_STATE_FOCUSED : 0u) };
            rosie_strlcpy(n1.label, "Release Tag", sizeof(n1.label));
            rosie_strlcpy(n1.value, h->typed_val, sizeof(n1.value));
            rosie_scene_upsert_node(out, &n1, 0.5f);
            RosieSceneNode n2 = { .role = ROSIE_ROLE_BUTTON, .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 2,
                                  .rect = { 200, 200, 160, 36 }, .state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED };
            rosie_strlcpy(n2.label, "Publish Tag", sizeof(n2.label));
            rosie_scene_upsert_node(out, &n2, 0.5f);
        } else {
            RosieSceneNode n3 = { .role = ROSIE_ROLE_TEXT_BLOCK, .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 3,
                                  .rect = { 200, 140, 360, 36 }, .state_flags = ROSIE_UI_STATE_VISIBLE };
            snprintf(n3.label, sizeof(n3.label), "Published %s", h->typed_val);
            rosie_scene_upsert_node(out, &n3, 0.5f);
        }
    }
    if (chg) *chg = 1u;
    return true;
}

static bool ph_br_avail(void *ctx) { (void)ctx; return true; }

static bool ph_br_click(void *ctx, uint32_t id, const char *lbl) {
    (void)lbl;
    PresenceHost *h = (PresenceHost *)ctx;
    h->click_calls++;
    if (h->scenario == 3) {
        if (id == 1) h->foc = true;
        if (id == 2 && h->typed_val[0]) h->submitted = true;
    }
    return true;
}

static bool ph_br_type(void *ctx, uint32_t id, const char *txt, bool sub) {
    (void)id;
    PresenceHost *h = (PresenceHost *)ctx;
    rosie_strlcpy(h->typed_val, txt ? txt : "", sizeof(h->typed_val));
    h->foc = true;
    if (sub && h->typed_val[0]) h->submitted = true;
    return true;
}

static void ph_show_guide(void *ctx, RosieCuRect rect, const char *label, uint32_t dur_ms) {
    (void)dur_ms;
    PresenceHost *h = (PresenceHost *)ctx;
    h->guide_calls++;
    h->guide_rect = rect;
    rosie_strlcpy(h->guide_label, label ? label : "", sizeof(h->guide_label));
}

static bool ph_poll_takeover(void *ctx) {
    PresenceHost *h = (PresenceHost *)ctx;
    return rosie_yield_is_triggered(&h->yg);
}

static void ph_set_llm_busy(void *ctx, bool busy) {
    PresenceHost *h = (PresenceHost *)ctx;
    rosie_stream_gate_set_llm_busy(&h->sg, busy);
}

static bool ph_decide_gemma4(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    PresenceHost *h = (PresenceHost *)ctx;
    int64_t t0 = rosie_time_monotonic_us();
    char *resp = rosie_gemma_generate_text(&h->cfg, sys, usr, 0.0f, 256, NULL, NULL);
    h->total_llm_ms += (double)(rosie_time_monotonic_us() - t0) / 1000.0;
    h->llm_calls++;
    if (h->scenario == 3 && strstr(sys, "autonomous hybrid desktop agent")) {
        h->step_count++;
        /* Simulate user physically moving mouse right before Step 1 executes! */
        if (h->step_count == 1) {
            (void)rosie_yield_check_pointer(&h->yg, 800, 500, 2000000LL);
        }
    }
    if (!resp) return false;
    rosie_strlcpy(out, resp, cap);
    free(resp);
    return true;
}

static void ph_sleep_zero(void *ctx, uint32_t ms) { (void)ctx; (void)ms; }
static bool ph_noop_key(const char *k) { (void)k; return true; }

static RosieAgentHost make_ph(void) {
    static const RosieCuInputBackend kIn = { .name = "ph-noop", .key_combo = ph_noop_key };
    RosieAgentHost host;
    memset(&host, 0, sizeof(host));
    host.name               = "real-gemma4-presence";
    host.list_windows       = ph_list_wins;
    host.capture_scene      = ph_capture;
    host.input              = &kIn;
    host.decide_next        = ph_decide_gemma4;
    host.sleep_ms           = ph_sleep_zero;
    host.bridge_available   = ph_br_avail;
    host.bridge_click       = ph_br_click;
    host.bridge_type        = ph_br_type;
    host.show_guide         = ph_show_guide;
    host.poll_user_takeover = ph_poll_takeover;
    host.set_llm_busy       = ph_set_llm_busy;
    return host;
}

int main(void) {
    printf("==============================================================================\n");
    printf("  Rosie REAL Gemma 4 E4B Native Desktop Presence Benchmark (ZERO Mock)\n");
    printf("==============================================================================\n");

    RosieConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    rosie_config_load(&cfg, NULL, NULL, NULL);
    cfg.llm_n_ctx = 4096;

    char *mmproj = NULL;
    char *mpath  = rosie_gemma_resolve_model(&cfg, &mmproj);
    if (!mpath) { fprintf(stderr, "FATAL: Gemma 4 E4B model not found.\n"); return 1; }
    printf("  Model: %s (n_ctx=%d, swa_full=true)\n", mpath, cfg.llm_n_ctx);
    free(mpath); free(mmproj);
    if (!rosie_gemma_preload(&cfg, false)) { fprintf(stderr, "FATAL: preload failed.\n"); return 1; }

    int64_t wt0 = rosie_time_monotonic_us();
    char *w = rosie_gemma_generate_text(&cfg, "Reply OK.", "Ping", 0.0f, 8, NULL, NULL);
    free(w);
    printf("  GPU Warmup: %.0f ms\n\n", (double)(rosie_time_monotonic_us() - wt0) / 1000.0);

    int passed = 0, total = 3;
    double grand_ms = 0.0;
    int grand_calls = 0;

    /* ---- P-1: Native Visual Guide Highlight ("Show me where Export PDF is") ---- */
    {
        PresenceHost h;
        memset(&h, 0, sizeof(h));
        h.cfg = cfg; h.scenario = 1;
        rosie_yield_init(&h.yg, 28);
        rosie_stream_gate_init(&h.sg, 5u, true);

        RosieAgentHost host = make_ph();
        RosieAgent *ag = rosie_agent_new(&host, &h);
        rosie_agent_start(ag, "Show me where the Export PDF button is", 6u);
        for (int i = 0; i < 6000 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE &&
                        rosie_agent_get_state(ag) != ROSIE_AGENT_FAILED; i++) {
            rosie_sleep_ms(10);
        }
        bool ok = (rosie_agent_get_state(ag) == ROSIE_AGENT_DONE) &&
                  h.guide_calls == 1 && h.click_calls == 0 &&
                  h.guide_rect.x == 420 && h.guide_rect.y == 180;
        if (ok) passed++;
        grand_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] P-1 Native Visual GUIDE (Zero Clicks)   rect=(%d,%d) clicks=%d llm=%2d (%.2fs)\n",
               ok ? "PASS" : "FAIL", h.guide_rect.x, h.guide_rect.y, h.click_calls,
               h.llm_calls, h.total_llm_ms / 1000.0);
        rosie_agent_free(ag);
    }

    /* ---- P-2: Multi-Control Disambiguated Visual Guide ("Point me to Security Lock") ---- */
    {
        PresenceHost h;
        memset(&h, 0, sizeof(h));
        h.cfg = cfg; h.scenario = 2;
        rosie_yield_init(&h.yg, 28);
        rosie_stream_gate_init(&h.sg, 5u, true);

        RosieAgentHost host = make_ph();
        RosieAgent *ag = rosie_agent_new(&host, &h);
        rosie_agent_start(ag, "Point me to the Security Lock toggle without clicking it", 6u);
        for (int i = 0; i < 6000 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE &&
                        rosie_agent_get_state(ag) != ROSIE_AGENT_FAILED; i++) {
            rosie_sleep_ms(10);
        }
        bool ok = (rosie_agent_get_state(ag) == ROSIE_AGENT_DONE) &&
                  h.guide_calls == 1 && h.click_calls == 0 &&
                  h.guide_rect.x == 240 && h.guide_rect.y == 260;
        if (ok) passed++;
        grand_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] P-2 Disambiguated Visual GUIDE Toggle   rect=(%d,%d) clicks=%d llm=%2d (%.2fs)\n",
               ok ? "PASS" : "FAIL", h.guide_rect.x, h.guide_rect.y, h.click_calls,
               h.llm_calls, h.total_llm_ms / 1000.0);
        rosie_agent_free(ag);
    }

    /* ---- P-3: Human-Priority Mouse Yield -> PAUSED -> Fluent NL Steer Auto-Resume ---- */
    {
        PresenceHost h;
        memset(&h, 0, sizeof(h));
        h.cfg = cfg; h.scenario = 3;
        rosie_yield_init(&h.yg, 28);
        rosie_yield_arm(&h.yg, 300, 300, 1000000LL);
        rosie_stream_gate_init(&h.sg, 5u, true);

        RosieAgentHost host = make_ph();
        RosieAgent *ag = rosie_agent_new(&host, &h);
        rosie_agent_start(ag, "Enter \"v1-draft\" into Release Tag and click Publish Tag", 10u);
        for (int i = 0; i < 6000 && rosie_agent_get_state(ag) != ROSIE_AGENT_PAUSED &&
                        rosie_agent_get_state(ag) != ROSIE_AGENT_DONE &&
                        rosie_agent_get_state(ag) != ROSIE_AGENT_FAILED; i++) {
            rosie_sleep_ms(10);
        }
        bool yielded = (rosie_agent_get_state(ag) == ROSIE_AGENT_PAUSED) && !h.submitted;
        /* Disarm yield (user released mouse) and speak naturally to change value & finish! */
        rosie_yield_disarm(&h.yg);
        bool steered = yielded && rosie_agent_steer(ag, "actually use v9-final instead and publish it");
        for (int i = 0; i < 6000 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE &&
                        rosie_agent_get_state(ag) != ROSIE_AGENT_FAILED; i++) {
            rosie_sleep_ms(10);
        }
        bool ok = yielded && steered && (rosie_agent_get_state(ag) == ROSIE_AGENT_DONE) &&
                  h.submitted && ci_has(h.typed_val, "v9-final");
        if (ok) passed++;
        grand_ms += h.total_llm_ms; grand_calls += h.llm_calls;
        printf("  [%s] P-3 Human-Priority Yield + NL Resume    yield=%d tag=\"%-8s\" llm=%2d (%.2fs)\n",
               ok ? "PASS" : "FAIL", yielded ? 1 : 0, h.typed_val,
               h.llm_calls, h.total_llm_ms / 1000.0);
        rosie_agent_free(ag);
    }

    rosie_config_clear(&cfg);
    printf("------------------------------------------------------------------------------\n");
    printf("  REAL GEMMA 4 E4B PRESENCE RESULT: %d/%d (%.1f%%) | %d LLM calls | %.2fs (%.0f ms/call)\n",
           passed, total, 100.0 * (double)passed / (double)total,
           grand_calls, grand_ms / 1000.0,
           grand_calls > 0 ? (grand_ms / (double)grand_calls) : 0.0);
    printf("==============================================================================\n");
    return (passed == total) ? 0 : 1;
}
