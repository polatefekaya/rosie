/* Implementation of rosie CLI subcommands (postprocess, edit, pause, notice, history, doctor, init). */
#include "commands.h"

#include "asr/asr.h"
#include "audio/audio.h"
#include "compositor/compositor.h"
#include "config.h"
#include "core/rosie_authz.h"
#include "core/rosie_chat_store.h"
#include "core/rosie_codec.h"
#include "core/rosie_cu_bridges.h"
#include "core/rosie_cu_pty.h"
#include "core/rosie_cu_queue.h"
#include "core/rosie_db.h"
#include "core/rosie_embedder.h"
#include "core/rosie_mcp.h"
#include "core/rosie_hw.h"
#include "core/rosie_os_actions.h"
#include "core/rosie_os_control.h"
#include "core/rosie_pqc.h"
#include "core/rosie_privacy.h"
#include "core/rosie_qr.h"
#include "core/rosie_remote.h"
#include "core/rosie_skills.h"
#include "core/rosie_sqlite_stores.h"
#include "core/rosie_vault_rag.h"
#include "core/rosie_vault_store.h"
#include "core/rosie_vault_ui.h"
#include "core/rosie_workflow.h"
#include "core/rosie_workflow_state.h"
#include "core/rosie_os_services.h"
#include "core/rosie_meeting_dsp.h"
#include "core/rosie_sound.h"
#include "core/rosie_speaker.h"
#include "core/rosie_tls.h"
#include "core/rosie_tts.h"
#include "deliver.h"
#include "hallucination.h"
#include "llm/llm.h"
#include "meeting.h"
#include "meeting_vault.h"
#include "picker.h"
#include "preview/preview.h"
#include "settings.h"
#include "state.h"
#include "voice_cmd.h"
#include "wake/wake.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool cli_unredacted_enabled(void) {
    const char *v = g_getenv("ROSIE_UNREDACTED_CLI");
    return v && strcmp(v, "1") == 0;
}

static void cli_print_status_safe(const char *raw, bool trailing_nl) {
    if (!raw) return;
    if (cli_unredacted_enabled()) {
        fputs(raw, stdout);
        if (trailing_nl) fputc('\n', stdout);
        return;
    }
    size_t cap = strlen(raw) + 256u;
    char *red = (char *)malloc(cap);
    if (red) {
        rosie_privacy_redact_text(raw, red, cap, NULL);
        fputs(red, stdout);
        if (trailing_nl) fputc('\n', stdout);
        free(red);
    } else {
        fputs("{\"redacted\":true}", stdout);
        if (trailing_nl) fputc('\n', stdout);
    }
}

static void scrub_and_unlink_file(const char *path) {
    if (!path || !*path) return;
    if (g_file_test(path, G_FILE_TEST_EXISTS)) {
        FILE *f = fopen(path, "r+b");
        if (f) {
            if (fseek(f, 0, SEEK_END) == 0) {
                long sz = ftell(f);
                if (sz > 0 && sz <= 1048576L) {
                    rewind(f);
                    unsigned char z[256];
                    memset(z, 0, sizeof(z));
                    long rem = sz;
                    while (rem > 0) {
                        size_t chunk = (size_t)(rem > (long)sizeof(z) ? (long)sizeof(z) : rem);
                        if (fwrite(z, 1u, chunk, f) != chunk) break;
                        rem -= (long)chunk;
                    }
                    fflush(f);
                }
            }
            fclose(f);
        }
        g_unlink(path);
    }
}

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

int vox_cmd_postprocess(const char *config_path) {
    VoxPaths paths = {0};
    VoxConfig cfg = {0};
    vox_paths_init(&paths);
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    vox_config_load(&cfg, cfg_file, NULL, NULL);

    g_autofree char *raw_stdin = read_all_stdin();
    bool auto_submit = false;
    g_autofree char *final_text = vox_deliver_process_transcript(&cfg, &paths, raw_stdin, &auto_submit);
    if (final_text && *final_text) {
        if (auto_submit) {
            /* Re-arm auto_submit so external ASR post_output_command (`rosie post-output`) sends Return. */
            vox_write_atomic(paths.auto_submit, "1");
        }
        fputs(final_text, stdout);
        fflush(stdout);
    } else if (auto_submit) {
        vox_deliver_send_return();
    }

    vox_config_clear(&cfg);
    vox_paths_clear(&paths);
    return 0;
}

int vox_cmd_paste_last(const char *config_path) {
    VoxPaths paths = {0};
    VoxConfig cfg  = {0};
    vox_paths_init(&paths);
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    vox_config_load(&cfg, cfg_file, NULL, NULL);

    g_autofree char *last = vox_read_trimmed(paths.last_text);
    if (!last || !*last) {
        fprintf(stderr, "rosie: no previous dictation to paste.\n");
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return 1;
    }

    bool ok = vox_deliver_paste_wayland(last, cfg.asr_restore_clipboard, false);
    vox_config_clear(&cfg);
    vox_paths_clear(&paths);
    return ok ? 0 : 1;
}

