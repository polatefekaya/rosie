/* Linux Live Meeting Engine — Dual-Track PipeWire Capture, Echo Gate, Diarizer,
 * 0-VRAM Vision Bookmarks, Mid-Call Q&A, Live Subtitles, Opus Playback & File Transcribe.
 */
#include "meeting.h"

#include "audio/audio.h"
#include "core/rosie_base.h"
#include "core/rosie_loopback.h"
#include "core/rosie_meeting_dsp.h"
#include "core/rosie_prompt.h"
#include "core/rosie_screen.h"
#include "core/rosie_sound.h"
#include "core/rosie_synth.h"
#include "llm/llm.h"

#ifdef ROSIE_HAS_MTMD
#include "core/rosie_gemma_ctx.h"
#endif

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BOOKMARK_RING_SECS 28
#define BOOKMARK_RING_SAMPLES (ROSIE_MEETING_SR * BOOKMARK_RING_SECS)
#define SUBTITLE_RING_SECS 4
#define SUBTITLE_RING_SAMPLES (ROSIE_MEETING_SR * SUBTITLE_RING_SECS)

typedef enum {
    MJOB_CHUNK = 0,
    MJOB_BOOKMARK,
    MJOB_ASK,
    MJOB_SUBTITLE,
    MJOB_FINISH,
} MeetingJobKind;

typedef struct {
    MeetingJobKind    kind;
    RosieTrackId      track;
    float            *pcm;
    size_t            pcm_len;
    int64_t           offset_ms;
    int64_t           recent_ms;
    char             *text;           /* question or template_name */
    RosieScreenImage  screen_img;     /* for MJOB_BOOKMARK */
    VoxMeetingDoneCb  done_cb;
    void             *done_userdata;
} MeetingJob;

struct VoxMeetingEngine {
    GMutex                  lock;
    GCond                   job_cond;
    VoxConfig               cfg;
    VoxPaths                paths;
    char                   *vault_dir;

    bool                    active;
    bool                    paused;
    bool                    dictation_duck;
    bool                    summarizing;
    bool                    asking;
    bool                    bookmarking;
    RosieMeetingCaptureMode capture_mode;
    RosieSubtitleMode       subtitle_mode;
    int64_t                 start_mono_us;
    int64_t                 paused_accum_ms;
    int64_t                 pause_started_us;

    VoxAudioStream         *mic_stream;
    RosieLoopbackStream    *sys_stream;
    RosieEchoGate           echo_gate;
    RosieTrackChunker       mic_chunker;
    RosieTrackChunker       sys_chunker;
    RosieSpeakerCluster     diarizer;
    RosieOpusArchive       *archive;

    float                   you_level;
    float                   other_level;

    /* Rolling mixed audio ring for Vision Bookmarks (28 s) & Live Subtitles (4 s) */
    float                  *bm_ring;
    size_t                  bm_ring_pos;
    bool                    bm_ring_filled;
    float                  *sub_ring;
    size_t                  sub_ring_pos;
    size_t                  sub_ring_new;
    int64_t                 last_sub_job_us;

    RosieMeetingRecord      record;

    /* Live UI feedback strings */
    char                    subtitle_text[512];
    char                    subtitle_speaker[32];
    int64_t                 subtitle_updated_us;
    char                    last_answer[2048];
    char                    last_question[256];
    int64_t                 answer_updated_us;
    char                    flash_msg[128];
    int64_t                 flash_until_us;

    /* Worker thread & job queue */
    GQueue                 *jobs;
    pthread_t               worker;
    bool                    worker_running;
    atomic_bool             stop_worker;
    atomic_bool             cancel_llm;
};

static void play_sfx(const VoxConfig *cfg, RosieSfxKind kind) {
    if (!cfg || !cfg->audio_sound_effects) return;
    rosie_synth_play(kind, cfg->audio_sound_volume);
}

static void meeting_job_free(MeetingJob *j) {
    if (!j) return;
    free(j->pcm);
    free(j->text);
    rosie_screen_image_clear(&j->screen_img);
    free(j);
}

static int64_t elapsed_ms_locked(const VoxMeetingEngine *eng) {
    if (!eng->active) return 0;
    int64_t now = g_get_monotonic_time();
    int64_t paused = eng->paused_accum_ms;
    if (eng->paused && eng->pause_started_us > 0) {
        paused += (now - eng->pause_started_us) / 1000;
    }
    int64_t el = (now - eng->start_mono_us) / 1000 - paused;
    return el < 0 ? 0 : el;
}

static void set_flash_locked(VoxMeetingEngine *eng, const char *msg, int duration_ms) {
    rosie_strlcpy(eng->flash_msg, msg ? msg : "", sizeof(eng->flash_msg));
    eng->flash_until_us = g_get_monotonic_time() + (int64_t)duration_ms * 1000;
}

static void enqueue_job_locked(VoxMeetingEngine *eng, MeetingJob *j) {
    if (!eng->jobs) {
        meeting_job_free(j);
        return;
    }
    /* Cap backlog so slow CPUs never exhaust RAM */
    if (j->kind == MJOB_SUBTITLE && g_queue_get_length(eng->jobs) > 2) {
        meeting_job_free(j);
        return;
    }
    if (j->kind == MJOB_CHUNK && g_queue_get_length(eng->jobs) > 16) {
        meeting_job_free(j);
        return;
    }
    g_queue_push_tail(eng->jobs, j);
    g_cond_signal(&eng->job_cond);
}

static void push_ring(float *ring, size_t cap, size_t *pos, bool *filled, const float *pcm, size_t n) {
    if (!ring || !pcm || n == 0) return;
    for (size_t i = 0; i < n; i++) {
        ring[*pos] = pcm[i];
        (*pos)++;
        if (*pos >= cap) {
            *pos = 0;
            if (filled) *filled = true;
        }
    }
}

static float *snapshot_ring(const float *ring, size_t cap, size_t pos, bool filled, size_t *out_len) {
    size_t count = filled ? cap : pos;
    if (!ring || count == 0) {
        if (out_len) *out_len = 0;
        return NULL;
    }
    float *out = (float *)malloc(count * sizeof(float));
    if (!out) {
        if (out_len) *out_len = 0;
        return NULL;
    }
    if (!filled) {
        memcpy(out, ring, count * sizeof(float));
    } else {
        size_t tail = cap - pos;
        memcpy(out, ring + pos, tail * sizeof(float));
        memcpy(out + tail, ring, pos * sizeof(float));
    }
    if (out_len) *out_len = count;
    return out;
}

static float rms_to_visual(float rms) {
    if (rms <= 1e-5f) return 0.0f;
    float db = 20.0f * log10f(rms);
    float norm = (db + 52.0f) / 40.0f;
    return ROSIE_CLAMP(norm, 0.0f, 1.0f);
}

/* =========================================================================
 * Real-Time Audio Capture Callbacks (PipeWire RT threads — keep lock tiny!)
 * ========================================================================= */

