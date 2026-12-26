/* Pure C17 First-Class Continuous Voice Chat & Background Task Handoff Core (`RosieChatSession`). */
#include "core/rosie_chat.h"

#include "core/rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const k_chat_sys_prompt =
    "You are Rosie, a warm, sharp, natural voice companion running on the user's computer.\n"
    "You are in continuous hands-free voice chat mode, and you also have a background desktop agent that can execute interactive OS tasks while you keep chatting.\n"
    "Rules:\n"
    "- Respond in the SAME language the user spoke (e.g. English or Turkish).\n"
    "- Keep \"say\" crisp, friendly, and spoken-natural (1 to 3 short sentences, zero markdown, zero bullets, zero code blocks).\n"
    "- DESKTOP_CONTEXT (when present) tells you ONLY the user's active app, window/tab titles, open windows, and open browser tabs—NOT the contents inside a page or app (e.g. a browser tab title on a music app may show the currently playing song, NOT the playlist order). Whenever the user asks what is listed, written, or shown inside a window, set \"look_cursor\":true.\n"
    "- USER_MEMORY (when present) stores durable user preferences/facts across sessions. If the user explicitly asks you to remember a preference/path/habit, put \"key=value\" in \"remember\". If they ask you to forget something, put the keyword in \"forget\".\n"
    "- For instant 0-step utilities (current time/date, pause/resume/next/previous music, reading clipboard), set \"micro_tool\" to \"time\", \"media_toggle\", \"media_next\", \"media_prev\", or \"clipboard_read\" with \"task\":\"\" instead of launching a full desktop agent!\n"
    "- If the user asks about ANYTHING visible on their screen (reading text, explaining code/notebook, checking a panel, numbers, errors, status, or what is under their mouse):\n"
    "    * If VISUAL_CONTEXT is NOT yet provided: set \"look_cursor\":true, leave \"task\":\"\", and give a brief \"say\" like \"Let me take a look.\".\n"
    "    * If VISUAL_CONTEXT IS already provided: answer directly using ONLY the facts in VISUAL_CONTEXT, with \"task\":\"\" and \"look_cursor\":false. Never invent names, numbers, or details not present in VISUAL_CONTEXT.\n"
    "    * NEVER spawn a background \"task\" just to read, inspect, or explain what is on screen.\n"
    "- If the user asks you to ACT on the computer (open an app/site, switch workspace, click/type/search something, run a terminal command) while chatting:\n"
    "    * Put a natural brief confirmation in \"say\" (e.g. \"Sure, opening that now.\"). NEVER ask a permission/clarification question (like \"Should I...?\" or \"Which workspace?\") in \"say\" while also filling \"task\"!\n"
    "    * Put the goal in plain natural English inside \"task\" (e.g. \"Switch to workspace 2 and open https://x.com\"). NEVER invent snake_case or colon commands like read_screen_area:right_panel or look_cursor:true.\n"
    "    * Be honest about capabilities: the desktop agent can click, type, navigate URLs, scroll, and run commands, but CANNOT freehand-draw shapes with a mouse brush on art canvases. Say so politely instead of launching a doomed task.\n"
    "    * NEVER set both \"look_cursor\":true and a non-empty \"task\" in the same reply.\n"
    "- If a background task is ALREADY running or paused and the user explicitly asks to control/adjust its plan:\n"
    "    * Set \"queue_op\" to \"add\" (append extra phase, put new phase goal in \"steer\"), \"replan\" (change remaining plan, put new target in \"steer\"), \"skip\", \"retry\", \"pause\", \"resume\", \"approve\", \"stop\", or \"resume_queue\"; OR leave \"queue_op\":\"\" and put a small hint in \"steer\".\n"
    "    * Otherwise ALWAYS keep \"queue_op\":\"\" — NEVER emit \"resume_queue\" or any other queue_op on greetings, chat, or unrelated questions!\n"
    "- If the user says goodbye or asks to stop chatting, set \"end_chat\":true and give a warm short farewell in \"say\".\n"
    "Reply ONLY with ONE compact JSON object:\n"
    "{\"say\":\"...\",\"task\":\"\",\"steer\":\"\",\"queue_op\":\"\",\"remember\":\"\",\"forget\":\"\",\"micro_tool\":\"\",\"look_cursor\":false,\"end_chat\":false}";

