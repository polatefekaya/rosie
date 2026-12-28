/* Shared transcript post-processing & Wayland clipboard-preserving text injection. */
#include "deliver.h"

#include "asr/asr.h"
#include "compositor/compositor.h"
#include "core/rosie_pipeline.h"
#include "core/rosie_pqc.h"
#include "core/rosie_privacy.h"
#include "core/rosie_skills.h"
#include "core/rosie_voice_cmd.h"
#include "llm/llm.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void on_llm_stream_token(const char *partial_text, void *userdata) {
    const VoxPaths *paths = (const VoxPaths *)userdata;
    if (paths && partial_text && *partial_text) {
        vox_write_atomic(paths->stream_text, partial_text);
    }
}

char *vox_deliver_read_selection(void) {
    static const char *const kWlPrimary[]   = {"wl-paste", "--primary", "--no-newline", NULL};
    static const char *const kWlClipboard[] = {"wl-paste", "--no-newline", NULL};
    static const char *const kX11Primary[]  = {"xclip", "-o", "-selection", "primary", NULL};
    static const char *const kX11Clip[]     = {"xclip", "-o", "-selection", "clipboard", NULL};
    static const char *const kXselPrim[]    = {"xsel", "-op", NULL};
    static const char *const kXselClip[]    = {"xsel", "-ob", NULL};

    const char *const *wl_cmds[2]  = { kWlPrimary, kWlClipboard };
    const char *const *x11_cmds[4] = { kX11Primary, kX11Clip, kXselPrim, kXselClip };
    bool is_x11 = vox_compositor_is_x11();
    const char *const **cmds = is_x11 ? x11_cmds : wl_cmds;
    size_t n_cmds = is_x11 ? 4u : 2u;

    for (size_t i = 0; i < n_cmds; i++) {
        g_autofree char *out = NULL;
        gint status = 0;
        if (g_spawn_sync(NULL, (char **)cmds[i], NULL,
                         G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                         NULL, NULL, &out, NULL, &status, NULL) &&
            status == 0 && out) {
            g_strstrip(out);
            if (*out != '\0') {
                return g_steal_pointer(&out);
            }
        }
    }
    return NULL;
}

static char *read_clipboard_exact(void) {
    static const char *const kWlCmd[]   = {"wl-paste", "--type", "text/plain;charset=utf-8", "--no-newline", NULL};
    static const char *const kXclipCmd[] = {"xclip", "-o", "-selection", "clipboard", NULL};
    static const char *const kXselCmd[]  = {"xsel", "-ob", NULL};
    const char *const *wl_list[1]  = { kWlCmd };
    const char *const *x11_list[2] = { kXclipCmd, kXselCmd };
    bool is_x11 = vox_compositor_is_x11();
    const char *const **cmds = is_x11 ? x11_list : wl_list;
    size_t n_cmds = is_x11 ? 2u : 1u;

    for (size_t i = 0; i < n_cmds; i++) {
        char *out = NULL;
        gint status = 0;
        if (g_spawn_sync(NULL, (char **)cmds[i], NULL,
                         G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                         NULL, NULL, &out, NULL, &status, NULL) && status == 0) {
            if (out && strlen(out) > 1024 * 1024) {
                g_free(out);
                return NULL; /* skip restoring huge >1 MB blobs */
            }
            return out;
        }
        g_free(out);
    }
    return NULL;
}

static bool pipe_text_to_cmd(const char *const *argv, const char *text) {
    gint stdin_fd = -1;
    /* Omit G_SPAWN_DO_NOT_REAP_CHILD so GLib double-forks cleanly — zero <defunct> clipboard zombies! */
    if (!g_spawn_async_with_pipes(
            NULL, (char **)argv, NULL,
            G_SPAWN_SEARCH_PATH |
            G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
            NULL, NULL, NULL, &stdin_fd, NULL, NULL, NULL)) {
        return false;
    }
    size_t len = strlen(text);
    size_t off = 0;
    while (off < len) {
        ssize_t nw = write(stdin_fd, text + off, len - off);
        if (nw <= 0) break;
        off += (size_t)nw;
    }
    close(stdin_fd);
    return (off == len);
}