static void on_sys_samples(const float *pcm, size_t n, void *userdata) {
    VoxMeetingEngine *eng = (VoxMeetingEngine *)userdata;
    if (!eng || !pcm || n == 0) return;

    g_mutex_lock(&eng->lock);
    if (!eng->active || eng->paused) {
        eng->other_level *= 0.85f;
        g_mutex_unlock(&eng->lock);
        return;
    }

    float env = rosie_echo_gate_feed_sys(&eng->echo_gate, pcm, n);
    eng->other_level = eng->other_level * 0.65f + rms_to_visual(env) * 0.35f;

    int64_t now_ms = elapsed_ms_locked(eng);
    if (eng->archive) {
        rosie_opus_archive_write(eng->archive, pcm, n);
    }
    push_ring(eng->bm_ring, BOOKMARK_RING_SAMPLES, &eng->bm_ring_pos, &eng->bm_ring_filled, pcm, n);

    /* Fast live subtitle trigger every ~2.2 s when subtitles enabled & audio active */
    if (eng->subtitle_mode != ROSIE_SUB_OFF) {
        push_ring(eng->sub_ring, SUBTITLE_RING_SAMPLES, &eng->sub_ring_pos, NULL, pcm, n);
        eng->sub_ring_new += n;
        int64_t now_us = g_get_monotonic_time();
        if (eng->sub_ring_new >= (size_t)(ROSIE_MEETING_SR * 22 / 10) &&
            now_us - eng->last_sub_job_us >= 1900000 &&
            env >= 0.012f) {
            size_t snap_n = 0;
            float *snap = snapshot_ring(eng->sub_ring, SUBTITLE_RING_SAMPLES,
                                        eng->sub_ring_pos,
                                        eng->sub_ring_new >= SUBTITLE_RING_SAMPLES, &snap_n);
            eng->sub_ring_new = 0;
            eng->last_sub_job_us = now_us;
            if (snap && snap_n >= 8000) {
                MeetingJob *sj = (MeetingJob *)calloc(1, sizeof(MeetingJob));
                if (sj) {
                    sj->kind      = MJOB_SUBTITLE;
                    sj->track     = ROSIE_TRACK_OTHER;
                    sj->pcm       = snap;
                    sj->pcm_len   = snap_n;
                    sj->offset_ms = now_ms;
                    enqueue_job_locked(eng, sj);
                } else {
                    free(snap);
                }
            } else {
                free(snap);
            }
        }
    }

    float *chunk_pcm = NULL;
    size_t chunk_len = 0;
    int64_t chunk_ms = 0;
    if (rosie_track_chunker_feed(&eng->sys_chunker, pcm, n, now_ms, false,
                                 &chunk_pcm, &chunk_len, &chunk_ms)) {
        MeetingJob *j = (MeetingJob *)calloc(1, sizeof(MeetingJob));
        if (j) {
            j->kind      = MJOB_CHUNK;
            j->track     = ROSIE_TRACK_OTHER;
            j->pcm       = chunk_pcm;
            j->pcm_len   = chunk_len;
            j->offset_ms = chunk_ms;
            enqueue_job_locked(eng, j);
        } else {
            free(chunk_pcm);
        }
    }
    g_mutex_unlock(&eng->lock);
}

static void on_mic_samples(const float *pcm, size_t n, void *userdata) {
    VoxMeetingEngine *eng = (VoxMeetingEngine *)userdata;
    if (!eng || !pcm || n == 0) return;

    g_mutex_lock(&eng->lock);
    if (!eng->active || eng->paused || eng->capture_mode != ROSIE_MEETING_DUAL) {
        eng->you_level *= 0.85f;
        g_mutex_unlock(&eng->lock);
        return;
    }

    float mic_env = 0.0f;
    bool bleed = eng->dictation_duck || rosie_echo_gate_is_bleed(&eng->echo_gate, pcm, n, &mic_env);
    eng->you_level = bleed ? (eng->you_level * 0.80f)
                           : (eng->you_level * 0.65f + rms_to_visual(mic_env) * 0.35f);

    int64_t now_ms = elapsed_ms_locked(eng);
    if (!bleed && mic_env >= 0.015f) {
        push_ring(eng->bm_ring, BOOKMARK_RING_SAMPLES, &eng->bm_ring_pos, &eng->bm_ring_filled, pcm, n);
    }

    float *chunk_pcm = NULL;
    size_t chunk_len = 0;
    int64_t chunk_ms = 0;
    if (rosie_track_chunker_feed(&eng->mic_chunker, pcm, n, now_ms, bleed,
                                 &chunk_pcm, &chunk_len, &chunk_ms)) {
        MeetingJob *j = (MeetingJob *)calloc(1, sizeof(MeetingJob));
        if (j) {
            j->kind      = MJOB_CHUNK;
            j->track     = ROSIE_TRACK_YOU;
            j->pcm       = chunk_pcm;
            j->pcm_len   = chunk_len;
            j->offset_ms = chunk_ms;
            enqueue_job_locked(eng, j);
        } else {
            free(chunk_pcm);
        }
    }
    g_mutex_unlock(&eng->lock);
}

/* =========================================================================
 * Local Multimodal Inference Helpers (Zero Extra VRAM — Reuses Resident Gemma 4)
 * ========================================================================= */

static char *infer_audio_chunk(
    const VoxConfig   *cfg,
    const char        *sys_prompt,
    const float       *pcm,
    size_t             n,
    const atomic_bool *cancel,
    int                max_tokens
) {
#ifdef ROSIE_HAS_MTMD
    if (!pcm || n < 3200) return NULL;
    char *raw = rosie_gemma_generate_audio(
        cfg, sys_prompt, "Transcribe the speech accurately.",
        pcm, n, 0.0f, max_tokens, cancel, false, NULL, NULL, NULL, NULL
    );
    if (!raw) return NULL;
    char *clean = rosie_llm_sanitize_output(raw);
    free(raw);
    if (!clean || !*clean) { free(clean); return NULL; }
    return clean;
#else
    (void)cfg; (void)sys_prompt; (void)pcm; (void)n; (void)cancel; (void)max_tokens;
    return NULL;
#endif
}

static char *infer_audio_vision_bookmark(
    const VoxConfig        *cfg,
    const char             *sys_prompt,
    const float            *pcm,
    size_t                  n,
    const RosieScreenImage *img,
    const atomic_bool      *cancel
) {
#ifdef ROSIE_HAS_MTMD
    char *raw = rosie_gemma_generate_audio_vision(
        cfg, sys_prompt, "Capture the key points shown on this screen/slide and spoken in the audio.",
        (pcm && n >= 3200) ? pcm : NULL, (pcm && n >= 3200) ? n : 0,
        (img && img->rgb) ? img : NULL,
        0.1f, 220, cancel, false, NULL, NULL, NULL, NULL
    );
    if (!raw) return NULL;
    char *clean = rosie_llm_sanitize_output(raw);
    free(raw);
    return clean;
#else
    (void)cfg; (void)sys_prompt; (void)pcm; (void)n; (void)img; (void)cancel;
    return NULL;
#endif
}

