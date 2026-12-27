/* Pure C17 Unified Language-Agnostic LLM Intent Engine Implementation. */
#include "core/rosie_intent.h"

#include "core/rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool match_pipe_aliases(const char *aliases, const char *cand) {
    if (!aliases || !*aliases || !cand || !*cand) return false;
    const char *p = aliases;
    while (*p) {
        const char *bar = strchr(p, '|');
        size_t len = bar ? (size_t)(bar - p) : strlen(p);
        if (len > 0u && len < 64u) {
            char tok[64];
            memcpy(tok, p, len);
            tok[len] = '\0';
            if (rosie_str_ieq(tok, cand)) return true;
        }
        if (!bar) break;
        p = bar + 1;
    }
    return false;
}

size_t rosie_intent_build_system_prompt(const RosieIntentSchema *schema, char *out, size_t cap) {
    if (!out || cap == 0u) return 0u;
    out[0] = '\0';
    if (!schema || !schema->actions || schema->n_actions == 0u) return 0u;

    const char *akey = (schema->action_key && schema->action_key[0]) ? schema->action_key : "action";
    RosieStr sb;
    rosie_str_init(&sb, 1024u);

    rosie_str_append_fmt(
        &sb,
        "%s Understand the user's spoken request in ANY language (English, Turkish, German, Spanish, etc.) "
        "and output ONLY ONE compact JSON object:\n{\"%s\":\"",
        (schema->role_line && schema->role_line[0]) ? schema->role_line : "You are Rosie's voice command interpreter.",
        akey
    );
    for (size_t i = 0u; i < schema->n_actions; i++) {
        if (i > 0u) rosie_str_append_char(&sb, '|');
        rosie_str_append(&sb, schema->actions[i].name ? schema->actions[i].name : "");
    }
    rosie_str_append(&sb, "\",\"arg\":\"\"");
    if (schema->extra_fields && schema->extra_fields[0]) {
        rosie_str_append(&sb, schema->extra_fields);
    }
    if (schema->include_say) {
        rosie_str_append(&sb, ",\"say\":\"\"");
    }
    rosie_str_append(&sb, "}\nRULES:\n");

    for (size_t i = 0u; i < schema->n_actions; i++) {
        if (!schema->actions[i].name || !schema->actions[i].name[0]) continue;
        rosie_str_append_fmt(&sb, "- %s: %s\n",
                             schema->actions[i].name,
                             schema->actions[i].rule ? schema->actions[i].rule : "");
    }
    if (schema->include_say) {
        rosie_str_append(&sb, "- say: optional 1-sentence natural spoken reply in the SAME language the user spoke.\n");
    }
    rosie_str_append(&sb, "Return ONLY the single JSON object.");

    rosie_strlcpy(out, sb.data ? sb.data : "", cap);
    rosie_str_clear(&sb);
    return strlen(out);
}

size_t rosie_intent_build_user_prompt(const char *context_block,
                                      const char *lang,
                                      const char *utterance,
                                      char       *out,
                                      size_t      cap) {
    if (!out || cap == 0u) return 0u;
    out[0] = '\0';
    RosieStr sb;
    rosie_str_init(&sb, 512u);
    if (context_block && *context_block) {
        rosie_str_append(&sb, context_block);
        if (sb.len > 0u && sb.data[sb.len - 1u] != '\n') rosie_str_append_char(&sb, '\n');
    }
    rosie_str_append_fmt(&sb, "USER_LANG: %s\nUSER_SAID: %s\n",
                         (lang && *lang) ? lang : "en",
                         (utterance && *utterance) ? utterance : "");
    rosie_strlcpy(out, sb.data ? sb.data : "", cap);
    rosie_str_clear(&sb);
    return strlen(out);
}