int vox_cmd_edit(const char *config_path, const char *action) {
    (void)config_path;
    const char *act = (action && *action) ? action : "toggle";

    VoxPaths paths = {0};
    vox_paths_init(&paths);
    const VoxAsrBackend *asr = vox_asr_backend();

    if (g_strcmp0(act, "cancel") == 0) {
        scrub_and_unlink_file(paths.edit_selection);
        g_unlink(paths.live_preview);
        g_unlink(paths.live_preview_json);
        g_unlink(paths.stream_text);
        asr->cancel_recording();
        vox_write_atomic(paths.agent_cmd, "stop");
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
        VoxWindowContext wctx = {0};
        vox_compositor_query_active(&wctx);
        char hush_reason[64] = "";
        bool sensitive = rosie_privacy_is_sensitive_window(wctx.app_class, wctx.title,
                                                           hush_reason, sizeof(hush_reason));
        vox_compositor_clear(&wctx);
        if (sensitive) {
            scrub_and_unlink_file(paths.edit_selection);
            vox_cmd_notice("Auto-Hush Active", "Voice Edit is blocked in sensitive windows", "Normal");
            vox_paths_clear(&paths);
            return 1;
        }
        g_autofree char *sel = vox_deliver_read_selection();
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

    fprintf(stderr, "Usage: rosie edit [toggle|start|cancel]\n");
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

int vox_cmd_post_output(void) {
    VoxPaths paths = {0};
    vox_paths_init(&paths);

    vox_compositor_reset_submap();

    if (g_file_test(paths.auto_submit, G_FILE_TEST_EXISTS)) {
        g_unlink(paths.auto_submit);
        vox_deliver_send_return();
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
                    /* Explicit PTT dictation hotkey always exits any lingering voice chat cleanly! */
                    if (paths.chat_state && g_file_test(paths.chat_state, G_FILE_TEST_EXISTS)) {
                        g_unlink(paths.chat_state);
                        if (paths.agent_cmd) vox_write_atomic(paths.agent_cmd, "chat-end");
                    }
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
                bool auto_sub = want_submit;
                g_autofree char *final_text = vox_deliver_process_transcript(&cfg, &paths, buf, &auto_sub);
                if (final_text && *final_text) {
                    vox_deliver_paste_wayland(final_text, cfg.asr_restore_clipboard, want_submit || auto_sub);
                }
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
            if (st == VOX_ASR_IDLE && paths.chat_state && g_file_test(paths.chat_state, G_FILE_TEST_EXISTS)) {
                g_unlink(paths.chat_state);
                if (paths.agent_cmd) vox_write_atomic(paths.agent_cmd, "chat-end");
            }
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
        if (paths.chat_state) g_unlink(paths.chat_state);
        asr->cancel_recording();
        vox_write_atomic(paths.agent_cmd, "stop");
        vox_compositor_reset_submap();
    } else {
        fprintf(stderr, "Usage: rosie pause {ptt-start|ptt-stop|rctrl-tap|pause-toggle|toggle|submit|cancel}\n");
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

static char *format_history_time(int64_t ts) {
    if (ts <= 0) return g_strdup("--:--");
    g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local(ts);
    if (!dt) return g_strdup("--:--");
    return g_date_time_format(dt, "%H:%M");
}

static int run_history_picker(const VoxConfig *cfg, const GPtrArray *entries, bool copy_only) {
    /* Seamless unified overlay: Dictations (`Ctrl+Alt+H`) <-> Meetings (`Tab`)! */
    bool in_meetings = (!entries || entries->len == 0);
    for (;;) {
        if (!in_meetings) {
            bool ui_copy_only = false;
            bool go_meetings  = false;
            g_autofree char *picked = vox_picker_select_ex(cfg, entries, &ui_copy_only, &go_meetings);
            if (go_meetings) {
                in_meetings = true;
                continue;
            }
            if (!picked || !*picked) return 0; /* cancelled with Esc */

            if (copy_only || ui_copy_only) {
                if (!vox_deliver_copy_wayland(picked)) {
                    fprintf(stderr, "rosie: wl-copy failed.\n");
                    return 1;
                }
                return 0;
            }

            /* Brief settle so Hyprland restores focus after layer-shell ungrab before wtype pastes. */
            g_usleep(120000);
            vox_compositor_set_submap("rosie_suppress");
            bool pasted = vox_deliver_paste_wayland(picked, cfg->asr_restore_clipboard, false);
            vox_compositor_reset_submap();
            if (!pasted) {
                fprintf(stderr, "rosie: wl-copy/wtype paste failed.\n");
                return 1;
            }
            return 0;
        } else {
            g_autofree char *copied = NULL;
            VoxVaultResult res = vox_meeting_vault_open(cfg, &copied);
            if (res == VOX_VAULT_SWITCH_DICTATIONS && entries && entries->len > 0) {
                in_meetings = false;
                continue;
            }
            if (res == VOX_VAULT_COPIED && copied && *copied) {
                if (!vox_deliver_copy_wayland(copied)) {
                    fprintf(stderr, "rosie: wl-copy failed.\n");
                    return 1;
                }
            }
            return 0;
        }
    }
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
        /* Allow explicit language code like `rosie lang de` */
        next = act;
    }

    /* Language switching is ONLY allowed when idle (never interrupts an active or paused session!).
     * Exception: if pressing Right Ctrl + Right Alt + Right Shift from idle accidentally triggered
     * a 2-key recording bind < 650 ms earlier, cleanly cancel that stray chord artifact and switch.
     */
    const VoxAsrBackend *asr = vox_asr_backend();
    VoxAsrState st = asr->get_state(&paths);
    if (vox_is_paused(&paths) || st == VOX_ASR_TRANSCRIBING) {
        fprintf(stderr, "rosie: cannot switch language while a dictation session is active.\n");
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
            fprintf(stderr, "rosie: cannot switch language while recording is active.\n");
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
    if (g_strcmp0(action, "pick") == 0) {
        write_monotonic_ts(paths.lang_chord, g_get_monotonic_time());
        if (vox_asr_backend()->get_state(&paths) == VOX_ASR_RECORDING) {
            vox_asr_backend()->cancel_recording();
        }
    }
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
            fprintf(stderr, "rosie: history index %lu out of range (have %u entries).\n", idx, entries->len);
            vox_config_clear(&cfg);
            vox_paths_clear(&paths);
            return 1;
        }
        const VoxHistoryEntry *e = (const VoxHistoryEntry *)g_ptr_array_index(entries, (guint)(idx - 1));
        bool ok = vox_deliver_paste_wayland(e->text, cfg.asr_restore_clipboard, false);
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

typedef struct {
    const char *filename;
    const char *sha256_hex;
} RosiePinnedOnnxAsset;

/* Pinned SHA-256 digests for official remote ONNX model downloads (verified before install).
 * Override or pin custom wake-word models via `ROSIE_MODEL_SHA256=<64-hex-chars>`. */
static const RosiePinnedOnnxAsset kPinnedOnnxAssets[] = {
    { "melspectrogram.onnx",  "ba2b0e0f8b7b875369a2c89cb13360ff53bac436f2895cced9f479fa65eb176f" },
    { "embedding_model.onnx", "70d164290c1d095d1d4ee149bc5e00543250a7316b59f31d056cff7bd3075c1f" },
    { "campplus.onnx",        "b50810498b5bcf5773d086f6993d344476bd0c88b566a41e8d801aaf8461efad" },
};

static bool is_valid_sha256_hex(const char *s) {
    if (!s || strlen(s) != 64u) return false;
    for (size_t i = 0u; i < 64u; i++) {
        if (!g_ascii_isxdigit(s[i])) return false;
    }
    return true;
}

static const char *lookup_pinned_onnx_sha256(const char *filename) {
    const char *env_pin = g_getenv("ROSIE_MODEL_SHA256");
    if (env_pin && is_valid_sha256_hex(env_pin)) return env_pin;
    if (!filename) return NULL;
    const char *base = strrchr(filename, '/');
    base = base ? (base + 1) : filename;
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(kPinnedOnnxAssets); i++) {
        if (strcmp(base, kPinnedOnnxAssets[i].filename) == 0) {
            return kPinnedOnnxAssets[i].sha256_hex;
        }
    }
    return NULL;
}

static bool verify_file_sha256(const char *path, const char *expected_hex, char actual_out[65]) {
    if (actual_out) actual_out[0] = '\0';
    if (!path || !expected_hex || !is_valid_sha256_hex(expected_hex)) return false;
    size_t flen = 0u;
    char *raw = rosie_fs_read_file(path, &flen);
    if (!raw || flen == 0u) {
        free(raw);
        return false;
    }
    char actual[65];
    rosie_sha256_hex((const uint8_t *)raw, flen, actual);
    free(raw);
    if (actual_out) rosie_strlcpy(actual_out, actual, 65u);

    char exp_low[65];
    for (size_t i = 0u; i < 64u; i++) {
        exp_low[i] = g_ascii_tolower(expected_hex[i]);
    }
    exp_low[64] = '\0';
    return rosie_ct_memeq(actual, exp_low, 64u);
}

static bool download_verified_onnx_asset(const char *url, const char *dest_path, const char *pin_name) {
    const char *expected = lookup_pinned_onnx_sha256(pin_name ? pin_name : dest_path);
    if (!expected) {
        fprintf(stderr,
                "rosie: refusing unpinned ONNX download for '%s' (set ROSIE_MODEL_SHA256=<64-hex> to pin custom models)\n",
                pin_name ? pin_name : dest_path);
        return false;
    }
    if (g_file_test(dest_path, G_FILE_TEST_EXISTS)) {
        char actual[65] = "";
        if (verify_file_sha256(dest_path, expected, actual)) {
            printf("  [verified] %s (sha256 OK)\n", dest_path);
            return true;
        }
        fprintf(stderr, "rosie: existing asset '%s' failed SHA-256 verification (expected %.16s..., got %.16s...)\n",
                dest_path, expected, actual[0] ? actual : "<unreadable>");
        return false;
    }
    if (!rosie_str_starts_with(url, "https://")) {
        fprintf(stderr, "rosie: refusing non-HTTPS model URL\n");
        return false;
    }
    printf("  [fetch]    %s -> %s\n", url, dest_path);
    fflush(stdout);
    g_autofree char *tmp = g_strdup_printf("%s.tmp", dest_path);
    const char *argv[] = {"curl", "-fsSL", "--proto", "=https", "-o", tmp, "--", url, NULL};
    int status = 0;
    if (!g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH,
                      NULL, NULL, NULL, NULL, &status, NULL) || status != 0) {
        g_unlink(tmp);
        fprintf(stderr, "rosie: failed to download %s\n", dest_path);
        return false;
    }
    char actual[65] = "";
    if (!verify_file_sha256(tmp, expected, actual)) {
        g_unlink(tmp);
        fprintf(stderr,
                "rosie: SHA-256 MISMATCH for '%s' — deleted downloaded file!\n"
                "  expected: %s\n"
                "  actual  : %s\n",
                dest_path, expected, actual[0] ? actual : "<read-error>");
        return false;
    }
    if (g_rename(tmp, dest_path) != 0) {
        g_unlink(tmp);
        return false;
    }
    printf("  [verified] %s (sha256=%.16s...)\n", dest_path, actual);
    return true;
}

static bool download_wake_asset(const char *url, const char *dest_path) {
    return download_verified_onnx_asset(url, dest_path, dest_path);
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
        const char *model = (arg && *arg) ? arg : (cfg.wake_model ? cfg.wake_model : "hey_rosie");
        size_t mlen = strlen(model);
        bool model_valid = (mlen > 0u && mlen <= 64u && model[0] != '.' && strstr(model, "..") == NULL);
        for (size_t i = 0u; model_valid && i < mlen; i++) {
            unsigned char c = (unsigned char)model[i];
            if (!(g_ascii_isalnum(c) || c == '.' || c == '_' || c == '-')) {
                model_valid = false;
            }
        }
        if (!model_valid) {
            fprintf(stderr, "rosie: invalid wake model name '%s' (allowed: [A-Za-z0-9._-]+, no path separators or '..')\n", model);
            vox_config_clear(&cfg);
            vox_paths_clear(&paths);
            return 1;
        }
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

        /* Check if the requested wake model is already bundled/installed (e.g. hey_rosie.onnx) */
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
            printf("\nDone! To enable Siri-style \"Hey Rosie\" wake-word:\n");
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
        printf("Rosie wake-word status\n");
        printf("  Backend    : %s\n", vox_wake_backend()->name);
        printf("  Config     : enabled=%s | model=%s | threshold=%.2f | cooldown=%dms\n",
               cfg.wake_enabled ? "true" : "false",
               cfg.wake_model ? cfg.wake_model : "hey_rosie",
               cfg.wake_threshold, cfg.wake_cooldown_ms);
        printf("  Auto-stop  : enabled=%s | silence=%dms | max_wait=%dms | on_toggle=%s\n",
               cfg.auto_stop_enabled ? "true" : "false",
               cfg.auto_stop_silence_ms, cfg.auto_stop_max_wait_ms,
               cfg.auto_stop_on_toggle ? "true" : "false");
        printf("  Runtime    : %s\n", muted ? "muted" : "active");
        printf("  Models dir : %s\n", dir);
        printf("  [%s] Health : %s\n", ok ? "OK" : "WARN", detail);
    } else {
        fprintf(stderr, "Usage: rosie wake [status|toggle|on|off|setup [hey_rosie|hey_jarvis|hey_mycroft|alexa]]\n");
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return 1;
    }

    vox_config_clear(&cfg);
    vox_paths_clear(&paths);
    return 0;
}

int vox_cmd_settings(const char *config_path) {
    return vox_settings_run_ex(config_path, false);
}

int vox_cmd_settings_ex(const char *config_path, bool start_in_settings) {
    return vox_settings_run_ex(config_path, start_in_settings);
}

static bool ip_is_private_lan(const char *ip, char *subnet24, size_t subnet_cap) {
    if (!ip || !*ip || !subnet24 || subnet_cap < 20u) return false;
    unsigned a = 0u, b = 0u, c = 0u, d = 0u;
    if (sscanf(ip, "%u.%u.%u.%u", &a, &b, &c, &d) != 4) return false;
    if (a > 255u || b > 255u || c > 255u || d > 255u) return false;
    bool is_priv = (a == 10u) || (a == 192u && b == 168u) || (a == 172u && b >= 16u && b <= 31u);
    if (!is_priv) return false;
    snprintf(subnet24, subnet_cap, "%u.%u.%u.0/24", a, b, c);
    return true;
}

static bool service_unit_active(const char *unit) {
    const char *argv[] = { "systemctl", "is-active", "--quiet", unit, NULL };
    gint status = 0;
    if (!g_spawn_sync(NULL, (char **)argv, NULL,
                      G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, NULL, NULL, &status, NULL)) {
        return false;
    }
    return status == 0;
}

static void doctor_check_lan_udp_firewall(const char *ip, int port) {
    char subnet[32] = "";
    if (!ip_is_private_lan(ip, subnet, sizeof(subnet))) return;

    bool ufw_on = false;
    g_autofree char *ufw_conf = NULL;
    if (g_file_get_contents("/etc/ufw/ufw.conf", &ufw_conf, NULL, NULL) && ufw_conf) {
        if (strstr(ufw_conf, "ENABLED=yes") != NULL) ufw_on = true;
    }
    if (!ufw_on && service_unit_active("ufw.service")) ufw_on = true;

    if (ufw_on) {
        printf("  [HINT] LAN-UDP : ufw firewall is active — to unlock direct LAN-UDP (zero WireGuard hop):\n");
        printf("                   sudo ufw allow from %s to any port %d proto udp\n", subnet, port);
        return;
    }
    if (service_unit_active("firewalld.service")) {
        printf("  [HINT] LAN-UDP : firewalld is active — to unlock direct LAN-UDP:\n");
        printf("                   sudo firewall-cmd --add-port=%d/udp --permanent && sudo firewall-cmd --reload\n", port);
        return;
    }
    printf("  [OK] LAN-UDP   : ready for direct LAN UDP on %s:%d\n", ip, port);
}

int vox_cmd_doctor(const char *config_path) {
    VoxPaths paths = {0};
    VoxConfig cfg = {0};
    vox_paths_init(&paths);
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    vox_config_load(&cfg, cfg_file, NULL, NULL);

    printf("Rosie doctor (C17 native)\n");
    printf("===========================\n");
    printf("  Build backends : ASR=%s | LLM=%s | AUDIO=%s | PREVIEW=%s | WAKE=%s\n",
           vox_asr_backend()->name,
           vox_llm_backend()->name,
           vox_audio_backend()->name,
           vox_preview_backend()->name,
           vox_wake_backend()->name);
    printf("  Compositor     : %s | Shortcuts: %s\n",
           vox_compositor_name(), vox_compositor_shortcuts_backend());
    printf("  Config file    : %s (%s)\n", cfg_file,
           g_file_test(cfg_file, G_FILE_TEST_EXISTS) ? "loaded" : "using defaults");
    printf("  HUD layout     : position=%s | palette=%s | intensity=%.2f\n",
           vox_position_name(cfg.position), vox_palette_name(cfg.palette), cfg.glow_intensity);
    const char *asr_model_disp = (g_strcmp0(vox_asr_backend()->name, "gemma4") == 0)
        ? (cfg.llm_model ? cfg.llm_model : "gemma4:e4b")
        : (cfg.asr_model ? cfg.asr_model : "large-v3-turbo");
    printf("  ASR config     : model=%s | gpu=%s | on_demand=%s | max=%ds | restore_clip=%s\n",
           asr_model_disp,
           cfg.asr_use_gpu ? "on" : "off",
           cfg.asr_on_demand_loading ? "on" : "off",
           cfg.asr_max_duration_secs,
           cfg.asr_restore_clipboard ? "on" : "off");
    printf("  LLM cleanup    : mode=%s | app-aware=%s | vocab=%zu | snippets=%zu | voice-cmds=%s\n",
           vox_cleanup_mode_name(cfg.cleanup_mode),
           cfg.app_aware ? "on" : "off",
           cfg.vocabulary.len,
           rosie_map_count(&cfg.snippets),
           cfg.commands_enabled ? "on" : "off");
    printf("  History        : ram=%d | disk=%s (%d)\n",
           cfg.history_ram_limit,
           cfg.history_disk_enabled ? "on" : "off",
           cfg.history_disk_limit);
    g_autofree char *act_lang = vox_active_language(&paths, &cfg);
    printf("  Language       : active=%s (%s) | primary=%s | secondary=%s\n",
           act_lang, vox_language_display_name(act_lang),
           cfg.primary_language, cfg.secondary_language);

    RosieHwInfo hw;
    rosie_hw_probe(&hw);
    RosieTierSpec tsp = rosie_hw_tier_spec(hw.recommended_tier);
    printf("  Hardware       : %s | VRAM=%.1f/%.1f GB | RAM=%.1f GB | %d threads -> Auto: %s\n",
           hw.gpu_name,
           (double)hw.vram_free_mb / 1024.0,
           (double)hw.vram_total_mb / 1024.0,
           (double)hw.ram_total_mb / 1024.0,
           hw.cpu_threads,
           tsp.summary);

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

    char ip[64] = "127.0.0.1";
    rosie_net_local_ipv4(ip, sizeof(ip));
    printf("  [%s] Server     : %s (wss://%s:%d, TLS 1.3=%s, Opus=%s)\n",
           cfg.server_enabled ? "ON" : "OFF",
           cfg.server_enabled ? "enabled" : "disabled",
           ip, cfg.server_port,
           rosie_tls_available() ? "mbedTLS" : "no",
           rosie_codec_has_opus() ? "yes" : "no");
    if (cfg.server_enabled) {
        doctor_check_lan_udp_firewall(ip, cfg.server_port);
    }
    printf("  [%s] Remote     : %s%s%s\n",
           cfg.remote_enabled ? "ON" : "OFF",
           cfg.remote_enabled ? "thin-client -> " : "local inference",
           (cfg.remote_enabled && cfg.remote_host && *cfg.remote_host) ? cfg.remote_host : "",
           (cfg.remote_enabled && (!cfg.remote_host || !*cfg.remote_host)) ? "(not paired — run `rosie pair connect <uri>`)" : "");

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
            "# rosie configuration (~/.config/rosie/config.toml)\n\n"
            "[hud]\n"
            "# Positions: bottom-center | bottom-left | bottom-right | top-center | top-left | top-right | center\n"
            "position = \"bottom-center\"\n"
            "# Palettes (max 3 colors): gemini | matugen | aurora | sunset | custom\n"
            "palette = \"rose\"\n"
            "glow_intensity = 1.0\n"
            "edge_margin_px = 26\n"
            "side_margin_px = 28\n"
            "auto_hide_secs = 4.0\n"
            "double_tap_ms = 420\n\n"
            "[llm]\n"
            "url = \"" ROSIE_DEFAULT_LLM_URL "\"\n"
            "model = \"" ROSIE_DEFAULT_LLM_MODEL "\"\n"
            "# Cleanup mode: \"faithful\" (strict copy-editor, never translates/paraphrases) | \"minimal\" | \"off\"\n"
            "cleanup_mode = \"faithful\"\n"
            "timeout_ms = 9000\n"
            "disable_thinking = true\n"
            "app_aware = true\n"
            "vocabulary = [\"rosie\", \"Voxtype\", \"Hyprland\", \"CachyOS\", \"Wayland\", \"Matugen\", \"Ollama\"]\n\n"
            "[asr]\n"
            "# Built-in native Whisper ASR (used when ASR_BACKEND=builtin; shares VRAM with [preview])\n"
            "model = \"large-v3-turbo\"\n"
            "max_duration_secs = 600\n"
            "use_gpu = true\n"
            "on_demand_loading = false\n"
            "restore_clipboard = true\n\n"
            "[preview]\n"
            "# Real-time live words while speaking (set model = \"tiny\"/\"base\"/\"small\" or enabled = false on low-spec hardware)\n"
            "enabled = true\n"
            "model = \"" ROSIE_DEFAULT_PREVIEW_MODEL "\"\n"
            "interval_ms = 550\n"
            "use_gpu = true\n\n"
            "[themes]\n"
            "# Reusable 3-color palettes: [primary, mid, highlight] (name by mood/color, never by language)\n"
            "#   index 0 (primary)   : glow/waveform start + language-switch badge accent\n"
            "#   index 1 (mid)       : middle blend bridging index 0 -> index 2\n"
            "#   index 2 (highlight) : bright glow finish + History Picker search-match glow\n"
            "# Built-in palettes: rose | gemini | aurora | sunset | matugen\n"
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
            "# Opt-in Siri-style local wake-word (requires WAKE_BACKEND=openwakeword + `rosie wake setup`)\n"
            "enabled = false\n"
            "model = \"hey_rosie\"\n"
            "threshold = 0.60\n"
            "cooldown_ms = 2000\n"
            "auto_stop = true\n"
            "auto_stop_silence_ms = 3200\n"
            "auto_stop_max_wait_ms = 8000\n"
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
    printf("  1. Test visually    : rosie preview\n");
    printf("  2. Verify pipeline  : rosie doctor\n");
    printf("  3. Enable service   : systemctl --user enable --now rosie.service\n");
    return 0;
}

int vox_cmd_pair(const char *config_path, const char *action, const char *arg) {
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    VoxConfig cfg = {0};
    vox_config_load(&cfg, cfg_file, NULL, NULL);

    if (action && g_ascii_strcasecmp(action, "connect") == 0) {
        if (!arg || !*arg) {
            fprintf(stderr, "Usage: rosie pair connect \"rosie://<host>:<port>?t=<token>&fp=<pin>\"\n");
            vox_config_clear(&cfg);
            return 1;
        }
        char host[128] = "", tok[128] = "", pin[65] = "";
        int port = 7878;
        if (!rosie_remote_parse_pair_uri(arg, host, sizeof(host), &port, tok, sizeof(tok), pin, sizeof(pin))) {
            fprintf(stderr, "rosie: invalid pairing URI. Expected rosie://<host>:<port>?t=<token>&fp=<pin>\n");
            vox_config_clear(&cfg);
            return 1;
        }
        const char *fields[3] = { host, tok, pin };
        bool fields_ok = (port > 0 && port <= 65535);
        for (size_t fi = 0u; fields_ok && fi < 3u; fi++) {
            for (const unsigned char *p = (const unsigned char *)fields[fi]; *p; p++) {
                if (*p < 0x20u || *p == 0x7fu || *p == '"' || *p == '\\') {
                    fields_ok = false;
                    break;
                }
            }
        }
        if (!fields_ok) {
            fprintf(stderr, "rosie: pairing URI contains unsafe characters or invalid port\n");
            vox_config_clear(&cfg);
            return 1;
        }
        char qbuf[256];
        rosie_config_write_key(cfg_file, "remote", "enabled", "true");
        snprintf(qbuf, sizeof(qbuf), "\"%s\"", host);
        rosie_config_write_key(cfg_file, "remote", "host", qbuf);
        snprintf(qbuf, sizeof(qbuf), "%d", port);
        rosie_config_write_key(cfg_file, "remote", "port", qbuf);
        snprintf(qbuf, sizeof(qbuf), "\"%s\"", tok);
        rosie_config_write_key(cfg_file, "remote", "token", qbuf);
        snprintf(qbuf, sizeof(qbuf), "\"%s\"", pin);
        rosie_config_write_key(cfg_file, "remote", "cert_pin", qbuf);

        printf("Paired thin-client mode -> wss://%s:%d (SHA-256 pinned, 0 MB local VRAM)\n", host, port);
        printf("Config updated: %s\n", cfg_file);
        vox_config_clear(&cfg);
        return 0;
    }

    if (action && g_ascii_strcasecmp(action, "rotate") == 0) {
        char new_tok[65] = "";
        if (!rosie_tls_generate_token(new_tok)) {
            fprintf(stderr, "rosie: failed to generate random token\n");
            vox_config_clear(&cfg);
            return 1;
        }
        char qbuf[80];
        snprintf(qbuf, sizeof(qbuf), "\"%s\"", new_tok);
        rosie_config_write_key(cfg_file, "server", "token", qbuf);
        printf("Rotated server auth token (hot-reloaded by daemon).\n");
        vox_config_clear(&cfg);
        return 0;
    }

    /* Default: display host pairing URI, SHA-256 cert fingerprint, and terminal QR code! */
    char *cert_dir = rosie_tls_default_cert_dir();
    char cert_path[512] = "", key_path[512] = "", fp[65] = "";
    bool cert_ok = cert_dir && rosie_tls_ensure_server_cert(cert_dir, cert_path, sizeof(cert_path),
                                                            key_path, sizeof(key_path), fp);
    free(cert_dir);
    if (!cert_ok) {
        fprintf(stderr, "rosie: mbedTLS certificate generation failed.\n");
        vox_config_clear(&cfg);
        return 1;
    }

    char tok[128] = "";
    if (cfg.server_token && *cfg.server_token) {
        rosie_strlcpy(tok, cfg.server_token, sizeof(tok));
    } else if (rosie_tls_generate_token(tok)) {
        char qbuf[160];
        snprintf(qbuf, sizeof(qbuf), "\"%s\"", tok);
        rosie_config_write_key(cfg_file, "server", "token", qbuf);
    }
    if (!cfg.server_enabled) {
        rosie_config_write_key(cfg_file, "server", "enabled", "true");
        printf("Enabled [server] in %s (hot-reloaded by running daemon).\n\n", cfg_file);
    }

    char ip[64] = "127.0.0.1";
    rosie_net_best_pair_host(cfg.server_public_host, true, ip, sizeof(ip));
    int port = cfg.server_port > 0 ? cfg.server_port : 7878;
    char uri[512];
    rosie_remote_build_pair_uri(ip, port, tok, fp, uri, sizeof(uri));

    printf("Rosie TLS 1.3 Server Pairing\n");
    printf("============================\n");
    printf("  Endpoint    : wss://%s:%d/v1\n", ip, port);
    printf("  SHA-256 Pin : %.16s:%.16s:%.16s:%.16s\n", fp, fp + 16, fp + 32, fp + 48);
    printf("  Pair URI    : %s\n\n", uri);
    printf("Connect another desktop (or paste in Quick Settings -> Network -> Connect Remote):\n");
    printf("  rosie pair connect \"%s\"\n\n", uri);

    RosieQr qr;
    if (rosie_qr_encode_str(uri, &qr)) {
        char *art = rosie_qr_render_utf8(&qr, 2);
        if (art) {
            fputs(art, stdout);
            free(art);
        }
    }

    vox_config_clear(&cfg);
    return 0;
}

int vox_cmd_models(const char *config_path, const char *action) {
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    VoxConfig cfg = {0};
    vox_config_load(&cfg, cfg_file, NULL, NULL);

    if (action && g_ascii_strcasecmp(action, "remove") == 0) {
        uint64_t freed = 0;
        int n = rosie_hw_models_remove_local(&freed);
        printf("Removed %d cached GGUF file(s) from Rosie model directory (freed %.1f MiB).\n",
               n, (double)freed / (1024.0 * 1024.0));
        vox_config_clear(&cfg);
        return 0;
    }

    char *mdir = rosie_hw_models_dir();
    int count = 0;
    uint64_t bytes = rosie_hw_models_disk_bytes(&count);
    printf("Rosie Model Status\n");
    printf("==================\n");
    printf("  Active Mode  : %s\n", cfg.remote_enabled ? "Remote Server (0 MB local VRAM)" : (cfg.llm_model ? cfg.llm_model : "gemma4:e4b"));
    printf("  Models Dir   : %s\n", mdir ? mdir : "(unknown)");
    printf("  Cached GGUFs : %d file(s), %.2f GiB\n", count, (double)bytes / (1024.0 * 1024.0 * 1024.0));
    printf("\nTip: run `rosie models remove` to delete local GGUFs when using Remote Server mode.\n");
    free(mdir);
    vox_config_clear(&cfg);
    return 0;
}

int vox_cmd_translate(const char *config_path, const char *action) {
    (void)config_path;
    const char *act = (action && *action) ? action : "toggle";
    VoxPaths p;
    vox_paths_init(&p);
    const VoxAsrBackend *asr = vox_asr_backend();

    if (g_strcmp0(act, "cancel") == 0) {
        g_unlink(p.translate_mode);
        asr->cancel_recording();
        vox_paths_clear(&p);
        return 0;
    }

    VoxAsrState st = asr->get_state(&p);
    if (g_strcmp0(act, "toggle") == 0 && st == VOX_ASR_RECORDING) {
        asr->stop_recording();
        vox_paths_clear(&p);
        return 0;
    }

    g_unlink(p.edit_selection);
    g_unlink(p.paused_flag);
    g_unlink(p.auto_submit);
    vox_write_atomic(p.translate_mode, "1");
    bool ok = asr->start_recording();
    if (!ok) g_unlink(p.translate_mode);
    vox_paths_clear(&p);
    return ok ? 0 : 1;
}

int vox_cmd_vocab(const char *config_path, const char *action, const char *word) {
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    const char *act = (action && *action) ? action : "list";

    if (g_ascii_strcasecmp(act, "add") == 0) {
        if (!word || !*word) {
            fprintf(stderr, "Usage: rosie vocab add <word>\n");
            return 1;
        }
        if (!rosie_config_add_vocab(cfg_file, word)) {
            fprintf(stderr, "rosie: failed to save vocabulary to %s\n", cfg_file);
            return 1;
        }
        printf("Added \"%s\" to vocabulary (%s).\n", word, cfg_file);
        return 0;
    }
    if (g_ascii_strcasecmp(act, "rm") == 0 || g_ascii_strcasecmp(act, "remove") == 0) {
        if (!word || !*word) {
            fprintf(stderr, "Usage: rosie vocab rm <word>\n");
            return 1;
        }
        if (!rosie_config_remove_vocab(cfg_file, word)) {
            fprintf(stderr, "rosie: \"%s\" not found in vocabulary.\n", word);
            return 1;
        }
        printf("Removed \"%s\" from vocabulary.\n", word);
        return 0;
    }

    VoxConfig cfg = {0};
    vox_config_load(&cfg, cfg_file, NULL, NULL);
    printf("Rosie Vocabulary (%zu term%s):\n", cfg.vocabulary.len, cfg.vocabulary.len == 1 ? "" : "s");
    for (size_t i = 0; i < cfg.vocabulary.len; i++) {
        printf("  - %s\n", (const char *)cfg.vocabulary.items[i]);
    }
    vox_config_clear(&cfg);
    return 0;
}

int vox_cmd_snippet(const char *config_path, const char *action, const char *trigger, const char *expansion) {
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    const char *act = (action && *action) ? action : "list";

    if (g_ascii_strcasecmp(act, "add") == 0) {
        if (!trigger || !*trigger || !expansion) {
            fprintf(stderr, "Usage: rosie snippet add <trigger> <expansion>\n");
            return 1;
        }
        if (!rosie_config_add_snippet(cfg_file, trigger, expansion)) {
            fprintf(stderr, "rosie: failed to save snippet to %s\n", cfg_file);
            return 1;
        }
        printf("Saved snippet \"%s\" -> \"%s\".\n", trigger, expansion);
        return 0;
    }
    if (g_ascii_strcasecmp(act, "rm") == 0 || g_ascii_strcasecmp(act, "remove") == 0) {
        if (!trigger || !*trigger) {
            fprintf(stderr, "Usage: rosie snippet rm <trigger>\n");
            return 1;
        }
        if (!rosie_config_remove_snippet(cfg_file, trigger)) {
            fprintf(stderr, "rosie: snippet \"%s\" not found.\n", trigger);
            return 1;
        }
        printf("Removed snippet \"%s\".\n", trigger);
        return 0;
    }

    VoxConfig cfg = {0};
    vox_config_load(&cfg, cfg_file, NULL, NULL);
    printf("Rosie Snippets (%zu):\n", cfg.snippets.len);
    for (size_t i = 0; i < cfg.snippets.cap; i++) {
        if (cfg.snippets.slots[i].state != 1) continue;
        printf("  \"%s\" -> \"%s\"\n", cfg.snippets.slots[i].key, (const char *)cfg.snippets.slots[i].val);
    }
    vox_config_clear(&cfg);
    return 0;
}

typedef struct {
    float  *buf;
    size_t  len;
    size_t  cap;
    GMutex  mu;
} EnrollMicRec;

static void on_enroll_mic_samples(const float *pcm, size_t n, void *ud) {
    EnrollMicRec *r = (EnrollMicRec *)ud;
    if (!r || !pcm || n == 0u) return;
    g_mutex_lock(&r->mu);
    if (r->len < r->cap) {
        size_t take = (r->cap - r->len < n) ? (r->cap - r->len) : n;
        memcpy(r->buf + r->len, pcm, take * sizeof(float));
        r->len += take;
    }
    g_mutex_unlock(&r->mu);
}

static char *resolve_meeting_id_alloc(const char *vdir, const char *id_or_latest) {
    if (!vdir || !id_or_latest || !*id_or_latest) return NULL;
    if (g_ascii_strcasecmp(id_or_latest, "latest") == 0 || g_ascii_strcasecmp(id_or_latest, "last") == 0) {
        RosieVec recs;
        rosie_meeting_vault_list(vdir, &recs);
        char *res = NULL;
        if (recs.len > 0u) {
            const RosieMeetingRecord *r = (const RosieMeetingRecord *)recs.items[0];
            if (r && r->id) res = rosie_strdup(r->id);
        }
        rosie_vec_clear(&recs);
        return res;
    }
    return rosie_strdup(id_or_latest);
}

int vox_cmd_meeting(const char *config_path, const char *action, const char *arg1, const char *arg2, const char *arg3) {
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    const char *act = (action && *action) ? action : "hub";

    if (g_ascii_strcasecmp(act, "status") == 0) {
        char *spath = vox_meeting_status_path();
        char *raw = spath ? rosie_fs_read_file(spath, NULL) : NULL;
        cli_print_status_safe((raw && *raw) ? raw : "{\"active\":false}", true);
        free(raw);
        free(spath);
        return 0;
    }

    if (g_ascii_strcasecmp(act, "pick") == 0 || g_ascii_strcasecmp(act, "vault") == 0) {
        VoxPaths paths = {0};
        VoxConfig cfg  = {0};
        vox_paths_init(&paths);
        vox_config_load(&cfg, cfg_file, NULL, NULL);
        g_autoptr(GPtrArray) entries = vox_history_load(&paths, &cfg);
        bool in_meetings = true;
        int rc = 0;
        for (;;) {
            if (in_meetings) {
                g_autofree char *copied = NULL;
                VoxVaultResult res = vox_meeting_vault_open(&cfg, &copied);
                if (res == VOX_VAULT_SWITCH_DICTATIONS && entries && entries->len > 0) {
                    in_meetings = false;
                    continue;
                }
                if (res == VOX_VAULT_COPIED && copied && *copied) {
                    if (!vox_deliver_copy_wayland(copied)) rc = 1;
                }
                break;
            } else {
                bool ui_copy = false, go_meetings = false;
                g_autofree char *picked = vox_picker_select_ex(&cfg, entries, &ui_copy, &go_meetings);
                if (go_meetings) { in_meetings = true; continue; }
                if (picked && *picked) {
                    if (ui_copy) {
                        if (!vox_deliver_copy_wayland(picked)) rc = 1;
                    } else {
                        g_usleep(120000);
                        vox_compositor_set_submap("rosie_suppress");
                        if (!vox_deliver_paste_wayland(picked, cfg.asr_restore_clipboard, false)) rc = 1;
                        vox_compositor_reset_submap();
                    }
                }
                break;
            }
        }
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return rc;
    }

    if (g_ascii_strcasecmp(act, "list") == 0) {
        VoxConfig cfg = {0};
        vox_config_load(&cfg, cfg_file, NULL, NULL);
        char *vdir = rosie_meeting_vault_dir(&cfg);
        RosieVec recs;
        rosie_meeting_vault_list(vdir, &recs);
        printf("Rosie Meeting Vault (%zu meeting%s in %s):\n", recs.len, recs.len == 1 ? "" : "s", vdir);
        for (size_t i = 0; i < recs.len; i++) {
            const RosieMeetingRecord *r = (const RosieMeetingRecord *)recs.items[i];
            char dur[24];
            rosie_meeting_fmt_time(r->duration_ms, dur, sizeof(dur));
            printf("  %2zu. [%s · %s · %s] %s\n",
                   i + 1, r->id, dur, r->template_name ? r->template_name : "general",
                   r->title ? r->title : r->id);
        }
        rosie_vec_clear(&recs);
        free(vdir);
        vox_config_clear(&cfg);
        return 0;
    }

    if (g_ascii_strcasecmp(act, "show") == 0) {
        if (!arg1 || !*arg1) {
            fprintf(stderr, "Usage: rosie meeting show <id|latest>\n");
            return 1;
        }
        VoxConfig cfg = {0};
        vox_config_load(&cfg, cfg_file, NULL, NULL);
        char *vdir = rosie_meeting_vault_dir(&cfg);
        char *id   = resolve_meeting_id_alloc(vdir, arg1);
        int rc = 1;
        if (id) {
            char *mp = rosie_meeting_md_path(vdir, id);
            char *md = mp ? rosie_fs_read_file(mp, NULL) : NULL;
            if (!md) {
                RosieMeetingRecord rec;
                rosie_meeting_record_init(&rec);
                if (rosie_meeting_load(vdir, id, &rec)) {
                    rosie_meeting_export_markdown(vdir, &rec);
                    md = mp ? rosie_fs_read_file(mp, NULL) : NULL;
                }
                rosie_meeting_record_clear(&rec);
            }
            if (md) {
                printf("%s\n", md);
                rc = 0;
                free(md);
            } else {
                fprintf(stderr, "rosie-meeting: meeting '%s' not found in %s\n", id, vdir);
            }
            free(mp);
            free(id);
        } else {
            fprintf(stderr, "rosie-meeting: no meetings in %s\n", vdir);
        }
        free(vdir);
        vox_config_clear(&cfg);
        return rc;
    }

    if (g_ascii_strcasecmp(act, "search") == 0) {
        if (!arg1 || !*arg1) {
            fprintf(stderr, "Usage: rosie meeting search <query>\n");
            return 1;
        }
        VoxConfig cfg = {0};
        vox_config_load(&cfg, cfg_file, NULL, NULL);
        char *vdir = rosie_meeting_vault_dir(&cfg);
        RosieVec recs;
        rosie_meeting_vault_list(vdir, &recs);
        size_t hits = 0u;
        for (size_t i = 0u; i < recs.len; i++) {
            const RosieMeetingRecord *r = (const RosieMeetingRecord *)recs.items[i];
            if (rosie_meeting_matches_query(r, arg1)) {
                char dur[24];
                rosie_meeting_fmt_time(r->duration_ms, dur, sizeof(dur));
                printf("  [%s · %s] %s\n", r->id, dur, r->title ? r->title : r->id);
                hits++;
            }
        }
        if (hits == 0u) printf("No meetings matched '%s'.\n", arg1);
        rosie_vec_clear(&recs);
        free(vdir);
        vox_config_clear(&cfg);
        return 0;
    }

    if (g_ascii_strcasecmp(act, "delete") == 0 || g_ascii_strcasecmp(act, "rm") == 0) {
        if (!arg1 || !*arg1) {
            fprintf(stderr, "Usage: rosie meeting delete <id>\n");
            return 1;
        }
        VoxConfig cfg = {0};
        vox_config_load(&cfg, cfg_file, NULL, NULL);
        char *vdir = rosie_meeting_vault_dir(&cfg);
        char *jp   = rosie_meeting_jsonl_path(vdir, arg1);
        bool exists = jp && rosie_fs_exists(jp);
        free(jp);
        int rc = 1;
        if (exists && rosie_meeting_delete(vdir, arg1)) {
            printf("Deleted meeting %s\n", arg1);
            rc = 0;
        } else {
            fprintf(stderr, "rosie-meeting: meeting '%s' not found\n", arg1);
        }
        free(vdir);
        vox_config_clear(&cfg);
        return rc;
    }

    if (g_ascii_strcasecmp(act, "rename-speaker") == 0) {
        if (!arg1 || !*arg1 || !arg2 || !*arg2 || !arg3 || !*arg3) {
            fprintf(stderr, "Usage: rosie meeting rename-speaker <id|latest|live> <old_speaker> <new_name>\n");
            return 1;
        }
        if (g_ascii_strcasecmp(arg1, "live") == 0 || g_ascii_strcasecmp(arg1, "active") == 0) {
            VoxPaths p = {0};
            vox_paths_init(&p);
            g_autofree char *payload = g_strdup_printf("rename-speaker %s|%s", arg2, arg3);
            bool ok = vox_write_atomic(p.meeting_cmd, payload);
            vox_paths_clear(&p);
            if (ok) printf("Sent live speaker rename '%s' -> '%s' to Rosie daemon.\n", arg2, arg3);
            return ok ? 0 : 1;
        }
        VoxConfig cfg = {0};
        vox_config_load(&cfg, cfg_file, NULL, NULL);
        char *vdir = rosie_meeting_vault_dir(&cfg);
        char *id   = resolve_meeting_id_alloc(vdir, arg1);
        int rc = 1;
        if (id) {
            RosieMeetingRecord rec;
            rosie_meeting_record_init(&rec);
            if (rosie_meeting_load(vdir, id, &rec)) {
                size_t chg = rosie_meeting_rename_speaker(vdir, &rec, arg2, arg3);
                char *sp_path = rosie_spk_vault_default_path();
                if (sp_path) {
                    RosieSpeakerVault sv;
                    rosie_spk_vault_init(&sv);
                    if (rosie_spk_vault_load(&sv, sp_path) &&
                        rosie_spk_vault_rename(&sv, arg2, arg3)) {
                        rosie_spk_vault_save(&sv, sp_path);
                    }
                    rosie_spk_vault_clear(&sv);
                    free(sp_path);
                }
                printf("Renamed '%s' -> '%s' in %s (%zu segments updated)\n", arg2, arg3, id, chg);
                rc = 0;
            } else {
                fprintf(stderr, "rosie-meeting: meeting '%s' not found\n", id);
            }
            rosie_meeting_record_clear(&rec);
            free(id);
        }
        free(vdir);
        vox_config_clear(&cfg);
        return rc;
    }

    if (g_ascii_strcasecmp(act, "speakers") == 0) {
        char *sp_path = rosie_spk_vault_default_path();
        RosieSpeakerVault sv;
        rosie_spk_vault_init(&sv);
        if (sp_path) rosie_spk_vault_load(&sv, sp_path);

        if (arg1 && g_ascii_strcasecmp(arg1, "setup") == 0) {
            const char *home = g_get_home_dir();
            g_autofree char *mdir = g_build_filename(home ? home : ".", ".local", "share", "rosie", "models", "speaker", NULL);
            g_autofree char *mpath = g_build_filename(mdir, "campplus.onnx", NULL);
            rosie_fs_mkdir_p(mdir);
            printf("Downloading WeSpeaker CAM++ ONNX speaker encoder (~28 MB, Apache-2.0, 0 MB VRAM) -> %s\n", mpath);
            const char *url = "https://huggingface.co/Wespeaker/wespeaker-voxceleb-campplus/resolve/main/voxceleb_CAM%2B%2B.onnx";
            if (!download_verified_onnx_asset(url, mpath, "campplus.onnx")) {
                rosie_spk_vault_clear(&sv);
                free(sp_path);
                return 1;
            }
            RosieSpeakerEncoder *test_enc = rosie_spk_encoder_new(mdir);
            printf("Installed neural speaker encoder: backend=%s dim=%u (restart rosie.service to activate)\n",
                   rosie_spk_encoder_backend_name(test_enc), rosie_spk_encoder_dim(test_enc));
            rosie_spk_encoder_free(test_enc);
            rosie_spk_vault_clear(&sv);
            free(sp_path);
            return 0;
        }

        if (arg1 && g_ascii_strcasecmp(arg1, "enroll") == 0) {
            if (!arg2 || !*arg2) {
                fprintf(stderr, "Usage: rosie meeting speakers enroll <name> [audio-file]\n");
                rosie_spk_vault_clear(&sv);
                free(sp_path);
                return 1;
            }
            float *pcm = NULL;
            size_t n_pcm = 0u;
            if (arg3 && *arg3) {
                if (!rosie_meeting_decode_audio_file(arg3, &pcm, &n_pcm) || !pcm || n_pcm < 16000u) {
                    fprintf(stderr, "rosie-meeting: could not decode '%s'\n", arg3);
                    free(pcm);
                    rosie_spk_vault_clear(&sv);
                    free(sp_path);
                    return 1;
                }
            } else {
                /* Record 4 x 10s (40 seconds total) guided multi-style prompts from live PipeWire mic */
                static const char *const k_prompts[4] = {
                    "[1/4 · 10s] Normal voice — Read aloud: \"Hey Rosie, today I am organizing my workspace, checking my notes, and getting ready to focus on my next project.\"",
                    "[2/4 · 10s] Quick commands — Say clearly: \"Open my terminal. Switch to workspace two. Set a ten minute timer. Search my vault for design notes.\"",
                    "[3/4 · 10s] Louder / slightly further back — Say clearly: \"Rosie, pause the music, turn on the desk lamp, and tell me what meetings are on my schedule today.\"",
                    "[4/4 · 10s] Softer / closer voice (or secondary language) — Read calmly: \"Sometimes I speak quietly late at night, and sometimes I switch languages: Bazen geceleri daha sakin bir tonda konuşurum.\"",
                };
                EnrollMicRec er = {0};
                er.cap = ROSIE_MEETING_SR * 42u;
                er.buf = (float *)calloc(er.cap, sizeof(float));
                g_mutex_init(&er.mu);
                VoxAudioStream *st = (er.buf && vox_audio_backend()->start)
                    ? vox_audio_backend()->start(on_enroll_mic_samples, &er) : NULL;
                if (!st) {
                    fprintf(stderr, "rosie-meeting: failed to open microphone for enrollment\n");
                    free(er.buf);
                    g_mutex_clear(&er.mu);
                    rosie_spk_vault_clear(&sv);
                    free(sp_path);
                    return 1;
                }
                printf("Guided 40-second voice enrollment for '%s' (4 prompts x 10s):\n", arg2);
                for (int p_idx = 0; p_idx < 4; p_idx++) {
                    printf("\n%s\n", k_prompts[p_idx]);
                    for (int sec = 10; sec >= 1; sec--) {
                        printf("\r  Recording prompt %d/4... %2ds left ", p_idx + 1, sec);
                        fflush(stdout);
                        for (int step_i = 0; step_i < 10; step_i++) {
                            rosie_sleep_ms(100);
                        }
                    }
                    printf("\r  Prompt %d/4 captured.              \n", p_idx + 1);
                    fflush(stdout);
                }
                vox_audio_backend()->stop(st);
                pcm = er.buf;
                n_pcm = er.len;
                g_mutex_clear(&er.mu);
            }
            RosieSpeakerEncoder *enc = rosie_spk_encoder_new(NULL);
            size_t added = rosie_spk_enroll_pcm(enc, &sv, arg2, pcm, n_pcm);
            bool saved = (added > 0u) && sp_path && rosie_spk_vault_save(&sv, sp_path);
            if (saved) {
                const RosieSpeakerProfile *pr = rosie_spk_vault_find(&sv, arg2, rosie_spk_encoder_backend_name(enc));
                printf("Enrolled '%s' (%zu sample%s -> %u/%u prototypes, %u total samples, encoder=%s %u-dim)\n",
                       arg2, added, added == 1u ? "" : "s",
                       pr ? pr->n_protos : (unsigned)added, (unsigned)ROSIE_SPK_MAX_PROTOS,
                       pr ? pr->total_samples : (unsigned)added,
                       rosie_spk_encoder_backend_name(enc), rosie_spk_encoder_dim(enc));
            } else {
                fprintf(stderr, "rosie-meeting: audio too short/quiet to enroll '%s'\n", arg2);
            }
            rosie_spk_encoder_free(enc);
            free(pcm);
            rosie_spk_vault_clear(&sv);
            free(sp_path);
            return saved ? 0 : 1;
        }

        if (arg1 && (g_ascii_strcasecmp(arg1, "verify") == 0 || g_ascii_strcasecmp(arg1, "identify") == 0)) {
            bool is_any = (!arg2 || !*arg2 ||
                           g_ascii_strcasecmp(arg2, "any") == 0 ||
                           g_ascii_strcasecmp(arg1, "identify") == 0);
            const char *file_arg = (g_ascii_strcasecmp(arg1, "identify") == 0) ? arg2 : arg3;
            float *pcm = NULL;
            size_t n_pcm = 0u;
            if (file_arg && *file_arg) {
                if (!rosie_meeting_decode_audio_file(file_arg, &pcm, &n_pcm) || !pcm || n_pcm < 16000u) {
                    fprintf(stderr, "rosie-meeting: could not decode '%s'\n", file_arg);
                    free(pcm);
                    rosie_spk_vault_clear(&sv);
                    free(sp_path);
                    return 1;
                }
            } else {
                EnrollMicRec er = {0};
                er.cap = ROSIE_MEETING_SR * 4u;
                er.buf = (float *)calloc(er.cap, sizeof(float));
                g_mutex_init(&er.mu);
                VoxAudioStream *st = (er.buf && vox_audio_backend()->start)
                    ? vox_audio_backend()->start(on_enroll_mic_samples, &er) : NULL;
                if (!st) {
                    fprintf(stderr, "rosie-meeting: failed to open microphone for verification\n");
                    free(er.buf);
                    g_mutex_clear(&er.mu);
                    rosie_spk_vault_clear(&sv);
                    free(sp_path);
                    return 1;
                }
                printf("Speak naturally for 4 seconds to %s...\n", is_any ? "identify speaker" : "verify voice");
                fflush(stdout);
                for (int t = 0; t < 42; t++) {
                    rosie_sleep_ms(100);
                    g_mutex_lock(&er.mu);
                    bool full = (er.len >= er.cap);
                    g_mutex_unlock(&er.mu);
                    if (full) break;
                }
                vox_audio_backend()->stop(st);
                pcm = er.buf;
                n_pcm = er.len;
                g_mutex_clear(&er.mu);
            }

            RosieSpeakerEncoder *enc = rosie_spk_encoder_new(NULL);
            int64_t t0 = g_get_monotonic_time();
            int rc = 1;
            if (is_any) {
                char matched[64] = "";
                float sim = 0.0f, margin = 0.0f;
                RosieSpkMatchTier tr = rosie_spk_identify_pcm(enc, &sv, pcm, n_pcm,
                                                              matched, sizeof(matched), &sim, &margin);
                double ms = (double)(g_get_monotonic_time() - t0) / 1000.0;
                const char *ts = (tr == ROSIE_SPK_MATCH_HIGH) ? "HIGH"
                               : (tr == ROSIE_SPK_MATCH_MEDIUM) ? "MEDIUM" : "NONE";
                printf("IDENTIFY: %-16s  [tier=%s · sim=%.3f · margin=%.3f · %.1f ms · %s %u-dim]\n",
                       matched[0] ? matched : "(unknown)", ts, (double)sim, (double)margin, ms,
                       rosie_spk_encoder_backend_name(enc), rosie_spk_encoder_dim(enc));
                rc = (tr == ROSIE_SPK_MATCH_HIGH) ? 0 : 1;
            } else {
                float sim = 0.0f, margin = 0.0f;
                bool ok = rosie_spk_verify_speaker(enc, &sv, arg2, pcm, n_pcm, &sim, &margin);
                double ms = (double)(g_get_monotonic_time() - t0) / 1000.0;
                printf("%s: '%s'  [sim=%.3f · margin=%.3f · %.1f ms · %s %u-dim]\n",
                       ok ? "VERIFIED" : "REJECTED", arg2, (double)sim, (double)margin, ms,
                       rosie_spk_encoder_backend_name(enc), rosie_spk_encoder_dim(enc));
                rc = ok ? 0 : 1;
            }
            rosie_spk_encoder_free(enc);
            free(pcm);
            rosie_spk_vault_clear(&sv);
            free(sp_path);
            return rc;
        }

        if (arg1 && (g_ascii_strcasecmp(arg1, "rm") == 0 || g_ascii_strcasecmp(arg1, "delete") == 0)) {
            if (!arg2 || !*arg2) {
                fprintf(stderr, "Usage: rosie meeting speakers rm <name>\n");
                rosie_spk_vault_clear(&sv);
                free(sp_path);
                return 1;
            }
            bool ok = rosie_spk_vault_delete(&sv, arg2) && sp_path && rosie_spk_vault_save(&sv, sp_path);
            if (ok) printf("Removed speaker voiceprint '%s'\n", arg2);
            else    fprintf(stderr, "Speaker '%s' not found in voiceprint vault\n", arg2);
            rosie_spk_vault_clear(&sv);
            free(sp_path);
            return ok ? 0 : 1;
        }

        RosieSpeakerEncoder *enc = rosie_spk_encoder_new(NULL);
        printf("Rosie Speaker Voiceprints (%zu profile%s, encoder=%s %u-dim):\n",
               sv.count, sv.count == 1 ? "" : "s",
               rosie_spk_encoder_backend_name(enc), rosie_spk_encoder_dim(enc));
        for (size_t i = 0u; i < sv.count; i++) {
            const RosieSpeakerProfile *pr = &sv.items[i];
            printf("  %2zu. %-22s  [role=%-7s · %s · %u-dim · %u/%u prototypes · %u samples%s%s%s]\n",
                   i + 1u, pr->name, rosie_role_name(pr->role), pr->backend, pr->dim,
                   pr->n_protos, (unsigned)ROSIE_SPK_MAX_PROTOS,
                   pr->total_samples ? pr->total_samples : pr->n_protos,
                   pr->anchor_locked ? " · anchored" : "",
                   pr->preferred_lang[0] ? " · lang=" : "",
                   pr->preferred_lang[0] ? pr->preferred_lang : "");
        }
        rosie_spk_encoder_free(enc);
        rosie_spk_vault_clear(&sv);
        free(sp_path);
        return 0;
    }

    if (g_ascii_strcasecmp(act, "tasks") == 0) {
        VoxConfig cfg = {0};
        vox_config_load(&cfg, cfg_file, NULL, NULL);
        char *vdir = rosie_meeting_vault_dir(&cfg);

        if (arg1 && (g_ascii_strcasecmp(arg1, "toggle") == 0 || g_ascii_strcasecmp(arg1, "done") == 0)) {
            if (!arg2 || !*arg2 || !arg3 || !*arg3) {
                fprintf(stderr, "Usage: rosie meeting tasks toggle <meeting_id|latest> <index>\n");
                free(vdir);
                vox_config_clear(&cfg);
                return 1;
            }
            char *id = resolve_meeting_id_alloc(vdir, arg2);
            int idx = atoi(arg3);
            int rc = 1;
            if (id && idx >= 0) {
                RosieMeetingRecord rec;
                rosie_meeting_record_init(&rec);
                bool done = false;
                if (rosie_meeting_load(vdir, id, &rec) &&
                    rosie_meeting_toggle_action(vdir, &rec, (size_t)idx, &done)) {
                    printf("[%c] Task #%d in %s\n", done ? 'x' : ' ', idx, id);
                    rc = 0;
                } else {
                    fprintf(stderr, "rosie-meeting: task #%d not found in '%s'\n", idx, id);
                }
                rosie_meeting_record_clear(&rec);
            }
            free(id);
            free(vdir);
            vox_config_clear(&cfg);
            return rc;
        }

        bool inc_done = (arg1 && g_ascii_strcasecmp(arg1, "all") == 0);
        const char *owner = (arg1 && !inc_done) ? arg1 : NULL;
        RosieMeetingTask tasks[64];
        size_t nt = rosie_meeting_collect_tasks(vdir, inc_done, owner, tasks, 64u);
        printf("Rosie Meeting Tasks (%zu %s%s%s):\n",
               nt, inc_done ? "total" : "open",
               owner ? " for " : "", owner ? owner : "");
        for (size_t i = 0u; i < nt; i++) {
            printf("  [%c] #%zu  %-12s  %s  (%s · %s)\n",
                   tasks[i].done ? 'x' : ' ',
                   tasks[i].action_idx,
                   tasks[i].owner[0] ? tasks[i].owner : "-",
                   tasks[i].text,
                   tasks[i].meeting_id,
                   tasks[i].meeting_title);
        }
        free(vdir);
        vox_config_clear(&cfg);
        return 0;
    }

    if (g_ascii_strcasecmp(act, "export") == 0) {
        if (!arg1 || !*arg1) {
            fprintf(stderr, "Usage: rosie meeting export <id|latest> [srt|vtt|slack|json|md]\n");
            return 1;
        }
        RosieMeetingExportFmt fmt = ROSIE_EXPORT_MD;
        if (arg2 && *arg2 && !rosie_meeting_parse_export_fmt(arg2, &fmt)) {
            fprintf(stderr, "Unknown export format '%s' (supported: srt, vtt, slack, json, md)\n", arg2);
            return 1;
        }
        VoxConfig cfg = {0};
        vox_config_load(&cfg, cfg_file, NULL, NULL);
        char *vdir = rosie_meeting_vault_dir(&cfg);
        char *id   = resolve_meeting_id_alloc(vdir, arg1);
        int rc = 1;
        if (id) {
            RosieMeetingRecord rec;
            rosie_meeting_record_init(&rec);
            if (rosie_meeting_load(vdir, id, &rec)) {
                char *out = rosie_meeting_export_format(&rec, fmt);
                if (out) {
                    printf("%s", out);
                    free(out);
                    rc = 0;
                }
            } else {
                fprintf(stderr, "rosie-meeting: meeting '%s' not found\n", id);
            }
            rosie_meeting_record_clear(&rec);
            free(id);
        }
        free(vdir);
        vox_config_clear(&cfg);
        return rc;
    }

    if (g_ascii_strcasecmp(act, "ask") == 0) {
        if (!arg1 || !*arg1) {
            fprintf(stderr, "Usage: rosie meeting ask [<id|latest>] <question>\n");
            return 1;
        }
        char *spath = vox_meeting_status_path();
        char *sraw  = spath ? rosie_fs_read_file(spath, NULL) : NULL;
        bool live_active = (sraw && strstr(sraw, "\"active\":true") != NULL);
        free(sraw);
        free(spath);

        bool looks_like_id = (g_ascii_strcasecmp(arg1, "latest") == 0 ||
                              (strlen(arg1) >= 8u && strncmp(arg1, "20", 2) == 0 &&
                               g_ascii_isdigit((unsigned char)arg1[2]) &&
                               g_ascii_isdigit((unsigned char)arg1[3])));

        if (live_active && !looks_like_id) {
            VoxPaths p = {0};
            vox_paths_init(&p);
            g_autofree char *full_q = (arg2 && *arg2)
                ? g_strdup_printf("%s %s", arg1, arg2)
                : g_strdup(arg1);
            g_autofree char *payload = g_strdup_printf("ask %s", full_q);
            bool ok = vox_write_atomic(p.meeting_cmd, payload);
            vox_paths_clear(&p);
            return ok ? 0 : 1;
        }

        VoxConfig cfg = {0};
        vox_config_load(&cfg, cfg_file, NULL, NULL);
        char *vdir = rosie_meeting_vault_dir(&cfg);

        const char *id_spec = "latest";
        g_autofree char *question = NULL;
        if (looks_like_id && arg2 && *arg2) {
            id_spec  = arg1;
            question = g_strdup(arg2);
        } else if (looks_like_id && (!arg2 || !*arg2)) {
            fprintf(stderr, "Usage: rosie meeting ask [<id|latest>] <question>\n");
            free(vdir);
            vox_config_clear(&cfg);
            return 1;
        } else {
            /* Check if arg1 explicitly matches an existing vault meeting ID when arg2 is present. */
            char *maybe_jp = (arg2 && *arg2) ? rosie_meeting_jsonl_path(vdir, arg1) : NULL;
            if (maybe_jp && rosie_fs_exists(maybe_jp)) {
                id_spec  = arg1;
                question = g_strdup(arg2);
            } else {
                id_spec  = "latest";
                question = (arg2 && *arg2) ? g_strdup_printf("%s %s", arg1, arg2) : g_strdup(arg1);
            }
            free(maybe_jp);
        }

        char *id = resolve_meeting_id_alloc(vdir, id_spec);
        int rc = 1;
        if (id) {
            char *ans = vox_meeting_rpc_vault_ask_via_daemon(id, question);
            if (!ans || !*ans) {
                free(ans);
                ans = NULL;
                RosieMeetingRecord rec;
                rosie_meeting_record_init(&rec);
                if (rosie_meeting_load(vdir, id, &rec)) {
                    ans = vox_meeting_vault_ask(&cfg, &rec, question);
                } else {
                    fprintf(stderr, "rosie-meeting: meeting '%s' not found in %s\n", id, vdir);
                }
                rosie_meeting_record_clear(&rec);
            }
            if (ans && *ans) {
                printf("%s\n", ans);
                rc = 0;
            } else {
                fprintf(stderr, "rosie-meeting: could not answer question for meeting '%s'\n", id);
            }
            free(ans);
            free(id);
        } else {
            fprintf(stderr, "rosie-meeting: no meetings in %s\n", vdir);
        }
        free(vdir);
        vox_config_clear(&cfg);
        return rc;
    }

    if (g_ascii_strcasecmp(act, "transcribe") == 0) {
        if (!arg1 || !*arg1) {
            /* No file argument -> open native GTK4 File Chooser via running daemon! */
            VoxPaths p = {0};
            vox_paths_init(&p);
            bool ok = vox_write_atomic(p.meeting_cmd, "transcribe-pick");
            vox_paths_clear(&p);
            return ok ? 0 : 1;
        }
        /* Try warm Daemon RPC first (0 duplicate VRAM, ~2 s instead of 16 s cold load!) */
        char rpc_out[512] = "";
        int rpc_rc = vox_meeting_rpc_transcribe_via_daemon(arg1, arg2, rpc_out, sizeof(rpc_out));
        if (rpc_rc > 0) {
            printf("Transcribed (warm daemon): %s\n", rpc_out);
            return 0;
        }
        if (rpc_rc < 0) {
            fprintf(stderr, "rosie-meeting: %s\n", rpc_out[0] ? rpc_out : "transcribe failed");
            return 1;
        }
        VoxConfig cfg = {0};
        vox_config_load(&cfg, cfg_file, NULL, NULL);
        int rc = vox_meeting_transcribe_file(&cfg, arg1, arg2);
        vox_config_clear(&cfg);
        return rc;
    }

    /* Live daemon control via atomic IPC (`$XDG_RUNTIME_DIR/voxtype/meeting.cmd`) */
    VoxPaths p = {0};
    vox_paths_init(&p);
    g_autofree char *payload = (arg1 && *arg1)
        ? g_strdup_printf("%s %s", act, arg1)
        : g_strdup(act);
    bool ok = vox_write_atomic(p.meeting_cmd, payload);
    vox_paths_clear(&p);
    return ok ? 0 : 1;
}

int vox_cmd_agent(const char *config_path, const char *action, const char *arg) {
    (void)config_path;
    const char *act = (action && *action) ? action : "hub";
    VoxPaths p = {0};
    vox_paths_init(&p);

    if (g_ascii_strcasecmp(act, "status") == 0) {
        g_autofree char *st = vox_read_trimmed(p.agent_status_json);
        cli_print_status_safe((st && *st) ? st : "{\"state\":\"idle\"}", true);
        vox_paths_clear(&p);
        return 0;
    }

    if (g_ascii_strcasecmp(act, "bridges") == 0) {
        const char *home = g_get_home_dir();
        g_autofree char *mcp_cfg = home ? g_build_filename(home, ".config", "rosie", "mcp.json", NULL) : NULL;
        printf("Rosie Universal Multi-Bridge Stack:\n");
        printf("  1. Browser / IDE WS Bridge : ws://127.0.0.1:%d/bridge (MV3 Browser + VS Code/Cursor/Windsurf IDE)\n",
               ROSIE_CU_BRIDGE_DEFAULT_PORT);
        printf("  2. Universal PTY / ConPTY  : POSIX PTY + OSC 133 + background event watcher (built-in)\n");
        printf("  3. Universal CDP Bridge    : Chromium/Electron/WebView2 --remote-debugging-port (built-in)\n");
        printf("  4. Actionable OS A11y      : Linux AT-SPI2 Action/EditableText + Windows UIA Invoke/Value\n");
        printf("  5. Native MCP Client       : %s (%s)\n",
               mcp_cfg ? mcp_cfg : "~/.config/rosie/mcp.json",
               (mcp_cfg && g_file_test(mcp_cfg, G_FILE_TEST_EXISTS)) ? "configured" : "not configured yet");
        vox_paths_clear(&p);
        return 0;
    }

    if (g_ascii_strcasecmp(act, "pty") == 0) {
        if (!arg || !*arg) {
            fprintf(stderr, "Usage: rosie agent pty \"<command>\"\n");
            vox_paths_clear(&p);
            return 1;
        }
        RosiePtySession *ps = rosie_pty_spawn("cli", arg, NULL);
        if (!ps) {
            fprintf(stderr, "rosie: failed to spawn PTY session\n");
            vox_paths_clear(&p);
            return 1;
        }
        int ec = 0;
        char out[4096] = "";
        (void)rosie_pty_wait_settled(ps, 15000, &ec, out, sizeof(out));
        rosie_pty_close(ps);
        if (out[0]) printf("%s\n", out);
        vox_paths_clear(&p);
        return ec == 0 ? 0 : 1;
    }

    if (g_ascii_strcasecmp(act, "queue") == 0) {
        const char *home = g_get_home_dir();
        g_autofree char *qpath = home ? g_build_filename(home, ".local", "share", "rosie", "task_queue.json", NULL) : NULL;
        RosieTaskQueue q;
        char pretty[2048] = "";
        if (qpath && rosie_cu_queue_load(&q, qpath)) {
            rosie_cu_queue_format_pretty(&q, pretty, sizeof(pretty));
        } else {
            rosie_strlcpy(pretty, "No active or saved task queue.\n", sizeof(pretty));
        }
        fputs(pretty, stdout);
        vox_paths_clear(&p);
        return 0;
    }

    if ((g_ascii_strcasecmp(act, "run") == 0 || g_ascii_strcasecmp(act, "plan") == 0 ||
         g_ascii_strcasecmp(act, "plan-step") == 0 || g_ascii_strcasecmp(act, "add") == 0 ||
         g_ascii_strcasecmp(act, "reply") == 0 || g_ascii_strcasecmp(act, "steer") == 0) &&
        (!arg || !*arg)) {
        fprintf(stderr, "Usage: rosie agent %s \"<text>\"\n", act);
        vox_paths_clear(&p);
        return 1;
    }

    const char *wire_act = (g_ascii_strcasecmp(act, "look") == 0) ? "look-cursor" : act;
    g_autofree char *payload = (arg && *arg)
        ? g_strdup_printf("%s %s", wire_act, arg)
        : g_strdup(wire_act);
    bool ok = vox_write_atomic(p.agent_cmd, payload);
    vox_paths_clear(&p);
    return ok ? 0 : 1;
}

int vox_cmd_chat(const char *config_path, const char *action, const char *arg) {
    (void)config_path;
    VoxPaths p = {0};
    vox_paths_init(&p);

    g_autofree char *payload = NULL;
    if (!action || !*action || g_ascii_strcasecmp(action, "start") == 0) {
        payload = (arg && *arg) ? g_strdup_printf("chat-start %s", arg) : g_strdup("chat-start");
    } else if (g_ascii_strcasecmp(action, "end") == 0 || g_ascii_strcasecmp(action, "stop") == 0) {
        payload = g_strdup("chat-end");
    } else if (g_ascii_strcasecmp(action, "input") == 0 || g_ascii_strcasecmp(action, "toggle") == 0) {
        payload = g_strdup("chat-input");
    } else {
        payload = (arg && *arg)
            ? g_strdup_printf("chat %s %s", action, arg)
            : g_strdup_printf("chat %s", action);
    }
    bool ok = vox_write_atomic(p.agent_cmd, payload);
    vox_paths_clear(&p);
    return ok ? 0 : 1;
}

int vox_cmd_skill(const char *config_path, const char *action, const char *arg) {
    (void)config_path;
    const char *act = (action && *action) ? action : "list";

    if (g_ascii_strcasecmp(act, "save") == 0 || g_ascii_strcasecmp(act, "refine") == 0) {
        VoxPaths p = {0};
        vox_paths_init(&p);
        g_autofree char *payload = (arg && *arg)
            ? g_strdup_printf("skill-%s %s", act, arg)
            : g_strdup_printf("skill-%s", act);
        bool ok = vox_write_atomic(p.agent_cmd, payload);
        vox_paths_clear(&p);
        return ok ? 0 : 1;
    }

    char *sdir = rosie_skills_default_dir();
    if (!sdir) return 1;

    if (g_ascii_strcasecmp(act, "dir") == 0) {
        g_mkdir_with_parents(sdir, 0755);
        printf("%s\n", sdir);
        free(sdir);
        return 0;
    }

    RosieSkillStore *store = (RosieSkillStore *)calloc(1u, sizeof(RosieSkillStore));
    if (!store) {
        free(sdir);
        return 1;
    }
    rosie_skills_load_dir(store, sdir);

    int rc = 0;
    if (g_ascii_strcasecmp(act, "list") == 0) {
        printf("Rosie Skills (%u in %s):\n", store->count, sdir);
        if (store->count == 0u) {
            printf("  (none yet — say \"Hey Rosie, save that as a skill\" after an agent run)\n");
        }
        for (uint32_t i = 0; i < store->count; i++) {
            const RosieSkill *sk = &store->items[i];
            const char *trig = (sk->n_triggers > 0 && sk->triggers[0][0]) ? sk->triggers[0] : "(semantic)";
            printf("  %2u. [%s] %-22s  trigger: \"%s\"%s%s\n",
                   i + 1u,
                   sk->enabled ? "On " : "Off",
                   sk->name[0] ? sk->name : sk->slug,
                   trig,
                   sk->description[0] ? "  ·  " : "",
                   sk->description);
        }
    } else if (g_ascii_strcasecmp(act, "show") == 0) {
        const RosieSkill *sk = rosie_skills_find(store, arg);
        if (!sk) {
            fprintf(stderr, "rosie skill show: skill not found: %s\n", arg ? arg : "(empty)");
            rc = 1;
        } else {
            char *raw = NULL;
            if (g_file_get_contents(sk->path, &raw, NULL, NULL) && raw) {
                fputs(raw, stdout);
                g_free(raw);
            } else {
                rc = 1;
            }
        }
    } else if (g_ascii_strcasecmp(act, "toggle") == 0) {
        const RosieSkill *sk = rosie_skills_find(store, arg);
        if (!sk) {
            fprintf(stderr, "rosie skill toggle: skill not found: %s\n", arg ? arg : "(empty)");
            rc = 1;
        } else {
            bool next_en = !sk->enabled;
            if (rosie_skills_set_enabled(sk->path, next_en)) {
                printf("Skill \"%s\" is now %s.\n", sk->name[0] ? sk->name : sk->slug,
                       next_en ? "On" : "Off");
            } else {
                fprintf(stderr, "rosie skill toggle: failed to update %s\n", sk->path);
                rc = 1;
            }
        }
    } else if (g_ascii_strcasecmp(act, "rm") == 0 || g_ascii_strcasecmp(act, "delete") == 0) {
        const RosieSkill *sk = rosie_skills_find(store, arg);
        if (!sk) {
            fprintf(stderr, "rosie skill rm: skill not found: %s\n", arg ? arg : "(empty)");
            rc = 1;
        } else if (rosie_skills_delete(sk->path)) {
            printf("Deleted skill \"%s\" (%s).\n", sk->name[0] ? sk->name : sk->slug, sk->path);
        } else {
            fprintf(stderr, "rosie skill rm: failed to delete %s\n", sk->path);
            rc = 1;
        }
    } else {
        fprintf(stderr, "Usage: rosie skill [list|show <name>|toggle <name>|rm <name>|dir|save [hint]|refine <name>]\n");
        rc = 1;
    }

    free(store);
    free(sdir);
    return rc;
}

extern const RosieOsServices *rosie_os_services(void);

static int workflow_wait_pick_file(const char *pick_path, int max_secs) {
    for (int i = 0; i < max_secs * 10; i++) {
        if (g_file_test(pick_path, G_FILE_TEST_EXISTS)) {
            size_t len = 0u;
            char *txt = rosie_fs_read_file(pick_path, &len);
            unlink(pick_path);
            if (!txt) return 1;
            if (strncmp(txt, "# CANCELLED", 11) == 0) {
                fprintf(stderr, "rosie workflow picker: cancelled or timed out.\n");
                free(txt);
                return 1;
            }
            printf("%s", txt);
            free(txt);
            return 0;
        }
        rosie_sleep_ms(100);
    }
    fprintf(stderr, "rosie workflow picker: timed out waiting for daemon (is rosie daemon running?).\n");
    return 1;
}

int vox_cmd_workflow(const char *config_path, const char *action, const char *arg1, const char *arg2) {
    (void)config_path;
    const char *act = (action && *action) ? action : "list";

    if (g_ascii_strcasecmp(act, "status") == 0) {
        const char *rt = g_get_user_runtime_dir();
        g_autofree char *jpath = g_build_filename(rt ? rt : "/tmp", "rosie", "workflow_status.json", NULL);
        size_t len = 0u;
        char *txt = rosie_fs_read_file(jpath, &len);
        if (!txt) {
            printf("{\"status\":\"idle\"}\n");
            return 0;
        }
        cli_print_status_safe(txt, false);
        free(txt);
        return 0;
    }

    if (g_ascii_strcasecmp(act, "run") == 0 ||
        g_ascii_strcasecmp(act, "dry-run") == 0 ||
        g_ascii_strcasecmp(act, "run-scheduled") == 0 ||
        g_ascii_strcasecmp(act, "resume") == 0) {
        if (!arg1 || !*arg1) {
            fprintf(stderr, "Usage: rosie workflow %s <name>\n", act);
            return 1;
        }
        /* Validate workflow existence BEFORE dispatching so nonexistent slugs fail fast (rc=1)! */
        char *wdir_chk = rosie_workflow_default_dir();
        RosieWorkflowStore *st_chk = (RosieWorkflowStore *)calloc(1u, sizeof(RosieWorkflowStore));
        char resolved_slug[64] = "";
        if (wdir_chk && st_chk) {
            (void)rosie_workflow_load_dir(st_chk, wdir_chk);
            const RosieWorkflow *found = rosie_workflow_find(st_chk, arg1);
            if (found) rosie_strlcpy(resolved_slug, found->slug, sizeof(resolved_slug));
        }
        free(st_chk);
        free(wdir_chk);
        if (!resolved_slug[0]) {
            fprintf(stderr, "rosie workflow %s: workflow not found: %s\n", act, arg1);
            return 1;
        }
        VoxPaths p;
        vox_paths_init(&p);
        const char *verb = g_ascii_strcasecmp(act, "dry-run") == 0 ? "workflow-dry-run"
                         : (g_ascii_strcasecmp(act, "run-scheduled") == 0 ? "workflow-sched"
                         : (g_ascii_strcasecmp(act, "resume") == 0 ? "workflow-resume" : "workflow-run"));
        g_autofree char *payload = g_strdup_printf("%s %s", verb, resolved_slug);
        bool ok = vox_write_atomic(p.agent_cmd, payload);
        vox_paths_clear(&p);
        if (ok) printf("Dispatched %s for \"%s\". Run `rosie workflow status` to inspect.\n", verb, resolved_slug);
        return ok ? 0 : 1;
    }

    if (g_ascii_strcasecmp(act, "stop") == 0) {
        VoxPaths p;
        vox_paths_init(&p);
        g_autofree char *payload = (arg1 && *arg1)
            ? g_strdup_printf("workflow-stop %s", arg1)
            : g_strdup("workflow-stop");
        bool ok = vox_write_atomic(p.agent_cmd, payload);
        vox_paths_clear(&p);
        if (ok) printf("Signalled cancellation for %s.\n", (arg1 && *arg1) ? arg1 : "all running workflows");
        return ok ? 0 : 1;
    }

    if (g_ascii_strcasecmp(act, "pick-web") == 0 || g_ascii_strcasecmp(act, "pick-native") == 0) {
        const char *rt = g_get_user_runtime_dir();
        g_autofree char *pick_path = g_build_filename(rt ? rt : "/tmp", "rosie", "workflow_pick.yaml", NULL);
        unlink(pick_path);
        VoxPaths p;
        vox_paths_init(&p);
        bool is_web = (g_ascii_strcasecmp(act, "pick-web") == 0);
        g_autofree char *payload = (arg1 && *arg1)
            ? g_strdup_printf("%s %s", is_web ? "workflow-pick-web" : "workflow-pick-native", arg1)
            : g_strdup(is_web ? "workflow-pick-web" : "workflow-pick-native");
        bool ok = vox_write_atomic(p.agent_cmd, payload);
        vox_paths_clear(&p);
        if (!ok) {
            fprintf(stderr, "rosie workflow %s: failed to signal daemon.\n", act);
            return 1;
        }
        fprintf(stderr, "%s\n",
                is_web ? "Click the target element in your browser tab (Esc to cancel)..."
                       : "Drag a selection box over the target UI element (Esc to cancel)...");
        return workflow_wait_pick_file(pick_path, 50);
    }

    char *wdir = rosie_workflow_default_dir();
    if (!wdir) return 1;
    if (g_ascii_strcasecmp(act, "dir") == 0) {
        printf("%s\n", wdir);
        free(wdir);
        return 0;
    }

    if (g_ascii_strcasecmp(act, "new") == 0) {
        if (!arg1 || !*arg1) {
            fprintf(stderr, "Usage: rosie workflow new <name> [browser_background|native_fg|hybrid]\n");
            free(wdir);
            return 1;
        }
        g_mkdir_with_parents(wdir, 0700);
        RosieWorkflow wf;
        memset(&wf, 0, sizeof(wf));
        rosie_strlcpy(wf.name, arg1, sizeof(wf.name));
        rosie_workflow_slugify(arg1, wf.slug, sizeof(wf.slug));
        snprintf(wf.path, sizeof(wf.path), "%s/%s.yaml", wdir, wf.slug);
        rosie_strlcpy(wf.description, "Deterministic Rosie workflow", sizeof(wf.description));
        wf.enabled = true;
        wf.default_gate = ROSIE_WF_GATE_CONFIRM;
        wf.lane = (arg2 && rosie_str_ieq(arg2, "native_fg")) ? ROSIE_WF_LANE_NATIVE_FG
                : ((arg2 && rosie_str_ieq(arg2, "hybrid")) ? ROSIE_WF_LANE_HYBRID : ROSIE_WF_LANE_BROWSER_BG);
        wf.n_steps = 1u;
        if (wf.lane == ROSIE_WF_LANE_NATIVE_FG) {
            wf.steps[0].kind = ROSIE_WF_STEP_APP;
            rosie_strlcpy(wf.steps[0].id, "focus_app", sizeof(wf.steps[0].id));
            rosie_strlcpy(wf.steps[0].app_id, "kitty", sizeof(wf.steps[0].app_id));
        } else {
            wf.steps[0].kind = ROSIE_WF_STEP_TAB;
            rosie_strlcpy(wf.steps[0].id, "open_tab", sizeof(wf.steps[0].id));
            rosie_strlcpy(wf.steps[0].tab_alias, "main", sizeof(wf.steps[0].tab_alias));
            rosie_strlcpy(wf.steps[0].url, "https://example.com", sizeof(wf.steps[0].url));
            wf.steps[0].reuse_tab = true;
            wf.steps[0].background = true;
        }
        bool saved = rosie_workflow_save_file(&wf);
        if (saved) printf("Created workflow \"%s\" at %s\n", wf.name, wf.path);
        else       fprintf(stderr, "rosie workflow new: failed to write %s\n", wf.path);
        free(wdir);
        return saved ? 0 : 1;
    }

    RosieWorkflowStore *store = (RosieWorkflowStore *)calloc(1u, sizeof(RosieWorkflowStore));
    if (!store) { free(wdir); return 1; }
    rosie_workflow_load_dir(store, wdir);
    int rc = 0;

    if (g_ascii_strcasecmp(act, "list") == 0) {
        printf("Rosie Workflows (%u loaded from %s):\n", store->count, wdir);
        if (store->count == 0u) {
            printf("  (none yet — run `rosie workflow new \"My Workflow\"` or `rosie workflow pick-web`)\n");
        }
        for (uint32_t i = 0u; i < store->count; i++) {
            const RosieWorkflow *wf = &store->items[i];
            char badge[48] = "";
            char *sp = rosie_wf_state_path_for_slug(wf->slug);
            if (sp) {
                RosieWorkflowState wst;
                if (rosie_wf_state_load(&wst, sp)) {
                    if (wst.circuit_open) snprintf(badge, sizeof(badge), " [CIRCUIT-OPEN:%u]", wst.consecutive_failures);
                    else if (wst.ckpt.valid) snprintf(badge, sizeof(badge), " [PAUSED@step%u]", wst.ckpt.next_step_idx + 1u);
                }
                free(sp);
            }
            printf("  [%s] %-24s  %-18s  %2u step(s)  gate=%-7s  %s%s%s\n",
                   wf->enabled ? "On " : "Off",
                   wf->slug,
                   rosie_workflow_lane_name(wf->lane),
                   wf->n_steps,
                   rosie_workflow_gate_name(wf->default_gate),
                   wf->name,
                   wf->schedule[0] ? " (scheduled)" : "",
                   badge);
        }
    } else if (g_ascii_strcasecmp(act, "show") == 0) {
        const RosieWorkflow *wf = rosie_workflow_find(store, arg1);
        if (!wf) {
            fprintf(stderr, "rosie workflow show: not found: %s\n", arg1 ? arg1 : "(empty)");
            rc = 1;
        } else {
            char *buf = (char *)malloc(32768u);
            if (buf) {
                (void)rosie_workflow_format_yaml(wf, buf, 32768u);
                printf("# %s\n%s", wf->path, buf);
                free(buf);
            }
        }
    } else if (g_ascii_strcasecmp(act, "toggle") == 0) {
        const RosieWorkflow *wf = rosie_workflow_find(store, arg1);
        if (!wf) {
            fprintf(stderr, "rosie workflow toggle: not found: %s\n", arg1 ? arg1 : "(empty)");
            rc = 1;
        } else if (rosie_workflow_set_enabled(wf->path, !wf->enabled)) {
            printf("Workflow \"%s\" is now %s.\n", wf->name, !wf->enabled ? "On" : "Off");
        } else {
            rc = 1;
        }
    } else if (g_ascii_strcasecmp(act, "rm") == 0 || g_ascii_strcasecmp(act, "delete") == 0) {
        const RosieWorkflow *wf = rosie_workflow_find(store, arg1);
        if (!wf) {
            fprintf(stderr, "rosie workflow rm: not found: %s\n", arg1 ? arg1 : "(empty)");
            rc = 1;
        } else if (rosie_workflow_delete(wf->path)) {
            printf("Deleted workflow \"%s\" (%s).\n", wf->name, wf->path);
        } else {
            rc = 1;
        }
    } else if (g_ascii_strcasecmp(act, "schedule") == 0) {
        const RosieWorkflow *wf = rosie_workflow_find(store, arg1);
        if (!wf || !arg2 || !*arg2) {
            fprintf(stderr, "Usage: rosie workflow schedule <name> <when-spec>\n"
                            "Examples: \"every 30m\", \"every 2h\", \"daily 09:00\", \"weekdays 08:30\", \"*:0/15\"\n");
            rc = 1;
        } else {
            char norm[128] = "";
            if (!rosie_workflow_normalize_schedule(arg2, norm, sizeof(norm))) {
                fprintf(stderr, "rosie workflow schedule: invalid schedule \"%s\" "
                                "(try \"every 30m\", \"every 2h\", \"daily 09:00\", \"weekdays 08:30\", or systemd OnCalendar).\n",
                        arg2);
                rc = 1;
            } else {
                const RosieOsServices *os = rosie_os_services();
                char jid[96], cmd[256];
                snprintf(jid, sizeof(jid), "wf-%s", wf->slug);
                snprintf(cmd, sizeof(cmd), "rosie workflow run-scheduled %s", wf->slug);
                if (os && os->schedule_add && os->schedule_add(jid, norm, cmd)) {
                    printf("Scheduled workflow \"%s\" (%s -> %s) -> %s\n", wf->name, arg2, norm, cmd);
                } else {
                    fprintf(stderr, "rosie workflow schedule: failed to register OS timer for \"%s\" (normalized: \"%s\").\n",
                            arg2, norm);
                    rc = 1;
                }
            }
        }
    } else if (g_ascii_strcasecmp(act, "reset-health") == 0) {
        const RosieWorkflow *wf = rosie_workflow_find(store, arg1);
        if (!wf) {
            fprintf(stderr, "rosie workflow reset-health: not found: %s\n", arg1 ? arg1 : "(empty)");
            rc = 1;
        } else {
            char *sp = rosie_wf_state_path_for_slug(wf->slug);
            RosieWorkflowState wst;
            rosie_wf_state_init(&wst);
            if (sp) (void)rosie_wf_state_load(&wst, sp);
            rosie_wf_state_reset_health(&wst);
            if (sp && rosie_wf_state_save(&wst, sp)) {
                printf("Reset SRE circuit breaker & health state for \"%s\".\n", wf->name);
            } else {
                fprintf(stderr, "rosie workflow reset-health: failed to save state file.\n");
                rc = 1;
            }
            free(sp);
        }
    } else {
        fprintf(stderr, "Usage: rosie workflow [list|show <name>|new <name> [lane]|run <name>|dry-run <name>|"
                        "resume <name>|stop [name]|reset-health <name>|pick-web [intent]|pick-native [intent]|"
                        "toggle <name>|rm <name>|schedule <name> <when>|status|dir]\n");
        rc = 1;
    }

    free(store);
    free(wdir);
    return rc;
}

int vox_cmd_speak(const char *config_path, const char *text, const char *voice_override) {
    if (!text || !*text) {
        fprintf(stderr, "Usage: rosie speak \"<text>\" [F1|F2|F3|M1|M2]\n");
        return 1;
    }
    VoxConfig cfg = {0};
    g_autofree char *cpath = config_path ? g_strdup(config_path) : vox_config_default_path();
    vox_config_load(&cfg, cpath, NULL, NULL);

    RosieTts *tts = rosie_tts_new(cfg.tts_model_dir);
    if (!tts) {
        vox_config_clear(&cfg);
        return 1;
    }
    if (cfg.tts_engine && *cfg.tts_engine) {
        rosie_tts_set_engine(tts, cfg.tts_engine);
    }
    const char *voice = (voice_override && *voice_override) ? voice_override
                      : ((cfg.tts_voice && *cfg.tts_voice) ? cfg.tts_voice : "F1");
    const char *lang = rosie_tts_detect_lang(text, cfg.primary_language ? cfg.primary_language : "en");
    float *pcm = NULL;
    size_t n_pcm = 0u;
    bool ok = rosie_tts_synthesize(tts, text, lang, voice, (float)cfg.tts_speed,
                                   cfg.tts_steps, (float)cfg.tts_volume, &pcm, &n_pcm);
    if (ok && pcm && n_pcm > 0u) {
        const RosieSoundBackend *snd = rosie_sound_backend();
        if (snd && snd->play_pcm_blocking) {
            atomic_bool cancel = false;
            snd->play_pcm_blocking(pcm, n_pcm, ROSIE_TTS_SAMPLE_RATE, &cancel);
        } else if (snd && snd->play_pcm) {
            snd->play_pcm(pcm, n_pcm, ROSIE_TTS_SAMPLE_RATE);
        }
    } else {
        fprintf(stderr, "rosie speak: TTS synthesis failed (install Supertonic-3 ONNX models in ~/.local/share/rosie/models/tts/supertonic3)\n");
    }
    free(pcm);
    rosie_tts_free(tts);
    vox_config_clear(&cfg);
    return ok ? 0 : 1;
}

static char *rosie_default_data_dir(void) {
    const char *xdg = g_getenv("XDG_DATA_HOME");
    if (xdg && *xdg) return g_build_filename(xdg, "rosie", NULL);
    const char *home = g_get_home_dir();
    return g_build_filename(home ? home : ".", ".local", "share", "rosie", NULL);
}

int vox_cmd_identity(const char *action, const char *arg1, const char *arg2, const char *arg3) {
    const char *act = (action && *action) ? action : "list";
    char *sp_path = rosie_spk_vault_default_path();
    RosieSpeakerVault sv;
    rosie_spk_vault_init(&sv);
    if (sp_path) rosie_spk_vault_load(&sv, sp_path);

    g_autofree char *ddir = rosie_default_data_dir();
    g_autofree char *audit_path = g_build_filename(ddir, "audit.jsonl", NULL);
    RosieAuthzCtx owner_ctx;
    rosie_authz_ctx_init(&owner_ctx, "owner", ROSIE_ROLE_OWNER, ddir);

    int rc = 0;
    if (g_ascii_strcasecmp(act, "list") == 0) {
        printf("Rosie Voice Identities (%zu profile%s):\n", sv.count, sv.count == 1u ? "" : "s");
        for (size_t i = 0u; i < sv.count; i++) {
            const RosieSpeakerProfile *pr = &sv.items[i];
            printf("  %2zu. %-20s  role=%-7s  lang=%-4s  voice=%-6s  [%s %u-dim · %u/%u protos%s]\n",
                   i + 1u, pr->name, rosie_role_name(pr->role),
                   pr->preferred_lang[0] ? pr->preferred_lang : "-",
                   pr->tts_voice[0] ? pr->tts_voice : "-",
                   pr->backend, pr->dim, pr->n_protos, (unsigned)ROSIE_SPK_MAX_PROTOS,
                   pr->anchor_locked ? " · anchored" : "");
        }
    } else if (g_ascii_strcasecmp(act, "role") == 0) {
        if (!arg1 || !*arg1 || !arg2 || !*arg2) {
            fprintf(stderr, "Usage: rosie identity role <name> <owner|trusted|contact|sandbox>\n");
            rc = 1;
        } else {
            RosieRole role = rosie_role_parse(arg2);
            if (g_ascii_strcasecmp(arg2, rosie_role_name(role)) != 0) {
                fprintf(stderr, "Unknown role '%s' (expected: owner, trusted, contact, sandbox)\n", arg2);
                rc = 1;
            } else if (!rosie_spk_vault_set_role(&sv, arg1, role) || !sp_path || !rosie_spk_vault_save(&sv, sp_path)) {
                fprintf(stderr, "Identity '%s' not found in voiceprint vault\n", arg1);
                rc = 1;
            } else {
                rosie_audit_append(audit_path, &owner_ctx, "identity.set_role", arg1,
                                   ROSIE_AUTHZ_ALLOW, rosie_role_name(role));
                printf("Updated '%s' role -> %s\n", arg1, rosie_role_name(role));
            }
        }
    } else if (g_ascii_strcasecmp(act, "rename") == 0) {
        if (!arg1 || !*arg1 || !arg2 || !*arg2) {
            fprintf(stderr, "Usage: rosie identity rename <old_name> <new_name>\n");
            rc = 1;
        } else if (!rosie_spk_vault_rename(&sv, arg1, arg2) || !sp_path || !rosie_spk_vault_save(&sv, sp_path)) {
            fprintf(stderr, "Could not rename '%s' -> '%s' (not found, duplicate, or reserved)\n", arg1, arg2);
            rc = 1;
        } else {
            rosie_audit_append(audit_path, &owner_ctx, "identity.rename", arg1, ROSIE_AUTHZ_ALLOW, arg2);
            printf("Renamed identity '%s' -> '%s'\n", arg1, arg2);
        }
    } else if (g_ascii_strcasecmp(act, "prefs") == 0) {
        if (!arg1 || !*arg1 || !arg2 || !*arg2) {
            fprintf(stderr, "Usage: rosie identity prefs <name> <lang> [tts_voice]\n");
            rc = 1;
        } else if (!rosie_spk_vault_set_prefs(&sv, arg1, arg2, arg3) || !sp_path || !rosie_spk_vault_save(&sv, sp_path)) {
            fprintf(stderr, "Identity '%s' not found in voiceprint vault\n", arg1);
            rc = 1;
        } else {
            printf("Updated '%s' prefs -> lang=%s%s%s\n", arg1, arg2,
                   (arg3 && *arg3) ? " voice=" : "", (arg3 && *arg3) ? arg3 : "");
        }
    } else {
        fprintf(stderr, "Usage: rosie identity [list|rename <old> <new>|role <name> <owner|trusted|contact>|prefs <name> <lang> [voice]]\n");
        rc = 1;
    }

    rosie_spk_vault_clear(&sv);
    free(sp_path);
    return rc;
}

int vox_cmd_vault(const char *action, const char *arg1) {
    const char *act = (action && *action) ? action : "list";
    g_autofree char *ddir = rosie_default_data_dir();
    g_autofree char *audit_path = g_build_filename(ddir, "audit.jsonl", NULL);

    /* Resolve actual enrolled owner name (supports renamed owner profiles like "Polat"). */
    char owner_nm[64] = "owner";
    char *sp_path = rosie_spk_vault_default_path();
    if (sp_path) {
        RosieSpeakerVault sv;
        rosie_spk_vault_init(&sv);
        if (rosie_spk_vault_load(&sv, sp_path)) {
            const RosieSpeakerProfile *op = rosie_spk_vault_find_owner(&sv, NULL);
            if (op && op->name[0]) rosie_strlcpy(owner_nm, op->name, sizeof(owner_nm));
        }
        rosie_spk_vault_clear(&sv);
        free(sp_path);
    }
    RosieAuthzCtx owner_ctx;
    rosie_authz_ctx_init(&owner_ctx, owner_nm, ROSIE_ROLE_OWNER, ddir);

    VoxConfig cfg = {0};
    g_autofree char *cfg_file = vox_config_default_path();
    vox_config_load(&cfg, cfg_file, NULL, NULL);
    bool enc_def = cfg.vault_encrypt_default;
    vox_config_clear(&cfg);

    char *dbp = rosie_db_default_path(ddir);
    RosieDb db;
    memset(&db, 0, sizeof(db));
    bool db_ok = dbp && rosie_db_open(&db, dbp);
    free(dbp);
    if (!db_ok) {
        fprintf(stderr, "rosie vault: failed to open unified SQLite database\n");
        return 1;
    }

    RosieEmbedder emb;
    rosie_embedder_spectral_init(&emb);

    if (g_ascii_strcasecmp(act, "status") == 0) {
        RosieDbStats st = {0};
        (void)rosie_db_get_stats(&db, &st);
        char badge[128] = "";
        rosie_dv_ui_format_db_status(&st, badge, sizeof(badge));
        printf("Rosie Unified SQLite Vault (%s):\n"
               "  Files: %u (Trash: %u) · Meetings: %u (Open tasks: %u)\n"
               "  Memory facts: %u · KG edges: %u · Chats: %u (%u msgs) · Dictations: %u\n",
               badge, st.vault_files, st.vault_trash, st.meetings, st.open_tasks,
               st.memory_facts, st.kg_edges, st.chat_sessions, st.chat_messages, st.history_entries);
        rosie_db_close(&db);
        return 0;
    }

    if (g_ascii_strcasecmp(act, "reconcile") == 0 || g_ascii_strcasecmp(act, "sync") == 0) {
        RosieVaultReconcileStats rs = {0};
        uint32_t jdone = 0u;
        bool ok = rosie_vault_sync_and_index(&db, ddir, enc_def, &owner_ctx, &rs, &jdone);
        printf("Rosie Vault Sync: %s (adopted=%u updated=%u missing=%u jobs=%u)\n",
               ok ? "OK" : "FAILED", rs.adopted, rs.updated, rs.missing, jdone);
        rosie_db_close(&db);
        return ok ? 0 : 1;
    }

    if (g_ascii_strcasecmp(act, "ingest") == 0) {
        if (!arg1 || !*arg1) {
            fprintf(stderr, "Usage: rosie vault ingest <file_path>\n");
            rosie_db_close(&db);
            return 1;
        }
        RosieVaultStore vs;
        memset(&vs, 0, sizeof(vs));
        bool ok = rosie_vault_store_open_shared(&vs, ddir, &db);
        char fid[40] = "", err[192] = "";
        if (ok) {
            uint8_t vkey[ROSIE_AES256_KEY_BYTES];
            memset(vkey, 0, sizeof(vkey));
            if (rosie_chat_store_load_or_create_key(ddir, vkey) == 0) rosie_vault_store_set_enc_key(&vs, vkey);
            rosie_secure_zero(vkey, sizeof(vkey));
            rosie_vault_store_set_encrypt_default(&vs, enc_def);
            rosie_vault_store_set_embedder(&vs, &emb);
            rosie_vault_store_set_context_summarizer(&vs, rosie_vault_default_context_prefix, NULL);
            ok = rosie_vault_ingest_local_file(&vs, &owner_ctx, arg1, "private", NULL, NULL, fid, err);
            rosie_vault_store_close(&vs);
        }
        rosie_db_close(&db);
        if (!ok) {
            fprintf(stderr, "rosie vault ingest failed: %s\n", err[0] ? err : "error");
            return 1;
        }
        printf("Ingested into Drop-Vault: %s (id=%s)\n", arg1, fid);
        return 0;
    }

    if (g_ascii_strcasecmp(act, "memory") == 0 || g_ascii_strcasecmp(act, "kg") == 0) {
        RosieKnowledgeSnap ks;
        memset(&ks, 0, sizeof(ks));
        (void)rosie_dv_ui_load_knowledge(&db, &owner_ctx, &ks);
        printf("Rosie Personal Memory (%zu facts, %zu KG edges):\n", ks.fact_count, ks.edge_count);
        for (size_t i = 0u; i < ks.fact_count; i++) {
            printf("  [fact #%lld] (%s · %s) %s = %s\n",
                   (long long)ks.facts[i].fact_id, ks.facts[i].scope,
                   ks.facts[i].category, ks.facts[i].norm_key, ks.facts[i].value);
        }
        for (size_t i = 0u; i < ks.edge_count; i++) {
            printf("  [kg   #%lld] %s (%s) --%s--> %s (%s)\n",
                   (long long)ks.edges[i].edge_id,
                   ks.edges[i].src_name, ks.edges[i].src_kind,
                   ks.edges[i].relation,
                   ks.edges[i].dst_name, ks.edges[i].dst_kind);
        }
        rosie_db_close(&db);
        return 0;
    }

    if (g_ascii_strcasecmp(act, "list") == 0) {
        RosieVaultStore vs;
        memset(&vs, 0, sizeof(vs));
        RosieVaultFileRecord files[64];
        size_t n = 0u;
        if (rosie_vault_store_open_shared(&vs, ddir, &db)) {
            n = rosie_vault_list_files(&vs, &owner_ctx, "all", false, files, 64u);
            rosie_vault_store_close(&vs);
        }
        printf("Rosie Drop-Vault (%zu file%s accessible to %s):\n", n, n == 1u ? "" : "s", owner_nm);
        for (size_t i = 0u; i < n; i++) {
            char sz[32];
            rosie_dv_ui_format_size(files[i].size_bytes, sz);
            printf("  %2zu. %-32s  [%s · %s · %s%s]\n",
                   i + 1u, files[i].rel_path, files[i].scope, sz,
                   rosie_dv_ui_index_label(files[i].index_state),
                   files[i].is_encrypted ? " · RSE2" : "");
        }
        rosie_db_close(&db);
        return 0;
    }

    if (g_ascii_strcasecmp(act, "search") != 0 || !arg1 || !*arg1) {
        fprintf(stderr, "Usage: rosie vault [status|list|reconcile|ingest <path>|memory|kg|search <query>]\n");
        rosie_db_close(&db);
        return 1;
    }

    RosieUnifiedHit uhits[12];
    size_t n = rosie_unified_search_hybrid(&db, &owner_ctx, &emb, arg1, uhits, 12u);
    rosie_db_close(&db);

    char redacted_query[256] = "";
    rosie_privacy_redact_text(arg1, redacted_query, sizeof(redacted_query), NULL);
    rosie_audit_append(audit_path, &owner_ctx, "vault.search", redacted_query, ROSIE_AUTHZ_ALLOW, "cli");

    printf("Rosie Unified Hybrid Search (%zu hit%s for \"%s\"):\n", n, n == 1u ? "" : "s", redacted_query);
    for (size_t i = 0u; i < n; i++) {
        char red_ex[384] = "";
        if (cli_unredacted_enabled()) {
            rosie_strlcpy(red_ex, uhits[i].snippet, sizeof(red_ex));
        } else {
            rosie_privacy_redact_text(uhits[i].snippet, red_ex, sizeof(red_ex), NULL);
        }
        printf("  %zu. [%s] %s (%s)\n     %s\n",
               i + 1u, uhits[i].kind, uhits[i].title[0] ? uhits[i].title : uhits[i].id,
               uhits[i].scope, red_ex);
    }
    return 0;
}

int vox_cmd_os(const char *action, const char *arg1, const char *arg2, const char *const *extra_argv, size_t extra_argc) {
    const char *act = (action && *action) ? action : "help";
    if (g_ascii_strcasecmp(act, "known-dir") == 0) {
        if (!arg1 || !*arg1) {
            fprintf(stderr, "Usage: rosie os known-dir <home|desktop|downloads|documents|pictures|music>\n");
            return 1;
        }
        RosieKnownDir kind = ROSIE_KDIR_HOME;
        if (g_ascii_strcasecmp(arg1, "home") == 0)           kind = ROSIE_KDIR_HOME;
        else if (g_ascii_strcasecmp(arg1, "desktop") == 0)   kind = ROSIE_KDIR_DESKTOP;
        else if (g_ascii_strcasecmp(arg1, "downloads") == 0) kind = ROSIE_KDIR_DOWNLOADS;
        else if (g_ascii_strcasecmp(arg1, "documents") == 0) kind = ROSIE_KDIR_DOCUMENTS;
        else if (g_ascii_strcasecmp(arg1, "pictures") == 0)  kind = ROSIE_KDIR_PICTURES;
        else if (g_ascii_strcasecmp(arg1, "music") == 0)     kind = ROSIE_KDIR_MUSIC;
        else {
            fprintf(stderr, "Unknown known-dir '%s'\n", arg1);
            return 1;
        }
        char out[512] = "";
        if (!rosie_os_known_dir(kind, out, sizeof(out))) {
            fprintf(stderr, "Failed to resolve known-dir '%s'\n", arg1);
            return 1;
        }
        printf("%s\n", out);
        return 0;
    }

    if (g_ascii_strcasecmp(act, "terminal-plan") == 0) {
        if (!arg1 || !*arg1 || !arg2 || !*arg2) {
            fprintf(stderr, "Usage: rosie os terminal-plan <terminal> <work_dir> [cmd...]\n");
            return 1;
        }
        RosieTerminalPlan plan;
        memset(&plan, 0, sizeof(plan));
        if (!rosie_os_build_terminal_plan(arg1, arg2, extra_argv, extra_argc, true, &plan)) {
            fprintf(stderr, "Failed to build terminal plan for '%s'\n", arg1);
            return 1;
        }
        printf("exe=%s argc=%zu\n", plan.exe, plan.argc);
        for (size_t i = 0u; i < plan.argc; i++) {
            printf("  argv[%zu] = %s\n", i, plan.argv[i]);
        }
        return 0;
    }

    if (g_ascii_strcasecmp(act, "deeplink") == 0) {
        RosieDeepLinkId id = rosie_os_parse_deeplink(arg1);
        if (id == ROSIE_DL_NONE) {
            fprintf(stderr, "Usage: rosie os deeplink <settings.wifi|settings.bluetooth|settings.sound|settings.display|settings.power|settings.storage|settings.apps|settings.privacy|settings.updates|settings.keyboard>\n");
            return 1;
        }
        g_autofree char *ddir = rosie_default_data_dir();
        g_autofree char *audit_path = g_build_filename(ddir, "audit.jsonl", NULL);
        RosieAuthzCtx owner_ctx;
        rosie_authz_ctx_init(&owner_ctx, "owner", ROSIE_ROLE_OWNER, ddir);
        RosieOsActions oa;
        rosie_os_actions_init(&oa, NULL, NULL);
        rosie_strlcpy(oa.audit_path, audit_path, sizeof(oa.audit_path));

        RosieOsActionResult res;
        memset(&res, 0, sizeof(res));
        bool ok = rosie_os_open_deeplink(&oa, &owner_ctx, id, arg2, &res);
        printf("deeplink=%s ok=%s target=%s vision_fallback=%s%s%s\n",
               rosie_os_deeplink_name(id), ok ? "true" : "false",
               res.resolved_target[0] ? res.resolved_target : "-",
               res.needs_vision_fallback ? "true" : "false",
               res.error[0] ? " err=" : "", res.error);
        return ok ? 0 : 1;
    }

    fprintf(stderr, "Usage: rosie os [known-dir <kind>|terminal-plan <term> <dir> [cmd...]|deeplink <semantic-id>]\n");
    return 1;
}

int vox_cmd_sys(const char *action, const char *arg1, const char *arg2, bool confirmed) {
    g_autofree char *ddir = rosie_default_data_dir();
    g_autofree char *audit_path = g_build_filename(ddir, "audit.jsonl", NULL);

    RosieOsControl ctrl;
    rosie_os_ctrl_init(&ctrl, NULL, NULL);
    rosie_strlcpy(ctrl.audit_path, audit_path, sizeof(ctrl.audit_path));

    if (!action || !*action || g_ascii_strcasecmp(action, "caps") == 0 ||
        g_ascii_strcasecmp(action, "status") == 0) {
        char caps_line[256] = "";
        (void)rosie_os_ctrl_format_caps(&ctrl, caps_line, sizeof(caps_line));
        printf("%s\n", caps_line);
        printf("  os=%s desktop=%s audio=%s net=%s svc=%s caps=0x%04x\n",
               ctrl.env.os_name[0] ? ctrl.env.os_name : "unknown",
               ctrl.env.desktop_env[0] ? ctrl.env.desktop_env : "unknown",
               ctrl.env.audio_backend[0] ? ctrl.env.audio_backend : "none",
               ctrl.env.net_backend[0] ? ctrl.env.net_backend : "none",
               ctrl.env.svc_backend[0] ? ctrl.env.svc_backend : "none",
               (unsigned)ctrl.env.caps);
        return 0;
    }

    RosieAuthzCtx owner_ctx;
    rosie_authz_ctx_init(&owner_ctx, "owner", ROSIE_ROLE_OWNER, ddir);
    owner_ctx.tier2_confirmed = confirmed;

    RosieOsCtrlResult res;
    memset(&res, 0, sizeof(res));
    bool ok = rosie_os_ctrl_exec(&ctrl, &owner_ctx, action, arg1, arg2, &res);

    const char *authz_s = (res.authz == ROSIE_AUTHZ_ALLOW) ? "ALLOW"
                        : (res.authz == ROSIE_AUTHZ_NEEDS_TIER2) ? "NEED_TIER2"
                        : "DENY";
    printf("verb=%s ok=%s authz=%s backend=%s\n",
           action, ok ? "true" : "false", authz_s,
           res.backend[0] ? res.backend : "-");
    if (res.summary[0]) printf("summary: %s\n", res.summary);
    if (res.data[0])    printf("data:\n%s\n", res.data);
    if (res.error[0])   fprintf(stderr, "error: %s\n", res.error);
    return ok ? 0 : 1;
}

int vox_cmd_audit(const char *action) {
    if (action && *action && g_ascii_strcasecmp(action, "verify") != 0) {
        fprintf(stderr, "Usage: rosie audit [verify]\n");
        return 1;
    }
    g_autofree char *ddir = rosie_default_data_dir();
    g_autofree char *audit_path = g_build_filename(ddir, "audit.jsonl", NULL);
    if (!g_file_test(audit_path, G_FILE_TEST_EXISTS)) {
        printf("Audit log not created yet (%s) — 0 entries, clean.\n", audit_path);
        return 0;
    }
    size_t entries = 0u, bad_line = 0u;
    bool ok = rosie_audit_verify_file(audit_path, &entries, &bad_line);
    if (ok) {
        printf("AUDIT OK: %zu hash-chained entr%s verified (%s)\n",
               entries, entries == 1u ? "y" : "ies", audit_path);
        return 0;
    }
    fprintf(stderr, "AUDIT TAMPER DETECTED at line %zu (%s)\n", bad_line, audit_path);
    return 1;
}

int vox_cmd_pqc(const char *action) {
    if (action && *action && g_ascii_strcasecmp(action, "self-test") != 0) {
        fprintf(stderr, "Usage: rosie pqc self-test\n");
        return 1;
    }
    int64_t t0 = g_get_monotonic_time();
    uint8_t pk[ROSIE_HYBRID_PK_BYTES], sk[ROSIE_HYBRID_SK_BYTES];
    uint8_t ct[ROSIE_HYBRID_CT_BYTES], ss_enc[ROSIE_HYBRID_SS_BYTES], ss_dec[ROSIE_HYBRID_SS_BYTES];
    const uint8_t ctx_info[] = "rosie-pqc-cli-selftest";
    if (!rosie_pq_hybrid_keygen(pk, sk) ||
        !rosie_pq_hybrid_encaps(ct, ss_enc, pk, ctx_info, sizeof(ctx_info) - 1u) ||
        !rosie_pq_hybrid_decaps(ss_dec, ct, sk, ctx_info, sizeof(ctx_info) - 1u) ||
        !rosie_ct_memeq(ss_enc, ss_dec, sizeof(ss_enc))) {
        fprintf(stderr, "PQC self-test FAILED: Hybrid X25519 + ML-KEM-768 mismatch\n");
        return 1;
    }
    double kem_ms = (double)(g_get_monotonic_time() - t0) / 1000.0;

    int64_t t1 = g_get_monotonic_time();
    const char *msg = "Rosie Post-Quantum RSE1 envelope live verification";
    const uint8_t aad[] = "vault/selftest";
    uint8_t *env = NULL, *pt = NULL;
    size_t env_len = 0u, pt_len = 0u;
    bool gcm_ok = rosie_pqc_seal_envelope(ss_enc, aad, sizeof(aad) - 1u,
                                          (const uint8_t *)msg, strlen(msg), &env, &env_len) &&
                  rosie_pqc_open_envelope(ss_dec, aad, sizeof(aad) - 1u, env, env_len, &pt, &pt_len) &&
                  pt_len == strlen(msg) && memcmp(pt, msg, pt_len) == 0;
    if (gcm_ok && env_len > 24u) {
        env[env_len - 1u] ^= 0x01u; /* tamper test */
        uint8_t *bad = NULL;
        size_t bad_len = 0u;
        if (rosie_pqc_open_envelope(ss_dec, aad, sizeof(aad) - 1u, env, env_len, &bad, &bad_len)) {
            gcm_ok = false;
        }
        free(bad);
    }
    free(env);
    free(pt);
    double gcm_ms = (double)(g_get_monotonic_time() - t1) / 1000.0;

    int64_t t2 = g_get_monotonic_time();
    uint8_t salt[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    uint8_t dk[32] = {0};
    bool kdf_ok = rosie_argon2id_derive((const uint8_t *)"rosie-selftest", 14u,
                                        salt, sizeof(salt), 2u, 16384u, 1u, dk, sizeof(dk));
    double kdf_ms = (double)(g_get_monotonic_time() - t2) / 1000.0;

    rosie_secure_zero(sk, sizeof(sk));
    rosie_secure_zero(ss_enc, sizeof(ss_enc));
    rosie_secure_zero(ss_dec, sizeof(ss_dec));
    rosie_secure_zero(dk, sizeof(dk));

    if (!gcm_ok || !kdf_ok) {
        fprintf(stderr, "PQC self-test FAILED (gcm=%d kdf=%d)\n", gcm_ok ? 1 : 0, kdf_ok ? 1 : 0);
        return 1;
    }
    printf("PQC SELF-TEST OK:\n"
           "  Hybrid X25519 + NIST FIPS 203 ML-KEM-768 (keygen+encaps+decaps): %.2f ms\n"
           "  AES-256-GCM RSE1 envelope (seal+open+tamper-reject):             %.2f ms\n"
           "  RFC 9106 Argon2id (16 MiB, t=2):                                 %.2f ms\n",
           kem_ms, gcm_ms, kdf_ms);
    return 0;
}