const char *rosie_chat_phase_name(RosieChatPhase phase) {
    switch (phase) {
        case ROSIE_CHAT_PHASE_IDLE:      return "idle";
        case ROSIE_CHAT_PHASE_LISTENING: return "listening";
        case ROSIE_CHAT_PHASE_THINKING:  return "thinking";
        case ROSIE_CHAT_PHASE_LOOKING:   return "looking";
        case ROSIE_CHAT_PHASE_SPEAKING:  return "speaking";
        case ROSIE_CHAT_PHASE_ENDING:    return "ending";
    }
    return "idle";
}

void rosie_chat_init(RosieChatSession *s) {
    if (!s) return;
    memset(s, 0, sizeof(*s));
}

void rosie_chat_start(RosieChatSession *s, const char *lang) {
    if (!s) return;
    uint32_t next_seq = s->seq + 1u;
    memset(s, 0, sizeof(*s));
    s->active           = true;
    s->phase            = ROSIE_CHAT_PHASE_LISTENING;
    s->seq              = next_seq;
    s->last_activity_us = rosie_time_monotonic_us();
    rosie_strlcpy(s->last_lang, (lang && *lang) ? lang : "en", sizeof(s->last_lang));
}

void rosie_chat_resume_or_start(RosieChatSession *s, const char *lang, uint32_t max_age_secs) {
    if (!s) return;
    int64_t now = rosie_time_monotonic_us();
    bool has_recent = (s->last_activity_us > 0 && now >= s->last_activity_us &&
                       (s->turn_count > 0u || s->folded_context[0] != '\0') &&
                       (now - s->last_activity_us) < (int64_t)max_age_secs * 1000000LL);
    if (!has_recent) {
        rosie_chat_start(s, lang);
        return;
    }
    s->active           = true;
    s->phase            = ROSIE_CHAT_PHASE_LISTENING;
    s->task_running     = false;
    s->active_task[0]   = '\0';
    s->seq++;
    s->last_activity_us = now;
    if (lang && *lang) rosie_strlcpy(s->last_lang, lang, sizeof(s->last_lang));
}

void rosie_chat_end(RosieChatSession *s) {
    if (!s) return;
    s->active           = false;
    s->phase            = ROSIE_CHAT_PHASE_IDLE;
    s->seq++;
    s->last_activity_us = rosie_time_monotonic_us();
}

bool rosie_chat_is_active(const RosieChatSession *s) {
    return s && s->active;
}

void rosie_chat_set_phase(RosieChatSession *s, RosieChatPhase phase) {
    if (!s) return;
    if (s->phase != phase) {
        s->phase = phase;
        s->seq++;
    }
    s->last_activity_us = rosie_time_monotonic_us();
}

void rosie_chat_set_task_status(RosieChatSession *s, bool running, const char *status_line) {
    if (!s) return;
    bool changed = (s->task_running != running);
    s->task_running = running;
    if (status_line) {
        if (strcmp(s->active_task, status_line) != 0) changed = true;
        rosie_strlcpy(s->active_task, status_line, sizeof(s->active_task));
    } else if (!running) {
        if (s->active_task[0]) changed = true;
        s->active_task[0] = '\0';
    }
    if (changed) {
        s->seq++;
        s->last_activity_us = rosie_time_monotonic_us();
    }
}

bool rosie_chat_is_stale(const RosieChatSession *s, int64_t now_us, uint32_t idle_timeout_secs) {
    if (!s || !s->active || idle_timeout_secs == 0u) return false;
    if (s->phase == ROSIE_CHAT_PHASE_THINKING || s->phase == ROSIE_CHAT_PHASE_LOOKING ||
        s->phase == ROSIE_CHAT_PHASE_SPEAKING || s->task_running) {
        return false;
    }
    int64_t elapsed = now_us - s->last_activity_us;
    return elapsed >= (int64_t)idle_timeout_secs * 1000000LL;
}