static bool wl_copy_supports_sensitive(void) {
    static gsize inited = 0;
    static bool supported = false;
    if (g_once_init_enter(&inited)) {
        static const char *const kHelp[] = {"wl-copy", "--help", NULL};
        g_autofree char *out = NULL;
        g_autofree char *err = NULL;
        gint st = 0;
        if (g_spawn_sync(NULL, (char **)kHelp, NULL, G_SPAWN_SEARCH_PATH,
                         NULL, NULL, &out, &err, &st, NULL)) {
            if ((out && strstr(out, "--sensitive")) || (err && strstr(err, "--sensitive"))) {
                supported = true;
            }
        }
        g_once_init_leave(&inited, 1);
    }
    return supported;
}

static bool copy_clipboard_internal(const char *text, bool sensitive, bool paste_once) {
    if (!text) return false;
    if (vox_compositor_is_x11()) {
        static const char *const kXclip[] = {"xclip", "-i", "-selection", "clipboard", NULL};
        static const char *const kXsel[]  = {"xsel", "-ib", NULL};
        return pipe_text_to_cmd(kXclip, text) || pipe_text_to_cmd(kXsel, text);
    }
    if (sensitive && wl_copy_supports_sensitive()) {
        /* wl-copy --sensitive advertises x-kde-passwordManagerHint ("secret") so KDE Klipper,
         * cliphist, and Wayland clipboard managers skip archiving sensitive/transient text. */
        if (paste_once) {
            static const char *const kWlSensOnce[] = {
                "wl-copy", "--sensitive", "--paste-once", "--type", "text/plain;charset=utf-8", NULL
            };
            if (pipe_text_to_cmd(kWlSensOnce, text)) return true;
        }
        static const char *const kWlSens[] = {
            "wl-copy", "--sensitive", "--type", "text/plain;charset=utf-8", NULL
        };
        if (pipe_text_to_cmd(kWlSens, text)) return true;
    }
    if (paste_once) {
        static const char *const kWlOnce[] = {
            "wl-copy", "--paste-once", "--type", "text/plain;charset=utf-8", NULL
        };
        if (pipe_text_to_cmd(kWlOnce, text)) return true;
    }
    static const char *const kWlCopy[] = {"wl-copy", "--type", "text/plain;charset=utf-8", NULL};
    return pipe_text_to_cmd(kWlCopy, text);
}

static void clear_clipboard_now(void) {
    if (vox_compositor_is_x11()) {
        static const char *const kXclip[] = {"xclip", "-i", "-selection", "clipboard", NULL};
        static const char *const kXsel[]  = {"xsel", "-bc", NULL};
        if (!pipe_text_to_cmd(kXclip, "")) {
            gint st = 0;
            (void)g_spawn_sync(NULL, (char **)kXsel, NULL,
                               G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                               NULL, NULL, NULL, NULL, &st, NULL);
        }
        return;
    }
    static const char *const kWlClear[] = {"wl-copy", "--clear", NULL};
    gint st = 0;
    (void)g_spawn_sync(NULL, (char **)kWlClear, NULL,
                       G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                       NULL, NULL, NULL, NULL, &st, NULL);
}

bool vox_deliver_copy_wayland(const char *text) {
    if (!text) return false;
    VoxWindowContext wctx = {0};
    vox_compositor_query_active(&wctx);
    bool sensitive = rosie_privacy_is_sensitive_window(wctx.app_class, wctx.title, NULL, 0u);
    vox_compositor_clear(&wctx);
    return copy_clipboard_internal(text, sensitive, false);
}

static gpointer restore_clipboard_thread(gpointer data) {
    char *saved = (char *)data;
    g_usleep(220000); /* give focused app 220 ms to finish reading pasted text */
    if (saved) {
        copy_clipboard_internal(saved, true, false);
        rosie_secure_zero(saved, strlen(saved));
        g_free(saved);
    } else {
        clear_clipboard_now();
    }
    return NULL;
}

static bool spawn_key_cmd(const char *const *argv) {
    gint status = 0;
    return g_spawn_sync(
        NULL, (char **)argv, NULL,
        G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
        NULL, NULL, NULL, NULL, &status, NULL
    ) && status == 0;
}