static char *infer_text_llm(
    const VoxConfig *cfg,
    const char      *sys_prompt,
    const char      *user_content,
    int              max_tokens
) {
#ifdef ROSIE_HAS_MTMD
    char *raw = rosie_gemma_generate_text(cfg, sys_prompt, user_content, 0.15f, max_tokens, NULL, NULL);
    if (!raw) return NULL;
    char *clean = rosie_llm_sanitize_output(raw);
    free(raw);
    return clean;
#else
    (void)cfg; (void)sys_prompt; (void)user_content; (void)max_tokens;
    return NULL;
#endif
}

static bool save_rgb_png(const RosieScreenImage *img, const char *path) {
    if (!img || !img->rgb || img->width <= 0 || img->height <= 0 || !path) return false;
    char *dir = rosie_fs_dirname(path);
    if (dir) { rosie_fs_mkdir_p(dir); free(dir); }
    GdkPixbuf *pb = gdk_pixbuf_new_from_data(
        img->rgb, GDK_COLORSPACE_RGB, FALSE, 8,
        img->width, img->height, img->width * 3, NULL, NULL
    );
    if (!pb) return false;
    GError *err = NULL;
    gboolean ok = gdk_pixbuf_save(pb, path, "png", &err, NULL);
    if (err) g_error_free(err);
    g_object_unref(pb);
    return ok == TRUE;
}

typedef struct {
    VoxMeetingDoneCb cb;
    void            *userdata;
    char            *id;
    char            *title;
    char            *md_path;
} FinishDispatch;

static gboolean finish_dispatch_main(gpointer data) {
    FinishDispatch *d = (FinishDispatch *)data;
    if (d->cb) d->cb(d->id, d->title, d->md_path, d->userdata);
    free(d->id);
    free(d->title);
    free(d->md_path);
    free(d);
    return G_SOURCE_REMOVE;
}

/* =========================================================================
 * Background Inference Worker Thread
 * ========================================================================= */

static void *meeting_worker_main(void *arg) {
    VoxMeetingEngine *eng = (VoxMeetingEngine *)arg;

    while (!atomic_load(&eng->stop_worker)) {
        g_mutex_lock(&eng->lock);
        while (!atomic_load(&eng->stop_worker) && g_queue_is_empty(eng->jobs)) {
            g_cond_wait(&eng->job_cond, &eng->lock);
        }
        MeetingJob *job = (MeetingJob *)g_queue_pop_head(eng->jobs);
        VoxConfig cfg_copy = {0};
        char *vault_copy = NULL;
        RosieSubtitleMode sub_mode = eng->subtitle_mode;
        bool diarize_on = eng->cfg.meeting_diarize;
        if (job) {
            vault_copy = rosie_strdup(eng->vault_dir);
            /* Snapshot lightweight config pointers via reload path or shared read */
            cfg_copy = eng->cfg;
        }
        g_mutex_unlock(&eng->lock);

        if (!job) {
            free(vault_copy);
            continue;
        }

        if (job->kind == MJOB_CHUNK && job->pcm && job->pcm_len > 0) {
            char speaker[32];
            if (job->track == ROSIE_TRACK_YOU) {
                rosie_strlcpy(speaker, "You", sizeof(speaker));
            } else if (diarize_on) {
                g_mutex_lock(&eng->lock);
                int sid = rosie_speaker_cluster_assign(&eng->diarizer, job->pcm, job->pcm_len);
                g_mutex_unlock(&eng->lock);
                if (sid > 0) snprintf(speaker, sizeof(speaker), "Speaker %d", sid);
                else         rosie_strlcpy(speaker, "Other", sizeof(speaker));
            } else {
                rosie_strlcpy(speaker, "Other", sizeof(speaker));
            }

            char *sys_p = rosie_llm_build_audio_dictation_prompt(&cfg_copy, "auto", "prose");
            char *txt = infer_audio_chunk(&cfg_copy, sys_p, job->pcm, job->pcm_len, &eng->cancel_llm, 256);
            free(sys_p);

            if (txt && *txt) {
                int64_t dur_ms = (int64_t)((job->pcm_len * 1000) / ROSIE_MEETING_SR);
                g_mutex_lock(&eng->lock);
                if (eng->record.id) {
                    rosie_meeting_append_segment(vault_copy, &eng->record, job->offset_ms, dur_ms, speaker, txt);
                    if (eng->subtitle_mode == ROSIE_SUB_ORIGINAL) {
                        rosie_strlcpy(eng->subtitle_text, txt, sizeof(eng->subtitle_text));
                        rosie_strlcpy(eng->subtitle_speaker, speaker, sizeof(eng->subtitle_speaker));
                        eng->subtitle_updated_us = g_get_monotonic_time();
                    }
                }
                g_mutex_unlock(&eng->lock);
            }
            free(txt);
        } else if (job->kind == MJOB_SUBTITLE && job->pcm && job->pcm_len > 0 && sub_mode != ROSIE_SUB_OFF) {
            bool do_tr = (sub_mode == ROSIE_SUB_TRANSLATE);
            const char *tgt = rosie_config_resolve_translate_target(&cfg_copy, cfg_copy.primary_language);
            char *sys_p = rosie_meeting_build_subtitle_system(&cfg_copy, do_tr, tgt);
            char *txt = infer_audio_chunk(&cfg_copy, sys_p, job->pcm, job->pcm_len, &eng->cancel_llm, 96);
            free(sys_p);
            if (txt && *txt) {
                g_mutex_lock(&eng->lock);
                rosie_strlcpy(eng->subtitle_text, txt, sizeof(eng->subtitle_text));
                rosie_strlcpy(eng->subtitle_speaker, do_tr ? tgt : "CC", sizeof(eng->subtitle_speaker));
                eng->subtitle_updated_us = g_get_monotonic_time();
                g_mutex_unlock(&eng->lock);
            }
            free(txt);
        } else if (job->kind == MJOB_BOOKMARK) {
            char *img_rel = NULL;
            g_mutex_lock(&eng->lock);
            char *mid = eng->record.id ? rosie_strdup(eng->record.id) : NULL;
            g_mutex_unlock(&eng->lock);

            if (mid && job->screen_img.rgb) {
                img_rel = rosie_asprintf("assets/%s_%lld.png", mid, (long long)job->offset_ms);
                char *abs_png = rosie_fs_join(vault_copy, img_rel);
                if (!save_rgb_png(&job->screen_img, abs_png)) {
                    free(img_rel);
                    img_rel = NULL;
                }
                free(abs_png);
            }
            free(mid);

            char *sys_p = rosie_meeting_build_bookmark_system(&cfg_copy);
            char *cap = infer_audio_vision_bookmark(&cfg_copy, sys_p, job->pcm, job->pcm_len,
                                                    &job->screen_img, &eng->cancel_llm);
            free(sys_p);
            if (!cap || !*cap) {
                free(cap);
                cap = rosie_strdup(img_rel ? "Visual slide snapshot captured." : "Audio moment bookmarked.");
            }

            g_mutex_lock(&eng->lock);
            if (eng->record.id) {
                rosie_meeting_append_bookmark(vault_copy, &eng->record, job->offset_ms, img_rel, cap);
                set_flash_locked(eng, "★ Highlight saved", 2400);
            }
            eng->bookmarking = false;
            g_mutex_unlock(&eng->lock);
            play_sfx(&cfg_copy, ROSIE_SFX_SENT);
            free(img_rel);
            free(cap);
        } else if (job->kind == MJOB_ASK) {
            g_mutex_lock(&eng->lock);
            char *qa_sys  = rosie_meeting_build_qa_system();
            char *qa_user = rosie_meeting_build_qa_user(&eng->record, job->text, job->recent_ms);
            g_mutex_unlock(&eng->lock);

            char *ans = infer_text_llm(&cfg_copy, qa_sys, qa_user, 320);
            free(qa_sys);
            free(qa_user);

            g_mutex_lock(&eng->lock);
            rosie_strlcpy(eng->last_question, job->text ? job->text : "What did I miss?", sizeof(eng->last_question));
            rosie_strlcpy(eng->last_answer,
                          (ans && *ans) ? ans : "No enough transcript yet to answer.",
                          sizeof(eng->last_answer));
            eng->answer_updated_us = g_get_monotonic_time();
            eng->asking = false;
            g_mutex_unlock(&eng->lock);
            play_sfx(&cfg_copy, ROSIE_SFX_SENT);
            free(ans);
        } else if (job->kind == MJOB_FINISH) {
            const char *tpl = (job->text && *job->text) ? job->text
                              : (cfg_copy.meeting_template ? cfg_copy.meeting_template : "general");
            bool skip_llm = rosie_str_ieq(tpl, "raw");

            char *title = NULL, *summary = NULL, *actions = NULL;
            g_mutex_lock(&eng->lock);
            size_t seg_n = eng->record.segments.len;
            size_t note_n = eng->record.notes.len;
            char *sum_sys  = (!skip_llm && (seg_n > 0 || note_n > 0)) ? rosie_meeting_build_summary_system(&cfg_copy, tpl) : NULL;
            char *sum_user = (!skip_llm && (seg_n > 0 || note_n > 0)) ? rosie_meeting_build_summary_user(&eng->record) : NULL;
            g_mutex_unlock(&eng->lock);

            if (sum_sys && sum_user) {
                char *llm_out = infer_text_llm(&cfg_copy, sum_sys, sum_user, 768);
                if (llm_out) {
                    rosie_meeting_parse_summary_output(llm_out, &title, &summary, &actions);
                    free(llm_out);
                }
            }
            free(sum_sys);
            free(sum_user);

            FinishDispatch *disp = NULL;
            g_mutex_lock(&eng->lock);
            if (eng->record.id) {
                if (title || summary || actions) {
                    rosie_meeting_set_summary(vault_copy, &eng->record, tpl, title, summary, actions);
                } else {
                    rosie_meeting_export_markdown(vault_copy, &eng->record);
                }
                if (job->done_cb) {
                    disp = (FinishDispatch *)calloc(1, sizeof(FinishDispatch));
                    if (disp) {
                        disp->cb       = job->done_cb;
                        disp->userdata = job->done_userdata;
                        disp->id       = rosie_strdup(eng->record.id);
                        disp->title    = rosie_strdup(eng->record.title ? eng->record.title : eng->record.id);
                        disp->md_path  = rosie_meeting_md_path(vault_copy, eng->record.id);
                    }
                }
            }
            eng->active = false;
            eng->paused = false;
            eng->summarizing = false;
            rosie_meeting_record_clear(&eng->record);
            rosie_meeting_record_init(&eng->record);
            g_mutex_unlock(&eng->lock);

            play_sfx(&cfg_copy, ROSIE_SFX_SENT);
            if (disp) g_idle_add_full(G_PRIORITY_DEFAULT, finish_dispatch_main, disp, NULL);
            free(title);
            free(summary);
            free(actions);
        }

        meeting_job_free(job);
        free(vault_copy);
    }
    return NULL;
}

