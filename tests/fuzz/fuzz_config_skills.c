/* Clang libFuzzer + ASan/UBSan harness for Semantic Markdown Skills & Prompt/Voice Cmd parsers. */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_platform_parse.h"
#include "core/rosie_skills.h"
#include "core/rosie_voice_cmd.h"
#include "core/rosie_workflow.h"
#include "core/rosie_workflow_builder.h"
#include "core/rosie_workflow_recover.h"
#include "core/rosie_workflow_state.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!data || size == 0u || size > 32768u) return 0;

    char *s = (char *)malloc(size + 1u);
    if (!s) return 0;
    memcpy(s, data, size);
    s[size] = '\0';

    RosieSkill sk;
    memset(&sk, 0, sizeof(sk));
    if (rosie_skills_parse_md(s, "fuzz-slug", "/tmp/fuzz.md", &sk)) {
        char md[4096];
        (void)rosie_skills_format_md(&sk, md, sizeof(md));
        RosieSkillStore *store = (RosieSkillStore *)calloc(1u, sizeof(RosieSkillStore));
        if (store) {
            store->items[0] = sk;
            store->count = 1u;
            RosieSkillMatch m;
            memset(&m, 0, sizeof(m));
            (void)rosie_skills_match_trigger(store, s, &m);
            char pb[2048];
            (void)rosie_skills_render_playbook(&sk, m.matched ? &m : NULL, pb, sizeof(pb));
            free(store);
        }
    }

    char slug[64] = "";
    rosie_skills_slugify(s, slug, sizeof(slug));

    char arg[256] = "";
    (void)rosie_voice_cmd_match_agent(s, "running", arg, sizeof(arg));
    (void)rosie_voice_cmd_match_agent(s, "idle", arg, sizeof(arg));

    RosieWorkflow *wf = (RosieWorkflow *)calloc(1u, sizeof(RosieWorkflow));
    if (wf) {
        if (rosie_workflow_parse_yaml(s, "fuzz-wf", "/tmp/fuzz.yaml", wf)) {
            char ybuf[4096];
            (void)rosie_workflow_format_yaml(wf, ybuf, sizeof(ybuf));
        }
        free(wf);
    }
    RosieWorkflowVars vars;
    rosie_wf_vars_init(&vars);
    rosie_wf_vars_set(&vars, "x", "val");
    char exp[256];
    (void)rosie_wf_expand_vars(&vars, s, exp, sizeof(exp));

    RosieWfRecoveryPlan plan;
    if (rosie_wf_recover_parse_plan(s, &plan)) {
        char rsn[128] = "";
        (void)rosie_wf_recover_is_safe_autonomous(&plan, rsn, sizeof(rsn));
    }

    RosieWorkflowState *wst = (RosieWorkflowState *)calloc(1u, sizeof(RosieWorkflowState));
    if (wst) {
        if (rosie_wf_state_parse(s, wst)) {
            char sbuf[4096];
            (void)rosie_wf_state_format(wst, sbuf, sizeof(sbuf));
        }
        (void)rosie_wf_fnv1a64_normalized(s);
        free(wst);
    }

    RosiePlatformKeyCombo kc;
    if (rosie_platform_parse_key_combo(s, &kc)) {
        char xfmt[64];
        (void)rosie_platform_format_xdotool_combo(&kc, xfmt, sizeof(xfmt));
        (void)rosie_platform_key_to_vk(kc.key);
    }
    int32_t gx, gy, gw, gh;
    (void)rosie_platform_parse_x11_geometry(s, &gx, &gy, &gw, &gh);
    RosiePlatformWindowInfo wi;
    memset(&wi, 0, sizeof(wi));
    (void)rosie_platform_parse_x11_xprop(s, &wi);
    RosiePlatformWindowInfo wlist[4];
    (void)rosie_platform_parse_wmctrl_list(s, wlist, 4u);

    RosieWfBuilderCmd wcmd;
    (void)rosie_wf_builder_parse_utterance(s, false, NULL, &wcmd);
    (void)rosie_wf_builder_parse_utterance(s, true, NULL, &wcmd);

    free(s);
    return 0;
}
