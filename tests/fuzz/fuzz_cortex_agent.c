/* Clang libFuzzer + ASan/UBSan harness for Cortex GBNF, Agent action, safety & presence parsers. */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_agent.h"
#include "core/rosie_cu_cortex.h"
#include "core/rosie_cu_presence.h"
#include "core/rosie_cu_queue.h"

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

    RosieCortexDecision cd;
    memset(&cd, 0, sizeof(cd));
    (void)rosie_cu_parse_cortex_action(s, &cd);

    RosieAgentAction act;
    memset(&act, 0, sizeof(act));
    if (rosie_agent_parse_action(s, &act)) {
        RosieCuMemory mem;
        rosie_cu_mem_init(&mem);
        RosieSceneGraph *scene = (RosieSceneGraph *)calloc(1u, sizeof(RosieSceneGraph));
        if (scene) {
            rosie_scene_init(scene, 1u, 1280, 720, "fuzz", "fuzz", 1u);
            char reason[128] = "";
            (void)rosie_agent_classify_safety(&mem, &act, scene, reason, sizeof(reason));
            free(scene);
        }
    }

    (void)rosie_agent_is_readonly_shell(s);
    (void)rosie_agent_is_destructive_shell(s);
    (void)rosie_goal_requests_guide(s);
    (void)rosie_cu_queue_should_split(s);

    RosieSteerIntent si;
    memset(&si, 0, sizeof(si));
    (void)rosie_cu_queue_parse_steer_intent(s, "fallback", &si);

    RosieTaskQueue *q = (RosieTaskQueue *)calloc(1u, sizeof(RosieTaskQueue));
    if (q) {
        rosie_cu_queue_init(q, s, false);
        (void)rosie_cu_queue_parse_explicit(q, s);
        (void)rosie_cu_queue_parse_llm_phases(q, s);
        free(q);
    }

    free(s);
    return 0;
}