/* =========================================================================
 * Public Engine Lifecycle & Controls
 * ========================================================================= */

VoxMeetingEngine *vox_meeting_engine_new(const VoxConfig *cfg, const VoxPaths *paths) {
    VoxMeetingEngine *eng = (VoxMeetingEngine *)calloc(1, sizeof(VoxMeetingEngine));
    if (!eng) return NULL;
    g_mutex_init(&eng->lock);
    g_cond_init(&eng->job_cond);
    rosie_meeting_record_init(&eng->record);
    rosie_echo_gate_init(&eng->echo_gate);
    rosie_track_chunker_init(&eng->mic_chunker);
    rosie_track_chunker_init(&eng->sys_chunker);
    rosie_speaker_cluster_init(&eng->diarizer);

    eng->bm_ring  = (float *)calloc(BOOKMARK_RING_SAMPLES, sizeof(float));
    eng->sub_ring = (float *)calloc(SUBTITLE_RING_SAMPLES, sizeof(float));
    eng->jobs     = g_queue_new();
    atomic_init(&eng->stop_worker, false);
    atomic_init(&eng->cancel_llm, false);

    if (cfg) {
        char *cpath = rosie_config_default_path();
        rosie_config_load(&eng->cfg, cpath, NULL, NULL);
        free(cpath);
        eng->cfg.meeting_capture_mode  = cfg->meeting_capture_mode;
        eng->cfg.meeting_archive_audio = cfg->meeting_archive_audio;
        eng->cfg.meeting_call_nudge    = cfg->meeting_call_nudge;
        eng->cfg.meeting_subtitles     = cfg->meeting_subtitles;
        eng->cfg.meeting_diarize       = cfg->meeting_diarize;
        eng->cfg.audio_sound_effects   = cfg->audio_sound_effects;
        eng->cfg.audio_sound_volume    = cfg->audio_sound_volume;
        eng->subtitle_mode             = cfg->meeting_subtitles;
    }
    if (paths) {
        vox_paths_init(&eng->paths);
    }
    eng->vault_dir = rosie_meeting_vault_dir(&eng->cfg);

    if (pthread_create(&eng->worker, NULL, meeting_worker_main, eng) == 0) {
        eng->worker_running = true;
    }
    return eng;
}

static void stop_streams_locked(VoxMeetingEngine *eng) {
    VoxAudioStream *ms = eng->mic_stream;
    RosieLoopbackStream *ss = eng->sys_stream;
    eng->mic_stream = NULL;
    eng->sys_stream = NULL;
    RosieOpusArchive *ar = eng->archive;
    eng->archive = NULL;
    g_mutex_unlock(&eng->lock);

    if (ms && vox_audio_backend()->stop) vox_audio_backend()->stop(ms);
    if (ss && rosie_loopback_backend()->stop) rosie_loopback_backend()->stop(ss);
    if (ar) rosie_opus_archive_close(ar);

    g_mutex_lock(&eng->lock);
}

