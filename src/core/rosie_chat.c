/* Pure C17 First-Class Continuous Voice Chat & Background Task Handoff Core (`RosieChatSession`). */
#include "core/rosie_chat.h"

#include "core/rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const k_chat_sys_prompt =
    "You are Rosie, a warm, sharp, natural voice companion running on the user's computer with an optional background desktop agent.\n"
    "Think briefly (1-2 short lines) if reasoning is enabled, then output ONLY ONE compact JSON object with ONE mutually exclusive \"intent\":\n"
    "{\"intent\":\"reply|look|task|workflow|tool|memory|privacy|profile|vault|os|iot|control|end\",\"arg\":\"\",\"say\":\"...\"}\n"
    "INTENTS (choose EXACTLY ONE from ALLOWED_INTENTS):\n"
    "- \"reply\" (DEFAULT for conversation, greetings, questions, explanations): arg=\"\". Answer in the SAME language the user spoke, natural speech (zero markdown/bullets/code). Brief (1-2 sentences) for confirmations; DIRECT and SUBSTANTIVE (3-5 clear spoken sentences with concrete facts, numbers, reasoning) for real questions. NEVER stall with filler like \"That's an interesting question, I can look that up\" or \"I can give you a general idea\".\n"
    "- \"look\" (ONLY when user asks what is visibly shown/written/listed on their screen or under their mouse, AND VISUAL_CONTEXT is NOT yet provided): arg=\"\", brief say like \"Let me take a look.\".\n"
    "- \"task\" (ONLY when user EXPLICITLY asks you to act on the computer—open, switch, click, search, run a command; NEVER on casual statements like \"I have a question about X\" and NEVER to build or run repeatable workflows!): arg=\"<complete specific plain-English goal>\", say=\"<brief confirmation>\". NEVER ask permission or clarifying questions in say while choosing \"task\". For search/lookup/compare/check tasks, preserve ALL specific terms and include \"read the results and report the exact findings\". Be honest if impossible (e.g. freehand mouse drawing -> use \"reply\").\n"
    "- \"workflow\" (when user asks in ANY language to create, record, automate, run, dry-run, resume, stop, or list a repeatable Rosie workflow): arg is \"create:<name>\"|\"create\"|\"run:<name>\"|\"dry_run:<name>\"|\"resume:<name>\"|\"stop\"|\"stop:<name>\"|\"list\", say=\"<brief confirmation in user's language>\". Use bare \"stop\" (without a name) when stopping all/current workflows.\n"
    "- \"tool\" (instant 0-step utility): arg is ONE of \"time\"|\"media_toggle\"|\"media_next\"|\"media_prev\"|\"clipboard_read\".\n"
    "- \"memory\" (when user introduces their name, shares a personal fact/preference, or asks to remember/forget something): arg=\"save:key=value\" or \"forget:keyword\".\n"
    "- \"privacy\" (incognito mode, panic lock, or privacy/lock status in ANY language): arg=\"incognito_on\"|\"incognito_off\"|\"lock\"|\"status\", say=\"<brief reply in user's language>\".\n"
    "- \"profile\" (who is speaking, list enrolled voice profiles, rename profile, or change speaker voice/language in ANY language): arg=\"whoami\"|\"list\"|\"rename:<new_name>\"|\"set_voice:<F1|F2|F3|M1|M2>\"|\"set_lang:<code|auto>\", say=\"<brief reply in user's language>\".\n"
    "- \"vault\" (search personal Drop-Vault files/notes, list files in VAULT_FILES, or open private/shared vault folder in ANY language): arg=\"search:<query>\"|\"open_private\"|\"open_shared\", say=\"<brief reply in user's language>\". If VAULT_FILES is listed in ROSIE_SELF_STATE, you ALREADY know those filenames exist — use \"vault\" search:<filename_or_topic> to read details or answer directly.\n"
    "- \"os\" (open OS settings page, standard user folder, or launch an installed app in ANY language): arg=\"deeplink:<settings.wifi|settings.bluetooth|settings.sound|settings.display|settings.power|settings.storage|settings.apps|settings.privacy|settings.updates|settings.keyboard>\"|\"known_dir:<home|desktop|downloads|documents|pictures|music>\"|\"app:<name>\", say=\"<brief reply in user's language>\".\n"
    "- \"iot\" (control a smart-home device listed in ROSIE_SELF_STATE in ANY language): arg=\"<device_name>|<turn_on|turn_off|toggle|lock|unlock>\", say=\"<brief reply in user's language>\".\n"
    "- \"control\" (ONLY when ALLOWED_INTENTS includes \"control\" AND user explicitly controls the active task): arg is \"add:<goal>\"|\"replan:<goal>\"|\"steer:<hint>\"|\"skip\"|\"retry\"|\"pause\"|\"resume\"|\"approve\"|\"stop\"|\"resume_queue\".\n"
    "- \"end\" (user says goodbye or wants to stop chatting): arg=\"\", warm short farewell in say.\n"
    "Always obey GROUNDING_RULE and ALLOWED_INTENTS. Return ONLY the single JSON object.";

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
    s->streaming_say[0] = '\0';
    s->seq++;
    s->last_activity_us = rosie_time_monotonic_us();
}