/* Direct keystroke injection without touching the system clipboard (used for Auto-Hush).
 * Only used for single-line printable text without control chars so terminals/editors stay clean. */
static bool try_direct_type_no_clipboard(const char *text) {
    if (!text || !*text) return false;
    size_t len = strlen(text);
    if (len > 4096u) return false;
    for (size_t i = 0u; i < len; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c < 0x20u || c == 0x7fu) return false; /* fallback to concealed paste for newlines/tabs */
    }
    if (vox_compositor_is_x11()) {
        const char *argv[] = {"xdotool", "type", "--clearmodifiers", "--delay", "1", "--", text, NULL};
        return spawn_key_cmd(argv);
    }
    const char *wl_argv[] = {"wtype", "--", text, NULL};
    if (spawn_key_cmd(wl_argv)) return true;
    const char *yd_argv[] = {"ydotool", "type", "--key-delay", "1", "--", text, NULL};
    return spawn_key_cmd(yd_argv);
}

void vox_deliver_send_return(void) {
    /* 180 ms settle ensures terminal bracketed-paste debounce never swallows Return after Ctrl+Shift+V. */
    g_usleep(180000);
    if (vox_compositor_is_x11()) {
        static const char *const kXRet[] = {"xdotool", "key", "--clearmodifiers", "Return", NULL};
        (void)spawn_key_cmd(kXRet);
        return;
    }
    static const char *const kWlRet[] = {"wtype", "-k", "Return", NULL};
    static const char *const kYdRet[] = {"ydotool", "key", "28:1", "28:0", NULL};
    if (!spawn_key_cmd(kWlRet)) (void)spawn_key_cmd(kYdRet);
}

bool vox_deliver_paste_wayland(const char *text, bool restore_clipboard, bool auto_submit) {
    if (!text || !*text) return false;

    VoxWindowContext wctx = {0};
    vox_compositor_query_active(&wctx);
    bool is_term     = (g_strcmp0(wctx.profile, "terminal") == 0);
    bool auto_hushed = rosie_privacy_is_sensitive_window(wctx.app_class, wctx.title, NULL, 0u);
    vox_compositor_clear(&wctx);

    /* Auto-Hush privacy protection (H-09): inject directly via keystrokes without touching
     * the system clipboard so clipboard history managers (cliphist, Klipper, CopyQ) never see it. */
    if (auto_hushed && try_direct_type_no_clipboard(text)) {
        if (auto_submit) vox_deliver_send_return();
        return true;
    }

    char *saved_clip = restore_clipboard ? read_clipboard_exact() : NULL;

    /* Always mark transient paste buffers as sensitive (`--sensitive` -> x-kde-passwordManagerHint)
     * so clipboard history managers do not archive temporary pastes or Auto-Hushed fallback pastes. */
    if (!copy_clipboard_internal(text, true, auto_hushed)) {
        if (saved_clip) {
            rosie_secure_zero(saved_clip, strlen(saved_clip));
            g_free(saved_clip);
        }
        return false;
    }

    /* Brief settle so clipboard server publishes the offer before Ctrl+V hits the app. */
    g_usleep(20000);

    if (vox_compositor_is_x11()) {
        static const char *const kXPasteNorm[] = {"xdotool", "key", "--clearmodifiers", "ctrl+v", NULL};
        static const char *const kXPasteTerm[] = {"xdotool", "key", "--clearmodifiers", "ctrl+shift+v", NULL};
        (void)spawn_key_cmd(is_term ? kXPasteTerm : kXPasteNorm);
    } else {
        static const char *const kPasteNorm[] = {"wtype", "-M", "ctrl", "-k", "v", "-m", "ctrl", NULL};
        static const char *const kPasteTerm[] = {"wtype", "-M", "ctrl", "-M", "shift", "-k", "v", "-m", "shift", "-m", "ctrl", NULL};
        static const char *const kYdNorm[]    = {"ydotool", "key", "29:1", "47:1", "47:0", "29:0", NULL};
        static const char *const kYdTerm[]    = {"ydotool", "key", "29:1", "42:1", "47:1", "47:0", "42:0", "29:0", NULL};
        if (!spawn_key_cmd(is_term ? kPasteTerm : kPasteNorm)) {
            (void)spawn_key_cmd(is_term ? kYdTerm : kYdNorm);
        }
    }

    if (auto_submit) {
        vox_deliver_send_return();
    }

    if (saved_clip || auto_hushed) {
        GThread *t = g_thread_new("rosie-clip-restore", restore_clipboard_thread, saved_clip);
        if (t) g_thread_unref(t);
        else {
            if (saved_clip) {
                rosie_secure_zero(saved_clip, strlen(saved_clip));
                g_free(saved_clip);
            } else {
                clear_clipboard_now();
            }
        }
    }

    return true;
}