void vox_meeting_engine_free(VoxMeetingEngine *eng) {
    if (!eng) return;
    atomic_store(&eng->cancel_llm, true);
    atomic_store(&eng->stop_worker, true);

    g_mutex_lock(&eng->lock);
    stop_streams_locked(eng);
    g_cond_broadcast(&eng->job_cond);
    g_mutex_unlock(&eng->lock);

    if (eng->worker_running) {
        pthread_join(eng->worker, NULL);
        eng->worker_running = false;
    }

    if (eng->jobs) {
        while (!g_queue_is_empty(eng->jobs)) {
            meeting_job_free((MeetingJob *)g_queue_pop_head(eng->jobs));
        }
        g_queue_free(eng->jobs);
    }
    rosie_track_chunker_clear(&eng->mic_chunker);
    rosie_track_chunker_clear(&eng->sys_chunker);
    rosie_meeting_record_clear(&eng->record);
    rosie_config_clear(&eng->cfg);
    vox_paths_clear(&eng->paths);
    free(eng->vault_dir);
    free(eng->bm_ring);
    free(eng->sub_ring);
    g_cond_clear(&eng->job_cond);
    g_mutex_clear(&eng->lock);
    free(eng);
}

void vox_meeting_engine_reload_config(VoxMeetingEngine *eng, const VoxConfig *cfg) {
    if (!eng || !cfg) return;
    g_mutex_lock(&eng->lock);
    eng->cfg.meeting_capture_mode  = cfg->meeting_capture_mode;
    eng->cfg.meeting_archive_audio = cfg->meeting_archive_audio;
    eng->cfg.meeting_call_nudge    = cfg->meeting_call_nudge;
    eng->cfg.meeting_diarize       = cfg->meeting_diarize;
    eng->cfg.audio_sound_effects   = cfg->audio_sound_effects;
    eng->cfg.audio_sound_volume    = cfg->audio_sound_volume;
    free(eng->cfg.meeting_template);
    eng->cfg.meeting_template = rosie_strdup(cfg->meeting_template ? cfg->meeting_template : "general");
    free(eng->cfg.meeting_export_dir);
    eng->cfg.meeting_export_dir = cfg->meeting_export_dir ? rosie_strdup(cfg->meeting_export_dir) : NULL;
    free(eng->vault_dir);
    eng->vault_dir = rosie_meeting_vault_dir(&eng->cfg);
    if (!eng->active) eng->subtitle_mode = cfg->meeting_subtitles;
    g_mutex_unlock(&eng->lock);
}

bool vox_meeting_start(VoxMeetingEngine *eng, RosieMeetingCaptureMode mode_override, bool use_override) {
    if (!eng) return false;
    g_mutex_lock(&eng->lock);
    if (eng->active || eng->summarizing) {
        g_mutex_unlock(&eng->lock);
        return false;
    }

    RosieMeetingCaptureMode mode = use_override ? mode_override : eng->cfg.meeting_capture_mode;
    bool archive = eng->cfg.meeting_archive_audio;
    const char *tpl = eng->cfg.meeting_template ? eng->cfg.meeting_template : "general";

    if (!rosie_meeting_create(eng->vault_dir, mode, tpl, archive, &eng->record)) {
        g_mutex_unlock(&eng->lock);
        return false;
    }

    rosie_echo_gate_init(&eng->echo_gate);
    rosie_track_chunker_clear(&eng->mic_chunker);
    rosie_track_chunker_init(&eng->mic_chunker);
    rosie_track_chunker_clear(&eng->sys_chunker);
    rosie_track_chunker_init(&eng->sys_chunker);
    rosie_speaker_cluster_init(&eng->diarizer);
    eng->bm_ring_pos = 0;
    eng->bm_ring_filled = false;
    eng->sub_ring_pos = 0;
    eng->sub_ring_new = 0;
    eng->subtitle_text[0] = '\0';
    eng->last_answer[0] = '\0';
    eng->last_question[0] = '\0';
    eng->capture_mode = mode;
    eng->subtitle_mode = eng->cfg.meeting_subtitles;
    eng->paused = false;
    eng->paused_accum_ms = 0;
    eng->pause_started_us = 0;
    eng->start_mono_us = g_get_monotonic_time();
    eng->you_level = 0.0f;
    eng->other_level = 0.0f;
    eng->active = true;
    atomic_store(&eng->cancel_llm, false);

    if (archive && eng->record.audio_rel) {
        char *apath = rosie_meeting_audio_path(eng->vault_dir, &eng->record);
        eng->archive = apath ? rosie_opus_archive_create(apath) : NULL;
        free(apath);
    }

    set_flash_locked(eng, mode == ROSIE_MEETING_DUAL ? "Meeting live · Dual" : "System capture live", 2200);
    VoxConfig cfg_snap = eng->cfg;
    g_mutex_unlock(&eng->lock);

    /* Start PipeWire streams outside the mutex so RT callbacks never deadlock */
    RosieLoopbackStream *ss = rosie_loopback_backend()->start
        ? rosie_loopback_backend()->start(on_sys_samples, eng) : NULL;
    VoxAudioStream *ms = (mode == ROSIE_MEETING_DUAL && vox_audio_backend()->start)
        ? vox_audio_backend()->start(on_mic_samples, eng) : NULL;

    g_mutex_lock(&eng->lock);
    eng->sys_stream = ss;
    eng->mic_stream = ms;
    g_mutex_unlock(&eng->lock);

    play_sfx(&cfg_snap, ROSIE_SFX_START);
    return true;
}

bool vox_meeting_start_subtitles(VoxMeetingEngine *eng) {
    if (!eng) return false;
    if (vox_meeting_is_active(eng)) {
        vox_meeting_cycle_subtitles(eng);
        return true;
    }
    if (!vox_meeting_start(eng, ROSIE_MEETING_SYSTEM, true)) return false;
    g_mutex_lock(&eng->lock);
    RosieSubtitleMode m = (eng->cfg.meeting_subtitles == ROSIE_SUB_TRANSLATE)
        ? ROSIE_SUB_TRANSLATE : ROSIE_SUB_ORIGINAL;
    eng->subtitle_mode = m;
    set_flash_locked(eng, m == ROSIE_SUB_TRANSLATE ? "Live Subtitles · Translate" : "Live Subtitles · System", 2400);
    g_mutex_unlock(&eng->lock);
    return true;
}

void vox_meeting_toggle_pause(VoxMeetingEngine *eng) {
    if (!eng) return;
    g_mutex_lock(&eng->lock);
    if (!eng->active || eng->summarizing) { g_mutex_unlock(&eng->lock); return; }
    if (!eng->paused) {
        eng->paused = true;
        eng->pause_started_us = g_get_monotonic_time();
        set_flash_locked(eng, "Meeting paused", 1800);
    } else {
        if (eng->pause_started_us > 0) {
            eng->paused_accum_ms += (g_get_monotonic_time() - eng->pause_started_us) / 1000;
            eng->pause_started_us = 0;
        }
        eng->paused = false;
        set_flash_locked(eng, "Meeting resumed", 1800);
    }
    VoxConfig cfg_snap = eng->cfg;
    g_mutex_unlock(&eng->lock);
    play_sfx(&cfg_snap, ROSIE_SFX_PAUSE);
}