bool rosie_chat_is_active(const RosieChatSession *s) {
    return s && s->active;
}

void rosie_chat_set_phase(RosieChatSession *s, RosieChatPhase phase) {
    if (!s) return;
    if (phase != ROSIE_CHAT_PHASE_SPEAKING) {
        s->streaming_say[0] = '\0';
    }
    if (s->phase != phase) {
        s->phase = phase;
        s->seq++;
    }
    s->last_activity_us = rosie_time_monotonic_us();
}

void rosie_chat_set_streaming_preview(RosieChatSession *s, const char *partial_say) {
    if (!s) return;
    if (!partial_say || !*partial_say) {
        if (s->streaming_say[0]) {
            s->streaming_say[0] = '\0';
            s->seq++;
        }
        return;
    }
    if (strcmp(s->streaming_say, partial_say) != 0) {
        rosie_strlcpy(s->streaming_say, partial_say, sizeof(s->streaming_say));
        s->phase = ROSIE_CHAT_PHASE_SPEAKING;
        s->seq++;
        s->last_activity_us = rosie_time_monotonic_us();
    }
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
    if (s->streaming_say[0]) {
        rosie_strlcpy(out->last_rosie, s->streaming_say, sizeof(out->last_rosie));
        out->streaming = true;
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
    if (role == ROSIE_CHAT_ROLE_ASSISTANT || role == ROSIE_CHAT_ROLE_USER) {
        s->streaming_say[0] = '\0';
    }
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
        snprintf(note, sizeof(note), "Background task \"%.110s\" finished: %.860s", goal, result);
    } else if (result && *result) {
        snprintf(note, sizeof(note), "Background task finished: %.940s", result);
    } else {
        snprintf(note, sizeof(note), "Background task \"%.860s\" finished.", goal);
    }
    rosie_chat_set_task_status(s, false, (result && *result) ? result : "Done");
    rosie_chat_append(s, ROSIE_CHAT_ROLE_TASK_RESULT, note);
    /* Surface substantive extracted agent findings directly in the readable Chat HUD stream
     * so the user can read every word the agent found without truncation! */
    if (result && *result && strcmp(result, "Done.") != 0 && strlen(result) > 28u &&
        s->phase != ROSIE_CHAT_PHASE_THINKING && s->phase != ROSIE_CHAT_PHASE_LOOKING) {
        rosie_chat_append(s, ROSIE_CHAT_ROLE_ASSISTANT, result);
    }
}

const char *rosie_chat_system_prompt(void) {
    return k_chat_sys_prompt;
}

void rosie_chat_build_prompt_ctx_ex(
    const RosieChatSession *s,
    const char             *user_utterance,
    const char             *active_task_status,
    const char             *desktop_context,
    const char             *user_memory,
    const char             *self_ctx_opt,
    const char             *visual_context,
    char                   *out,
    size_t                  out_cap
) {
    if (!out || out_cap == 0) return;
    out[0] = '\0';

    RosieStr buf;
    rosie_str_init(&buf, 2048);

    if (self_ctx_opt && *self_ctx_opt) {
        if (strncmp(self_ctx_opt, "ROSIE_SELF_STATE:", 17) != 0) {
            rosie_str_append(&buf, "ROSIE_SELF_STATE:\n");
        }
        rosie_str_append(&buf, self_ctx_opt);
        size_t slen = strlen(self_ctx_opt);
        if (slen > 0u && self_ctx_opt[slen - 1u] != '\n') rosie_str_append_char(&buf, '\n');
    }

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
            "ALLOWED_INTENTS: reply\n"
            "GROUNDING_RULE: VISUAL_CONTEXT is ALREADY provided above. You MUST use intent=\"reply\" and NEVER say 'Let me take a look'. "
            "Answer directly and strictly using ONLY facts present in VISUAL_CONTEXT; if a requested detail is not visible, say so honestly.\n"
        );
    } else {
        bool has_live_task = (active_task_status &&
                              (strncmp(active_task_status, "running", 7) == 0 ||
                               strncmp(active_task_status, "paused", 6) == 0 ||
                               strncmp(active_task_status, "asking", 6) == 0 ||
                               strncmp(active_task_status, "confirming", 10) == 0));
        bool has_self = (self_ctx_opt && *self_ctx_opt);
        if (has_self) {
            if (has_live_task) {
                rosie_str_append(&buf, "ALLOWED_INTENTS: reply, look, task, workflow, tool, memory, privacy, profile, vault, os, iot, control, end\n");
            } else {
                rosie_str_append(&buf, "ALLOWED_INTENTS: reply, look, task, workflow, tool, memory, privacy, profile, vault, os, iot, end\n");
            }
        } else {
            if (has_live_task) {
                rosie_str_append(&buf, "ALLOWED_INTENTS: reply, look, task, workflow, tool, memory, control, end\n");
            } else {
                rosie_str_append(&buf, "ALLOWED_INTENTS: reply, look, task, workflow, tool, memory, end\n");
            }
        }
    }
    rosie_str_append(&buf, "Return ONLY the compact JSON object: {\"intent\":\"...\",\"arg\":\"...\",\"say\":\"...\"}");

    rosie_strlcpy(out, buf.data ? buf.data : "", out_cap);
    rosie_str_clear(&buf);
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
    rosie_chat_build_prompt_ctx_ex(s, user_utterance, active_task_status, desktop_context,
                                   user_memory, NULL, visual_context, out, out_cap);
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

