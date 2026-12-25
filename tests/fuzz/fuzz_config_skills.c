/* Clang libFuzzer + ASan/UBSan harness for Semantic Markdown Skills & Prompt/Voice Cmd parsers. */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_skills.h"
#include "core/rosie_voice_cmd.h"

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

    free(s);
    return 0;
}