void vox_meeting_set_dictation_duck(VoxMeetingEngine *eng, bool active) {
    if (!eng) return;
    g_mutex_lock(&eng->lock);
    eng->dictation_duck = active;
    g_mutex_unlock(&eng->lock);
}

void vox_meeting_cycle_subtitles(VoxMeetingEngine *eng) {
    if (!eng) return;
    g_mutex_lock(&eng->lock);
    eng->subtitle_mode = (RosieSubtitleMode)(((int)eng->subtitle_mode + 1) % 3);
    const char *msg = (eng->subtitle_mode == ROSIE_SUB_ORIGINAL) ? "Subtitles · Original"
                    : (eng->subtitle_mode == ROSIE_SUB_TRANSLATE) ? "Subtitles · Translate"
                    : "Subtitles · Off";
    if (eng->subtitle_mode == ROSIE_SUB_OFF) eng->subtitle_text[0] = '\0';
    set_flash_locked(eng, msg, 1800);
    g_mutex_unlock(&eng->lock);
}

void vox_meeting_set_subtitles(VoxMeetingEngine *eng, RosieSubtitleMode mode) {
    if (!eng) return;
    g_mutex_lock(&eng->lock);
    eng->subtitle_mode = mode;
    if (mode == ROSIE_SUB_OFF) eng->subtitle_text[0] = '\0';
    g_mutex_unlock(&eng->lock);
}

void vox_meeting_add_note(VoxMeetingEngine *eng, const char *note_text) {
    if (!eng || !note_text || !*note_text) return;
    g_mutex_lock(&eng->lock);
    if (!eng->active || !eng->record.id) { g_mutex_unlock(&eng->lock); return; }
    int64_t ms = elapsed_ms_locked(eng);
    rosie_meeting_append_note(eng->vault_dir, &eng->record, ms, note_text);
    set_flash_locked(eng, "✎ Note saved", 2000);
    VoxConfig cfg_snap = eng->cfg;
    g_mutex_unlock(&eng->lock);
    play_sfx(&cfg_snap, ROSIE_SFX_SENT);
}

void vox_meeting_trigger_bookmark(VoxMeetingEngine *eng) {
    if (!eng) return;
    g_mutex_lock(&eng->lock);
    if (!eng->active || !eng->record.id || eng->bookmarking) {
        g_mutex_unlock(&eng->lock);
        return;
    }
    eng->bookmarking = true;
    int64_t ms = elapsed_ms_locked(eng);
    size_t pcm_len = 0;
    float *pcm = snapshot_ring(eng->bm_ring, BOOKMARK_RING_SAMPLES,
                               eng->bm_ring_pos, eng->bm_ring_filled, &pcm_len);
    set_flash_locked(eng, "★ Capturing slide…", 2600);
    VoxConfig cfg_snap = eng->cfg;
    g_mutex_unlock(&eng->lock);

    play_sfx(&cfg_snap, ROSIE_SFX_WAKE);

    /* Grab active window RGB frame outside lock (uses Milestone 11 RosieScreenBackend vtable!) */
    RosieScreenImage img = {0};
    const RosieScreenBackend *scr = rosie_screen_backend();
    if (scr && scr->capture_active_window) {
        scr->capture_active_window(640, &img);
    }

    MeetingJob *j = (MeetingJob *)calloc(1, sizeof(MeetingJob));
    if (!j) {
        free(pcm);
        rosie_screen_image_clear(&img);
        return;
    }
    j->kind       = MJOB_BOOKMARK;
    j->pcm        = pcm;
    j->pcm_len    = pcm_len;
    j->offset_ms  = ms;
    j->screen_img = img;

    g_mutex_lock(&eng->lock);
    enqueue_job_locked(eng, j);
    g_mutex_unlock(&eng->lock);
}

void vox_meeting_ask(VoxMeetingEngine *eng, const char *question, int64_t recent_only_ms) {
    if (!eng) return;
    g_mutex_lock(&eng->lock);
    if (!eng->active || !eng->record.id) { g_mutex_unlock(&eng->lock); return; }
    eng->asking = true;
    set_flash_locked(eng, "Thinking…", 4000);

    MeetingJob *j = (MeetingJob *)calloc(1, sizeof(MeetingJob));
    if (j) {
        j->kind      = MJOB_ASK;
        j->text      = rosie_strdup((question && *question) ? question : "Summarize what I just missed in 3 short bullets.");
        j->recent_ms = recent_only_ms;
        enqueue_job_locked(eng, j);
    } else {
        eng->asking = false;
    }
    g_mutex_unlock(&eng->lock);
}

void vox_meeting_clear_answer(VoxMeetingEngine *eng) {
    if (!eng) return;
    g_mutex_lock(&eng->lock);
    eng->last_answer[0] = '\0';
    eng->last_question[0] = '\0';
    g_mutex_unlock(&eng->lock);
}

void vox_meeting_finish(VoxMeetingEngine *eng, const char *template_name, VoxMeetingDoneCb on_done, void *userdata) {
    if (!eng) return;
    g_mutex_lock(&eng->lock);
    if (!eng->active || eng->summarizing) { g_mutex_unlock(&eng->lock); return; }
    eng->summarizing = true;
    eng->record.duration_ms = elapsed_ms_locked(eng);
    set_flash_locked(eng, "Summarizing meeting…", 15000);

    /* Stop live audio streams cleanly first */
    stop_streams_locked(eng);

    /* Flush any tail speech from both tracks into the job queue before MJOB_FINISH */
    float *pcm = NULL;
    size_t len = 0;
    int64_t ms = 0;
    if (rosie_track_chunker_flush(&eng->sys_chunker, &pcm, &len, &ms)) {
        MeetingJob *cj = (MeetingJob *)calloc(1, sizeof(MeetingJob));
        if (cj) {
            cj->kind = MJOB_CHUNK; cj->track = ROSIE_TRACK_OTHER;
            cj->pcm = pcm; cj->pcm_len = len; cj->offset_ms = ms;
            enqueue_job_locked(eng, cj);
        } else free(pcm);
    }
    if (rosie_track_chunker_flush(&eng->mic_chunker, &pcm, &len, &ms)) {
        MeetingJob *cj = (MeetingJob *)calloc(1, sizeof(MeetingJob));
        if (cj) {
            cj->kind = MJOB_CHUNK; cj->track = ROSIE_TRACK_YOU;
            cj->pcm = pcm; cj->pcm_len = len; cj->offset_ms = ms;
            enqueue_job_locked(eng, cj);
        } else free(pcm);
    }

    MeetingJob *fj = (MeetingJob *)calloc(1, sizeof(MeetingJob));
    if (fj) {
        fj->kind          = MJOB_FINISH;
        fj->text          = template_name ? rosie_strdup(template_name) : NULL;
        fj->done_cb       = on_done;
        fj->done_userdata = userdata;
        enqueue_job_locked(eng, fj);
    }
    g_mutex_unlock(&eng->lock);
}