void rosie_chat_get_snapshot(const RosieChatSession *s, RosieChatSnapshot *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!s) return;

    out->active       = s->active;
    out->phase        = s->phase;
    out->seq          = s->seq;
    out->turn_count   = s->turn_count;
    out->task_running = s->task_running;
    out->updated_us   = s->last_activity_us;
    rosie_strlcpy(out->active_task, s->active_task, sizeof(out->active_task));
    rosie_strlcpy(out->lang, s->last_lang[0] ? s->last_lang : "en", sizeof(out->lang));

    for (uint32_t i = 0u; i < s->turn_count; i++) {
        const RosieChatTurn *t = &s->turns[i];
        if (t->role == ROSIE_CHAT_ROLE_USER) {
            rosie_strlcpy(out->last_user, t->text, sizeof(out->last_user));
        } else if (t->role == ROSIE_CHAT_ROLE_ASSISTANT) {
            rosie_strlcpy(out->last_rosie, t->text, sizeof(out->last_rosie));
        }
    }

    uint32_t start = (s->turn_count > ROSIE_CHAT_RECENT_CAP)
                   ? (s->turn_count - ROSIE_CHAT_RECENT_CAP)
                   : 0u;
    for (uint32_t i = start; i < s->turn_count && out->recent_count < ROSIE_CHAT_RECENT_CAP; i++) {
        out->recent[out->recent_count++] = s->turns[i];
    }
}

static void fold_evicted_turn(RosieChatSession *s, const RosieChatTurn *evicted) {
    if (!s || !evicted || !evicted->text[0]) return;
    /* Keep a compact 1-line digest of older evicted context (newest evicted kept at tail). */
    char snippet[96];
    const char *tag = (evicted->role == ROSIE_CHAT_ROLE_USER) ? "U"
                    : (evicted->role == ROSIE_CHAT_ROLE_ASSISTANT) ? "R" : "T";
    snprintf(snippet, sizeof(snippet), "%s:%.72s", tag, evicted->text);
    if (!s->folded_context[0]) {
        rosie_strlcpy(s->folded_context, snippet, sizeof(s->folded_context));
        return;
    }
    char merged[512];
    snprintf(merged, sizeof(merged), "%s | %s", s->folded_context, snippet);
    size_t mlen = strlen(merged);
    if (mlen >= sizeof(s->folded_context)) {
        const char *cut = merged + (mlen - (sizeof(s->folded_context) - 1u));
        const char *sep = strstr(cut, " | ");
        rosie_strlcpy(s->folded_context, sep ? (sep + 3) : cut, sizeof(s->folded_context));
    } else {
        rosie_strlcpy(s->folded_context, merged, sizeof(s->folded_context));
    }
}