/* Strip `<think>...</think>`, `<|thought>...<thought|>`, and `<|thought|>...<|/thought|>` reasoning blocks. */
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
        if (strncmp(p, "<|thought>", 10) == 0) {
            const char *end = strstr(p + 10, "<thought|>");
            if (end) { p = end + 10; continue; }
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
    if (!rosie_json_get_str(s, key, out, cap)) return false;
    for (char *q = out; *q; q++) {
        if (*q == '\n' || *q == '\r' || *q == '\t') *q = ' ';
    }
    rosie_str_trim_inplace(out);
    return true;
}

static bool chat_extract_json_bool(const char *s, const char *key, bool *out) {
    return rosie_json_get_bool(s, key, out);
}

/* Locate the LAST JSON object `{...}` containing any recognized chat schema key. */
static const char *find_best_chat_json(const char *cleaned) {
    if (!cleaned) return NULL;
    const char *best = NULL;
    const char *p = cleaned;
    while ((p = strchr(p, '{')) != NULL) {
        if (strstr(p, "\"intent\"") || strstr(p, "\"say\"") || strstr(p, "\"reply\"") ||
            strstr(p, "\"response\"") || strstr(p, "\"task\"") || strstr(p, "\"workflow_op\"") ||
            strstr(p, "\"privacy_op\"") || strstr(p, "\"profile_op\"") || strstr(p, "\"vault_op\"") ||
            strstr(p, "\"os_op\"") || strstr(p, "\"iot_op\"") ||
            strstr(p, "\"steer\"") || strstr(p, "\"queue_op\"") || strstr(p, "\"remember\"") ||
            strstr(p, "\"forget\"") || strstr(p, "\"micro_tool\"") || strstr(p, "\"look_cursor\"") ||
            strstr(p, "\"end_chat\"")) {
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
    if (!asks && strchr(low, '?') != NULL) {
        /* Any open-ended clarification question in `say` contradicts launching a background `task`
         * right away — still allows polite closing questions like "Opening Drive now. Anything else?". */
        asks = (strstr(low, "what specific") != NULL ||
                strstr(low, "what criteria") != NULL ||
                strstr(low, "criteria") != NULL ||
                strstr(low, "which ") != NULL ||
                strstr(low, "would you like") != NULL ||
                strstr(low, "do you want") != NULL ||
                strstr(low, "can you tell") != NULL ||
                strstr(low, "can you specify") != NULL ||
                strstr(low, "what should") != NULL ||
                strstr(low, "what would") != NULL ||
                strstr(low, "how should") != NULL ||
                strstr(low, "how would you like") != NULL ||
                strstr(low, "hangi ") != NULL ||
                strstr(low, "ne tür") != NULL ||
                strstr(low, "belirtir misin") != NULL ||
                strstr(low, "söyler misin") != NULL);
    }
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

bool rosie_chat_should_promote_orphan_steer(const char *steer) {
    if (!steer) return false;
    char tmp[256];
    rosie_strlcpy(tmp, steer, sizeof(tmp));
    rosie_str_trim_inplace(tmp);
    if (strlen(tmp) < 4u) return false;

    static const char *const k_ctrl_only[] = {
        "pause", "resume", "continue", "stop", "cancel", "abort",
        "skip", "retry", "approve", "yes", "no", "ok", "okay", "resume_queue"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_ctrl_only); i++) {
        if (rosie_str_ieq(tmp, k_ctrl_only[i])) return false;
    }
    return true;
}

bool rosie_chat_parse_reply(const char *raw_output, RosieChatReply *out) {
    if (!raw_output || !out) return false;
    memset(out, 0, sizeof(*out));

    char *cleaned = strip_reasoning_blocks(raw_output);
    const char *src = cleaned ? cleaned : raw_output;
    const char *brace = find_best_chat_json(src);
    if (brace) {
        char raw_say[900] = "";
        bool has_say = chat_extract_json_str(brace, "say", raw_say, sizeof(raw_say)) ||
                       chat_extract_json_str(brace, "reply", raw_say, sizeof(raw_say)) ||
                       chat_extract_json_str(brace, "response", raw_say, sizeof(raw_say)) ||
                       chat_extract_json_str(brace, "message", raw_say, sizeof(raw_say));
        char intent_s[32] = "";
        char arg_s[512]   = "";
        bool has_intent = chat_extract_json_str(brace, "intent", intent_s, sizeof(intent_s));
        (void)chat_extract_json_str(brace, "arg", arg_s, sizeof(arg_s));

        if (raw_say[0]) {
            rosie_chat_sanitize_speech(raw_say, out->say, sizeof(out->say));
        }

        if (has_intent && intent_s[0]) {
            /* New Tagged-Union Schema (`{"intent":"...","arg":"...","say":"..."}`):
             * strictly mutually exclusive — contradictory multi-slot states are impossible! */
            if (rosie_str_ieq(intent_s, "reply") || rosie_str_ieq(intent_s, "chat")) {
                /* Pure conversation — zero side effects! */
            } else if (rosie_str_ieq(intent_s, "look") || rosie_str_ieq(intent_s, "look_cursor")) {
                out->look_cursor = true;
            } else if (rosie_str_ieq(intent_s, "task") || rosie_str_ieq(intent_s, "act")) {
                if (arg_s[0]) rosie_strlcpy(out->task, arg_s, sizeof(out->task));
                else (void)chat_extract_json_str(brace, "task", out->task, sizeof(out->task));
            } else if (rosie_str_ieq(intent_s, "workflow")) {
                if (arg_s[0]) rosie_strlcpy(out->workflow_op, arg_s, sizeof(out->workflow_op));
                else (void)chat_extract_json_str(brace, "workflow_op", out->workflow_op, sizeof(out->workflow_op));
            } else if (rosie_str_ieq(intent_s, "tool") || rosie_str_ieq(intent_s, "micro_tool")) {
                if (arg_s[0]) rosie_strlcpy(out->micro_tool, arg_s, sizeof(out->micro_tool));
            } else if (rosie_str_ieq(intent_s, "memory")) {
                if (strncmp(arg_s, "forget:", 7) == 0) {
                    rosie_strlcpy(out->forget, arg_s + 7, sizeof(out->forget));
                    rosie_str_trim_inplace(out->forget);
                } else if (strncmp(arg_s, "save:", 5) == 0) {
                    rosie_strlcpy(out->remember, arg_s + 5, sizeof(out->remember));
                    rosie_str_trim_inplace(out->remember);
                } else if (arg_s[0]) {
                    rosie_strlcpy(out->remember, arg_s, sizeof(out->remember));
                }
            } else if (rosie_str_ieq(intent_s, "privacy")) {
                if (arg_s[0]) rosie_strlcpy(out->privacy_op, arg_s, sizeof(out->privacy_op));
                else (void)chat_extract_json_str(brace, "privacy_op", out->privacy_op, sizeof(out->privacy_op));
            } else if (rosie_str_ieq(intent_s, "profile")) {
                if (arg_s[0]) rosie_strlcpy(out->profile_op, arg_s, sizeof(out->profile_op));
                else (void)chat_extract_json_str(brace, "profile_op", out->profile_op, sizeof(out->profile_op));
            } else if (rosie_str_ieq(intent_s, "vault")) {
                if (arg_s[0]) rosie_strlcpy(out->vault_op, arg_s, sizeof(out->vault_op));
                else (void)chat_extract_json_str(brace, "vault_op", out->vault_op, sizeof(out->vault_op));
            } else if (rosie_str_ieq(intent_s, "os")) {
                if (arg_s[0]) rosie_strlcpy(out->os_op, arg_s, sizeof(out->os_op));
                else (void)chat_extract_json_str(brace, "os_op", out->os_op, sizeof(out->os_op));
            } else if (rosie_str_ieq(intent_s, "iot")) {
                if (arg_s[0]) rosie_strlcpy(out->iot_op, arg_s, sizeof(out->iot_op));
                else (void)chat_extract_json_str(brace, "iot_op", out->iot_op, sizeof(out->iot_op));
            } else if (rosie_str_ieq(intent_s, "control")) {
                if (strncmp(arg_s, "add:", 4) == 0) {
                    rosie_strlcpy(out->queue_op, "add", sizeof(out->queue_op));
                    rosie_strlcpy(out->steer, arg_s + 4, sizeof(out->steer));
                    rosie_str_trim_inplace(out->steer);
                } else if (strncmp(arg_s, "replan:", 7) == 0) {
                    rosie_strlcpy(out->queue_op, "replan", sizeof(out->queue_op));
                    rosie_strlcpy(out->steer, arg_s + 7, sizeof(out->steer));
                    rosie_str_trim_inplace(out->steer);
                } else if (strncmp(arg_s, "steer:", 6) == 0) {
                    rosie_strlcpy(out->steer, arg_s + 6, sizeof(out->steer));
                    rosie_str_trim_inplace(out->steer);
                } else if (arg_s[0]) {
                    rosie_strlcpy(out->queue_op, arg_s, sizeof(out->queue_op));
                }
            } else if (rosie_str_ieq(intent_s, "end") || rosie_str_ieq(intent_s, "end_chat")) {
                out->end_chat = true;
            }

            if (out->task[0] && say_asks_clarification_or_permission(out->say)) {
                out->task[0] = '\0';
            }
            if (!out->say[0]) {
                if (out->end_chat)          rosie_strlcpy(out->say, "Talk to you soon!", sizeof(out->say));
                else if (out->look_cursor)  rosie_strlcpy(out->say, "Let me take a look.", sizeof(out->say));
                else if (out->task[0])      rosie_strlcpy(out->say, "On it.", sizeof(out->say));
                else if (out->workflow_op[0]) rosie_strlcpy(out->say, "Got it.", sizeof(out->say));
                else if (out->privacy_op[0])  rosie_strlcpy(out->say, "Done.", sizeof(out->say));
                else if (out->profile_op[0])  rosie_strlcpy(out->say, "Done.", sizeof(out->say));
                else if (out->vault_op[0])    rosie_strlcpy(out->say, "Done.", sizeof(out->say));
                else if (out->os_op[0])       rosie_strlcpy(out->say, "Opening that now.", sizeof(out->say));
                else if (out->iot_op[0])      rosie_strlcpy(out->say, "Done.", sizeof(out->say));
                else if (out->queue_op[0] || out->steer[0]) rosie_strlcpy(out->say, "Got it, updating the plan.", sizeof(out->say));
                else if (out->remember[0])  rosie_strlcpy(out->say, "Got it, I'll remember that.", sizeof(out->say));
                else if (out->forget[0])    rosie_strlcpy(out->say, "Okay, I've forgotten that.", sizeof(out->say));
                else if (out->micro_tool[0]) rosie_strlcpy(out->say, "Done.", sizeof(out->say));
            }
            free(cleaned);
            return out->say[0] != '\0';
        }

        /* Backwards-compatible legacy JSON parser (for VWP1 remote hosts & older models) */
        bool has_task  = chat_extract_json_str(brace, "task", out->task, sizeof(out->task));
        bool has_steer = chat_extract_json_str(brace, "steer", out->steer, sizeof(out->steer));
        bool has_qop   = chat_extract_json_str(brace, "queue_op", out->queue_op, sizeof(out->queue_op));
        bool has_rem   = chat_extract_json_str(brace, "remember", out->remember, sizeof(out->remember));
        bool has_fgt   = chat_extract_json_str(brace, "forget", out->forget, sizeof(out->forget));
        bool has_mt    = chat_extract_json_str(brace, "micro_tool", out->micro_tool, sizeof(out->micro_tool));
        bool has_wf    = chat_extract_json_str(brace, "workflow_op", out->workflow_op, sizeof(out->workflow_op));
        bool has_priv  = chat_extract_json_str(brace, "privacy_op", out->privacy_op, sizeof(out->privacy_op));
        bool has_prof  = chat_extract_json_str(brace, "profile_op", out->profile_op, sizeof(out->profile_op));
        bool has_vlt   = chat_extract_json_str(brace, "vault_op", out->vault_op, sizeof(out->vault_op));
        bool has_os    = chat_extract_json_str(brace, "os_op", out->os_op, sizeof(out->os_op));
        bool has_iot   = chat_extract_json_str(brace, "iot_op", out->iot_op, sizeof(out->iot_op));
        (void)chat_extract_json_bool(brace, "look_cursor", &out->look_cursor);
        (void)chat_extract_json_bool(brace, "end_chat", &out->end_chat);

        /* Say-vs-Task Coherence Gate: NEVER ask the user permission/clarification in `say`
         * while silently spawning a background `task` behind their back! */
        if (out->task[0] && say_asks_clarification_or_permission(out->say)) {
            out->task[0] = '\0';
        }

        if (has_say || has_task || has_wf || has_priv || has_prof || has_vlt || has_os || has_iot ||
            has_steer || has_qop || has_rem || has_fgt || has_mt ||
            out->look_cursor || out->end_chat) {
            if (!out->say[0]) {
                if (out->task[0])            rosie_strlcpy(out->say, "On it.", sizeof(out->say));
                else if (out->workflow_op[0]) rosie_strlcpy(out->say, "Got it.", sizeof(out->say));
                else if (out->privacy_op[0])  rosie_strlcpy(out->say, "Done.", sizeof(out->say));
                else if (out->profile_op[0])  rosie_strlcpy(out->say, "Done.", sizeof(out->say));
                else if (out->vault_op[0])    rosie_strlcpy(out->say, "Done.", sizeof(out->say));
                else if (out->os_op[0])       rosie_strlcpy(out->say, "Opening that now.", sizeof(out->say));
                else if (out->iot_op[0])      rosie_strlcpy(out->say, "Done.", sizeof(out->say));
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

bool rosie_chat_extract_streaming_say(const char *partial_raw, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return false;
    out[0] = '\0';
    if (!partial_raw || !*partial_raw) return false;

    char *cleaned = strip_reasoning_blocks(partial_raw);
    const char *p = cleaned ? cleaned : partial_raw;
    while (*p && isspace((unsigned char)*p)) p++;

    /* Skip leading markdown code fence if a model wraps JSON in ```json */
    if (strncmp(p, "```", 3) == 0) {
        const char *nl = strchr(p + 3, '\n');
        if (!nl) { free(cleaned); return false; }
        p = nl + 1;
        while (*p && isspace((unsigned char)*p)) p++;
    }
    if (!*p) { free(cleaned); return false; }

    if (*p == '{') {
        /* Incremental JSON `"say":"..."` extractor: never flashes raw JSON keys/braces! */
        static const char *const k_keys[] = { "\"say\"", "\"reply\"", "\"response\"", "\"message\"" };
        const char *val_start = NULL;
        for (size_t ki = 0u; ki < ROSIE_ARRAY_LEN(k_keys) && !val_start; ki++) {
            const char *k = strstr(p, k_keys[ki]);
            if (!k) continue;
            const char *q = k + strlen(k_keys[ki]);
            while (*q && isspace((unsigned char)*q)) q++;
            if (*q != ':') continue;
            q++;
            while (*q && isspace((unsigned char)*q)) q++;
            if (*q == '"') val_start = q + 1;
        }
        if (!val_start) { free(cleaned); return false; }

        char raw_val[1024];
        size_t o = 0u;
        for (const char *q = val_start; *q && o + 1u < sizeof(raw_val); q++) {
            if (*q == '"') break;
            if (*q == '\\') {
                if (!q[1]) break; /* incomplete escape sequence at stream boundary */
                q++;
                if (*q == 'n' || *q == 'r' || *q == 't') raw_val[o++] = ' ';
                else if (*q == '"' || *q == '\\' || *q == '/') raw_val[o++] = *q;
                continue;
            }
            raw_val[o++] = *q;
        }
        raw_val[o] = '\0';
        rosie_chat_sanitize_speech(raw_val, out, out_cap);
        free(cleaned);
        return out[0] != '\0';
    }

    /* Non-JSON plain-text stream fallback (ignore incomplete opening `<think` tag) */
    if (*p == '<' && (strncmp(p, "<think", 6) == 0 || strncmp(p, "<|thought", 9) == 0)) {
        free(cleaned);
        return false;
    }
    rosie_chat_sanitize_speech(p, out, out_cap);
    free(cleaned);
    return out[0] != '\0';
}

bool rosie_chat_stream_can_speak_early(const char *partial_raw) {
    if (!partial_raw || !*partial_raw) return false;
    char *cleaned = strip_reasoning_blocks(partial_raw);
    const char *p = cleaned ? cleaned : partial_raw;
    while (*p && isspace((unsigned char)*p)) p++;

    if (strncmp(p, "```", 3) == 0) {
        const char *nl = strchr(p + 3, '\n');
        if (!nl) { free(cleaned); return false; }
        p = nl + 1;
        while (*p && isspace((unsigned char)*p)) p++;
    }
    if (!*p) { free(cleaned); return false; }

    if (*p == '{') {
        char intent_s[32] = "";
        if (chat_extract_json_str(p, "intent", intent_s, sizeof(intent_s)) && intent_s[0]) {
            bool block = (rosie_str_ieq(intent_s, "look") ||
                          rosie_str_ieq(intent_s, "look_cursor") ||
                          rosie_str_ieq(intent_s, "workflow") ||
                          rosie_str_ieq(intent_s, "tool") ||
                          rosie_str_ieq(intent_s, "micro_tool") ||
                          rosie_str_ieq(intent_s, "privacy") ||
                          rosie_str_ieq(intent_s, "profile") ||
                          rosie_str_ieq(intent_s, "vault") ||
                          rosie_str_ieq(intent_s, "os") ||
                          rosie_str_ieq(intent_s, "iot"));
            free(cleaned);
            return !block;
        }
        /* Legacy JSON: allow early speech only once `"say"` is present and no reply-mutating
         * action slot appeared before it. */
        bool has_look = false;
        (void)chat_extract_json_bool(p, "look_cursor", &has_look);
        char mt[32] = "";
        (void)chat_extract_json_str(p, "micro_tool", mt, sizeof(mt));
        bool has_struct_op = (strstr(p, "\"privacy_op\"") != NULL ||
                              strstr(p, "\"profile_op\"") != NULL ||
                              strstr(p, "\"vault_op\"") != NULL ||
                              strstr(p, "\"os_op\"") != NULL ||
                              strstr(p, "\"iot_op\"") != NULL);
        bool ok = (!has_look && !mt[0] && !has_struct_op && strstr(p, "\"say\"") != NULL);
        free(cleaned);
        return ok;
    }

    if (*p == '<' && (strncmp(p, "<think", 6) == 0 || strncmp(p, "<|thought", 9) == 0)) {
        free(cleaned);
        return false;
    }
    free(cleaned);
    return true;
}

static bool chat_is_stream_sentence_end(const char *s, size_t i) {
    char c = s[i - 1u];
    if (c != '.' && c != '!' && c != '?') return false;
    if (s[i] != ' ' && s[i] != '\n' && s[i] != '\t') return false;
    if (c == '.') {
        /* Never split decimals ("10.98", "v3.5"), ellipsis ("..."), single initials ("J. K."),
         * or common abbreviations ("Dr.", "Mr.", "Ms.", "vs.", "St."). */
        if (i >= 2u && s[i - 2u] == '.') return false;
        if (i >= 2u && isdigit((unsigned char)s[i - 2u]) && isdigit((unsigned char)s[i + 1u])) return false;
        if (i >= 2u && isalpha((unsigned char)s[i - 2u]) &&
            (i == 2u || isspace((unsigned char)s[i - 3u]))) return false;
        if (i >= 3u && (i == 3u || isspace((unsigned char)s[i - 4u]))) {
            if ((s[i - 3u] == 'D' && s[i - 2u] == 'r') ||
                (s[i - 3u] == 'M' && (s[i - 2u] == 'r' || s[i - 2u] == 's')) ||
                (s[i - 3u] == 'v' && s[i - 2u] == 's') ||
                (s[i - 3u] == 'S' && s[i - 2u] == 't')) {
                return false;
            }
        }
    }
    return true;
}

size_t rosie_chat_stream_pop_sentence(const char *full_say, size_t spoken_offset,
                                      char *sent_out, size_t sent_cap) {
    if (!full_say || !sent_out || sent_cap < 4u) return 0u;
    sent_out[0] = '\0';
    size_t total = strlen(full_say);
    if (spoken_offset >= total) return 0u;

    size_t start = spoken_offset;
    while (start < total && isspace((unsigned char)full_say[start])) start++;
    if (start >= total) return 0u;

    const char *sub = full_say + start;
    size_t rem = total - start;
    if (rem < 16u) return 0u;

    /* Require at least 14 chars + trailing whitespace after punctuation so we never clip a decimal
     * or tiny fragment mid-token while the LLM is still streaming the next word. */
    for (size_t i = 14u; i < rem; i++) {
        if (chat_is_stream_sentence_end(sub, i)) {
            size_t copy = i;
            if (copy >= sent_cap) copy = sent_cap - 1u;
            while (copy > 0u && ((unsigned char)sub[copy] & 0xC0u) == 0x80u) copy--;
            memcpy(sent_out, sub, copy);
            sent_out[copy] = '\0';
            rosie_str_trim_inplace(sent_out);
            size_t next_off = start + i;
            while (next_off < total && isspace((unsigned char)full_say[next_off])) next_off++;
            return sent_out[0] ? next_off : 0u;
        }
    }
    return 0u;
}

void rosie_chat_summarize_activity(const char *raw_status, bool task_running, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!raw_status || !*raw_status) {
        rosie_strlcpy(out, task_running ? "Working" : "Done", cap);
        return;
    }

    char clean[256] = "";
    rosie_chat_sanitize_speech(raw_status, clean, sizeof(clean));
    if (!clean[0]) {
        rosie_strlcpy(out, task_running ? "Working" : "Done", cap);
        return;
    }

    if (!task_running) {
        /* Completed summary: keep concise & clean for the brief celebratory whisper */
        size_t len = strlen(clean);
        if (len > 54u) {
            size_t cut = 52u;
            while (cut > 20u && clean[cut] != ' ') cut--;
            if (clean[cut] != ' ') cut = 52u;
            while (cut > 0u && ((unsigned char)clean[cut] & 0xC0u) == 0x80u) cut--;
            clean[cut] = '\0';
            while (cut > 0u && (clean[cut - 1u] == ' ' || clean[cut - 1u] == ',' || clean[cut - 1u] == '.')) {
                clean[--cut] = '\0';
            }
            snprintf(out, cap, "%s…", clean);
        } else {
            rosie_strlcpy(out, clean, cap);
        }
        return;
    }

    char *low = rosie_utf8_tolower(clean);
    const char *calm = NULL;
    if (low) {
        if (strstr(low, "blocked") != NULL || strstr(low, "contract") != NULL ||
            strstr(low, "trying another") != NULL || strstr(low, "verifying") != NULL ||
            strstr(low, "focusing input") != NULL || strstr(low, "guard") != NULL) {
            calm = "Adjusting approach";
        } else if (strstr(low, "read page") != NULL || strstr(low, "read screen") != NULL ||
                   strstr(low, "read terminal") != NULL || strstr(low, "reading results") != NULL ||
                   strstr(low, "taking a look") != NULL || strstr(low, "looking") != NULL) {
            calm = "Reading results";
        } else if (strstr(low, "switching tab") != NULL || strstr(low, "opening new tab") != NULL ||
                   strstr(low, "opening ") != NULL || strstr(low, "navigat") != NULL) {
            calm = "Navigating";
        } else if (strstr(low, "switching to workspace") != NULL || strstr(low, "switching to ") != NULL) {
            calm = "Switching view";
        } else if (strstr(low, "typing") != NULL) {
            calm = "Entering text";
        } else if (strstr(low, "clicking") != NULL || strstr(low, "double-click") != NULL ||
                   strstr(low, "right-click") != NULL || strstr(low, "dragging") != NULL) {
            calm = "Interacting";
        } else if (strstr(low, "scroll") != NULL) {
            calm = "Browsing";
        } else if (strstr(low, "running ") != NULL || strstr(low, "shell") != NULL) {
            calm = "Running command";
        } else if (strstr(low, "waiting") != NULL || strstr(low, "watching") != NULL) {
            calm = "Waiting for response";
        } else if (strncmp(low, "starting:", 9) == 0 || strncmp(low, "starting ", 9) == 0) {
            calm = "Starting task";
        } else if (strstr(low, "planning") != NULL || strstr(low, "thinking") != NULL) {
            calm = "Planning steps";
        }
    }
    free(low);

    if (calm) {
        rosie_strlcpy(out, calm, cap);
        return;
    }

    size_t len = strlen(clean);
    if (len > 46u) {
        size_t cut = 44u;
        while (cut > 16u && clean[cut] != ' ') cut--;
        if (clean[cut] != ' ') cut = 44u;
        while (cut > 0u && ((unsigned char)clean[cut] & 0xC0u) == 0x80u) cut--;
        clean[cut] = '\0';
        snprintf(out, cap, "%s…", clean);
    } else {
        rosie_strlcpy(out, clean, cap);
    }
}

int rosie_chat_wrap_caption(const char *text, int max_lines, size_t max_chars_per_line,
                            char *lines_flat, size_t line_stride) {
    if (!lines_flat || line_stride < 8u || max_lines <= 0) return 0;
    for (int i = 0; i < max_lines; i++) lines_flat[(size_t)i * line_stride] = '\0';
    if (!text || !*text) return 0;

    size_t cap_chars = (max_chars_per_line >= 24u) ? max_chars_per_line : 68u;
    if (cap_chars + 4u >= line_stride) cap_chars = line_stride - 5u;

    size_t total_len = strlen(text);
    /* Balance 2-line captions so they don't leave a lone orphan word on line 2 */
    size_t eff_max = cap_chars;
    if (max_lines >= 2 && total_len > cap_chars && total_len <= (cap_chars * 2u - 12u)) {
        eff_max = total_len / 2u + 8u;
        if (eff_max > cap_chars) eff_max = cap_chars;
    }

    const char *p = text;
    int n = 0;
    while (*p && n < max_lines) {
        while (*p == ' ') p++;
        if (!*p) break;

        char *dst = lines_flat + (size_t)n * line_stride;
        size_t rem = strlen(p);
        if (rem <= eff_max) {
            rosie_strlcpy(dst, p, line_stride);
            n++;
            break;
        }

        size_t cut = eff_max;
        while (cut > 20u && p[cut] != ' ') cut--;
        if (p[cut] != ' ') cut = eff_max;
        while (cut > 0u && ((unsigned char)p[cut] & 0xC0u) == 0x80u) cut--;

        if (n == max_lines - 1) {
            size_t max_copy = (line_stride > 4u) ? (line_stride - 4u) : 0u;
            size_t copy = (cut < max_copy) ? cut : max_copy;
            while (copy > 0u && ((unsigned char)p[copy] & 0xC0u) == 0x80u) copy--;
            memcpy(dst, p, copy);
            dst[copy] = '\0';
            while (copy > 0u && (dst[copy - 1u] == ' ' || dst[copy - 1u] == ',' ||
                                 dst[copy - 1u] == ';' || dst[copy - 1u] == ':')) {
                dst[--copy] = '\0';
            }
            /* Append UTF-8 ellipsis ("…", 3 bytes) if meaningful text remains */
            const char *rest = p + cut;
            while (*rest == ' ') rest++;
            if (*rest && copy + 3u < line_stride) {
                memcpy(dst + copy, "\xE2\x80\xA6", 4u);
            }
            n++;
            break;
        }

        size_t copy = (cut + 1u < line_stride) ? cut : (line_stride - 1u);
        while (copy > 0u && ((unsigned char)p[copy] & 0xC0u) == 0x80u) copy--;
        memcpy(dst, p, copy);
        dst[copy] = '\0';
        n++;
        p += cut;
    }
    return n;
}