void vox_meeting_cancel(VoxMeetingEngine *eng) {
    if (!eng) return;
    atomic_store(&eng->cancel_llm, true);
    g_mutex_lock(&eng->lock);
    stop_streams_locked(eng);
    while (!g_queue_is_empty(eng->jobs)) {
        meeting_job_free((MeetingJob *)g_queue_pop_head(eng->jobs));
    }
    if (eng->record.id && eng->record.segments.len == 0 && eng->record.notes.len == 0 && eng->record.bookmarks.len == 0) {
        rosie_meeting_delete(eng->vault_dir, eng->record.id);
    }
    rosie_meeting_record_clear(&eng->record);
    rosie_meeting_record_init(&eng->record);
    eng->active = false;
    eng->paused = false;
    eng->summarizing = false;
    eng->asking = false;
    eng->bookmarking = false;
    VoxConfig cfg_snap = eng->cfg;
    g_mutex_unlock(&eng->lock);
    play_sfx(&cfg_snap, ROSIE_SFX_CANCEL);
}

void vox_meeting_snapshot(VoxMeetingEngine *eng, VoxMeetingSnapshot *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!eng) return;

    g_mutex_lock(&eng->lock);
    out->active              = eng->active;
    out->paused              = eng->paused;
    out->summarizing         = eng->summarizing;
    out->asking              = eng->asking;
    out->bookmarking         = eng->bookmarking;
    out->capture_mode        = eng->capture_mode;
    out->subtitle_mode       = eng->subtitle_mode;
    out->elapsed_ms          = elapsed_ms_locked(eng);
    out->you_level           = eng->you_level;
    out->other_level         = eng->other_level;
    out->segment_count       = eng->record.segments.len;
    out->note_count          = eng->record.notes.len;
    out->bookmark_count      = eng->record.bookmarks.len;
    rosie_strlcpy(out->meeting_id, eng->record.id ? eng->record.id : "", sizeof(out->meeting_id));
    rosie_strlcpy(out->title, eng->record.title ? eng->record.title : "", sizeof(out->title));
    rosie_strlcpy(out->subtitle_text, eng->subtitle_text, sizeof(out->subtitle_text));
    rosie_strlcpy(out->subtitle_speaker, eng->subtitle_speaker, sizeof(out->subtitle_speaker));
    out->subtitle_updated_us = eng->subtitle_updated_us;
    rosie_strlcpy(out->last_answer, eng->last_answer, sizeof(out->last_answer));
    rosie_strlcpy(out->last_question, eng->last_question, sizeof(out->last_question));
    out->answer_updated_us   = eng->answer_updated_us;
    if (g_get_monotonic_time() <= eng->flash_until_us) {
        rosie_strlcpy(out->flash_msg, eng->flash_msg, sizeof(out->flash_msg));
        out->flash_until_us = eng->flash_until_us;
    }
    g_mutex_unlock(&eng->lock);
}

bool vox_meeting_is_active(VoxMeetingEngine *eng) {
    if (!eng) return false;
    g_mutex_lock(&eng->lock);
    bool a = eng->active || eng->summarizing;
    g_mutex_unlock(&eng->lock);
    return a;
}

/* =========================================================================
 * Vault Operations & Standalone File Transcribe (`rosie meeting transcribe`)
 * ========================================================================= */

char *vox_meeting_vault_ask(const VoxConfig *cfg, const RosieMeetingRecord *rec, const char *question) {
    if (!cfg || !rec || !question || !*question) return NULL;
    char *sys_p = rosie_meeting_build_qa_system();
    char *usr_p = rosie_meeting_build_qa_user(rec, question, 0);
    char *ans   = infer_text_llm(cfg, sys_p, usr_p, 384);
    free(sys_p);
    free(usr_p);
    return ans;
}

bool vox_meeting_vault_resummarize(
    const VoxConfig    *cfg,
    const char         *vault_dir,
    RosieMeetingRecord *rec,
    const char         *template_name
) {
    if (!cfg || !vault_dir || !rec || !rec->id) return false;
    const char *tpl = (template_name && *template_name) ? template_name : "general";
    char *sys_p = rosie_meeting_build_summary_system(cfg, tpl);
    char *usr_p = rosie_meeting_build_summary_user(rec);
    char *raw   = infer_text_llm(cfg, sys_p, usr_p, 768);
    free(sys_p);
    free(usr_p);
    if (!raw) return false;

    char *title = NULL, *summary = NULL, *actions = NULL;
    rosie_meeting_parse_summary_output(raw, &title, &summary, &actions);
    free(raw);
    bool ok = rosie_meeting_set_summary(vault_dir, rec, tpl, title, summary, actions);
    free(title);
    free(summary);
    free(actions);
    return ok;
}

bool vox_meeting_vault_play_slice(
    const char               *vault_dir,
    const RosieMeetingRecord *rec,
    int64_t                   start_ms,
    int64_t                   duration_ms
) {
    if (!vault_dir || !rec || !rec->audio_rel) return false;
    const RosieSoundBackend *sb = rosie_sound_backend();
    if (!sb || !sb->play_pcm) return false;

    char *apath = rosie_meeting_audio_path(vault_dir, rec);
    if (!apath) return false;
    float *pcm = NULL;
    size_t len = 0;
    bool ok = rosie_opus_archive_read_range(apath, start_ms, duration_ms > 0 ? duration_ms : 15000, &pcm, &len);
    free(apath);
    if (!ok || !pcm || len == 0) { free(pcm); return false; }

    bool played = sb->play_pcm(pcm, len, ROSIE_MEETING_SR);
    free(pcm);
    return played;
}