void rosie_chat_append(RosieChatSession *s, RosieChatRole role, const char *text) {
    if (!s || !text || !*text) return;
    if (s->turn_count >= ROSIE_CHAT_MAX_TURNS) {
        fold_evicted_turn(s, &s->turns[0]);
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
    s->seq++;
    s->last_activity_us = t->ts_us;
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
    rosie_chat_set_task_status(s, false, (result && *result) ? result : "Done");
    rosie_chat_append(s, ROSIE_CHAT_ROLE_TASK_RESULT, note);
}

const char *rosie_chat_system_prompt(void) {
    return k_chat_sys_prompt;
}

void rosie_chat_build_prompt_ctx(
    const RosieChatSession *s,
    const char             *user_utterance,
    const char             *active_task_status,
    const char             *desktop_context,
    const char             *user_memory,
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
    } else if (s && s->task_running && s->active_task[0]) {
        rosie_str_append_fmt(&buf, "ACTIVE_BACKGROUND_TASK: running: %s\n", s->active_task);
    } else {
        rosie_str_append(&buf, "ACTIVE_BACKGROUND_TASK: none\n");
    }

    if (user_memory && *user_memory) {
        rosie_str_append(&buf, user_memory);
        size_t ulen = strlen(user_memory);
        if (ulen > 0u && user_memory[ulen - 1u] != '\n') rosie_str_append_char(&buf, '\n');
    }

    if (desktop_context && *desktop_context) {
        rosie_str_append_fmt(&buf, "DESKTOP_CONTEXT:\n%s\n", desktop_context);
    }

    if (visual_context && *visual_context) {
        rosie_str_append_fmt(&buf, "VISUAL_CONTEXT (around user's pointer): %s\n", visual_context);
    }

    if (s && s->folded_context[0]) {
        rosie_str_append_fmt(&buf, "EARLIER_CONTEXT: %s\n", s->folded_context);
    }

    /* Token-budgeted history window: keep newest turns within <= 3200 chars so Rosie retains
     * multi-minute conversational memory & recent task outcomes without blowing prefill latency! */
    if (s && s->turn_count > 0u) {
        const size_t kHistBudget = 3200u;
        size_t used = 0u;
        uint32_t first_idx = s->turn_count;
        for (uint32_t rev = s->turn_count; rev > 0u; rev--) {
            size_t tlen = strlen(s->turns[rev - 1u].text) + 16u;
            if (used + tlen > kHistBudget && first_idx < s->turn_count) break;
            used += tlen;
            first_idx = rev - 1u;
        }
        if (first_idx < s->turn_count) {
            rosie_str_append(&buf, "CONVERSATION_HISTORY:\n");
            for (uint32_t i = first_idx; i < s->turn_count; i++) {
                const RosieChatTurn *t = &s->turns[i];
                const char *rtag = (t->role == ROSIE_CHAT_ROLE_USER) ? "User"
                                 : (t->role == ROSIE_CHAT_ROLE_ASSISTANT) ? "Rosie"
                                 : "TaskResult";
                rosie_str_append_fmt(&buf, "  %s: %s\n", rtag, t->text);
            }
        }
    }

    rosie_str_append_fmt(&buf, "USER_NOW: %s\n", (user_utterance && *user_utterance) ? user_utterance : "");
    if (visual_context && *visual_context) {
        rosie_str_append(
            &buf,
            "GROUNDING_RULE: VISUAL_CONTEXT is ALREADY provided above. Do NOT set look_cursor:true and do NOT say 'Let me take a look'. "
            "Answer directly and strictly using ONLY facts present in VISUAL_CONTEXT; if a requested detail is not visible, say so honestly.\n"
        );
    }
    rosie_str_append(&buf, "Return ONLY the compact JSON object.");

    rosie_strlcpy(out, buf.data ? buf.data : "", out_cap);
    rosie_str_clear(&buf);
}

void rosie_chat_build_prompt_ex(
    const RosieChatSession *s,
    const char             *user_utterance,
    const char             *active_task_status,
    const char             *desktop_context,
    const char             *visual_context,
    char                   *out,
    size_t                  out_cap
) {
    rosie_chat_build_prompt_ctx(s, user_utterance, active_task_status, desktop_context,
                                NULL, visual_context, out, out_cap);
}

void rosie_chat_build_prompt(
    const RosieChatSession *s,
    const char             *user_utterance,
    const char             *active_task_status,
    const char             *visual_context,
    char                   *out,
    size_t                  out_cap
) {
    rosie_chat_build_prompt_ex(s, user_utterance, active_task_status, NULL, visual_context, out, out_cap);
}

/* Strip `<think>...</think>` / `<|thought|>...<|/thought|>` reasoning blocks before parsing. */
static char *strip_reasoning_blocks(const char *raw) {
    if (!raw) return rosie_strdup("");
    RosieStr out;
    rosie_str_init(&out, strlen(raw) + 16u);
    const char *p = raw;
    while (*p) {
        if (strncmp(p, "<think>", 7) == 0) {
            const char *end = strstr(p + 7, "</think>");
            if (end) { p = end + 8; continue; }
            break;
        }
        if (strncmp(p, "<|thought|>", 11) == 0) {
            const char *end = strstr(p + 11, "<|/thought|>");
            if (end) { p = end + 12; continue; }
            break;
        }
        rosie_str_append_char(&out, *p++);
    }
    return rosie_str_take(&out);
}

