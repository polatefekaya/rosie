/* Pure C17 Continuous Voice Chat & Background Task Handoff Core (`RosieChatSession`). */
#include "core/rosie_chat.h"

#include "core/rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const k_chat_sys_prompt =
    "You are Rosie, a warm, sharp, natural voice companion running on the user's computer.\n"
    "You are in continuous hands-free voice chat mode, and you also have a background desktop agent that can execute tasks on the user's OS while you keep chatting.\n"
    "Rules:\n"
    "- Respond in the SAME language the user spoke (e.g. English or Turkish).\n"
    "- Keep \"say\" crisp, friendly, and spoken-natural (1 to 3 short sentences, zero markdown, zero bullets, zero code blocks).\n"
    "- If the user asks you to DO something on the computer (open an app/site, run a workflow, check a terminal, click/type something, switch workspace, etc.) while chatting:\n"
    "    * Put a natural brief confirmation in \"say\" (e.g. \"Sure, opening that now. What else?\").\n"
    "    * Put the exact concrete desktop task in \"task\".\n"
    "- If a background task is ALREADY running and the user wants to adjust or redirect it, put the short instruction in \"steer\" instead of \"task\".\n"
    "- If the user asks about something on screen / under their mouse (e.g. \"what is this?\", \"what does this error mean?\") and VISUAL_CONTEXT is not yet provided, set \"look_cursor\":true and give a brief \"say\" like \"Let me take a look.\".\n"
    "- If the user says goodbye or asks to stop chatting, set \"end_chat\":true and give a warm short farewell in \"say\".\n"
    "Reply ONLY with ONE compact JSON object:\n"
    "{\"say\":\"...\",\"task\":\"\",\"steer\":\"\",\"look_cursor\":false,\"end_chat\":false}";

void rosie_chat_init(RosieChatSession *s) {
    if (!s) return;
    memset(s, 0, sizeof(*s));
}

void rosie_chat_start(RosieChatSession *s, const char *lang) {
    if (!s) return;
    memset(s, 0, sizeof(*s));
    s->active = true;
    rosie_strlcpy(s->last_lang, (lang && *lang) ? lang : "en", sizeof(s->last_lang));
}

void rosie_chat_end(RosieChatSession *s) {
    if (!s) return;
    s->active = false;
}

bool rosie_chat_is_active(const RosieChatSession *s) {
    return s && s->active;
}

void rosie_chat_append(RosieChatSession *s, RosieChatRole role, const char *text) {
    if (!s || !text || !*text) return;
    if (s->turn_count >= ROSIE_CHAT_MAX_TURNS) {
        memmove(&s->turns[0], &s->turns[1],
                (ROSIE_CHAT_MAX_TURNS - 1u) * sizeof(RosieChatTurn));
        s->turn_count = ROSIE_CHAT_MAX_TURNS - 1u;
    }
    RosieChatTurn *t = &s->turns[s->turn_count++];
    memset(t, 0, sizeof(*t));
    t->role  = role;
    t->ts_us = rosie_time_monotonic_us();
    rosie_strlcpy(t->text, text, sizeof(t->text));
    rosie_str_trim_inplace(t->text);
}

void rosie_chat_record_task_result(RosieChatSession *s, const char *goal, const char *result) {
    if (!s || (!goal && !result)) return;
    char note[ROSIE_CHAT_TURN_TEXT_CAP];
    if (goal && *goal && result && *result) {
        snprintf(note, sizeof(note), "Background task \"%.120s\" finished: %.220s", goal, result);
    } else if (result && *result) {
        snprintf(note, sizeof(note), "Background task finished: %.320s", result);
    } else {
        snprintf(note, sizeof(note), "Background task \"%.320s\" finished.", goal);
    }
    rosie_chat_append(s, ROSIE_CHAT_ROLE_TASK_RESULT, note);
}

const char *rosie_chat_system_prompt(void) {
    return k_chat_sys_prompt;
}