int vox_meeting_transcribe_file(const VoxConfig *cfg, const char *file_path, const char *template_name) {
    if (!cfg || !file_path || !*file_path) {
        fprintf(stderr, "Usage: rosie meeting transcribe <audio-or-video-file> [--template <name>]\n");
        return 1;
    }

    printf("Decoding %s -> 16 kHz mono PCM...\n", file_path);
    float *pcm = NULL;
    size_t total = 0;
    if (!rosie_meeting_decode_audio_file(file_path, &pcm, &total) || !pcm || total == 0) {
        fprintf(stderr, "rosie: failed to decode '%s' (ensure WAV or ffmpeg installed).\n", file_path);
        free(pcm);
        return 1;
    }

    char *vault_dir = rosie_meeting_vault_dir(cfg);
    const char *tpl = (template_name && *template_name) ? template_name
                      : (cfg->meeting_template ? cfg->meeting_template : "lecture");
    RosieMeetingRecord rec = {0};
    if (!rosie_meeting_create(vault_dir, ROSIE_MEETING_SYSTEM, tpl, false, &rec)) {
        fprintf(stderr, "rosie: failed to create meeting record in %s\n", vault_dir);
        free(vault_dir);
        free(pcm);
        return 1;
    }

    /* Seed initial title from file basename */
    const char *base = strrchr(file_path, '/');
    base = base ? (base + 1) : file_path;
    free(rec.title);
    rec.title = rosie_strdup(base);

    RosieTrackChunker chunker;
    rosie_track_chunker_init(&chunker);
    RosieSpeakerCluster diarizer;
    rosie_speaker_cluster_init(&diarizer);

    char *sys_p = rosie_llm_build_audio_dictation_prompt(cfg, "auto", "prose");
    atomic_bool never_cancel = ATOMIC_VAR_INIT(false);

    const size_t step = 1600; /* 100 ms blocks */
    int64_t total_ms = (int64_t)((total * 1000) / ROSIE_MEETING_SR);
    printf("Transcribing %.1f s locally via Gemma 4...\n", (double)total_ms / 1000.0);

    for (size_t off = 0; off < total; off += step) {
        size_t take = (total - off < step) ? (total - off) : step;
        int64_t cur_ms = (int64_t)((off * 1000) / ROSIE_MEETING_SR);
        float *cpcm = NULL;
        size_t clen = 0;
        int64_t cms = 0;
        if (rosie_track_chunker_feed(&chunker, pcm + off, take, cur_ms, false, &cpcm, &clen, &cms)) {
            int sid = cfg->meeting_diarize ? rosie_speaker_cluster_assign(&diarizer, cpcm, clen) : 0;
            char spk[32];
            if (sid > 0) snprintf(spk, sizeof(spk), "Speaker %d", sid);
            else         rosie_strlcpy(spk, "Speaker", sizeof(spk));

            char *txt = infer_audio_chunk(cfg, sys_p, cpcm, clen, &never_cancel, 256);
            if (txt && *txt) {
                char tb[24];
                rosie_meeting_fmt_time(cms, tb, sizeof(tb));
                printf("  [%s] %s: %s\n", tb, spk, txt);
                rosie_meeting_append_segment(vault_dir, &rec, cms,
                                             (int64_t)((clen * 1000) / ROSIE_MEETING_SR), spk, txt);
            }
            free(txt);
            free(cpcm);
        }
    }

    float *tail = NULL;
    size_t tlen = 0;
    int64_t tms = 0;
    if (rosie_track_chunker_flush(&chunker, &tail, &tlen, &tms)) {
        int sid = cfg->meeting_diarize ? rosie_speaker_cluster_assign(&diarizer, tail, tlen) : 0;
        char spk[32];
        if (sid > 0) snprintf(spk, sizeof(spk), "Speaker %d", sid);
        else         rosie_strlcpy(spk, "Speaker", sizeof(spk));
        char *txt = infer_audio_chunk(cfg, sys_p, tail, tlen, &never_cancel, 256);
        if (txt && *txt) {
            rosie_meeting_append_segment(vault_dir, &rec, tms,
                                         (int64_t)((tlen * 1000) / ROSIE_MEETING_SR), spk, txt);
        }
        free(txt);
        free(tail);
    }
    rec.duration_ms = total_ms;
    free(sys_p);
    rosie_track_chunker_clear(&chunker);
    free(pcm);

    if (rec.segments.len > 0 && !rosie_str_ieq(tpl, "raw")) {
        printf("Synthesizing '%s' summary...\n", tpl);
        vox_meeting_vault_resummarize(cfg, vault_dir, &rec, tpl);
    } else {
        rosie_meeting_export_markdown(vault_dir, &rec);
    }

    char *md_path = rosie_meeting_md_path(vault_dir, rec.id);
    printf("\nSaved to Vault: %s\n", md_path ? md_path : rec.id);
    printf("Open anytime with `rosie meeting pick` or `Ctrl+Alt+H` -> Tab (Meetings).\n");
    free(md_path);
    rosie_meeting_record_clear(&rec);
    free(vault_dir);
    return 0;
}

typedef struct {
    VoxMeetingEngine *eng;
    char             *file_path;
    char             *template_name;
    VoxMeetingDoneCb  done_cb;
    void             *done_userdata;
} AsyncFileJob;

static gpointer async_file_transcribe_thread(gpointer data) {
    AsyncFileJob *fj = (AsyncFileJob *)data;
    VoxMeetingEngine *eng = fj->eng;

    g_mutex_lock(&eng->lock);
    VoxConfig cfg_local = {0};
    char *cpath = rosie_config_default_path();
    rosie_config_load(&cfg_local, cpath, NULL, NULL);
    free(cpath);
    cfg_local.meeting_diarize = eng->cfg.meeting_diarize;
    eng->summarizing = true;
    set_flash_locked(eng, "Transcribing file…", 600000);
    g_mutex_unlock(&eng->lock);

    const char *tpl = (fj->template_name && *fj->template_name) ? fj->template_name
                      : (cfg_local.meeting_template ? cfg_local.meeting_template : "lecture");

    int rc = vox_meeting_transcribe_file(&cfg_local, fj->file_path, tpl);

    /* Find the newly created record (newest in vault) to report title/path cleanly */
    char *vdir = rosie_meeting_vault_dir(&cfg_local);
    RosieVec recs;
    rosie_meeting_vault_list(vdir, &recs);
    FinishDispatch *disp = NULL;
    if (rc == 0 && fj->done_cb && recs.len > 0) {
        const RosieMeetingRecord *newest = (const RosieMeetingRecord *)recs.items[0];
        disp = (FinishDispatch *)calloc(1, sizeof(FinishDispatch));
        if (disp) {
            disp->cb       = fj->done_cb;
            disp->userdata = fj->done_userdata;
            disp->id       = rosie_strdup(newest->id ? newest->id : "");
            disp->title    = rosie_strdup(newest->title ? newest->title : "Transcribed File");
            disp->md_path  = rosie_meeting_md_path(vdir, newest->id);
        }
    }
    rosie_vec_clear(&recs);
    free(vdir);

    g_mutex_lock(&eng->lock);
    eng->summarizing = false;
    if (rc == 0) {
        set_flash_locked(eng, "File saved to Vault", 3500);
    } else {
        set_flash_locked(eng, "File decode failed", 3200);
    }
    g_mutex_unlock(&eng->lock);

    play_sfx(&cfg_local, rc == 0 ? ROSIE_SFX_SENT : ROSIE_SFX_CANCEL);
    if (disp) g_idle_add_full(G_PRIORITY_DEFAULT, finish_dispatch_main, disp, NULL);

    rosie_config_clear(&cfg_local);
    free(fj->file_path);
    free(fj->template_name);
    free(fj);
    return NULL;
}

void vox_meeting_transcribe_file_async(
    VoxMeetingEngine *eng,
    const char       *file_path,
    const char       *template_name,
    VoxMeetingDoneCb  on_done,
    void             *userdata
) {
    if (!eng || !file_path || !*file_path) return;
    AsyncFileJob *fj = (AsyncFileJob *)calloc(1, sizeof(AsyncFileJob));
    if (!fj) return;
    fj->eng           = eng;
    fj->file_path     = rosie_strdup(file_path);
    fj->template_name = template_name ? rosie_strdup(template_name) : NULL;
    fj->done_cb       = on_done;
    fj->done_userdata = userdata;
    g_thread_unref(g_thread_new("rosie-file-asr", async_file_transcribe_thread, fj));
}
