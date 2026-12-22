/* Shared transcript post-processing & Wayland clipboard-preserving text injection. */
#include "deliver.h"

#include "asr/asr.h"
#include "compositor/compositor.h"
#include "core/volly_prompt.h"
#include "hallucination.h"
#include "llm/llm.h"
#include "voice_cmd.h"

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

static char *read_clipboard_exact(void) {
    static const char *const kCmd[] = {"wl-paste", "--type", "text/plain;charset=utf-8", "--no-newline", NULL};
    char *out = NULL;
    gint status = 0;
    if (!g_spawn_sync(NULL, (char **)kCmd, NULL,
                      G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, &out, NULL, &status, NULL) || status != 0) {
        g_free(out);
        return NULL;
    }
    if (out && strlen(out) > 1024 * 1024) {
        g_free(out);
        return NULL; /* skip restoring huge >1 MB blobs */
    }
    return out;
}

bool vox_deliver_copy_wayland(const char *text) {
    if (!text) return false;
    static const char *const kCmd[] = {"wl-copy", "--type", "text/plain;charset=utf-8", NULL};
    gint stdin_fd = -1;
    GPid pid = 0;
    if (!g_spawn_async_with_pipes(
            NULL, (char **)kCmd, NULL,
            G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD |
            G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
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

static gpointer restore_clipboard_thread(gpointer data) {
    char *saved = (char *)data;
    g_usleep(220000); /* give focused app 220 ms to finish reading pasted text */
    if (saved) {
        vox_deliver_copy_wayland(saved);
        g_free(saved);
    }
    return NULL;
}

void vox_deliver_send_return(void) {
    /* 180 ms settle ensures terminal bracketed-paste debounce never swallows Return after Ctrl+Shift+V. */
    g_usleep(180000);
    const char *const kRet[] = {"wtype", "-k", "Return", NULL};
    g_spawn_sync(
        NULL, (char **)kRet, NULL,
        G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
        NULL, NULL, NULL, NULL, NULL, NULL
    );
}

bool vox_deliver_paste_wayland(const char *text, bool restore_clipboard, bool auto_submit) {
    if (!text || !*text) return false;

    char *saved_clip = restore_clipboard ? read_clipboard_exact() : NULL;

    VoxWindowContext wctx = {0};
    vox_compositor_query_active(&wctx);
    bool is_term = (g_strcmp0(wctx.profile, "terminal") == 0);
    vox_compositor_clear(&wctx);

    if (!vox_deliver_copy_wayland(text)) {
        g_free(saved_clip);
        return false;
    }

    /* Brief settle so wl-copy publishes the clipboard offer before Ctrl+V hits the app. */
    g_usleep(20000);

    const char *const kPasteNorm[] = {"wtype", "-M", "ctrl", "-k", "v", "-m", "ctrl", NULL};
    const char *const kPasteTerm[] = {"wtype", "-M", "ctrl", "-M", "shift", "-k", "v", "-m", "shift", "-m", "ctrl", NULL};
    g_spawn_sync(
        NULL,
        (char **)(is_term ? kPasteTerm : kPasteNorm),
        NULL,
        G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
        NULL, NULL, NULL, NULL, NULL, NULL
    );

    if (auto_submit) {
        vox_deliver_send_return();
    }

    if (saved_clip) {
        GThread *t = g_thread_new("volly-clip-restore", restore_clipboard_thread, saved_clip);
        if (t) g_thread_unref(t);
        else   g_free(saved_clip);
    }

    return true;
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

    /* 1. Multilingual Whisper Hallucination Guard ("Altyazı M.K.", "Thanks for watching", etc.). */
    g_autofree char *raw = vox_strip_whisper_hallucinations(raw_transcript, false);

    /* 2. If paused via double-tap Right Ctrl, buffer this segment and skip pasting for now. */
    if (vox_is_paused(paths)) {
        g_unlink(paths->live_preview);
        g_unlink(paths->live_preview_json);
        g_unlink(paths->stream_text);
        if (raw && *raw) {
            vox_append_pause_buffer(paths, raw);
        }
        return NULL;
    }

    /* 3. Stitch any previously buffered segments with the final segment. */
    g_autofree char *buffered = vox_read_trimmed(paths->pause_buffer);
    g_unlink(paths->pause_buffer);
    g_unlink(paths->wake_session);

    g_autofree char *full_input = NULL;
    if (buffered && raw && *raw) {
        char *stitched = volly_join_transcript_chunks(buffered, raw);
        full_input = stitched ? g_strdup(stitched) : g_strdup_printf("%s %s", buffered, raw);
        free(stitched);
    } else if (buffered) {
        full_input = g_strdup(buffered);
    } else if (raw && *raw) {
        full_input = g_strdup(raw);
    }

    if (!full_input || !*full_input) {
        g_unlink(paths->edit_selection);
        g_unlink(paths->live_preview);
        g_unlink(paths->live_preview_json);
        g_unlink(paths->stream_text);
        g_unlink(paths->auto_submit);
        return NULL;
    }

    bool submit_armed = g_file_test(paths->auto_submit, G_FILE_TEST_EXISTS);
    g_unlink(paths->auto_submit);

    /* 4. Detect focused app for App-Aware Rewriting (~2 ms IPC query). */
    VoxWindowContext wctx = {0};
    if (cfg->app_aware) {
        vox_compositor_query_active(&wctx);
    } else {
        wctx.profile = "prose";
    }

    g_autofree char *selection = vox_read_trimmed(paths->edit_selection);
    g_unlink(paths->edit_selection);

    /* 5. Opt-in hands-free Voice Commands (non-Edit mode only). */
    if (!selection && cfg->commands_enabled) {
        VoxVoiceCmdResult vcmd = vox_voice_cmd_match(cfg, full_input);
        if (vcmd.kind == VOX_VCMD_CANCEL) {
            vox_voice_cmd_clear(&vcmd);
            g_unlink(paths->live_preview);
            g_unlink(paths->live_preview_json);
            g_unlink(paths->stream_text);
            vox_compositor_clear(&wctx);
            return NULL;
        }
        if (vcmd.kind == VOX_VCMD_LANG_TOGGLE ||
            vcmd.kind == VOX_VCMD_LANG_PRIMARY ||
            vcmd.kind == VOX_VCMD_LANG_SECONDARY) {
            const char *primary   = (cfg->primary_language   && *cfg->primary_language)   ? cfg->primary_language   : "en";
            const char *secondary = (cfg->secondary_language && *cfg->secondary_language) ? cfg->secondary_language : "tr";
            g_autofree char *cur  = vox_active_language(paths, cfg);
            const char *next = primary;
            if (vcmd.kind == VOX_VCMD_LANG_SECONDARY) {
                next = secondary;
            } else if (vcmd.kind == VOX_VCMD_LANG_TOGGLE) {
                next = (g_ascii_strcasecmp(cur, primary) == 0) ? secondary : primary;
            }
            vox_write_atomic(paths->active_lang, next);
            const VoxAsrBackend *asr = vox_asr_backend();
            if (asr->set_language) asr->set_language(paths, next);
            vox_voice_cmd_clear(&vcmd);
            g_unlink(paths->live_preview);
            g_unlink(paths->live_preview_json);
            g_unlink(paths->stream_text);
            vox_compositor_clear(&wctx);
            return NULL;
        }
        if (vcmd.kind == VOX_VCMD_SEND_ONLY) {
            vox_voice_cmd_clear(&vcmd);
            g_unlink(paths->live_preview);
            g_unlink(paths->live_preview_json);
            g_unlink(paths->stream_text);
            if (auto_submit_out) *auto_submit_out = true;
            vox_compositor_clear(&wctx);
            return NULL;
        }
        if (vcmd.kind == VOX_VCMD_SEND_TRAILING && vcmd.stripped_text) {
            g_free(full_input);
            full_input = g_steal_pointer(&vcmd.stripped_text);
            submit_armed = true;
        }
        vox_voice_cmd_clear(&vcmd);
    }

    /* 6. Voice Edit -> deterministic 0 ms Snippets -> Faithful LLM SSE streaming cleanup. */
    g_autofree char *llm_out = NULL;
    const char *final_text = NULL;
    const char *hist_tag = wctx.profile;

    if (selection) {
        llm_out = vox_llm_backend()->transform(
            cfg, selection, full_input, wctx.profile, on_llm_stream_token, (void *)paths
        );
        final_text = (llm_out && *llm_out) ? llm_out : selection;
        hist_tag = "edit";
    } else {
        const char *snippet = vox_config_match_snippet(cfg, full_input);
        if (snippet) {
            final_text = snippet;
            hist_tag = "snippet";
        } else if (already_cleaned) {
            final_text = full_input;
        } else {
            llm_out = vox_llm_backend()->cleanup(
                cfg, full_input, wctx.profile, on_llm_stream_token, (void *)paths
            );
            final_text = (llm_out && *llm_out) ? llm_out : full_input;
        }
    }

    /* Defensive post-LLM standalone command check (in case Whisper fillers hid "Send it." pre-LLM). */
    if (!selection && cfg->commands_enabled && final_text && strlen(final_text) <= 28) {
        VoxVoiceCmdResult post_cmd = vox_voice_cmd_match(cfg, final_text);
        if (post_cmd.kind == VOX_VCMD_SEND_ONLY) {
            vox_voice_cmd_clear(&post_cmd);
            g_unlink(paths->live_preview);
            g_unlink(paths->live_preview_json);
            g_unlink(paths->stream_text);
            if (auto_submit_out) *auto_submit_out = true;
            vox_compositor_clear(&wctx);
            return NULL;
        }
        vox_voice_cmd_clear(&post_cmd);
    }

    char *result = NULL;
    if (!selection &&
        (cfg->cleanup_mode == VOLLY_CLEANUP_FAITHFUL || cfg->cleanup_mode == VOLLY_CLEANUP_POLISHED) &&
        final_text && *final_text) {
        char *scrubbed = volly_llm_strip_fillers_ex(final_text, cfg->cleanup_mode == VOLLY_CLEANUP_POLISHED);
        result = scrubbed ? g_strdup(scrubbed) : g_strdup(final_text);
        free(scrubbed);
    } else {
        result = g_strdup(final_text);
    }
    vox_write_atomic(paths->last_text, result);
    vox_history_append(paths, cfg, result, hist_tag);
    g_unlink(paths->live_preview);
    g_unlink(paths->live_preview_json);
    g_unlink(paths->stream_text);

    if (auto_submit_out) *auto_submit_out = submit_armed;
    vox_compositor_clear(&wctx);
    return result;
}

char *vox_deliver_process_transcript(
    const VoxConfig *cfg,
    const VoxPaths  *paths,
    const char      *raw_transcript,
    bool            *auto_submit_out
) {
    return vox_deliver_process_transcript_ex(cfg, paths, raw_transcript, false, auto_submit_out);
}