bool rosie_intent_parse_json(const RosieIntentSchema *schema,
                             const char              *raw_llm,
                             RosieIntentResult       *out) {
    if (!schema || !schema->actions || schema->n_actions == 0u || !raw_llm || !*raw_llm || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->action_id = -1;

    const char *obj = rosie_json_find_llm_object(raw_llm);
    if (!obj) return false;

    const char *akey = (schema->action_key && schema->action_key[0]) ? schema->action_key : "action";
    char raw_act[32] = "";
    bool used_primary = rosie_json_get_str(obj, akey, raw_act, sizeof(raw_act)) && raw_act[0] != '\0';
    if (!used_primary) {
        /* Tolerate LLM swapping "action" <-> "intent" ONLY if the value matches a declared action
         * (never fall back to `default_id` on unrelated JSON like GUI `{"action":"CLICK"}`!) */
        const char *alt_key = rosie_str_ieq(akey, "action") ? "intent" : "action";
        if (!rosie_json_get_str(obj, alt_key, raw_act, sizeof(raw_act)) || !raw_act[0]) {
            return false;
        }
    }
    rosie_str_trim_inplace(raw_act);

    int matched_id = -1;
    const char *matched_name = raw_act;
    for (size_t i = 0u; i < schema->n_actions; i++) {
        const RosieIntentActionSpec *sp = &schema->actions[i];
        if ((sp->name && rosie_str_ieq(sp->name, raw_act)) ||
            match_pipe_aliases(sp->aliases, raw_act)) {
            matched_id = sp->id;
            matched_name = sp->name ? sp->name : raw_act;
            break;
        }
    }
    if (matched_id < 0) {
        if (used_primary && schema->default_id >= 0) {
            matched_id = schema->default_id;
        } else {
            return false;
        }
    }

    out->action_id = matched_id;
    rosie_strlcpy(out->action_name, matched_name, sizeof(out->action_name));

    (void)rosie_json_get_str(obj, "arg", out->arg, sizeof(out->arg));
    rosie_str_trim_inplace(out->arg);

    (void)rosie_json_get_str(obj, "var", out->var_name, sizeof(out->var_name));
    rosie_str_trim_inplace(out->var_name);

    (void)rosie_json_get_str(obj, "title", out->title, sizeof(out->title));
    rosie_str_trim_inplace(out->title);

    (void)rosie_json_get_str(obj, "if_contains", out->cond, sizeof(out->cond));
    rosie_str_trim_inplace(out->cond);

    (void)rosie_json_get_str(obj, "say", out->say, sizeof(out->say));
    rosie_str_trim_inplace(out->say);

    bool bval = false;
    if (rosie_json_get_bool(obj, "native", &bval)) out->flag_native = bval;
    if (rosie_json_get_bool(obj, "submit", &bval)) out->flag_submit = bval;

    int64_t ival = 0;
    if (rosie_json_get_int(obj, "wait_ms", &ival) && ival > 0) {
        if (ival > 120000) ival = 120000;
        out->num_ms = (int32_t)ival;
    }
    if (rosie_json_get_int(obj, "scroll_dy", &ival) && ival != 0) {
        if (ival > 60) ival = 60;
        if (ival < -60) ival = -60;
        out->num_delta = (int32_t)ival;
    }
    return true;
}

/* ---------- Built-in Language-Agnostic Meeting Voice Command Schema ---------- */

static const RosieIntentActionSpec k_meeting_actions[] = {
    { ROSIE_MEET_INTENT_BOOKMARK,  "bookmark",  "mark|flag|timestamp", "drop a timestamped bookmark in the meeting (arg=optional short label)" },
    { ROSIE_MEET_INTENT_NOTE,      "note",      "add_note|jot",        "append a spoken note to the meeting transcript (arg=note text)" },
    { ROSIE_MEET_INTENT_ASK,       "ask",       "question|what_missed","answer a question about what was discussed (arg=user's question)" },
    { ROSIE_MEET_INTENT_SUMMARIZE, "summarize", "recap|summary",       "summarize the meeting or recent minutes (arg=optional scope)" },
    { ROSIE_MEET_INTENT_PAUSE,     "pause",     NULL,                  "pause meeting recording" },
    { ROSIE_MEET_INTENT_RESUME,    "resume",    "continue",            "resume meeting recording" },
    { ROSIE_MEET_INTENT_STOP,      "stop",      "end|finish",          "stop and finalize the meeting recording" },
    { ROSIE_MEET_INTENT_CHAT,      "chat",      "reply",               "brief conversational response without altering recording (put answer in say)" },
};

static const RosieIntentSchema k_meeting_schema = {
    .role_line    = "You are Rosie's live Meeting Companion voice interpreter.",
    .action_key   = "action",
    .extra_fields = NULL,
    .actions      = k_meeting_actions,
    .n_actions    = ROSIE_ARRAY_LEN(k_meeting_actions),
    .default_id   = -1,
    .include_say  = true,
};

const RosieIntentSchema *rosie_intent_meeting_schema(void) {
    return &k_meeting_schema;
}
