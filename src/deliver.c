/* Shared transcript post-processing & Wayland clipboard-preserving text injection. */
#include "deliver.h"

#include "asr/asr.h"
#include "compositor/compositor.h"
#include "core/volly_pipeline.h"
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

static char *deliver_llm_cleanup(
    const VollyConfig    *cfg,
    const char           *raw_text,
    const char           *app_profile,
    VollyPipelineStreamCb on_partial,
    void                 *userdata
) {
    return vox_llm_backend()->cleanup(cfg, raw_text, app_profile, on_partial, userdata);
}

static char *deliver_llm_transform(
    const VollyConfig    *cfg,
    const char           *selection,
    const char           *instruction,
    const char           *app_profile,
    VollyPipelineStreamCb on_partial,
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

    if (!paused) {
        submit_armed = g_file_test(paths->auto_submit, G_FILE_TEST_EXISTS);
        g_unlink(paths->auto_submit);
        is_translate = g_file_test(paths->translate_mode, G_FILE_TEST_EXISTS);
        g_unlink(paths->translate_mode);
        if (cfg->app_aware) vox_compositor_query_active(&wctx);
        else                wctx.profile = "prose";
        selection = vox_read_trimmed(paths->edit_selection);
        g_unlink(paths->edit_selection);
    }

    static const VollyPipelineLlmOps kOps = {
        .cleanup   = deliver_llm_cleanup,
        .transform = deliver_llm_transform,
    };

    VollyPipelineInput pin = {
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
        .on_partial       = on_llm_stream_token,
        .userdata         = (void *)paths,
    };

    VollyPipelineResult res;
    volly_pipeline_process_transcript(&pin, &res);

    g_unlink(paths->live_preview);
    g_unlink(paths->live_preview_json);
    g_unlink(paths->stream_text);
    vox_compositor_clear(&wctx);

    if (res.action == VOLLY_PIPE_BUFFERED) {
        if (res.new_pause_buffer && *res.new_pause_buffer) {
            vox_write_atomic(paths->pause_buffer, res.new_pause_buffer);
        }
        volly_pipeline_result_clear(&res);
        return NULL;
    }

    if (res.action == VOLLY_PIPE_LANG_SWITCH && res.next_lang[0]) {
        vox_write_atomic(paths->active_lang, res.next_lang);
        const VoxAsrBackend *asr = vox_asr_backend();
        if (asr->set_language) asr->set_language(paths, res.next_lang);
        volly_pipeline_result_clear(&res);
        return NULL;
    }

    if (res.action == VOLLY_PIPE_REMEMBER_WORD && res.final_text && *res.final_text) {
        g_autofree char *cfg_p = vox_config_default_path();
        if (volly_config_add_vocab(cfg_p, res.final_text)) {
            g_autofree char *njson = g_strdup_printf(
                "{\"summary\":\"Remembered\",\"body\":\"Added \\\"%s\\\" to vocabulary\",\"urgency\":\"normal\"}",
                res.final_text
            );
            vox_write_atomic(paths->last_notice, njson);
        }
        volly_pipeline_result_clear(&res);
        return NULL;
    }

    if (res.action == VOLLY_PIPE_SEND_ONLY) {
        if (auto_submit_out) *auto_submit_out = true;
        volly_pipeline_result_clear(&res);
        return NULL;
    }

    if (res.action != VOLLY_PIPE_DELIVER || !res.final_text || !*res.final_text) {
        volly_pipeline_result_clear(&res);
        return NULL;
    }

    vox_write_atomic(paths->last_text, res.final_text);
    vox_history_append(paths, cfg, res.final_text, res.history_tag);

    if (auto_submit_out) *auto_submit_out = res.auto_submit;
    char *paste_out = g_strdup(res.paste_text ? res.paste_text : res.final_text);
    volly_pipeline_result_clear(&res);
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