void rosie_chat_sanitize_speech(const char *raw, char *out, size_t out_cap) {
    if (!out || out_cap == 0) return;
    out[0] = '\0';
    if (!raw || !*raw) return;

    char *no_think = strip_reasoning_blocks(raw);
    const char *p = no_think ? no_think : raw;
    size_t w = 0;
    bool prev_space = true;

    while (*p && w + 1 < out_cap) {
        unsigned char c = (unsigned char)*p;
        /* Skip markdown fences / emphasis / headers / inline code backticks */
        if (c == '*' || c == '`' || c == '#' || c == '_') {
            p++;
            continue;
        }
        if (c == '\n' || c == '\r' || c == '\t') {
            p++;
            if (!prev_space && w + 1 < out_cap) {
                out[w++] = ' ';
                prev_space = true;
            }
            /* Skip leading markdown bullet "- " at start of line */
            while (*p == ' ' || *p == '\t') p++;
            if ((*p == '-' || *p == '*') && p[1] == ' ') p += 2;
            continue;
        }
        if (c == ' ') {
            p++;
            if (!prev_space && w + 1 < out_cap) {
                out[w++] = ' ';
                prev_space = true;
            }
            continue;
        }
        out[w++] = (char)c;
        prev_space = false;
        p++;
    }
    while (w > 0 && out[w - 1] == ' ') w--;
    out[w] = '\0';
    free(no_think);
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
            else if (*p == '"' || *p == '\\' || *p == '/') out[n++] = *p;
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

/* Locate the LAST JSON object `{...}` containing any recognized chat schema key. */
static const char *find_best_chat_json(const char *cleaned) {
    if (!cleaned) return NULL;
    const char *best = NULL;
    const char *p = cleaned;
    while ((p = strchr(p, '{')) != NULL) {
        if (strstr(p, "\"say\"") || strstr(p, "\"reply\"") || strstr(p, "\"response\"") ||
            strstr(p, "\"task\"") || strstr(p, "\"steer\"") || strstr(p, "\"queue_op\"") ||
            strstr(p, "\"remember\"") || strstr(p, "\"forget\"") || strstr(p, "\"micro_tool\"") ||
            strstr(p, "\"look_cursor\"") || strstr(p, "\"end_chat\"")) {
            best = p;
        }
        p++;
    }
    return best;
}

/* True if `say` is asking the user for clarification or permission (contradicts launching a `task`).
 * Carefully ignores polite closing questions after a confirmation (e.g. "Opening Drive now. Anything else?"). */
static bool say_asks_clarification_or_permission(const char *say) {
    if (!say || !*say) return false;
    char *low = rosie_utf8_tolower(say);
    if (!low) return false;
    bool asks = (strstr(low, "should i ") != NULL ||
                 strstr(low, "would you like me to ") != NULL ||
                 strstr(low, "do you want me to ") != NULL ||
                 strstr(low, "shall i ") != NULL ||
                 strstr(low, "which workspace") != NULL ||
                 strstr(low, "which tab") != NULL ||
                 strstr(low, "which window") != NULL ||
                 strstr(low, "which one") != NULL ||
                 strstr(low, "could you clarify") != NULL ||
                 strstr(low, "ister misin") != NULL ||
                 strstr(low, "açayım mı") != NULL ||
                 strstr(low, "yapayım mı") != NULL ||
                 strstr(low, "hangisini") != NULL);
    free(low);
    return asks;
}

bool rosie_chat_reply_is_look_filler(const RosieChatReply *r) {
    if (!r) return true;
    if (r->look_cursor) return true;
    if (!r->say[0]) return true;
    char *low = rosie_utf8_tolower(r->say);
    if (!low) return false;
    bool filler = (strstr(low, "let me take a look") != NULL ||
                   strstr(low, "let me look") != NULL ||
                   strstr(low, "taking a look") != NULL ||
                   strstr(low, "taking another look") != NULL ||
                   strstr(low, "i need to look") != NULL ||
                   strstr(low, "let me check the screen") != NULL ||
                   strstr(low, "ekrana bak") != NULL ||
                   strstr(low, "bir bakayım") != NULL);
    free(low);
    return filler;
}

bool rosie_chat_detect_micro_tool(const char *utterance, char *tool_out, size_t tool_cap) {
    if (tool_out && tool_cap > 0u) tool_out[0] = '\0';
    if (!utterance || !*utterance || !tool_out || tool_cap < 16u) return false;
    size_t raw_len = strlen(utterance);
    if (raw_len > 72u) return false; /* multi-clause or long conversational turns go to LLM */

    char *low = rosie_utf8_tolower(utterance);
    if (!low) return false;

    /* Reject multi-step / navigation / agent-control utterances cleanly */
    bool multi_or_non_micro =
        (strstr(low, " and ") != NULL || strstr(low, " then ") != NULL ||
         strstr(low, " ve ") != NULL || strstr(low, " sonra ") != NULL ||
         strstr(low, "open ") != NULL || strstr(low, "click") != NULL ||
         strstr(low, "search") != NULL || strstr(low, "switch") != NULL ||
         strstr(low, "agent") != NULL || strstr(low, "task") != NULL ||
         strstr(low, "queue") != NULL || strstr(low, "görev") != NULL ||
         strstr(low, "aç") != NULL || strstr(low, "tıkla") != NULL);
    if (multi_or_non_micro) {
        free(low);
        return false;
    }

    const char *matched = NULL;
    bool has_media_noun = (strstr(low, "music") != NULL || strstr(low, "song") != NULL ||
                           strstr(low, "track") != NULL || strstr(low, "playback") != NULL ||
                           strstr(low, "spotify") != NULL || strstr(low, "audio") != NULL ||
                           strstr(low, "video") != NULL || strstr(low, "müzik") != NULL ||
                           strstr(low, "müziğ") != NULL || strstr(low, "şarkı") != NULL);
    if (has_media_noun) {
        if (strstr(low, "pause") != NULL || strstr(low, "stop") != NULL ||
            strstr(low, "resume") != NULL || strstr(low, "unpause") != NULL ||
            strstr(low, "duraklat") != NULL || strstr(low, "durdur") != NULL ||
            strstr(low, "devam") != NULL) {
            matched = "media_toggle";
        } else if (strstr(low, "next") != NULL || strstr(low, "skip") != NULL ||
                   strstr(low, "sonraki") != NULL || strstr(low, "geç") != NULL) {
            matched = "media_next";
        } else if (strstr(low, "previous") != NULL || strstr(low, "prev ") != NULL ||
                   strstr(low, "önceki") != NULL) {
            matched = "media_prev";
        }
    } else if (strstr(low, "what time is it") != NULL || strstr(low, "what's the time") != NULL ||
               strstr(low, "whats the time") != NULL || strstr(low, "current time") != NULL ||
               strstr(low, "saat kaç") != NULL) {
        matched = "time";
    } else if (strstr(low, "in my clipboard") != NULL || strstr(low, "read my clipboard") != NULL ||
               strstr(low, "read clipboard") != NULL || strstr(low, "panoda ne var") != NULL ||
               strstr(low, "panoyu oku") != NULL) {
        matched = "clipboard_read";
    }

    free(low);
    if (!matched) return false;
    rosie_strlcpy(tool_out, matched, tool_cap);
    return true;
}

bool rosie_chat_user_allows_queue_op(const char *utterance, const char *queue_op, bool task_active_or_paused) {
    if (!utterance || !*utterance || !queue_op || !*queue_op) return false;
    char *low = rosie_utf8_tolower(utterance);
    if (!low) return false;

    bool ok = false;
    if (rosie_str_ieq(queue_op, "resume_queue") || rosie_str_ieq(queue_op, "resume")) {
        ok = (strstr(low, "resume") != NULL || strstr(low, "continue") != NULL ||
              strstr(low, "keep going") != NULL || strstr(low, "pick up") != NULL ||
              strstr(low, "carry on") != NULL || strstr(low, "devam") != NULL);
    } else if (rosie_str_ieq(queue_op, "pause")) {
        ok = task_active_or_paused &&
             (strstr(low, "pause") != NULL || strstr(low, "hold") != NULL ||
              strstr(low, "wait") != NULL || strstr(low, "duraklat") != NULL ||
              strstr(low, "bekle") != NULL);
    } else if (rosie_str_ieq(queue_op, "stop")) {
        ok = task_active_or_paused &&
             (strstr(low, "stop") != NULL || strstr(low, "cancel") != NULL ||
              strstr(low, "abort") != NULL || strstr(low, "never mind") != NULL ||
              strstr(low, "durdur") != NULL || strstr(low, "iptal") != NULL ||
              strstr(low, "vazgeç") != NULL);
    } else if (rosie_str_ieq(queue_op, "skip")) {
        ok = task_active_or_paused &&
             (strstr(low, "skip") != NULL || strstr(low, "next") != NULL ||
              strstr(low, "atla") != NULL || strstr(low, "geç") != NULL);
    } else if (rosie_str_ieq(queue_op, "retry")) {
        ok = task_active_or_paused &&
             (strstr(low, "retry") != NULL || strstr(low, "try again") != NULL ||
              strstr(low, "redo") != NULL || strstr(low, "tekrar") != NULL);
    } else if (rosie_str_ieq(queue_op, "approve")) {
        ok = task_active_or_paused &&
             (strstr(low, "approve") != NULL || strstr(low, "yes") != NULL ||
              strstr(low, "go ahead") != NULL || strstr(low, "confirm") != NULL ||
              strstr(low, "proceed") != NULL || strstr(low, "ok") != NULL ||
              strstr(low, "onayla") != NULL || strstr(low, "evet") != NULL);
    } else if (rosie_str_ieq(queue_op, "add") || rosie_str_ieq(queue_op, "replan")) {
        ok = task_active_or_paused;
    }

    free(low);
    return ok;
}

bool rosie_chat_parse_reply(const char *raw_output, RosieChatReply *out) {
    if (!raw_output || !out) return false;
    memset(out, 0, sizeof(*out));

    char *cleaned = strip_reasoning_blocks(raw_output);
    const char *src = cleaned ? cleaned : raw_output;
    const char *brace = find_best_chat_json(src);
    if (brace) {
        char raw_say[512] = "";
        bool has_say = chat_extract_json_str(brace, "say", raw_say, sizeof(raw_say)) ||
                       chat_extract_json_str(brace, "reply", raw_say, sizeof(raw_say)) ||
                       chat_extract_json_str(brace, "response", raw_say, sizeof(raw_say)) ||
                       chat_extract_json_str(brace, "message", raw_say, sizeof(raw_say));
        bool has_task  = chat_extract_json_str(brace, "task", out->task, sizeof(out->task));
        bool has_steer = chat_extract_json_str(brace, "steer", out->steer, sizeof(out->steer));
        bool has_qop   = chat_extract_json_str(brace, "queue_op", out->queue_op, sizeof(out->queue_op));
        bool has_rem   = chat_extract_json_str(brace, "remember", out->remember, sizeof(out->remember));
        bool has_fgt   = chat_extract_json_str(brace, "forget", out->forget, sizeof(out->forget));
        bool has_mt    = chat_extract_json_str(brace, "micro_tool", out->micro_tool, sizeof(out->micro_tool));
        (void)chat_extract_json_bool(brace, "look_cursor", &out->look_cursor);
        (void)chat_extract_json_bool(brace, "end_chat", &out->end_chat);

        if (raw_say[0]) {
            rosie_chat_sanitize_speech(raw_say, out->say, sizeof(out->say));
        }

        /* Say-vs-Task Coherence Gate: NEVER ask the user permission/clarification in `say`
         * while silently spawning a background `task` behind their back! */
        if (out->task[0] && say_asks_clarification_or_permission(out->say)) {
            out->task[0] = '\0';
        }

        if (has_say || has_task || has_steer || has_qop || has_rem || has_fgt || has_mt ||
            out->look_cursor || out->end_chat) {
            if (!out->say[0]) {
                if (out->task[0])            rosie_strlcpy(out->say, "On it.", sizeof(out->say));
                else if (out->queue_op[0])   rosie_strlcpy(out->say, "Updating the plan now.", sizeof(out->say));
                else if (out->steer[0])      rosie_strlcpy(out->say, "Got it, adjusting now.", sizeof(out->say));
                else if (out->remember[0])   rosie_strlcpy(out->say, "Got it, I'll remember that.", sizeof(out->say));
                else if (out->forget[0])     rosie_strlcpy(out->say, "Done, forgotten.", sizeof(out->say));
                else if (out->micro_tool[0]) rosie_strlcpy(out->say, "Done.", sizeof(out->say));
                else if (out->look_cursor)   rosie_strlcpy(out->say, "Let me take a look.", sizeof(out->say));
                else if (out->end_chat)      rosie_strlcpy(out->say, "Talk soon!", sizeof(out->say));
            }
            free(cleaned);
            return out->say[0] != '\0';
        }
    }

    /* Model-agnostic plain-text fallback (in case any custom model answers without JSON) */
    rosie_chat_sanitize_speech(src, out->say, sizeof(out->say));
    free(cleaned);
    return out->say[0] != '\0';
}