static char *deliver_llm_cleanup(
    const RosieConfig    *cfg,
    const char           *raw_text,
    const char           *app_profile,
    RosiePipelineStreamCb on_partial,
    void                 *userdata
) {
    return vox_llm_backend()->cleanup(cfg, raw_text, app_profile, on_partial, userdata);
}

static char *deliver_llm_transform(
    const RosieConfig    *cfg,
    const char           *selection,
    const char           *instruction,
    const char           *app_profile,
    RosiePipelineStreamCb on_partial,
    void                 *userdata
) {
    return vox_llm_backend()->transform(cfg, selection, instruction, app_profile, on_partial, userdata);
}

char *vox_deliver_process_transcript_ex(
    const VoxConfig *cfg,
    const VoxPaths  *paths,
    const char      *raw_transcript,
    bool             already_cleaned,
    bool            *auto_submit_out
) {
    if (auto_submit_out) *auto_submit_out = false;
    if (!cfg || !paths) return NULL;

    bool paused = vox_is_paused(paths);
    g_autofree char *buffered = vox_read_trimmed(paths->pause_buffer);
    if (!paused) {
        g_unlink(paths->pause_buffer);
        g_unlink(paths->wake_session);
    }

    bool submit_armed = false;
    bool is_translate = false;
    g_autofree char *selection = NULL;
    VoxWindowContext wctx = {0};
    g_autofree char *cur_lang = vox_active_language(paths, cfg);

    /* ALWAYS query active window upfront (even when app_aware == false or paused == true!)
     * so Auto-Hush privacy protection can NEVER be bypassed. */
    vox_compositor_query_active(&wctx);
    if (!cfg->app_aware) {
        wctx.profile = "prose";
    }
    char hush_reason[64] = "";
    bool auto_hushed = rosie_privacy_is_sensitive_window(
        wctx.app_class, wctx.title, hush_reason, sizeof(hush_reason)
    );

    if (auto_hushed) {
        /* Never keep or consume edit_selection.txt when Auto-Hush is active (even if paused). */
        g_unlink(paths->edit_selection);
    }
    if (!paused) {
        submit_armed = g_file_test(paths->auto_submit, G_FILE_TEST_EXISTS);
        g_unlink(paths->auto_submit);
        is_translate = g_file_test(paths->translate_mode, G_FILE_TEST_EXISTS);
        g_unlink(paths->translate_mode);
        if (!auto_hushed) {
            selection = vox_read_trimmed(paths->edit_selection);
        }
        g_unlink(paths->edit_selection);
    }

    /* Live Hybrid Agent voice command intercept (before normal dictation pasting!):
     * Handles "agent <goal>", "rosie do <goal>", "ajan <hedef>", live "approve"/"deny" on
     * Tier-2 confirmation, and automatic spoken replies when the agent is in ASKING state!
     * Skipped strictly when auto_hushed so sensitive dictations never leak to agent_cmd.
     */
    if (!paused && !auto_hushed && !selection && !is_translate && raw_transcript && *raw_transcript && paths->agent_cmd) {
        g_autofree char *ag_state   = vox_read_trimmed(paths->agent_state);
        g_autofree char *chat_state = paths->chat_state ? vox_read_trimmed(paths->chat_state) : NULL;
        bool chat_active = (chat_state && strcmp(chat_state, "active") == 0);
        char ag_arg[512] = "";
        RosieAgentVoiceCmd acmd = rosie_voice_cmd_match_agent(
            raw_transcript, ag_state ? ag_state : "idle", ag_arg, sizeof(ag_arg)
        );
        if (acmd == ROSIE_AVCMD_NONE && !chat_active && cfg->agent_enabled &&
            (!ag_state || strcmp(ag_state, "idle") == 0)) {
            /* Direct Semantic Skill Trigger Match (< 1 ms, zero LLM call):
             * If an enabled user skill in ~/.config/rosie/skills/ explicitly matches
             * the spoken utterance (e.g. "Hey Rosie, ask agy check the build"), fire it
             * directly without requiring the user to say "agent" first!
             */
            char *sdir = rosie_skills_default_dir();
            RosieSkillStore *store = (RosieSkillStore *)calloc(1u, sizeof(RosieSkillStore));
            if (sdir && store && rosie_skills_load_dir(store, sdir) > 0u) {
                RosieSkillMatch sm;
                if (rosie_skills_match_trigger(store, raw_transcript, &sm)) {
                    acmd = ROSIE_AVCMD_RUN;
                    g_strlcpy(ag_arg, raw_transcript, sizeof(ag_arg));
                }
            }
            free(store);
            free(sdir);
        }
        if (acmd != ROSIE_AVCMD_NONE || chat_active) {
            g_autofree char *payload = NULL;
            bool ag_busy = (ag_state && (strcmp(ag_state, "running") == 0 ||
                                         strcmp(ag_state, "watching") == 0 ||
                                         strcmp(ag_state, "asking") == 0 ||
                                         strcmp(ag_state, "confirming") == 0));
            if (acmd == ROSIE_AVCMD_NONE && chat_active) {
                if (!ag_busy && rosie_voice_cmd_is_chat_exit(raw_transcript)) {
                    payload = g_strdup("chat-end");
                } else {
                    payload = g_strdup_printf("chat %s", raw_transcript);
                }
            } else {
                switch (acmd) {
                    case ROSIE_AVCMD_RUN:          payload = g_strdup_printf("run %s", ag_arg); break;
                    case ROSIE_AVCMD_HUB:          payload = g_strdup("hub"); break;
                    case ROSIE_AVCMD_STOP:         payload = g_strdup("stop"); break;
                    case ROSIE_AVCMD_PAUSE:        payload = g_strdup("pause"); break;
                    case ROSIE_AVCMD_RESUME:       payload = g_strdup("resume"); break;
                    case ROSIE_AVCMD_APPROVE:      payload = g_strdup("approve"); break;
                    case ROSIE_AVCMD_DENY:         payload = g_strdup("deny"); break;
                    case ROSIE_AVCMD_REPLY:        payload = g_strdup_printf("reply %s", ag_arg); break;
                    case ROSIE_AVCMD_STEER:        payload = g_strdup_printf("steer %s", ag_arg); break;
                    case ROSIE_AVCMD_CHAT_START:
                        payload = ag_arg[0] ? g_strdup_printf("chat-start %s", ag_arg) : g_strdup("chat-start");
                        break;
                    case ROSIE_AVCMD_CHAT_END:     payload = g_strdup("chat-end"); break;
                    case ROSIE_AVCMD_LOOK_CURSOR:  payload = g_strdup_printf("look-cursor %s", ag_arg); break;
                    case ROSIE_AVCMD_SKILL_SAVE:   payload = g_strdup_printf("skill-save %s", ag_arg); break;
                    case ROSIE_AVCMD_SKILL_REFINE: payload = g_strdup_printf("skill-refine %s", ag_arg); break;
                    case ROSIE_AVCMD_SKIP_PHASE:   payload = g_strdup("skip"); break;
                    case ROSIE_AVCMD_RETRY_PHASE:  payload = g_strdup("retry"); break;
                    case ROSIE_AVCMD_RESUME_QUEUE: payload = g_strdup("resume-queue"); break;
                    default: break;
                }
            }
            if (payload) vox_write_atomic(paths->agent_cmd, payload);
            g_unlink(paths->live_preview);
            g_unlink(paths->live_preview_json);
            g_unlink(paths->stream_text);
            vox_compositor_clear(&wctx);
            return NULL;
        }
    }

    static const RosiePipelineLlmOps kOps = {
        .cleanup   = deliver_llm_cleanup,
        .transform = deliver_llm_transform,
    };

    RosiePipelineInput pin = {
        .cfg              = cfg,
        .raw_transcript   = raw_transcript,
        .pause_buffer     = buffered,
        .edit_selection   = selection,
        .app_profile      = wctx.profile ? wctx.profile : "prose",
        .app_id           = wctx.app_class,
        .window_title     = wctx.title,
        .active_lang      = cur_lang,
        .is_paused        = paused,
        .is_translate     = is_translate,
        .submit_armed     = submit_armed,
        .skip_llm_cleanup = already_cleaned || is_translate,
        .llm              = &kOps,
        .on_partial       = auto_hushed ? NULL : on_llm_stream_token,
        .userdata         = auto_hushed ? NULL : (void *)paths,
    };

    RosiePipelineResult res;
    rosie_pipeline_process_transcript(&pin, &res);

    g_unlink(paths->live_preview);
    g_unlink(paths->live_preview_json);
    g_unlink(paths->stream_text);
    vox_compositor_clear(&wctx);

    if (res.action == ROSIE_PIPE_BUFFERED) {
        if (!auto_hushed && res.new_pause_buffer && *res.new_pause_buffer) {
            vox_write_atomic(paths->pause_buffer, res.new_pause_buffer);
        }
        rosie_pipeline_result_clear(&res);
        return NULL;
    }

    if (res.action == ROSIE_PIPE_LANG_SWITCH && res.next_lang[0]) {
        vox_write_atomic(paths->active_lang, res.next_lang);
        const VoxAsrBackend *asr = vox_asr_backend();
        if (asr->set_language) asr->set_language(paths, res.next_lang);
        rosie_pipeline_result_clear(&res);
        return NULL;
    }

    if (res.action == ROSIE_PIPE_REMEMBER_WORD && res.final_text && *res.final_text) {
        if (!auto_hushed) {
            g_autofree char *cfg_p = vox_config_default_path();
            if (rosie_config_add_vocab(cfg_p, res.final_text)) {
                RosieStr js;
                rosie_str_init(&js, 192u);
                rosie_str_append(&js, "{\"summary\":\"Remembered\",\"body\":\"Added \\\"");
                rosie_json_append_escaped(&js, res.final_text);
                rosie_str_append(&js, "\\\" to vocabulary\",\"urgency\":\"normal\"}");
                vox_write_atomic(paths->last_notice, js.data ? js.data : "{}");
                rosie_str_clear(&js);
            }
        }
        rosie_pipeline_result_clear(&res);
        return NULL;
    }

    if (res.action == ROSIE_PIPE_SEND_ONLY) {
        if (auto_submit_out) *auto_submit_out = true;
        rosie_pipeline_result_clear(&res);
        return NULL;
    }

    if (res.action != ROSIE_PIPE_DELIVER || !res.final_text || !*res.final_text) {
        rosie_pipeline_result_clear(&res);
        return NULL;
    }

    if (!auto_hushed) {
        vox_write_atomic(paths->last_text, res.final_text);
        vox_history_append(paths, cfg, res.final_text, res.history_tag);
    } else {
        fprintf(stderr, "rosie-privacy: auto-hush active (%s) — skipping history/last_text disk write\n",
                hush_reason[0] ? hush_reason : "sensitive window");
    }

    if (auto_submit_out) *auto_submit_out = res.auto_submit;
    char *paste_out = g_strdup(res.paste_text ? res.paste_text : res.final_text);
    rosie_pipeline_result_clear(&res);
    return paste_out;
}

char *vox_deliver_process_transcript(
    const VoxConfig *cfg,
    const VoxPaths  *paths,
    const char      *raw_transcript,
    bool            *auto_submit_out
) {
    return vox_deliver_process_transcript_ex(cfg, paths, raw_transcript, false, auto_submit_out);
}
