/* Pure C17 Adaptive Anticipatory Policy Trees — AAPT (Phase 13.2, arXiv:2607.28399).
 *
 * Eliminates autoregressive LLM decoding from the decision-time critical path!
 * During idle periods, the Cortex compiles compact conditional rules (`RosieAaptRule`)
 * with observable scene/tile guards, deadlines, cooldowns, and max-fire caps.
 * Loop 2 evaluates the active policy tree in < 0.05 ms with ZERO LLM inference delay.
 *
 * ZERO GLib / GTK / Wayland / Win32 dependencies.
 */
#ifndef ROSIE_CORE_CU_AAPT_H
#define ROSIE_CORE_CU_AAPT_H

#include "core/rosie_cu_exec.h"
#include "core/rosie_cu_scene.h"
#include "core/rosie_cu_tiles.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_AAPT_MAX_RULES 64

typedef enum {
    ROSIE_AAPT_ACT_CLICK_MATCH = 0,  /* click matched SceneGraph node directly */
    ROSIE_AAPT_ACT_KEY_COMBO = 1,    /* send key combo e.g. "Return", "y" */
    ROSIE_AAPT_ACT_TYPE_TEXT = 2,    /* type predefined text payload */
    ROSIE_AAPT_ACT_HUD_NOTIFY = 3,   /* emit stage milestone notice to user HUD */
    ROSIE_AAPT_ACT_ASK_USER = 4,     /* pause & ask user for confirmation/direction */
    ROSIE_AAPT_ACT_ESCALATE = 5      /* wake Cortex immediately with context */
} RosieAaptActionKind;

typedef struct {
    uint32_t            rule_id;
    int32_t             priority;          /* higher runs first */
    bool                enabled;

    /* Observable guards (all non-empty guards must match!) */
    char                app_substr[64];
    char                label_substr[96];  /* matched against any visible SceneGraph node */
    RosieUiRole         role_filter;       /* ROSIE_ROLE_UNKNOWN = any role */
    bool                require_semantic_settle;
    bool                require_scroll;

    /* Pre-authorized action */
    RosieAaptActionKind act_kind;
    char                payload[192];      /* key combo, text, or HUD message */

    /* Safety & timing bounds */
    uint64_t            expires_us;        /* 0 = no deadline */
    uint32_t            cooldown_ms;
    uint32_t            max_fires;         /* 0 = unlimited (capped defensively) */
    uint32_t            fire_count;
    uint64_t            last_fired_us;
} RosieAaptRule;

typedef struct {
    bool                 matched;
    uint32_t             rule_id;
    RosieAaptActionKind  act_kind;
    RosieCuAction        action;           /* ready-to-dispatch action if click/key/type */
    char                 message[192];     /* stage notice or ask-user prompt */
    double               eval_us;
} RosieAaptDecision;

typedef struct {
    RosieAaptRule rules[ROSIE_AAPT_MAX_RULES];
    uint32_t      n_rules;
    uint32_t      next_rule_id;
    uint64_t      total_evals;
    uint64_t      total_hits;
} RosieAaptTree;

void rosie_aapt_init(RosieAaptTree *tree);
void rosie_aapt_clear(RosieAaptTree *tree);

/* Add a pre-compiled branch rule. Returns assigned rule_id or 0 if full. */
uint32_t rosie_aapt_add_rule(RosieAaptTree *tree, const RosieAaptRule *rule);

/* Parse compact Cortex-emitted rules, one per line:
 *   IF app=<a|*> label="<substr>" [role=Button] -> KEY <combo> | CLICK | TYPE "<txt>" | NOTIFY "<msg>" | ASK "<q>"
 * Returns number of rules compiled. */
uint32_t rosie_aapt_compile_text(RosieAaptTree *tree, const char *spec_text,
                                 uint64_t now_us, uint32_t default_ttl_ms);

/* Evaluate all active branches against the current SceneGraph & TileEngine in < 50 us. */
RosieAaptDecision rosie_aapt_evaluate(RosieAaptTree *tree,
                                      const RosieSceneGraph *scene,
                                      const RosieCuTileEngine *tiles,
                                      uint64_t now_us);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_AAPT_H */