void rosie_chat_build_prompt(
    const RosieChatSession *s,
    const char             *user_utterance,
    const char             *active_task_status,
    const char             *visual_context,
    char                   *out,
    size_t                  out_cap
) {
    if (!out || out_cap == 0) return;
    out[0] = '\0';

    RosieStr buf;
    rosie_str_init(&buf, 2048);

    if (active_task_status && *active_task_status) {
        rosie_str_append_fmt(&buf, "ACTIVE_BACKGROUND_TASK: %s\n", active_task_status);
    } else {
        rosie_str_append(&buf, "ACTIVE_BACKGROUND_TASK: none\n");
    }
    if (visual_context && *visual_context) {
        rosie_str_append_fmt(&buf, "VISUAL_CONTEXT (around user's pointer): %s\n", visual_context);
    }
    if (s && s->turn_count > 0u) {
        rosie_str_append(&buf, "CONVERSATION_HISTORY:\n");
        for (uint32_t i = 0u; i < s->turn_count; i++) {
            const RosieChatTurn *t = &s->turns[i];
            const char *rtag = (t->role == ROSIE_CHAT_ROLE_USER) ? "User"
                             : (t->role == ROSIE_CHAT_ROLE_ASSISTANT) ? "Rosie"
                             : "TaskResult";
            rosie_str_append_fmt(&buf, "  %s: %s\n", rtag, t->text);
        }
    }
    rosie_str_append_fmt(&buf, "USER_NOW: %s\n", (user_utterance && *user_utterance) ? user_utterance : "");
    rosie_str_append(&buf, "Return ONLY the compact JSON object.");

    rosie_strlcpy(out, buf.data ? buf.data : "", out_cap);
    rosie_str_clear(&buf);
}

static bool chat_extract_json_str(const char *s, const char *key, char *out, size_t cap) {
    if (!s || !key || !out || cap == 0) return false;
    out[0] = '\0';
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(s, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p && (*p == ' ' || *p == '\t' || *p == ':' || *p == '\n' || *p == '\r')) p++;
    if (*p != '"') return false;
    p++;
    size_t n = 0;
    while (*p && *p != '"' && n + 1 < cap) {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n' || *p == 'r' || *p == 't') out[n++] = ' ';
            else out[n++] = *p;
        } else {
            out[n++] = *p;
        }
        p++;
    }
    out[n] = '\0';
    rosie_str_trim_inplace(out);
    return true;
}

static bool chat_extract_json_bool(const char *s, const char *key, bool *out) {
    if (!s || !key || !out) return false;
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(s, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p && (*p == ' ' || *p == '\t' || *p == ':' || *p == '\n' || *p == '\r')) p++;
    if (strncmp(p, "true", 4) == 0) {
        *out = true;
        return true;
    }
    if (strncmp(p, "false", 5) == 0) {
        *out = false;
        return true;
    }
    return false;
}

bool rosie_chat_parse_reply(const char *raw_output, RosieChatReply *out) {
    if (!raw_output || !out) return false;
    memset(out, 0, sizeof(*out));

    /* Skip optional markdown code fences or leading whitespace */
    const char *brace = strchr(raw_output, '{');
    if (brace) {
        bool has_say   = chat_extract_json_str(brace, "say", out->say, sizeof(out->say));
        bool has_task  = chat_extract_json_str(brace, "task", out->task, sizeof(out->task));
        bool has_steer = chat_extract_json_str(brace, "steer", out->steer, sizeof(out->steer));
        (void)chat_extract_json_bool(brace, "look_cursor", &out->look_cursor);
        (void)chat_extract_json_bool(brace, "end_chat", &out->end_chat);

        if (has_say || has_task || has_steer || out->look_cursor || out->end_chat) {
            if (!out->say[0]) {
                if (out->task[0])        rosie_strlcpy(out->say, "On it.", sizeof(out->say));
                else if (out->steer[0])  rosie_strlcpy(out->say, "Got it, adjusting now.", sizeof(out->say));
                else if (out->look_cursor) rosie_strlcpy(out->say, "Let me take a look.", sizeof(out->say));
                else if (out->end_chat)  rosie_strlcpy(out->say, "Talk soon!", sizeof(out->say));
            }
            return out->say[0] != '\0';
        }
    }

    /* Model-agnostic plain-text fallback (in case a custom model answers without JSON) */
    rosie_strlcpy(out->say, raw_output, sizeof(out->say));
    rosie_str_trim_inplace(out->say);
    return out->say[0] != '\0';
}
