/* Implementation of volly CLI subcommands (postprocess, edit, pause, notice, history, doctor, init). */
#include "commands.h"

#include "asr/asr.h"
#include "audio/audio.h"
#include "compositor/compositor.h"
#include "config.h"
#include "hallucination.h"
#include "llm/llm.h"
#include "picker.h"
#include "preview/preview.h"
#include "state.h"
#include "voice_cmd.h"
#include "wake/wake.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char *read_all_stdin(void) {
    g_autoptr(GString) buf = g_string_new(NULL);
    char chunk[4096];
    size_t n = 0;
    while ((n = fread(chunk, 1, sizeof(chunk), stdin)) > 0) {
        g_string_append_len(buf, chunk, (gssize)n);
    }
    g_strstrip(buf->str);
    return g_string_free(g_steal_pointer(&buf), FALSE);
}

/* Read text from Wayland selection via wl-paste (primary first, clipboard fallback). */
static char *read_wayland_selection(void) {
    static const char *const kPrimary[]   = {"wl-paste", "--primary", "--no-newline", NULL};
    static const char *const kClipboard[] = {"wl-paste", "--no-newline", NULL};
    const char *const *cmds[2] = {kPrimary, kClipboard};

    for (size_t i = 0; i < 2; i++) {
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

/* Stream cleaned LLM tokens atomically to stream_text.txt so the HUD displays them live. */
static void on_llm_stream_token(const char *partial_text, void *userdata) {
    const VoxPaths *paths = (const VoxPaths *)userdata;
    if (paths && partial_text && *partial_text) {
        vox_write_atomic(paths->stream_text, partial_text);
    }
}

int vox_cmd_postprocess(const char *config_path) {
    VoxPaths paths = {0};
    VoxConfig cfg = {0};
    vox_paths_init(&paths);
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    vox_config_load(&cfg, cfg_file, NULL, NULL);

    g_autofree char *raw_stdin = read_all_stdin();
    /* Strip multilingual Whisper subtitle/outro hallucinations ("Altyazı M.K.", "Thanks for watching", etc.). */
    g_autofree char *raw = vox_strip_whisper_hallucinations(raw_stdin, false);

    /* If paused via double-tap Right Ctrl, buffer this segment and skip pasting for now. */
    if (vox_is_paused(&paths)) {
        g_unlink(paths.live_preview);
        g_unlink(paths.live_preview_json);
        g_unlink(paths.stream_text);
        if (raw && *raw) {
            vox_append_pause_buffer(&paths, raw);
        }
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return 0;
    }

    /* Stitch any previously buffered segments with the final segment. */
    g_autofree char *buffered = vox_read_trimmed(paths.pause_buffer);
    g_unlink(paths.pause_buffer);
    g_unlink(paths.wake_session);

    g_autofree char *full_input = NULL;
    if (buffered && raw && *raw) {
        full_input = g_strdup_printf("%s %s", buffered, raw);
    } else if (buffered) {
        full_input = g_strdup(buffered);
    } else if (raw && *raw) {
        full_input = g_strdup(raw);
    }

    if (!full_input || !*full_input) {
        g_unlink(paths.edit_selection);
        g_unlink(paths.live_preview);
        g_unlink(paths.live_preview_json);
        g_unlink(paths.stream_text);
        g_unlink(paths.auto_submit);
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return 0;
    }

    /* Detect focused app for App-Aware Rewriting (fast ~2ms IPC query). */
    VoxWindowContext wctx = {0};
    if (cfg.app_aware) {
        vox_compositor_query_active(&wctx);
    } else {
        wctx.profile = "prose";
    }

    /* 1. Voice Edit mode: if edit_selection.txt exists, apply spoken instruction to it. */
    g_autofree char *selection = vox_read_trimmed(paths.edit_selection);
    g_unlink(paths.edit_selection);

    /* 1b. Opt-in hands-free Voice Commands ([commands] enabled = true, non-Edit mode only). */
    if (!selection && cfg.commands_enabled) {
        VoxVoiceCmdResult vcmd = vox_voice_cmd_match(&cfg, full_input);
        if (vcmd.kind == VOX_VCMD_CANCEL) {
            vox_voice_cmd_clear(&vcmd);
            g_unlink(paths.live_preview);
            g_unlink(paths.live_preview_json);
            g_unlink(paths.stream_text);
            g_unlink(paths.auto_submit);
            vox_compositor_clear(&wctx);
            vox_config_clear(&cfg);
            vox_paths_clear(&paths);
            return 0;
        }
        if (vcmd.kind == VOX_VCMD_LANG_TOGGLE ||
            vcmd.kind == VOX_VCMD_LANG_PRIMARY ||
            vcmd.kind == VOX_VCMD_LANG_SECONDARY) {
            const char *primary   = (cfg.primary_language   && *cfg.primary_language)   ? cfg.primary_language   : "en";
            const char *secondary = (cfg.secondary_language && *cfg.secondary_language) ? cfg.secondary_language : "tr";
            g_autofree char *cur  = vox_active_language(&paths, &cfg);
            const char *next = primary;
            if (vcmd.kind == VOX_VCMD_LANG_SECONDARY) {
                next = secondary;
            } else if (vcmd.kind == VOX_VCMD_LANG_TOGGLE) {
                next = (g_ascii_strcasecmp(cur, primary) == 0) ? secondary : primary;
            }
            vox_write_atomic(paths.active_lang, next);
            const VoxAsrBackend *asr = vox_asr_backend();
            if (asr->set_language) asr->set_language(&paths, next);
            vox_voice_cmd_clear(&vcmd);
            g_unlink(paths.live_preview);
            g_unlink(paths.live_preview_json);
            g_unlink(paths.stream_text);
            g_unlink(paths.auto_submit);
            vox_compositor_clear(&wctx);
            vox_config_clear(&cfg);
            vox_paths_clear(&paths);
            return 0;
        }
        if (vcmd.kind == VOX_VCMD_SEND_TRAILING && vcmd.stripped_text) {
            g_free(full_input);
            full_input = g_steal_pointer(&vcmd.stripped_text);
            vox_write_atomic(paths.auto_submit, "1");
        }
        vox_voice_cmd_clear(&vcmd);
    }

    g_autofree char *llm_out = NULL;
    const char *final_text = NULL;
    const char *hist_tag = wctx.profile;

    if (selection) {
        llm_out = vox_llm_backend()->transform(
            &cfg, selection, full_input, wctx.profile, on_llm_stream_token, &paths
        );
        final_text = (llm_out && *llm_out) ? llm_out : selection;
        hist_tag = "edit";
    } else {
        /* 2. Deterministic 0ms Voice Snippets checked BEFORE hitting the LLM. */
        const char *snippet = vox_config_match_snippet(&cfg, full_input);
        if (snippet) {
            final_text = snippet;
            hist_tag = "snippet";
        } else {
            /* 3. Faithful LLM copy-editing streaming tokens live into the HUD. */
            llm_out = vox_llm_backend()->cleanup(
                &cfg, full_input, wctx.profile, on_llm_stream_token, &paths
            );
            final_text = (llm_out && *llm_out) ? llm_out : full_input;
        }
    }

    vox_write_atomic(paths.last_text, final_text);
    vox_history_append(&paths, &cfg, final_text, hist_tag);
    g_unlink(paths.live_preview);
    g_unlink(paths.live_preview_json);
    g_unlink(paths.stream_text);
    fputs(final_text, stdout);
    fflush(stdout);

    vox_compositor_clear(&wctx);
    vox_config_clear(&cfg);
    vox_paths_clear(&paths);
    return 0;
}

int vox_cmd_edit(const char *config_path, const char *action) {
    (void)config_path;
    const char *act = (action && *action) ? action : "toggle";

    VoxPaths paths = {0};
    vox_paths_init(&paths);
    const VoxAsrBackend *asr = vox_asr_backend();

    if (g_strcmp0(act, "cancel") == 0) {
        g_unlink(paths.edit_selection);
        g_unlink(paths.live_preview);
        g_unlink(paths.live_preview_json);
        g_unlink(paths.stream_text);
        asr->cancel_recording();
        vox_compositor_reset_submap();
        vox_paths_clear(&paths);
        return 0;
    }

    VoxAsrState st = asr->get_state(&paths);
    if (g_strcmp0(act, "toggle") == 0 && st == VOX_ASR_RECORDING) {
        /* Second press stops recording and triggers Voice Edit transform automatically. */
        asr->stop_recording();
        vox_paths_clear(&paths);
        return 0;
    }

    if (g_strcmp0(act, "toggle") == 0 || g_strcmp0(act, "start") == 0) {
        g_autofree char *sel = read_wayland_selection();
        if (!sel) {
            vox_cmd_notice("Voice Edit", "Highlight text first, then press Voice Edit", "Normal");
            vox_paths_clear(&paths);
            return 1;
        }
        vox_write_atomic(paths.edit_selection, sel);
        asr->start_recording();
        vox_paths_clear(&paths);
        return 0;
    }

    fprintf(stderr, "Usage: volly edit [toggle|start|cancel]\n");
    vox_paths_clear(&paths);
    return 1;
}

static void pause_toggle_now(const VoxPaths *paths) {
    const VoxAsrBackend *asr = vox_asr_backend();
    VoxAsrState st = asr->get_state(paths);
    if (st == VOX_ASR_RECORDING) {
        vox_write_atomic(paths->paused_flag, "1");
        asr->stop_recording();
    } else if (vox_is_paused(paths)) {
        /* Wait briefly if ASR is still finishing transcription of the paused segment. */
        for (int i = 0; i < 60; i++) {
            if (asr->get_state(paths) == VOX_ASR_IDLE) break;
            g_usleep(100000);
        }
        g_unlink(paths->paused_flag);
        asr->start_recording();
    }
}

static void paste_text_via_wayland(const char *text) {
    if (!text || !*text) return;
    /* Copy to clipboard with wl-copy, then simulate Ctrl+V with wtype. */
    int in_fd = -1;
    const char *copy_argv[] = {"wl-copy", NULL};
    if (g_spawn_async_with_pipes(NULL, (char **)copy_argv, NULL,
                                 G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                                 NULL, NULL, NULL, &in_fd, NULL, NULL, NULL)) {
        size_t len = strlen(text);
        ssize_t ignored = write(in_fd, text, len);
        (void)ignored;
        close(in_fd);
    }
    const char *type_argv[] = {"wtype", "-M", "ctrl", "-k", "v", "-m", "ctrl", NULL};
    g_spawn_sync(NULL, (char **)type_argv, NULL,
                 G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                 NULL, NULL, NULL, NULL, NULL, NULL);
}

static void send_return_key(void) {
    /* Brief settle so the focused app finishes handling Ctrl+V before Enter submits. */
    g_usleep(80000);
    const char *ret_argv[] = {"wtype", "-k", "Return", NULL};
    g_spawn_sync(NULL, (char **)ret_argv, NULL,
                 G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                 NULL, NULL, NULL, NULL, NULL, NULL);
}

int vox_cmd_post_output(void) {
    VoxPaths paths = {0};
    vox_paths_init(&paths);

    vox_compositor_reset_submap();

    if (g_file_test(paths.auto_submit, G_FILE_TEST_EXISTS)) {
        g_unlink(paths.auto_submit);
        send_return_key();
    }

    vox_paths_clear(&paths);
    return 0;
}

static int64_t read_monotonic_ts(const char *path) {
    g_autofree char *s = vox_read_trimmed(path);
    return s ? g_ascii_strtoll(s, NULL, 10) : 0;
}

static void write_monotonic_ts(const char *path, int64_t ts_us) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%" G_GINT64_FORMAT, ts_us);
    vox_write_atomic(path, buf);
}

/* True if a 3-key language chord (Right Ctrl + Right Alt + Right Shift) just fired,
 * meaning a simultaneous 2-key bind (Right Ctrl + Alt/Shift) must stand down.
 */
static bool recent_lang_chord(const VoxPaths *paths, int64_t now_us) {
    int64_t chord_us = read_monotonic_ts(paths->lang_chord);
    return (chord_us > 0 && (now_us - chord_us) >= 0 && (now_us - chord_us) < 250000LL);
}

int vox_cmd_pause(const char *config_path, const char *action) {
    VoxPaths paths = {0};
    VoxConfig cfg = {0};
    vox_paths_init(&paths);
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    vox_config_load(&cfg, cfg_file, NULL, NULL);

    const VoxAsrBackend *asr = vox_asr_backend();

    if (g_strcmp0(action, "ptt-start") == 0) {
        if (asr->get_state(&paths) == VOX_ASR_IDLE && !vox_is_paused(&paths)) {
            int64_t t0 = g_get_monotonic_time();
            if (!recent_lang_chord(&paths, t0)) {
                /* Brief 55 ms chord-disambiguation window so holding Right Ctrl and pressing
                 * Right Alt + Right Shift together never falsely launches a PTT recording.
                 */
                g_usleep(55000);
                int64_t now = g_get_monotonic_time();
                int64_t rel = read_monotonic_ts(paths.ptt_release);
                if (!recent_lang_chord(&paths, now) && rel < t0 && asr->get_state(&paths) == VOX_ASR_IDLE) {
                    g_unlink(paths.paused_flag);
                    g_unlink(paths.tap_timestamp);
                    g_unlink(paths.edit_selection);
                    g_unlink(paths.auto_submit);
                    asr->start_recording();
                }
            }
        }
    } else if (g_strcmp0(action, "ptt-stop") == 0) {
        write_monotonic_ts(paths.ptt_release, g_get_monotonic_time());
        if (asr->get_state(&paths) == VOX_ASR_RECORDING) {
            asr->stop_recording();
        }
    } else if (g_strcmp0(action, "rctrl-tap") == 0) {
        VoxAsrState st = asr->get_state(&paths);
        if (st != VOX_ASR_RECORDING && !vox_is_paused(&paths)) {
            g_unlink(paths.tap_timestamp);
        } else {
            int64_t now_ms = g_get_monotonic_time() / 1000LL;
            g_autofree char *prev_s = vox_read_trimmed(paths.tap_timestamp);
            int64_t prev_ms = prev_s ? g_ascii_strtoll(prev_s, NULL, 10) : 0;
            int64_t delta = now_ms - prev_ms;
            if (prev_ms > 0 && delta > 0 && delta <= cfg.double_tap_ms) {
                g_unlink(paths.tap_timestamp);
                pause_toggle_now(&paths);
            } else {
                char buf[32];
                snprintf(buf, sizeof(buf), "%" G_GINT64_FORMAT, now_ms);
                vox_write_atomic(paths.tap_timestamp, buf);
            }
        }
    } else if (g_strcmp0(action, "pause-toggle") == 0) {
        pause_toggle_now(&paths);
    } else if (g_strcmp0(action, "toggle") == 0 || g_strcmp0(action, "submit") == 0) {
        bool want_submit = (g_strcmp0(action, "submit") == 0);
        VoxAsrState st = asr->get_state(&paths);
        if (vox_is_paused(&paths) && st == VOX_ASR_IDLE) {
            /* Finish paused session immediately by cleaning, pasting, and optionally pressing Return. */
            g_unlink(paths.paused_flag);
            g_unlink(paths.tap_timestamp);
            g_unlink(paths.auto_submit);
            g_autofree char *buf = vox_read_trimmed(paths.pause_buffer);
            g_unlink(paths.pause_buffer);
            if (buf) {
                VoxWindowContext wctx = {0};
                if (cfg.app_aware) vox_compositor_query_active(&wctx);
                else               wctx.profile = "prose";
                const char *snip = vox_config_match_snippet(&cfg, buf);
                g_autofree char *cleaned = snip ? NULL : vox_llm_backend()->cleanup(
                    &cfg, buf, wctx.profile, on_llm_stream_token, &paths
                );
                const char *final_text = snip ? snip : ((cleaned && *cleaned) ? cleaned : buf);
                vox_write_atomic(paths.last_text, final_text);
                vox_history_append(&paths, &cfg, final_text, snip ? "snippet" : wctx.profile);
                g_unlink(paths.live_preview);
                g_unlink(paths.stream_text);
                paste_text_via_wayland(final_text);
                if (want_submit) {
                    send_return_key();
                }
                vox_compositor_clear(&wctx);
            }
            vox_compositor_reset_submap();
        } else if (want_submit) {
            /* Speak & Send: arm auto_submit and stop recording cleanly. */
            if (st == VOX_ASR_RECORDING) {
                g_unlink(paths.paused_flag);
                g_unlink(paths.tap_timestamp);
                vox_write_atomic(paths.auto_submit, "1");
                asr->stop_recording();
            }
        } else {
            if (st == VOX_ASR_IDLE && !vox_is_paused(&paths)) {
                /* Brief 55 ms chord-disambiguation window when starting from idle so holding
                 * Right Ctrl and pressing Right Alt + Right Shift together switches language
                 * cleanly instead of racing into a recording session.
                 */
                if (recent_lang_chord(&paths, g_get_monotonic_time())) {
                    vox_config_clear(&cfg);
                    vox_paths_clear(&paths);
                    return 0;
                }
                g_usleep(55000);
                if (recent_lang_chord(&paths, g_get_monotonic_time())) {
                    vox_config_clear(&cfg);
                    vox_paths_clear(&paths);
                    return 0;
                }
            }
            g_unlink(paths.paused_flag);
            g_unlink(paths.tap_timestamp);
            g_unlink(paths.edit_selection);
            g_unlink(paths.auto_submit);
            asr->toggle_recording();
        }
    } else if (g_strcmp0(action, "cancel") == 0) {
        g_unlink(paths.paused_flag);
        g_unlink(paths.pause_buffer);
        g_unlink(paths.tap_timestamp);
        g_unlink(paths.edit_selection);
        g_unlink(paths.live_preview);
        g_unlink(paths.live_preview_json);
        g_unlink(paths.stream_text);
        g_unlink(paths.auto_submit);
        asr->cancel_recording();
        vox_compositor_reset_submap();
    } else {
        fprintf(stderr, "Usage: volly pause {ptt-start|ptt-stop|rctrl-tap|pause-toggle|toggle|submit|cancel}\n");
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return 1;
    }

    vox_config_clear(&cfg);
    vox_paths_clear(&paths);
    return 0;
}

int vox_cmd_notice(const char *summary, const char *body, const char *urgency) {
    VoxPaths paths = {0};
    vox_paths_init(&paths);

    const char *s = summary ? summary : g_getenv("SWAYNC_SUMMARY");
    const char *b = body    ? body    : g_getenv("SWAYNC_BODY");
    const char *u = urgency ? urgency : g_getenv("SWAYNC_URGENCY");

    g_autoptr(JsonBuilder) jb = json_builder_new();
    json_builder_begin_object(jb);
    json_builder_set_member_name(jb, "summary");
    json_builder_add_string_value(jb, s ? s : "");
    json_builder_set_member_name(jb, "body");
    json_builder_add_string_value(jb, b ? b : "");
    json_builder_set_member_name(jb, "urgency");
    json_builder_add_string_value(jb, u ? u : "Normal");
    json_builder_end_object(jb);

    g_autoptr(JsonNode) root = json_builder_get_root(jb);
    g_autoptr(JsonGenerator) gen = json_generator_new();
    json_generator_set_root(gen, root);
    g_autofree char *json = json_generator_to_data(gen, NULL);

    bool ok = vox_write_atomic(paths.last_notice, json);
    vox_paths_clear(&paths);
    return ok ? 0 : 1;
}

static bool copy_to_wayland_clipboard(const char *text) {
    if (!text || !*text) return false;
    static const char *const kCmd[] = {"wl-copy", NULL};
    gint stdin_fd = -1;
    GPid pid = 0;
    if (!g_spawn_async_with_pipes(
            NULL, (char **)kCmd, NULL,
            G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
            NULL, NULL, &pid, &stdin_fd, NULL, NULL, NULL)) {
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
    g_spawn_close_pid(pid);
    return (off == len);
}

static void paste_into_focused_window(void) {
    VoxWindowContext wctx = {0};
    vox_compositor_query_active(&wctx);
    bool is_term = (g_strcmp0(wctx.profile, "terminal") == 0);
    vox_compositor_clear(&wctx);

    g_usleep(90000); /* 90 ms for launcher window to close and previous window to regain focus */
    const char *const kPasteNorm[] = {"wtype", "-M", "ctrl", "-k", "v", "-m", "ctrl", NULL};
    const char *const kPasteTerm[] = {"wtype", "-M", "ctrl", "-M", "shift", "-k", "v", "-m", "shift", "-m", "ctrl", NULL};
    g_spawn_sync(
        NULL,
        (char **)(is_term ? kPasteTerm : kPasteNorm),
        NULL,
        G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
        NULL, NULL, NULL, NULL, NULL, NULL
    );
}

static char *format_history_time(int64_t ts) {
    if (ts <= 0) return g_strdup("--:--");
    g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local(ts);
    if (!dt) return g_strdup("--:--");
    return g_date_time_format(dt, "%H:%M");
}

static int run_history_picker(const VoxConfig *cfg, const GPtrArray *entries, bool copy_only) {
    if (!entries || entries->len == 0) {
        fprintf(stderr, "volly: history is empty.\n");
        return 1;
    }

    /* Native volly frosted-obsidian glass picker UI (zero external rofi/wofi dependency!). */
    bool ui_copy_only = false;
    g_autofree char *picked = vox_picker_select(cfg, entries, &ui_copy_only);
    if (!picked || !*picked) return 0; /* cancelled with Esc */

    if (!copy_to_wayland_clipboard(picked)) {
        fprintf(stderr, "volly: wl-copy failed.\n");
        return 1;
    }
    if (!copy_only && !ui_copy_only) {
        paste_into_focused_window();
    }
    return 0;
}

int vox_cmd_lang(const char *config_path, const char *action) {
    const char *act = (action && *action) ? action : "toggle";

    VoxPaths paths = {0};
    VoxConfig cfg  = {0};
    vox_paths_init(&paths);
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    vox_config_load(&cfg, cfg_file, NULL, NULL);

    g_autofree char *cur = vox_active_language(&paths, &cfg);
    if (g_strcmp0(act, "get") == 0) {
        puts(cur);
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return 0;
    }

    const char *primary   = (cfg.primary_language   && *cfg.primary_language)   ? cfg.primary_language   : "en";
    const char *secondary = (cfg.secondary_language && *cfg.secondary_language) ? cfg.secondary_language : "tr";

    const char *next = primary;
    if (g_strcmp0(act, "secondary") == 0) {
        next = secondary;
    } else if (g_strcmp0(act, "primary") == 0) {
        next = primary;
    } else if (g_strcmp0(act, "toggle") == 0) {
        next = (g_ascii_strcasecmp(cur, primary) == 0) ? secondary : primary;
    } else {
        /* Allow explicit language code like `volly lang de` */
        next = act;
    }

    /* Language switching is ONLY allowed when idle (never interrupts an active or paused session!).
     * Exception: if pressing Right Ctrl + Right Alt + Right Shift from idle accidentally triggered
     * a 2-key recording bind < 650 ms earlier, cleanly cancel that stray chord artifact and switch.
     */
    const VoxAsrBackend *asr = vox_asr_backend();
    VoxAsrState st = asr->get_state(&paths);
    if (vox_is_paused(&paths) || st == VOX_ASR_TRANSCRIBING) {
        fprintf(stderr, "volly: cannot switch language while a dictation session is active.\n");
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return 1;
    }
    if (st == VOX_ASR_RECORDING) {
        int64_t age_us = g_get_real_time() - vox_file_mtime_us(paths.state_file);
        if (age_us >= 0 && age_us < 650000LL && !g_file_test(paths.pause_buffer, G_FILE_TEST_EXISTS)) {
            write_monotonic_ts(paths.lang_chord, g_get_monotonic_time());
            g_unlink(paths.paused_flag);
            g_unlink(paths.edit_selection);
            g_unlink(paths.auto_submit);
            asr->cancel_recording();
            vox_compositor_reset_submap();
            /* Wait briefly for ASR state to return to idle before updating active_lang so the
             * HUD daemon receives state=idle before active_lang and never drops the toast!
             */
            for (int i = 0; i < 20; i++) {
                if (asr->get_state(&paths) == VOX_ASR_IDLE) break;
                g_usleep(10000);
            }
        } else {
            fprintf(stderr, "volly: cannot switch language while recording is active.\n");
            vox_config_clear(&cfg);
            vox_paths_clear(&paths);
            return 1;
        }
    } else {
        /* Stamp lang_chord immediately to cancel any in-flight 2-key bind in its 55 ms window. */
        write_monotonic_ts(paths.lang_chord, g_get_monotonic_time());
    }

    /* Atomically update active_lang -> wakes HUD daemon via inotify for the minimal flip animation! */
    vox_write_atomic(paths.active_lang, next);

    /* Sync the ASR daemon's active language (live over D-Bus on Voxtype -> 0ms, zero restart!). */
    if (asr->set_language) {
        asr->set_language(&paths, next);
    }

    printf("%s (%s)\n", next, vox_language_display_name(next));
    vox_config_clear(&cfg);
    vox_paths_clear(&paths);
    return 0;
}

int vox_cmd_history(const char *config_path, const char *action, const char *arg) {
    VoxPaths paths = {0};
    VoxConfig cfg  = {0};
    vox_paths_init(&paths);
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    vox_config_load(&cfg, cfg_file, NULL, NULL);

    if (g_strcmp0(action, "clear") == 0) {
        bool inc_disk = (g_strcmp0(arg, "--all") == 0 || g_strcmp0(arg, "all") == 0);
        vox_history_clear(&paths, inc_disk);
        printf("Cleared %s dictation history.\n", inc_disk ? "RAM and disk" : "RAM");
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return 0;
    }

    g_autoptr(GPtrArray) entries = vox_history_load(&paths, &cfg);

    if (g_strcmp0(action, "pick") == 0) {
        bool copy_only = (g_strcmp0(arg, "--copy") == 0);
        int rc = run_history_picker(&cfg, entries, copy_only);
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return rc;
    }

    if (g_strcmp0(action, "paste") == 0) {
        unsigned long idx = (arg && *arg) ? strtoul(arg, NULL, 10) : 1UL;
        if (idx == 0 || idx > entries->len) {
            fprintf(stderr, "volly: history index %lu out of range (have %u entries).\n", idx, entries->len);
            vox_config_clear(&cfg);
            vox_paths_clear(&paths);
            return 1;
        }
        const VoxHistoryEntry *e = (const VoxHistoryEntry *)g_ptr_array_index(entries, (guint)(idx - 1));
        bool ok = copy_to_wayland_clipboard(e->text);
        if (ok) paste_into_focused_window();
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return ok ? 0 : 1;
    }

    if (g_strcmp0(action, "--json") == 0 || g_strcmp0(action, "json") == 0) {
        g_autoptr(JsonBuilder) b = json_builder_new();
        json_builder_begin_array(b);
        for (guint i = 0; i < entries->len; i++) {
            const VoxHistoryEntry *e = (const VoxHistoryEntry *)g_ptr_array_index(entries, i);
            json_builder_begin_object(b);
            json_builder_set_member_name(b, "ts");
            json_builder_add_int_value(b, e->ts);
            json_builder_set_member_name(b, "profile");
            json_builder_add_string_value(b, e->profile);
            json_builder_set_member_name(b, "text");
            json_builder_add_string_value(b, e->text);
            json_builder_end_object(b);
        }
        json_builder_end_array(b);
        g_autoptr(JsonNode) root = json_builder_get_root(b);
        g_autoptr(JsonGenerator) gen = json_generator_new();
        json_generator_set_pretty(gen, TRUE);
        json_generator_set_root(gen, root);
        g_autofree char *json = json_generator_to_data(gen, NULL);
        puts(json ? json : "[]");
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return 0;
    }

    if (entries->len == 0) {
        puts("No dictations recorded yet.");
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return 0;
    }

    guint limit = entries->len;
    if (action && *action) {
        unsigned long n = strtoul(action, NULL, 10);
        if (n > 0 && n < limit) limit = (guint)n;
    }
    for (guint i = 0; i < limit; i++) {
        const VoxHistoryEntry *e = (const VoxHistoryEntry *)g_ptr_array_index(entries, i);
        g_autofree char *hm = format_history_time(e->ts);
        printf("%2u. [%s · %s] %s\n", i + 1U, hm, e->profile, e->text);
    }

    vox_config_clear(&cfg);
    vox_paths_clear(&paths);
    return 0;
}

static bool download_wake_asset(const char *url, const char *dest_path) {
    if (g_file_test(dest_path, G_FILE_TEST_EXISTS)) {
        printf("  [exists] %s\n", dest_path);
        return true;
    }
    printf("  [fetch]  %s -> %s\n", url, dest_path);
    fflush(stdout);
    g_autofree char *tmp = g_strdup_printf("%s.tmp", dest_path);
    const char *argv[] = {"curl", "-fsSL", "-o", tmp, url, NULL};
    int status = 0;
    if (!g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH,
                      NULL, NULL, NULL, NULL, &status, NULL) || status != 0) {
        g_unlink(tmp);
        fprintf(stderr, "volly: failed to download %s\n", url);
        return false;
    }
    if (g_rename(tmp, dest_path) != 0) {
        g_unlink(tmp);
        return false;
    }
    return true;
}

int vox_cmd_wake(const char *config_path, const char *action, const char *arg) {
    const char *act = (action && *action) ? action : "status";

    VoxPaths paths = {0};
    VoxConfig cfg  = {0};
    vox_paths_init(&paths);
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    vox_config_load(&cfg, cfg_file, NULL, NULL);

    if (g_strcmp0(act, "on") == 0) {
        g_unlink(paths.wake_muted);
        puts("Wake-word listening: unmuted");
    } else if (g_strcmp0(act, "off") == 0 || g_strcmp0(act, "mute") == 0) {
        vox_write_atomic(paths.wake_muted, "1");
        puts("Wake-word listening: muted");
    } else if (g_strcmp0(act, "toggle") == 0) {
        if (g_file_test(paths.wake_muted, G_FILE_TEST_EXISTS)) {
            g_unlink(paths.wake_muted);
            puts("Wake-word listening: unmuted");
        } else {
            vox_write_atomic(paths.wake_muted, "1");
            puts("Wake-word listening: muted");
        }
    } else if (g_strcmp0(act, "setup") == 0) {
        const char *model = (arg && *arg) ? arg : (cfg.wake_model ? cfg.wake_model : "hey_volly");
        g_autofree char *dir = vox_wake_models_dir();
        g_mkdir_with_parents(dir, 0755);

        static const char *const kBase = "https://github.com/dscripka/openWakeWord/releases/download/v0.5.1";
        g_autofree char *mel_url = g_strdup_printf("%s/melspectrogram.onnx", kBase);
        g_autofree char *emb_url = g_strdup_printf("%s/embedding_model.onnx", kBase);
        g_autofree char *mel_dst = g_build_filename(dir, "melspectrogram.onnx", NULL);
        g_autofree char *emb_dst = g_build_filename(dir, "embedding_model.onnx", NULL);

        printf("Setting up openWakeWord models in %s...\n", dir);
        bool ok = download_wake_asset(mel_url, mel_dst) &&
                  download_wake_asset(emb_url, emb_dst);

        /* Check if the requested wake model is already bundled/installed (e.g. hey_volly.onnx) */
        g_autofree char *exact_file = g_str_has_suffix(model, ".onnx")
            ? g_strdup(model)
            : g_strdup_printf("%s.onnx", model);
        g_autofree char *exact_dst = g_build_filename(dir, exact_file, NULL);

        if (ok && g_file_test(exact_dst, G_FILE_TEST_EXISTS)) {
            printf("  [bundled] %s\n", exact_dst);
        } else if (ok) {
            g_autofree char *mfile = g_str_has_suffix(model, ".onnx")
                ? g_strdup(model)
                : g_strdup_printf("%s_v0.1.onnx", model);
            g_autofree char *m_url = g_strdup_printf("%s/%s", kBase, mfile);
            g_autofree char *m_dst = g_build_filename(dir, mfile, NULL);
            ok = download_wake_asset(m_url, m_dst);
        }

        if (ok) {
            printf("\nDone! To enable Siri-style \"Hey Volly\" wake-word:\n");
            printf("  1. Ensure built with WAKE_BACKEND=openwakeword (needs onnxruntime-cpu)\n");
            printf("  2. Set [wake] enabled = true and model = \"%s\" in %s\n", model, cfg_file);
        }
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return ok ? 0 : 1;
    } else if (g_strcmp0(act, "status") == 0) {
        char detail[256] = {0};
        bool ok = vox_wake_backend()->check_health(&cfg, detail, sizeof(detail));
        bool muted = g_file_test(paths.wake_muted, G_FILE_TEST_EXISTS);
        g_autofree char *dir = vox_wake_models_dir();
        printf("Volly wake-word status\n");
        printf("  Backend    : %s\n", vox_wake_backend()->name);
        printf("  Config     : enabled=%s | model=%s | threshold=%.2f | cooldown=%dms\n",
               cfg.wake_enabled ? "true" : "false",
               cfg.wake_model ? cfg.wake_model : "hey_volly",
               cfg.wake_threshold, cfg.wake_cooldown_ms);
        printf("  Auto-stop  : enabled=%s | silence=%dms | max_wait=%dms | on_toggle=%s\n",
               cfg.auto_stop_enabled ? "true" : "false",
               cfg.auto_stop_silence_ms, cfg.auto_stop_max_wait_ms,
               cfg.auto_stop_on_toggle ? "true" : "false");
        printf("  Runtime    : %s\n", muted ? "muted" : "active");
        printf("  Models dir : %s\n", dir);
        printf("  [%s] Health : %s\n", ok ? "OK" : "WARN", detail);
    } else {
        fprintf(stderr, "Usage: volly wake [status|toggle|on|off|setup [hey_volly|hey_jarvis|hey_mycroft|alexa]]\n");
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return 1;
    }

    vox_config_clear(&cfg);
    vox_paths_clear(&paths);
    return 0;
}

int vox_cmd_doctor(const char *config_path) {
    VoxPaths paths = {0};
    VoxConfig cfg = {0};
    vox_paths_init(&paths);
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    vox_config_load(&cfg, cfg_file, NULL, NULL);

    printf("Volly doctor (C17 native)\n");
    printf("===========================\n");
    printf("  Build backends : ASR=%s | LLM=%s | AUDIO=%s | PREVIEW=%s | WAKE=%s\n",
           vox_asr_backend()->name,
           vox_llm_backend()->name,
           vox_audio_backend()->name,
           vox_preview_backend()->name,
           vox_wake_backend()->name);
    printf("  Compositor     : %s\n", vox_compositor_name());
    printf("  Config file    : %s (%s)\n", cfg_file,
           g_file_test(cfg_file, G_FILE_TEST_EXISTS) ? "loaded" : "using defaults");
    printf("  HUD layout     : position=%s | palette=%s | intensity=%.2f\n",
           vox_position_name(cfg.position), vox_palette_name(cfg.palette), cfg.glow_intensity);
    printf("  LLM cleanup    : mode=%s | app-aware=%s | vocab=%u | snippets=%u | voice-cmds=%s\n",
           vox_cleanup_mode_name(cfg.cleanup_mode),
           cfg.app_aware ? "on" : "off",
           cfg.vocabulary ? cfg.vocabulary->len : 0U,
           cfg.snippets ? g_hash_table_size(cfg.snippets) : 0U,
           cfg.commands_enabled ? "on" : "off");
    printf("  History        : ram=%d | disk=%s (%d)\n",
           cfg.history_ram_limit,
           cfg.history_disk_enabled ? "on" : "off",
           cfg.history_disk_limit);
    g_autofree char *act_lang = vox_active_language(&paths, &cfg);
    printf("  Language       : active=%s (%s) | primary=%s | secondary=%s\n",
           act_lang, vox_language_display_name(act_lang),
           cfg.primary_language, cfg.secondary_language);

    char detail[256] = {0};
    bool asr_ok = vox_asr_backend()->check_health(detail, sizeof(detail));
    printf("  [%s] ASR        : %s\n", asr_ok ? "OK" : "FAIL", detail);

    detail[0] = '\0';
    bool llm_ok = vox_llm_backend()->check_health(&cfg, detail, sizeof(detail));
    printf("  [%s] LLM        : %s\n", llm_ok ? "OK" : "FAIL", detail);

    detail[0] = '\0';
    bool prev_ok = vox_preview_backend()->check_health(&cfg, detail, sizeof(detail));
    printf("  [%s] Preview    : %s\n", prev_ok ? "OK" : "WARN", detail);

    detail[0] = '\0';
    bool wake_ok = vox_wake_backend()->check_health(&cfg, detail, sizeof(detail));
    printf("  [%s] Wake-word  : %s\n", wake_ok ? "OK" : "WARN", detail);

    g_autofree char *wtype   = g_find_program_in_path("wtype");
    g_autofree char *wlcopy  = g_find_program_in_path("wl-copy");
    g_autofree char *wlpaste = g_find_program_in_path("wl-paste");
    printf("  [%s] Wayland    : wtype=%s | wl-copy=%s | wl-paste=%s\n",
           (wtype && wlcopy && wlpaste) ? "OK" : "WARN",
           wtype ? wtype : "missing",
           wlcopy ? wlcopy : "missing",
           wlpaste ? wlpaste : "missing");

    vox_config_clear(&cfg);
    vox_paths_clear(&paths);
    return (asr_ok && llm_ok) ? 0 : 1;
}

int vox_cmd_init(const char *config_path) {
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    g_autofree char *dir = g_path_get_dirname(cfg_file);
    g_mkdir_with_parents(dir, 0755);

    if (g_file_test(cfg_file, G_FILE_TEST_EXISTS)) {
        printf("Config already exists: %s\n", cfg_file);
    } else {
        const char *starter =
            "# volly configuration (~/.config/volly/config.toml)\n\n"
            "[hud]\n"
            "# Positions: bottom-center | bottom-left | bottom-right | top-center | top-left | top-right | center\n"
            "position = \"bottom-center\"\n"
            "# Palettes (max 3 colors): gemini | matugen | aurora | sunset | custom\n"
            "palette = \"gemini\"\n"
            "glow_intensity = 1.0\n"
            "edge_margin_px = 26\n"
            "side_margin_px = 28\n"
            "auto_hide_secs = 4.0\n"
            "double_tap_ms = 420\n\n"
            "[llm]\n"
            "url = \"" VOLLY_DEFAULT_LLM_URL "\"\n"
            "model = \"" VOLLY_DEFAULT_LLM_MODEL "\"\n"
            "# Cleanup mode: \"faithful\" (strict copy-editor, never translates/paraphrases) | \"minimal\" | \"off\"\n"
            "cleanup_mode = \"faithful\"\n"
            "timeout_ms = 9000\n"
            "disable_thinking = true\n"
            "app_aware = true\n"
            "vocabulary = [\"volly\", \"Voxtype\", \"Hyprland\", \"CachyOS\", \"Wayland\", \"Matugen\", \"Ollama\"]\n\n"
            "[preview]\n"
            "# Real-time live words while speaking (set model = \"tiny\"/\"base\"/\"small\" or enabled = false on low-spec hardware)\n"
            "enabled = true\n"
            "model = \"" VOLLY_DEFAULT_PREVIEW_MODEL "\"\n"
            "interval_ms = 550\n"
            "use_gpu = true\n\n"
            "[themes]\n"
            "# Reusable 3-color palettes: [primary, mid, highlight] (name by mood/color, never by language)\n"
            "#   index 0 (primary)   : glow/waveform start + language-switch badge accent\n"
            "#   index 1 (mid)       : middle blend bridging index 0 -> index 2\n"
            "#   index 2 (highlight) : bright glow finish + History Picker search-match glow\n"
            "# Built-in palettes: gemini | aurora | sunset | matugen\n"
            "crimson = [\"#e81e34\", \"#ff4d5a\", \"#ff8590\"]\n\n"
            "[language]\n"
            "# Primary (default) and secondary spoken languages (toggle when idle: Right Ctrl + Right Alt + Right Shift)\n"
            "primary = \"en\"\n"
            "secondary = \"tr\"\n\n"
            "[language.themes]\n"
            "# Assign any built-in or [themes] name per language (multiple languages can share one theme)\n"
            "en = \"gemini\"\n"
            "tr = \"crimson\"\n\n"
            "[history]\n"
            "# RAM-only session history (wiped on reboot) + optional persistent disk history\n"
            "ram_limit = 20\n"
            "disk_enabled = false\n"
            "disk_limit = 100\n\n"
            "[wake]\n"
            "# Opt-in Siri-style local wake-word (requires WAKE_BACKEND=openwakeword + `volly wake setup`)\n"
            "enabled = false\n"
            "model = \"hey_volly\"\n"
            "threshold = 0.55\n"
            "cooldown_ms = 2000\n"
            "auto_stop = true\n"
            "auto_stop_silence_ms = 1800\n"
            "auto_stop_max_wait_ms = 6000\n"
            "auto_stop_on_toggle = false\n\n"
            "[commands]\n"
            "# Opt-in hands-free voice commands (\"switch language\", \"türkçe\", \"english\", \"cancel dictation\", trailing \"send it\")\n"
            "enabled = false\n"
            "trailing_send = true\n\n"
            "[snippets]\n"
            "# Instant 0ms voice macros (case-insensitive, ignores trailing punctuation)\n"
            "# \"my github\" = \"https://github.com/yourname\"\n";
        if (vox_write_atomic(cfg_file, starter)) {
            printf("Created starter config: %s\n", cfg_file);
        } else {
            fprintf(stderr, "Failed to write %s\n", cfg_file);
            return 1;
        }
    }

    printf("\nDetected compositor : %s\n", vox_compositor_name());
    printf("Compiled backends   : ASR=%s | LLM=%s\n", vox_asr_backend()->name, vox_llm_backend()->name);
    printf("Next steps:\n");
    printf("  1. Test visually    : volly preview\n");
    printf("  2. Verify pipeline  : volly doctor\n");
    printf("  3. Enable service   : systemctl --user enable --now volly.service\n");
    return 0;
}
