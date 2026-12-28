/* Native unified Gemma 4 Audio ASR backend (ASR_BACKEND=gemma4 in build.conf).
 *
 * 100% standalone C17 single-model dictation engine with ZERO Whisper & ZERO Voxtype:
 *  - Shares ONE resident Gemma 4 model + audio mmproj (`rosie_gemma_ctx`) across live preview,
 *    final single-pass audio->cleaned dictation, and Voice Edit!
 *  - Single PipeWire/Pulse mic stream feeds BOTH the 144 Hz HUD waveform AND live preview.
 *  - Normal dictation runs ONE single GPU pass (audio encode + cleaned token stream straight to HUD).
 *  - Voice Edit runs raw spoken-command transcription -> `llm->transform()` on the same resident model.
 *  - Incremental >26s quiet-valley background chunking keeps stop-to-paste instant even on 2-min rants.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "asr.h"
#include "asr_daemon_common.h"

#include "audio/audio.h"
#include "compositor/compositor.h"
#include "core/rosie_audio_dsp.h"
#include "core/rosie_gemma_ctx.h"
#include "core/rosie_pipeline.h"
#include "core/rosie_privacy.h"
#include "core/rosie_prompt.h"
#include "core/rosie_remote.h"
#include "core/rosie_screen.h"
#include "deliver.h"

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#define GEMMA_ASR_INIT_SECS          8
#define GEMMA_ASR_CHUNK_POLL_SAMPLES (VOX_AUDIO_SAMPLE_RATE / 5) /* 200 ms poll */

typedef struct {
    VoxConfig          cfg;
    VoxPaths           paths;
    VoxPreviewEngine  *preview;
    VoxAsrAudioLevelCb level_cb;
    void              *level_userdata;
    VoxAsrAudioDoneCb  audio_done_cb;
    void              *audio_done_userdata;

    int                srv_fd;
    GIOChannel        *srv_chan;
    guint              srv_watch_id;
    guint              idle_timer_id;

    GMutex             lock;
    VoxAsrState        state;
    VoxAudioStream    *audio;
    float             *pcm;
    size_t             pcm_len;
    size_t             pcm_cap;
    size_t             max_samples;
    bool               limit_hit_queued;

    /* 3-zone smart pause-based background chunking (9-24s sentence pause, 24-32s aggressive breath, 32s cap). */
    size_t             committed_samples;
    size_t             last_chunk_check_samples;
    size_t             pending_split_sample;
    const char        *pending_split_reason;
    GString           *committed_text;
    char               last_sentence[200];
    bool               chunk_running;
    bool               chunk_queued;
    GThread           *chunk_worker;

    int64_t            last_activity_us;
    bool               model_unloaded_idle;

    atomic_bool        cancel_requested;
    atomic_bool        level_pending;
    atomic_int         level_lo_bits;
    atomic_int         level_hi_bits;
    atomic_int         level_db_bits;

    /* Live 5-band vocal Goertzel frame for Mascot HUD (computed ONLY when debug_mascot_hud != OFF!) */
    RosieMascotAudioFrame mascot_frame;
    int64_t               mascot_frame_us;

    /* Opt-in 0-VRAM active-window snapshot captured async on recording start (`[llm] screen_context`) */
    RosieScreenImage      screen_snap;
    GThread              *screen_worker;

    GThread           *worker;
    GThread           *preloader;
    GThread           *unload_worker; /* off-main-thread idle VRAM unload (joined on teardown) */

    /* Symmetrical Thin-Client mode (`[remote] enabled = true` -> 0 MB local VRAM!) */
    RosieRemoteClient *remote;
    bool               remote_recording;
    bool               recording_hushed;
    char               rem_host_bound[128];
    int                rem_port_bound;
    char               rem_token_bound[128];
    char               rem_pin_bound[65];
    RosieNetCodec      rem_codec_bound;
} GemmaAsrDaemon;

static GemmaAsrDaemon *g_local_daemon = NULL;

VoxAsrState vox_asr_parse_state(const char *s) {
    return vox_asr_common_parse_state(s);
}

static void daemon_set_state(GemmaAsrDaemon *d, VoxAsrState next) {
    g_mutex_lock(&d->lock);
    d->state = next;
    if (next == VOX_ASR_IDLE) {
        d->last_activity_us = g_get_monotonic_time();
    }
    g_mutex_unlock(&d->lock);
    vox_write_atomic(d->paths.state_file, vox_asr_common_state_to_str(next));
}

static gboolean deliver_audio_level_main(gpointer userdata) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    if (!d) return G_SOURCE_REMOVE;
    atomic_store(&d->level_pending, false);

    if (d->level_cb) {
        float lo = 0.0f, hi = 0.0f, db = -90.0f;
        vox_asr_common_load_level_bits(&d->level_lo_bits, &d->level_hi_bits, &d->level_db_bits, &lo, &hi, &db);
        d->level_cb(lo, hi, db, d->level_userdata);
    }
    return G_SOURCE_REMOVE;
}

static void gemma_stop_recording_local(GemmaAsrDaemon *d);
static gboolean on_chunk_trigger_main(gpointer userdata);

/* ---------- Remote Thin-Client Mode (0 MB Local VRAM over TLS 1.3 VWP1) ---------- */

static void write_remote_status_file(GemmaAsrDaemon *d) {
    if (!d || !d->paths.dir) return;
    g_autofree char *st_path = g_build_filename(d->paths.dir, "remote_status", NULL);
    if (!d->remote) {
        g_unlink(st_path);
        return;
    }
    RosieRemoteStatus rst;
    rosie_remote_get_status(d->remote, &rst);
    g_autofree char *body = g_strdup_printf(
        "connected=%d\nauth=%d\nrtt_ms=%.1f\ncodec=%s\ntls=%s\nmodel=%s\nerr=%s\n",
        rst.connected ? 1 : 0, rst.authenticated ? 1 : 0, rst.rtt_ms,
        rst.negotiated_codec == VWP_CODEC_OPUS ? "opus" : "pcm16",
        rst.tls_version, rst.server_model, rst.last_error
    );
    vox_write_atomic(st_path, body);
}

static void on_remote_state_cb(bool connected, const VwpHelloMsg *hello, double rtt_ms,
                               const char *err_msg, void *userdata) {
    (void)hello; (void)rtt_ms; (void)err_msg;
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    if (!d) return;
    write_remote_status_file(d);
    if (connected) {
        fprintf(stderr, "rosie: remote server connected (%s:%d)\n",
                d->rem_host_bound, d->rem_port_bound);
        fflush(stderr);
    }
}

static void on_remote_preview_cb(const VwpPreviewMsg *pm, void *userdata) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    if (!d || !pm || pm->word_count == 0) return;
    g_mutex_lock(&d->lock);
    bool hushed = d->recording_hushed;
    g_mutex_unlock(&d->lock);
    if (hushed) return;
    RosieStr js;
    rosie_str_init(&js, 256);
    rosie_str_append_char(&js, '[');
    for (uint16_t i = 0; i < pm->word_count; i++) {
        if (i > 0) rosie_str_append_char(&js, ',');
        double u = (double)pm->words[i].loudness / 255.0;
        char ubuf[16];
        g_ascii_formatd(ubuf, sizeof(ubuf), "%.2f", u);
        rosie_str_append(&js, "{\"t\":\"");
        rosie_json_append_escaped(&js, pm->words[i].text ? pm->words[i].text : "");
        rosie_str_append_fmt(&js, "\",\"a\":%s,\"p\":%s,\"b\":%s}", ubuf, ubuf, ubuf);
    }
    rosie_str_append_char(&js, ']');
    vox_write_atomic(d->paths.live_preview_json, js.data ? js.data : "[]");
    rosie_str_clear(&js);
}

static void on_remote_delta_cb(const char *partial_text, void *userdata) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    if (!d || !partial_text || !*partial_text) return;
    g_mutex_lock(&d->lock);
    bool hushed = d->recording_hushed;
    g_mutex_unlock(&d->lock);
    if (hushed) return;
    vox_write_atomic(d->paths.stream_text, partial_text);
}

static void on_remote_lang_cb(const char *lang, void *userdata) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    if (d && lang && *lang) {
        vox_write_atomic(d->paths.active_lang, lang);
    }
}

static void on_remote_final_cb(const VwpFinalMsg *fm, void *userdata) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    if (!d || !fm) return;

    g_unlink(d->paths.live_preview);
    g_unlink(d->paths.live_preview_json);
    g_unlink(d->paths.stream_text);
    g_unlink(d->paths.edit_selection);
    g_unlink(d->paths.auto_submit);

    if (!atomic_load(&d->cancel_requested)) {
        if (fm->action == ROSIE_PIPE_LANG_SWITCH && fm->next_lang[0]) {
            vox_write_atomic(d->paths.active_lang, fm->next_lang);
        } else if (fm->action == ROSIE_PIPE_SEND_ONLY) {
            vox_deliver_send_return();
        } else if (fm->action == ROSIE_PIPE_DELIVER) {
            g_mutex_lock(&d->lock);
            bool hushed = d->recording_hushed;
            g_mutex_unlock(&d->lock);
            if (!hushed) {
                VoxWindowContext wctx = {0};
                vox_compositor_query_active(&wctx);
                hushed = rosie_privacy_is_sensitive_window(wctx.app_class, wctx.title, NULL, 0u);
                vox_compositor_clear(&wctx);
            }
            const char *paste = (fm->paste_text && *fm->paste_text) ? fm->paste_text : fm->final_text;
            if (!hushed && fm->final_text && *fm->final_text) {
                vox_write_atomic(d->paths.last_text, fm->final_text);
                vox_history_append(&d->paths, &d->cfg, fm->final_text,
                                   fm->history_tag[0] ? fm->history_tag : "remote");
            } else if (hushed) {
                fprintf(stderr, "rosie-privacy: auto-hush active — skipping remote last_text/history write\n");
            }
            if (paste && *paste) {
                vox_compositor_set_submap("rosie_suppress");
                vox_deliver_paste_wayland(paste, d->cfg.asr_restore_clipboard, false);
                vox_compositor_reset_submap();
                if (fm->auto_submit) vox_deliver_send_return();
            } else if (fm->auto_submit) {
                vox_deliver_send_return();
            }
        }
    }
    daemon_set_state(d, VOX_ASR_IDLE);
}

static void on_remote_error_cb(uint16_t code, const char *message, void *userdata) {
    (void)code;
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    if (!d) return;
    fprintf(stderr, "rosie: remote server error: %s\n", message ? message : "");
    fflush(stderr);
    write_remote_status_file(d);
    daemon_set_state(d, VOX_ASR_IDLE);
}

static void sync_remote_client(GemmaAsrDaemon *d) {
    if (!d) return;
    if (!d->cfg.remote_enabled || !d->cfg.remote_host || !*d->cfg.remote_host) {
        if (d->remote) {
            rosie_remote_destroy(d->remote);
            d->remote = NULL;
            write_remote_status_file(d);
        }
        return;
    }

    /* Thin-client mode: guarantee 0 MB local VRAM! */
    rosie_gemma_unload();

    const char *host = d->cfg.remote_host;
    int port = d->cfg.remote_port > 0 ? d->cfg.remote_port : 7878;
    const char *tok = d->cfg.remote_token ? d->cfg.remote_token : "";
    const char *pin = d->cfg.remote_cert_pin ? d->cfg.remote_cert_pin : "";
    RosieNetCodec codec = d->cfg.remote_codec;

    if (d->remote &&
        strcmp(host, d->rem_host_bound) == 0 &&
        port == d->rem_port_bound &&
        strcmp(tok, d->rem_token_bound) == 0 &&
        strcmp(pin, d->rem_pin_bound) == 0 &&
        codec == d->rem_codec_bound) {
        return;
    }
    if (d->remote) {
        rosie_remote_destroy(d->remote);
        d->remote = NULL;
    }

    RosieRemoteParams p;
    memset(&p, 0, sizeof(p));
    rosie_strlcpy(p.host, host, sizeof(p.host));
    p.port = port;
    rosie_strlcpy(p.token, tok, sizeof(p.token));
    rosie_strlcpy(p.cert_pin, pin, sizeof(p.cert_pin));
    rosie_strlcpy(p.device_name, "rosie-linux", sizeof(p.device_name));
    p.codec_pref = codec;

    RosieRemoteCallbacks cbs = {
        .on_state     = on_remote_state_cb,
        .on_preview   = on_remote_preview_cb,
        .on_delta     = on_remote_delta_cb,
        .on_final     = on_remote_final_cb,
        .on_lang_sync = on_remote_lang_cb,
        .on_error     = on_remote_error_cb,
        .userdata     = d,
    };
    d->remote = rosie_remote_create(&p, &cbs);
    rosie_strlcpy(d->rem_host_bound, host, sizeof(d->rem_host_bound));
    d->rem_port_bound = port;
    rosie_strlcpy(d->rem_token_bound, tok, sizeof(d->rem_token_bound));
    rosie_strlcpy(d->rem_pin_bound, pin, sizeof(d->rem_pin_bound));
    d->rem_codec_bound = codec;
    write_remote_status_file(d);
}

static gboolean on_max_duration_reached_main(gpointer userdata) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    if (d) gemma_stop_recording_local(d);
    return G_SOURCE_REMOVE;
}

static gboolean on_chunk_send_stop_main(gpointer userdata) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    if (d) {
        vox_write_atomic(d->paths.auto_submit, "1");
        gemma_stop_recording_local(d);
    }
    return G_SOURCE_REMOVE;
}

static void on_gemma_pcm(const float *samples, size_t count, void *userdata) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    if (!d || !samples || count == 0) return;

    float lo = 0.0f, hi = 0.0f, rms = 0.0f, db = -90.0f;
    vox_asr_common_pcm_levels(samples, count, &lo, &hi, &rms, &db);
    (void)rms;

    g_mutex_lock(&d->lock);
    bool rem_rec        = d->remote_recording;
    bool rec_hushed     = d->recording_hushed;
    bool compute_mascot = (d->cfg.debug_mascot_hud != ROSIE_MASCOT_HUD_OFF);
    double audio_gain   = d->cfg.audio_gain;
    g_mutex_unlock(&d->lock);

    if (rem_rec && d->remote) {
        rosie_remote_feed_pcm(d->remote, samples, count);
    } else if (!rec_hushed && d->preview && vox_preview_backend()->feed_pcm) {
        vox_preview_backend()->feed_pcm(d->preview, samples, count);
    }

    if (d->level_cb) {
        vox_asr_common_store_level_bits(&d->level_lo_bits, &d->level_hi_bits, &d->level_db_bits, lo, hi, db);
        if (!atomic_exchange(&d->level_pending, true)) {
            g_idle_add_full(G_PRIORITY_DEFAULT, deliver_audio_level_main, d, NULL);
        }
    }

    /* Compute 5-band vocal Goertzel + brightness ONLY when Mascot HUD debug mode is enabled (0% overhead when off!). */
    RosieMascotAudioFrame maf;
    if (compute_mascot) {
        rosie_mascot_analyze_pcm(samples, count, VOX_AUDIO_SAMPLE_RATE, audio_gain, &maf);
    }

    bool hit_limit     = false;
    bool trigger_chunk = false;
    g_mutex_lock(&d->lock);
    if (compute_mascot) {
        d->mascot_frame    = maf;
        d->mascot_frame_us = g_get_monotonic_time();
    }
    if (d->state == VOX_ASR_RECORDING && !d->remote_recording) {
        vox_asr_common_append_pcm(&d->pcm, &d->pcm_len, &d->pcm_cap,
                                  d->max_samples, GEMMA_ASR_INIT_SECS, samples, count);
        if (!d->chunk_running && !d->chunk_queued &&
            d->pcm_len > d->committed_samples &&
            d->pcm_len >= d->last_chunk_check_samples + GEMMA_ASR_CHUNK_POLL_SAMPLES) {
            d->last_chunk_check_samples = d->pcm_len;
            RosieChunkDecision cdec = rosie_audio_chunker_check(
                d->pcm, d->pcm_len, d->committed_samples, VOX_AUDIO_SAMPLE_RATE, d->cfg.audio_noise_gate_db
            );
            if (cdec.should_split && cdec.split_sample > d->committed_samples) {
                d->pending_split_sample = cdec.split_sample;
                d->pending_split_reason = cdec.reason;
                d->chunk_queued         = true;
                trigger_chunk           = true;
            }
        }
        if (d->pcm_len >= d->max_samples && !d->limit_hit_queued) {
            d->limit_hit_queued = true;
            hit_limit = true;
        }
    }
    g_mutex_unlock(&d->lock);

    if (trigger_chunk) {
        g_idle_add_full(G_PRIORITY_DEFAULT, on_chunk_trigger_main, d, NULL);
    }
    if (hit_limit) {
        g_idle_add_full(G_PRIORITY_DEFAULT, on_max_duration_reached_main, d, NULL);
    }
}

static void on_gemma_stream_token(const char *partial_text, void *userdata) {
    const VoxPaths *paths = (const VoxPaths *)userdata;
    if (paths && partial_text && *partial_text) {
        vox_write_atomic(paths->stream_text, partial_text);
    }
}

/* Silent-tail speech gate: returns true ONLY if the uncommitted tail PCM actually contains
 * vocal energy above the noise gate (>= 80 ms of active 20 ms frames). Prevents Gemma 4 Audio
 * from echoing `prev_context` verbatim when the user sits silent after a sentence-pause chunk! */
static bool gemma_tail_has_speech(const float *pcm, size_t n, int sample_rate, double noise_gate_db) {
    if (!pcm || n == 0u || sample_rate <= 0) return false;
    const size_t hop = (size_t)(sample_rate / 50); /* 20 ms frames */
    if (hop == 0u) return false;
    const size_t nf = n / hop;
    if (nf < 4u) return false; /* < 80 ms total tail cannot contain a new spoken word */

    double eff_gate_db = (noise_gate_db >= -70.0 && noise_gate_db <= -10.0) ? noise_gate_db : -36.0;
    double thr = pow(10.0, eff_gate_db / 20.0) * 0.80; /* ~2 dB below HUD noise gate */
    if (thr < 0.0025) thr = 0.0025; /* -52 dBFS absolute floor */

    size_t active_frames = 0u;
    for (size_t f = 0u; f < nf; f++) {
        const float *fp = pcm + f * hop;
        double sum_sq = 0.0;
        for (size_t i = 0u; i < hop; i++) {
            double v = (double)fp[i];
            sum_sq += v * v;
        }
        double rms = sqrt(sum_sq / (double)hop);
        if (rms >= thr) {
            active_frames++;
            if (active_frames >= 4u) return true;
        }
    }
    return false;
}

typedef struct {
    const char *orig_start;
    char       *norm;
} GemmaNormWord;

static void gemma_free_norm_words(GemmaNormWord *words, size_t count) {
    if (!words) return;
    for (size_t i = 0u; i < count; i++) {
        g_free(words[i].norm);
    }
    g_free(words);
}

static void gemma_extract_norm_words(const char *s,
                                     GemmaNormWord **words_out,
                                     size_t *count_out,
                                     GString **flat_out) {
    *words_out = NULL;
    *count_out = 0u;
    if (flat_out) *flat_out = g_string_new("");
    if (!s || !*s) return;

    size_t cap = 16u;
    size_t cnt = 0u;
    GemmaNormWord *arr = g_new0(GemmaNormWord, cap);

    const char *p = s;
    while (*p) {
        while (*p) {
            gunichar ch = g_utf8_get_char(p);
            if (!g_unichar_isspace(ch)) break;
            p = g_utf8_next_char(p);
        }
        if (!*p) break;

        const char *tok_start = p;
        GString *wbuf = g_string_new("");
        while (*p) {
            gunichar ch = g_utf8_get_char(p);
            if (g_unichar_isspace(ch)) break;
            if (g_unichar_isalnum(ch)) {
                gunichar lo = g_unichar_tolower(ch);
                char u8[8];
                gint nbytes = g_unichar_to_utf8(lo, u8);
                if (nbytes > 0) {
                    g_string_append_len(wbuf, u8, nbytes);
                    if (flat_out && *flat_out) {
                        g_string_append_len(*flat_out, u8, nbytes);
                    }
                }
            }
            p = g_utf8_next_char(p);
        }
        if (wbuf->len > 0u) {
            if (cnt >= cap) {
                cap *= 2u;
                arr = g_renew(GemmaNormWord, arr, cap);
            }
            arr[cnt].orig_start = tok_start;
            arr[cnt].norm       = g_string_free(wbuf, FALSE);
            cnt++;
        } else {
            g_string_free(wbuf, TRUE);
        }
    }

    *words_out = arr;
    *count_out = cnt;
}

/* Post-decode echo deduplicator: strips any echoed copy of `prefix` (exact match, suffix of
 * `prefix`, or `prefix` / multi-word suffix of `prefix` followed by genuinely new words) from
 * `tail_text`. Returns a newly malloc'd string (caller frees with free()), or NULL if empty. */
static char *gemma_strip_prefix_echo(const char *prefix, const char *tail_text) {
    if (!tail_text || !*tail_text) return NULL;
    if (!prefix || !*prefix) return rosie_strdup(tail_text);

    GemmaNormWord *pw = NULL, *tw = NULL;
    size_t np = 0u, nt = 0u;
    GString *pflat = NULL, *tflat = NULL;
    gemma_extract_norm_words(prefix, &pw, &np, &pflat);
    gemma_extract_norm_words(tail_text, &tw, &nt, &tflat);

    char *result = NULL;
    if (nt == 0u || !tflat || tflat->len == 0u) {
        result = NULL;
    } else if (np == 0u || !pflat || pflat->len == 0u) {
        result = rosie_strdup(tail_text);
    } else {
        /* 1. Exact flat alphanumeric equality or flat suffix echo */
        bool whole_echo = false;
        if (strcmp(tflat->str, pflat->str) == 0) {
            whole_echo = true;
        } else if (tflat->len <= pflat->len &&
                   strcmp(pflat->str + (pflat->len - tflat->len), tflat->str) == 0 &&
                   (tflat->len >= 6u || nt == np)) {
            whole_echo = true;
        }

        if (!whole_echo) {
            /* 2. Word-aligned suffix(prefix) == prefix(tail) overlap check */
            size_t max_k = (np < nt) ? np : nt;
            size_t match_k = 0u;
            for (size_t k = max_k; k >= 1u; k--) {
                bool eq = true;
                for (size_t i = 0u; i < k; i++) {
                    if (strcmp(pw[np - k + i].norm, tw[i].norm) != 0) {
                        eq = false;
                        break;
                    }
                }
                if (eq) {
                    /* Strip when entire tail is a suffix of prefix, or tail starts with full prefix,
                     * or tail repeats a >= 2-word suffix of prefix. */
                    if (k == nt || k == np || k >= 2u) {
                        match_k = k;
                    }
                    break;
                }
            }

            if (match_k == nt) {
                result = NULL;
            } else if (match_k > 0u) {
                const char *rem = tw[match_k].orig_start;
                result = rosie_strdup(rem);
                if (result) {
                    rosie_str_trim_inplace(result);
                    if (!result[0]) {
                        free(result);
                        result = NULL;
                    }
                }
            } else if (tflat->len > pflat->len &&
                       strncmp(tflat->str, pflat->str, pflat->len) == 0) {
                /* 3. Flat-alphanumeric prefix match (handles spacing/punctuation splits like "file name" vs "filename") */
                size_t need = pflat->len;
                size_t seen = 0u;
                const char *p = tail_text;
                while (*p && seen < need) {
                    gunichar ch = g_utf8_get_char(p);
                    if (g_unichar_isalnum(ch)) {
                        gunichar lo = g_unichar_tolower(ch);
                        char u8[8];
                        gint nb = g_unichar_to_utf8(lo, u8);
                        if (nb > 0) seen += (size_t)nb;
                    }
                    p = g_utf8_next_char(p);
                }
                /* Advance past trailing punctuation / whitespace after the echoed prefix */
                while (*p) {
                    gunichar ch = g_utf8_get_char(p);
                    if (g_unichar_isalnum(ch)) break;
                    p = g_utf8_next_char(p);
                }
                if (*p) {
                    result = rosie_strdup(p);
                    if (result) {
                        rosie_str_trim_inplace(result);
                        if (!result[0]) {
                            free(result);
                            result = NULL;
                        }
                    }
                }
            } else {
                result = rosie_strdup(tail_text);
            }
        }
    }

    gemma_free_norm_words(pw, np);
    gemma_free_norm_words(tw, nt);
    if (pflat) g_string_free(pflat, TRUE);
    if (tflat) g_string_free(tflat, TRUE);
    return result;
}

typedef struct {
    GemmaAsrDaemon *daemon;
    float          *pcm;
    size_t          pcm_len;
    size_t          chunk_end;
    const char     *reason;
} ChunkJob;

static gpointer chunk_worker_thread(gpointer arg) {
    ChunkJob *job = (ChunkJob *)arg;
    GemmaAsrDaemon *d = job->daemon;

    VoxConfig cfg = {0};
    g_autofree char *cfg_path = vox_config_default_path();
    vox_config_load(&cfg, cfg_path, NULL, NULL);

    g_autofree char *lang = vox_active_language(&d->paths, &cfg);
    VoxWindowContext wctx = {0};
    if (cfg.app_aware) vox_compositor_query_active(&wctx);
    else               wctx.profile = "prose";

    char prev_ctx[192] = {0};
    g_mutex_lock(&d->lock);
    if (d->committed_text && d->committed_text->len > 0) {
        size_t l = d->committed_text->len;
        const char *tail_p = (l > 160) ? (d->committed_text->str + l - 160) : d->committed_text->str;
        g_strlcpy(prev_ctx, tail_p, sizeof(prev_ctx));
    }
    g_mutex_unlock(&d->lock);

    double enc_ms = 0.0, tot_ms = 0.0, polish_ms = 0.0;
    char *raw = rosie_pipeline_transcribe_audio_ex(
        &cfg, job->pcm, job->pcm_len, lang, wctx.profile, prev_ctx[0] ? prev_ctx : NULL,
        false, 384, &d->cancel_requested, NULL, NULL, &enc_ms, &tot_ms
    );

    char *text = NULL;
    bool chunk_send = false;
    if (raw && *raw && !atomic_load(&d->cancel_requested)) {
        int64_t pt0 = rosie_time_monotonic_us();
        text = rosie_pipeline_polish_chunk(
            &cfg, raw, wctx.profile, rosie_pipeline_gemma_llm_ops(), NULL, NULL, &chunk_send
        );
        polish_ms = (double)(rosie_time_monotonic_us() - pt0) / 1000.0;
    }
    free(raw);
    vox_compositor_clear(&wctx);

    bool trigger_send_stop = false;
    g_mutex_lock(&d->lock);
    if (!atomic_load(&d->cancel_requested) && (text && *text)) {
        if (d->committed_text && d->committed_text->len > 0) {
            char *dedup = gemma_strip_prefix_echo(d->committed_text->str, text);
            free(text);
            text = dedup;
        }
    }
    if (!atomic_load(&d->cancel_requested) && (text && *text)) {
        if (!d->committed_text) {
            d->committed_text = g_string_new(text);
        } else if (d->committed_text->len > 0) {
            char *stitched = rosie_join_transcript_chunks(d->committed_text->str, text);
            if (stitched) {
                g_string_assign(d->committed_text, stitched);
                free(stitched);
            }
        } else {
            g_string_append(d->committed_text, text);
        }
        d->committed_samples = job->chunk_end;
        fprintf(stderr, "rosie: gemma4 bg chunk [%s] done in %.0f+%.0f ms (enc=%.0f ms, chunk=%.1fs, committed=%.1fs%s)\n",
                job->reason ? job->reason : "pause", tot_ms, polish_ms, enc_ms,
                (double)job->pcm_len / (double)VOX_AUDIO_SAMPLE_RATE,
                (double)job->chunk_end / (double)VOX_AUDIO_SAMPLE_RATE,
                chunk_send ? ", SEND" : "");
        fflush(stderr);
        if (chunk_send && d->state == VOX_ASR_RECORDING) {
            trigger_send_stop = true;
        }
    } else if (!atomic_load(&d->cancel_requested)) {
        d->committed_samples = job->chunk_end;
        if (chunk_send && d->state == VOX_ASR_RECORDING) {
            fprintf(stderr, "rosie: gemma4 bg chunk [%s] detected standalone SEND (%.0f ms)\n",
                    job->reason ? job->reason : "pause", tot_ms);
            fflush(stderr);
            trigger_send_stop = true;
        }
    }
    d->chunk_running = false;
    g_mutex_unlock(&d->lock);

    if (trigger_send_stop) {
        g_idle_add_full(G_PRIORITY_DEFAULT, on_chunk_send_stop_main, d, NULL);
    }

    free(text);
    vox_config_clear(&cfg);
    g_free(job->pcm);
    g_free(job);
    return NULL;
}

static gboolean on_chunk_trigger_main(gpointer userdata) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    if (!d) return G_SOURCE_REMOVE;

    ChunkJob *job = NULL;
    g_mutex_lock(&d->lock);
    d->chunk_queued = false;
    if (d->state == VOX_ASR_RECORDING && !d->chunk_running) {
        size_t cut = d->pending_split_sample;
        if (cut > d->pcm_len) cut = d->pcm_len;
        if (cut > d->committed_samples) {
            size_t n = cut - d->committed_samples;
            job = g_new0(ChunkJob, 1);
            job->daemon    = d;
            job->pcm       = g_memdup2(d->pcm + d->committed_samples, n * sizeof(float));
            job->pcm_len   = n;
            job->chunk_end = cut;
            job->reason    = d->pending_split_reason;
            d->chunk_running = true;
        }
    }
    GThread *old_cw = NULL;
    if (job && d->chunk_worker) {
        old_cw = d->chunk_worker;
        d->chunk_worker = NULL;
    }
    g_mutex_unlock(&d->lock);

    if (old_cw) g_thread_join(old_cw);
    if (job) {
        d->chunk_worker = g_thread_new("rosie-gemma-chunk", chunk_worker_thread, job);
    }
    return G_SOURCE_REMOVE;
}

typedef struct {
    GemmaAsrDaemon  *daemon;
    float           *pcm;
    size_t           pcm_len;
    size_t           tail_start;
    RosieScreenImage screen_img;
} TranscribeJob;

static gpointer screen_capture_thread(gpointer arg) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)arg;
    char hush_reason[64] = "";
    if (vox_asr_common_check_auto_hush(hush_reason, sizeof(hush_reason)) ||
        vox_asr_common_is_incognito(&d->paths)) {
        fprintf(stderr, "rosie-privacy: auto-hush active (%s) — skipping screen context capture\n",
                hush_reason[0] ? hush_reason : "sensitive window");
        return NULL;
    }

    RosieScreenImage img = {0};
    if (rosie_screen_backend()->capture_active_window(448, &img)) {
        /* Post-capture TOCTOU re-check (PV-15): discard capture if focus moved to sensitive window. */
        if (vox_asr_common_check_auto_hush(NULL, 0u) || vox_asr_common_is_incognito(&d->paths)) {
            rosie_screen_image_clear(&img);
            return NULL;
        }
        g_mutex_lock(&d->lock);
        rosie_screen_image_clear(&d->screen_snap);
        d->screen_snap = img;
        g_mutex_unlock(&d->lock);
    }
    return NULL;
}

static gpointer transcribe_worker_thread(gpointer arg) {
    TranscribeJob *job = (TranscribeJob *)arg;
    GemmaAsrDaemon *d  = job->daemon;

    /* Wait for any in-flight background chunk or async screen capture first. */
    g_mutex_lock(&d->lock);
    GThread *cw = d->chunk_worker;
    d->chunk_worker = NULL;
    GThread *sw = d->screen_worker;
    d->screen_worker = NULL;
    g_mutex_unlock(&d->lock);
    if (cw) {
        g_thread_join(cw);
        g_mutex_lock(&d->lock);
        job->tail_start = d->committed_samples;
        g_mutex_unlock(&d->lock);
    }
    if (sw) {
        g_thread_join(sw);
    }
    g_mutex_lock(&d->lock);
    job->screen_img = d->screen_snap;
    memset(&d->screen_snap, 0, sizeof(d->screen_snap));
    g_mutex_unlock(&d->lock);

    VoxConfig cfg = {0};
    g_autofree char *cfg_path = vox_config_default_path();
    vox_config_load(&cfg, cfg_path, NULL, NULL);

    g_autofree char *lang = vox_active_language(&d->paths, &cfg);

    /* Check Voice Edit & One-Pass Speech-to-Translate runtime flags. */
    bool is_voice_edit = g_file_test(d->paths.edit_selection, G_FILE_TEST_EXISTS);
    bool is_translate  = !is_voice_edit && g_file_test(d->paths.translate_mode, G_FILE_TEST_EXISTS);

    VoxWindowContext wctx = {0};
    vox_compositor_query_active(&wctx);
    if (!cfg.app_aware) {
        wctx.profile = "prose";
    }
    const RosieAppRule *app_rule = rosie_config_match_app_rule(&cfg, wctx.app_class, wctx.title);
    const char *eff_lang = (app_rule && app_rule->language && *app_rule->language) ? app_rule->language : lang;
    const char *translate_tgt = is_translate ? rosie_config_resolve_translate_target(&cfg, eff_lang) : NULL;

    /* Grab already-polished background chunks first so we can pass tail continuity context! */
    g_mutex_lock(&d->lock);
    bool rec_hushed = d->recording_hushed;
    char *prefix = d->committed_text ? g_string_free(d->committed_text, FALSE) : NULL;
    d->committed_text    = NULL;
    d->committed_samples = 0;
    g_mutex_unlock(&d->lock);

    bool hushed = rec_hushed || rosie_privacy_is_sensitive_window(wctx.app_class, wctx.title, NULL, 0u);

    const char *prev_ctx = NULL;
    if (prefix && *prefix) {
        size_t pl = strlen(prefix);
        prev_ctx = (pl > 160) ? (prefix + pl - 160) : prefix;
    }

    double enc_ms = 0.0, tot_ms = 0.0, polish_ms = 0.0;
    size_t tail_len = (job->pcm && job->pcm_len > job->tail_start) ? (job->pcm_len - job->tail_start) : 0;
    bool has_bg_prefix = (prefix != NULL && *prefix != '\0');
    bool decode_tail = (tail_len > 0u);
    if (decode_tail && has_bg_prefix && !is_voice_edit) {
        decode_tail = gemma_tail_has_speech(job->pcm + job->tail_start, tail_len,
                                            VOX_AUDIO_SAMPLE_RATE, cfg.audio_noise_gate_db);
    }
    RosieAudioTranscribeOpts topts = {
        .lang             = eff_lang,
        .app_profile      = wctx.profile,
        .window_title     = wctx.title,
        .prev_context     = prev_ctx,
        .tone_hint        = app_rule ? app_rule->tone : NULL,
        .translate_target = translate_tgt,
        .screen_img       = (!hushed && !is_voice_edit && !is_translate && job->screen_img.rgb) ? &job->screen_img : NULL,
        .is_voice_edit    = is_voice_edit,
        .max_tokens       = 512,
    };
    char *tail_text = decode_tail
        ? rosie_pipeline_transcribe_audio_opts(
            &cfg,
            job->pcm + job->tail_start,
            tail_len,
            &topts,
            &d->cancel_requested,
            (is_voice_edit || hushed) ? NULL : on_gemma_stream_token,
            (is_voice_edit || hushed) ? NULL : &d->paths,
            &enc_ms,
            &tot_ms
        )
        : NULL;
    rosie_screen_image_clear(&job->screen_img);
    if (has_bg_prefix && tail_text && *tail_text && !is_voice_edit) {
        char *dedup = gemma_strip_prefix_echo(prefix, tail_text);
        free(tail_text);
        tail_text = dedup;
    }
    bool tail_ran = (tail_text != NULL && *tail_text != '\0');

    /* If background chunks already ran, they are ALREADY polished! Polish ONLY the short tail here
     * so end-of-session latency stays constant (~250-400 ms) even after a 3-minute monologue!
     */
    bool tail_send = false;
    if (has_bg_prefix && tail_ran && !is_voice_edit && !atomic_load(&d->cancel_requested)) {
        int64_t pt0 = rosie_time_monotonic_us();
        char *tp = rosie_pipeline_polish_chunk(
            &cfg, tail_text, wctx.profile, rosie_pipeline_gemma_llm_ops(),
            hushed ? NULL : on_gemma_stream_token,
            hushed ? NULL : &d->paths, &tail_send
        );
        polish_ms = (double)(rosie_time_monotonic_us() - pt0) / 1000.0;
        free(tail_text);
        tail_text = tp;
        if (tail_text && *tail_text) {
            char *dedup2 = gemma_strip_prefix_echo(prefix, tail_text);
            free(tail_text);
            tail_text = dedup2;
        }
    }
    vox_compositor_clear(&wctx);

    g_autofree char *combined = NULL;
    if (has_bg_prefix && tail_text && *tail_text) {
        char *stitched = rosie_join_transcript_chunks(prefix, tail_text);
        combined = stitched ? g_strdup(stitched) : g_strdup_printf("%s %s", prefix, tail_text);
        free(stitched);
    } else if (has_bg_prefix) {
        combined = g_strdup(prefix);
    } else if (tail_text && *tail_text) {
        combined = g_strdup(tail_text);
    }
    g_free(prefix);
    free(tail_text);

    if (combined && *combined) {
        if (tail_ran) {
            RosieGemmaLastStats gs;
            rosie_gemma_get_last_stats(&gs);
            double tps = (gs.decode_ms > 0.1) ? ((double)gs.gen_tokens * 1000.0 / gs.decode_ms) : 0.0;
            double acc = (gs.spec_drafted > 0) ? (100.0 * (double)gs.spec_accepted / (double)gs.spec_drafted) : 0.0;
            fprintf(stderr, "rosie: gemma4 done in %.0f+%.0f ms (enc=%.0f ms, dec=%.0f ms @ %.1f tok/s, spec=%.0f%%, pfx=%zu, lang=%s, tail=%.1fs, bg=%d, chars=%zu)\n",
                    tot_ms, polish_ms, enc_ms, gs.decode_ms, tps, acc, gs.prefix_cached_tokens,
                    (lang && *lang) ? lang : "auto",
                    (double)tail_len / (double)VOX_AUDIO_SAMPLE_RATE,
                    has_bg_prefix ? 1 : 0,
                    strlen(combined));
        } else {
            fprintf(stderr, "rosie: gemma4 done in 0 ms (all speech already committed & polished in background, tail_sil=%.1fs, chars=%zu)\n",
                    (double)tail_len / (double)VOX_AUDIO_SAMPLE_RATE,
                    strlen(combined));
        }
        fflush(stderr);
        if (!is_voice_edit && !hushed) {
            size_t cl = strlen(combined);
            const char *tail_p = (cl > 180) ? (combined + cl - 180) : combined;
            g_mutex_lock(&d->lock);
            g_strlcpy(d->last_sentence, tail_p, sizeof(d->last_sentence));
            g_mutex_unlock(&d->lock);
        }
    }

    /* C-07: NEVER learn/adapt owner voiceprint or mutate speakers.json during Auto-Hush or incognito! */
    bool incognito = vox_asr_common_is_incognito(&d->paths);
    bool should_learn_owner = (!atomic_load(&d->cancel_requested) &&
                               !hushed && !incognito &&
                               combined && *combined &&
                               job->pcm && job->pcm_len >= (size_t)(VOX_AUDIO_SAMPLE_RATE * 2));

    if (!atomic_load(&d->cancel_requested)) {
        if (tail_send) {
            vox_write_atomic(d->paths.auto_submit, "1");
        }
        bool auto_submit = false;
        g_autofree char *paste_text = vox_deliver_process_transcript_ex(
            &cfg, &d->paths, combined, has_bg_prefix && !is_voice_edit, &auto_submit
        );
        if (tail_send) auto_submit = true;
        if (!atomic_load(&d->cancel_requested)) {
            if (auto_submit) {
                fprintf(stderr, "rosie: auto-submit armed (paste=%d, chars=%zu)\n",
                        (paste_text && *paste_text) ? 1 : 0,
                        paste_text ? strlen(paste_text) : 0);
                fflush(stderr);
            }
            if (paste_text && *paste_text) {
                vox_compositor_set_submap("rosie_suppress");
                vox_deliver_paste_wayland(paste_text, cfg.asr_restore_clipboard, false);
                vox_compositor_reset_submap();
                if (auto_submit) {
                    vox_deliver_send_return();
                }
            } else if (auto_submit) {
                vox_deliver_send_return();
            }
        }
    } else {
        vox_asr_common_unlink_ephemeral(&d->paths, true);
    }

    /* Post-delivery owner voiceprint hook: runs AFTER text is pasted (0 ms dictation latency!) */
    if (should_learn_owner) {
        g_mutex_lock(&d->lock);
        VoxAsrAudioDoneCb done_cb = d->audio_done_cb;
        void             *done_ud = d->audio_done_userdata;
        g_mutex_unlock(&d->lock);
        if (done_cb) {
            done_cb(job->pcm, job->pcm_len, done_ud);
        }
    }

    g_free(job->pcm);
    g_free(job);

    vox_config_clear(&cfg);
    daemon_set_state(d, VOX_ASR_IDLE);
    return NULL;
}

static bool gemma_start_recording_local(GemmaAsrDaemon *d) {
    if (!d) return false;
    g_mutex_lock(&d->lock);
    if (d->state != VOX_ASR_IDLE) {
        g_mutex_unlock(&d->lock);
        return false;
    }
    if (d->worker) {
        GThread *old = d->worker;
        d->worker = NULL;
        g_mutex_unlock(&d->lock);
        g_thread_join(old);
        g_mutex_lock(&d->lock);
        if (d->state != VOX_ASR_IDLE) {
            g_mutex_unlock(&d->lock);
            return false;
        }
    }

    g_clear_pointer(&d->pcm, g_free);
    d->pcm_cap             = (size_t)(VOX_AUDIO_SAMPLE_RATE * GEMMA_ASR_INIT_SECS);
    d->pcm                 = g_new0(float, d->pcm_cap);
    d->pcm_len                  = 0;
    d->committed_samples        = 0;
    d->last_chunk_check_samples = 0;
    d->pending_split_sample     = 0;
    d->pending_split_reason     = NULL;
    if (d->committed_text) {
        g_string_free(d->committed_text, TRUE);
        d->committed_text = NULL;
    }
    d->chunk_running       = false;
    d->chunk_queued        = false;
    d->max_samples         = (size_t)d->cfg.asr_max_duration_secs * (size_t)VOX_AUDIO_SAMPLE_RATE;
    d->limit_hit_queued    = false;
    d->model_unloaded_idle = false;
    d->last_activity_us    = g_get_monotonic_time();
    d->state               = VOX_ASR_RECORDING;
    d->remote_recording    = false;
    atomic_store(&d->cancel_requested, false);
    bool want_remote = d->cfg.remote_enabled && d->remote != NULL;
    g_mutex_unlock(&d->lock);

    /* Check Auto-Hush & incognito on recording start before spawning preview / remote / screen capture. */
    char hush_reason[64] = "";
    bool is_hushed    = vox_asr_common_check_auto_hush(hush_reason, sizeof(hush_reason));
    bool is_incognito = vox_asr_common_is_incognito(&d->paths);
    if (is_hushed || is_incognito) {
        fprintf(stderr, "rosie-privacy: auto-hush/incognito active on recording start (%s) — suppressing live preview/stream/history\n",
                hush_reason[0] ? hush_reason : (is_incognito ? "incognito" : "sensitive window"));
        vox_asr_common_unlink_ephemeral(&d->paths, is_hushed);
    }

    g_mutex_lock(&d->lock);
    d->recording_hushed = is_hushed || is_incognito;
    g_mutex_unlock(&d->lock);

    if (want_remote) {
        g_autofree char *lang = vox_active_language(&d->paths, &d->cfg);
        g_autofree char *edit_sel = (is_hushed || is_incognito) ? NULL : vox_read_trimmed(d->paths.edit_selection);
        VoxWindowContext wctx = {0};
        if (d->cfg.app_aware) vox_compositor_query_active(&wctx);
        else wctx.profile = "prose";

        RosieRemoteSessionOpts ropts = {
            .cleanup_mode     = d->cfg.cleanup_mode,
            .preview_enabled  = !(is_hushed || is_incognito) && d->cfg.preview_enabled,
            .commands_enabled = d->cfg.commands_enabled,
            .trailing_space   = d->cfg.asr_trailing_space,
            .trailing_send    = d->cfg.commands_trailing_send,
            .submit_armed     = g_file_test(d->paths.auto_submit, G_FILE_TEST_EXISTS),
            .incognito        = is_hushed || is_incognito,
            .lang             = lang,
            .app_profile      = wctx.profile,
            .edit_selection   = edit_sel,
        };
        uint32_t rseq = rosie_remote_start_session(d->remote, &ropts);
        vox_compositor_clear(&wctx);
        if (rseq > 0) {
            g_mutex_lock(&d->lock);
            d->remote_recording = true;
            g_mutex_unlock(&d->lock);
        } else if (!d->cfg.remote_auto_fallback) {
            g_mutex_lock(&d->lock);
            g_clear_pointer(&d->pcm, g_free);
            d->pcm_len = d->pcm_cap = 0;
            d->state = VOX_ASR_IDLE;
            g_mutex_unlock(&d->lock);
            return false;
        }
    }

    if (!d->remote_recording && !is_hushed && d->preview && d->cfg.preview_enabled && vox_preview_backend()->start_external) {
        vox_preview_backend()->start_external(d->preview, &d->cfg, &d->paths);
    }

    /* Opt-in 0-VRAM active-window vision spelling: capture asynchronously right on recording start! */
    if (!d->remote_recording && !is_hushed && d->cfg.llm_screen_context &&
        !g_file_test(d->paths.edit_selection, G_FILE_TEST_EXISTS)) {
        g_mutex_lock(&d->lock);
        GThread *old_sw = d->screen_worker;
        d->screen_worker = NULL;
        rosie_screen_image_clear(&d->screen_snap);
        g_mutex_unlock(&d->lock);
        if (old_sw) g_thread_join(old_sw);
        d->screen_worker = g_thread_new("rosie-screen-ctx", screen_capture_thread, d);
    }

    d->audio = vox_audio_backend()->start(on_gemma_pcm, d);
    if (!d->audio) {
        if (d->preview) vox_preview_backend()->stop(d->preview);
        g_mutex_lock(&d->lock);
        g_clear_pointer(&d->pcm, g_free);
        d->pcm_len = d->pcm_cap = 0;
        d->state = VOX_ASR_IDLE;
        g_mutex_unlock(&d->lock);
        return false;
    }

    vox_compositor_set_submap("rosie_recording");
    vox_write_atomic(d->paths.state_file, "recording");
    return true;
}

static void gemma_stop_recording_local(GemmaAsrDaemon *d) {
    if (!d) return;
    g_mutex_lock(&d->lock);
    if (d->state != VOX_ASR_RECORDING) {
        g_mutex_unlock(&d->lock);
        return;
    }
    VoxAudioStream *aud = d->audio;
    d->audio = NULL;
    bool was_remote = d->remote_recording;
    d->remote_recording = false;
    g_mutex_unlock(&d->lock);

    if (was_remote) {
        if (aud) vox_audio_backend()->stop(aud);
        vox_compositor_reset_submap();
        bool submit_armed = g_file_test(d->paths.auto_submit, G_FILE_TEST_EXISTS);
        bool is_paused    = vox_is_paused(&d->paths);
        g_mutex_lock(&d->lock);
        d->state = VOX_ASR_TRANSCRIBING;
        g_mutex_unlock(&d->lock);
        vox_write_atomic(d->paths.state_file, "transcribing");
        if (!d->remote || !rosie_remote_stop_session(d->remote, submit_armed, is_paused)) {
            daemon_set_state(d, VOX_ASR_IDLE);
        }
        return;
    }

    /* Preempt preview IMMEDIATELY (< 8 ms) before joining preview thread! */
    rosie_gemma_set_preempt_preview(true);
    if (aud) vox_audio_backend()->stop(aud);
    if (d->preview) vox_preview_backend()->stop(d->preview);
    rosie_gemma_set_preempt_preview(false);
    vox_compositor_reset_submap();

    TranscribeJob *job = g_new0(TranscribeJob, 1);
    job->daemon = d;

    g_mutex_lock(&d->lock);
    job->pcm        = d->pcm;
    job->pcm_len    = d->pcm_len;
    job->tail_start = d->committed_samples;
    d->pcm          = NULL;
    d->pcm_len      = 0;
    d->pcm_cap      = 0;
    d->state        = VOX_ASR_TRANSCRIBING;
    g_mutex_unlock(&d->lock);

    vox_write_atomic(d->paths.state_file, "transcribing");
    d->worker = g_thread_new("rosie-gemma-asr", transcribe_worker_thread, job);
}

static void gemma_cancel_recording_local(GemmaAsrDaemon *d) {
    if (!d) return;
    atomic_store(&d->cancel_requested, true);
    rosie_gemma_set_preempt_preview(true);

    g_mutex_lock(&d->lock);
    VoxAudioStream *aud = d->audio;
    d->audio = NULL;
    VoxAsrState prev = d->state;
    bool was_remote = d->remote_recording;
    d->remote_recording = false;
    g_mutex_unlock(&d->lock);

    if (was_remote && d->remote) {
        rosie_remote_cancel_session(d->remote);
    }

    if (aud) vox_audio_backend()->stop(aud);
    if (d->preview) vox_preview_backend()->stop(d->preview);
    rosie_gemma_set_preempt_preview(false);
    vox_compositor_reset_submap();

    if (prev == VOX_ASR_RECORDING) {
        g_mutex_lock(&d->lock);
        GThread *cw = d->chunk_worker;
        d->chunk_worker = NULL;
        g_clear_pointer(&d->pcm, g_free);
        d->pcm_len = d->pcm_cap = 0;
        d->committed_samples = 0;
        if (d->committed_text) {
            g_string_free(d->committed_text, TRUE);
            d->committed_text = NULL;
        }
        d->state = VOX_ASR_IDLE;
        d->last_activity_us = g_get_monotonic_time();
        g_mutex_unlock(&d->lock);
        if (cw) g_thread_join(cw);
        vox_asr_common_unlink_ephemeral(&d->paths, true);
        vox_write_atomic(d->paths.state_file, "idle");
    }
}

static void gemma_toggle_recording_local(GemmaAsrDaemon *d) {
    if (!d) return;
    g_mutex_lock(&d->lock);
    VoxAsrState st = d->state;
    g_mutex_unlock(&d->lock);

    if (st == VOX_ASR_RECORDING) {
        gemma_stop_recording_local(d);
    } else if (st == VOX_ASR_IDLE) {
        gemma_start_recording_local(d);
    }
}

static void ctl_on_start(void *ctx)  { (void)gemma_start_recording_local((GemmaAsrDaemon *)ctx); }
static void ctl_on_stop(void *ctx)   { gemma_stop_recording_local((GemmaAsrDaemon *)ctx); }
static void ctl_on_toggle(void *ctx) { gemma_toggle_recording_local((GemmaAsrDaemon *)ctx); }
static void ctl_on_cancel(void *ctx) { gemma_cancel_recording_local((GemmaAsrDaemon *)ctx); }

static gboolean on_ctl_socket_accept(GIOChannel *src, GIOCondition cond, gpointer userdata) {
    (void)src;
    if (cond & (G_IO_ERR | G_IO_HUP | G_IO_NVAL)) return G_SOURCE_REMOVE;
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    static const VoxAsrCtlOps kOps = {
        .on_start  = ctl_on_start,
        .on_stop   = ctl_on_stop,
        .on_toggle = ctl_on_toggle,
        .on_cancel = ctl_on_cancel,
    };
    vox_asr_common_accept_ctl(d->srv_fd, &kOps, d);
    return G_SOURCE_CONTINUE;
}

static gpointer preloader_thread(gpointer arg) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)arg;
    if (!d) return NULL;
    VoxConfig snap = {0};
    g_mutex_lock(&d->lock);
    vox_config_clone(&snap, &d->cfg);
    g_mutex_unlock(&d->lock);
    if (!snap.remote_enabled && !snap.asr_on_demand_loading && !snap.llm_on_demand_loading) {
        if (rosie_gemma_preload(&snap, true)) {
            fprintf(stderr, "rosie: unified Gemma 4 Audio preloaded (%s, gpu=%s)\n",
                    snap.llm_model ? snap.llm_model : "gemma4:e4b",
                    snap.llm_use_gpu ? "on" : "off");
            fflush(stderr);
        }
    }
    vox_config_clear(&snap);
    return NULL;
}

static gpointer idle_unload_thread(gpointer arg) {
    (void)arg;
    rosie_gemma_unload();
    fprintf(stderr, "rosie: idle VRAM auto-unload freed unified Gemma 4 Audio model\n");
    return NULL;
}

static gboolean on_idle_unload_tick(gpointer userdata) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)userdata;
    if (!d) return G_SOURCE_REMOVE;

    int64_t now = g_get_monotonic_time();
    bool do_unload = false;
    GThread *old_uw = NULL;

    g_mutex_lock(&d->lock);
    int limit_s = d->cfg.asr_idle_unload_secs > 0 ? d->cfg.asr_idle_unload_secs : d->cfg.llm_idle_unload_secs;
    if (limit_s > 0 && d->state == VOX_ASR_IDLE && d->last_activity_us > 0 && !d->model_unloaded_idle) {
        if ((now - d->last_activity_us) / 1000000LL >= limit_s) {
            d->model_unloaded_idle = true;
            do_unload = true;
            old_uw = d->unload_worker;
            d->unload_worker = NULL;
        }
    }
    g_mutex_unlock(&d->lock);

    if (old_uw) g_thread_join(old_uw);
    if (do_unload) {
        /* Offload multi-second VRAM teardown off the GTK main thread (joined in daemon_stop). */
        d->unload_worker = g_thread_new("rosie-gemma-unload", idle_unload_thread, NULL);
    }
    return G_SOURCE_CONTINUE;
}

static void sync_idle_unload_timer(GemmaAsrDaemon *d) {
    bool need = (d->cfg.asr_idle_unload_secs > 0 || d->cfg.llm_idle_unload_secs > 0);
    if (need && !d->idle_timer_id) {
        d->idle_timer_id = g_timeout_add_seconds(10, on_idle_unload_tick, d);
    } else if (!need && d->idle_timer_id) {
        g_source_remove(d->idle_timer_id);
        d->idle_timer_id = 0;
    }
}

static void *gemma_daemon_start(
    const VoxConfig   *cfg,
    const VoxPaths    *paths,
    VoxPreviewEngine  *preview,
    VoxAsrAudioLevelCb level_cb,
    void              *level_userdata
) {
    GemmaAsrDaemon *d = g_new0(GemmaAsrDaemon, 1);
    g_mutex_init(&d->lock);
    vox_paths_init(&d->paths);
    (void)paths;
    vox_asr_common_clone_config(&d->cfg, cfg);
    d->preview          = preview;
    d->level_cb         = level_cb;
    d->level_userdata   = level_userdata;
    d->state            = VOX_ASR_IDLE;
    d->srv_fd           = -1;
    d->last_activity_us = g_get_monotonic_time();

    vox_asr_common_open_ctl_socket(d->paths.ctl_sock, on_ctl_socket_accept, d,
                                   &d->srv_fd, &d->srv_chan, &d->srv_watch_id);

    vox_write_atomic(d->paths.state_file, "idle");
    g_local_daemon = d;
    sync_idle_unload_timer(d);
    sync_remote_client(d);

    if (!d->cfg.remote_enabled && !d->cfg.asr_on_demand_loading && !d->cfg.llm_on_demand_loading) {
        d->preloader = g_thread_new("rosie-gemma-preload", preloader_thread, d);
    }
    return d;
}

static void gemma_daemon_reload(void *handle, const VoxConfig *cfg) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)handle;
    if (!d || !cfg) return;
    VoxConfig next = {0};
    vox_asr_common_clone_config(&next, cfg);
    g_mutex_lock(&d->lock);
    VoxConfig old = d->cfg;
    d->cfg = next;
    g_mutex_unlock(&d->lock);
    vox_config_clear(&old);
    sync_idle_unload_timer(d);
    sync_remote_client(d);
}

static void gemma_daemon_stop(void *handle) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)handle;
    if (!d) return;
    g_local_daemon = NULL;

    if (d->idle_timer_id) {
        g_source_remove(d->idle_timer_id);
        d->idle_timer_id = 0;
    }

    gemma_cancel_recording_local(d);
    if (d->remote) {
        rosie_remote_destroy(d->remote);
        d->remote = NULL;
        write_remote_status_file(d);
    }

    vox_asr_common_close_ctl_socket(d->paths.ctl_sock, &d->srv_chan, &d->srv_watch_id);

    if (d->preloader) {
        g_thread_join(d->preloader);
        d->preloader = NULL;
    }
    if (d->unload_worker) {
        g_thread_join(d->unload_worker);
        d->unload_worker = NULL;
    }
    if (d->chunk_worker) {
        g_thread_join(d->chunk_worker);
        d->chunk_worker = NULL;
    }
    if (d->screen_worker) {
        g_thread_join(d->screen_worker);
        d->screen_worker = NULL;
    }
    rosie_screen_image_clear(&d->screen_snap);
    if (d->worker) {
        g_thread_join(d->worker);
        d->worker = NULL;
    }
    if (d->committed_text) {
        g_string_free(d->committed_text, TRUE);
        d->committed_text = NULL;
    }

    rosie_gemma_unload();
    g_clear_pointer(&d->pcm, g_free);
    vox_config_clear(&d->cfg);
    vox_paths_clear(&d->paths);
    g_mutex_clear(&d->lock);
    g_free(d);
}

/* ---- Control-socket IPC client for CLI processes (`rosie toggle`, `rosie cancel`, etc.) ---- */
static bool send_ctl_cmd(const char *cmd) {
    return vox_asr_common_send_ctl_cmd(cmd);
}

static VoxAsrState gemma_get_state(const VoxPaths *paths) {
    if (g_local_daemon) {
        g_mutex_lock(&g_local_daemon->lock);
        VoxAsrState st = g_local_daemon->state;
        g_mutex_unlock(&g_local_daemon->lock);
        return st;
    }
    if (!paths) return VOX_ASR_IDLE;
    g_autofree char *raw = vox_read_trimmed(paths->state_file);
    return vox_asr_parse_state(raw);
}

static bool gemma_start_recording(void) {
    if (g_local_daemon) return gemma_start_recording_local(g_local_daemon);
    return send_ctl_cmd("start");
}

static bool gemma_stop_recording(void) {
    if (g_local_daemon) { gemma_stop_recording_local(g_local_daemon); return true; }
    return send_ctl_cmd("stop");
}

static bool gemma_toggle_recording(void) {
    if (g_local_daemon) { gemma_toggle_recording_local(g_local_daemon); return true; }
    return send_ctl_cmd("toggle");
}

static bool gemma_cancel_recording(void) {
    if (g_local_daemon) { gemma_cancel_recording_local(g_local_daemon); return true; }
    return send_ctl_cmd("cancel");
}

static int gemma_max_duration_secs(void) {
    if (g_local_daemon) return g_local_daemon->cfg.asr_max_duration_secs;
    VoxConfig cfg = {0};
    g_autofree char *cfg_path = vox_config_default_path();
    vox_config_load(&cfg, cfg_path, NULL, NULL);
    int secs = cfg.asr_max_duration_secs;
    vox_config_clear(&cfg);
    return secs;
}

static bool gemma_set_language(const VoxPaths *paths, const char *lang) {
    if (!paths || !lang || !*lang) return false;
    if (g_local_daemon && g_local_daemon->cfg.remote_enabled && g_local_daemon->remote) {
        rosie_remote_lang_op(g_local_daemon->remote, VWP_LANG_SET, lang);
    }
    return vox_write_atomic(paths->active_lang, lang);
}

static bool gemma_check_health(char *detail_out, size_t detail_cap) {
    VoxConfig cfg = {0};
    g_autofree char *cfg_path = vox_config_default_path();
    vox_config_load(&cfg, cfg_path, NULL, NULL);
    bool ok = rosie_gemma_audio_available(&cfg, detail_out, detail_cap);
    vox_config_clear(&cfg);
    return ok;
}

static bool gemma_daemon_get_mascot_audio(void *handle, RosieMascotAudioFrame *out) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)handle;
    if (!d || !out) return false;
    g_mutex_lock(&d->lock);
    int64_t age = g_get_monotonic_time() - d->mascot_frame_us;
    bool fresh = (d->mascot_frame_us > 0 && age < 140000);
    if (fresh) *out = d->mascot_frame;
    g_mutex_unlock(&d->lock);
    return fresh;
}

static void gemma_daemon_set_audio_done_cb(void *handle, VoxAsrAudioDoneCb cb, void *userdata) {
    GemmaAsrDaemon *d = (GemmaAsrDaemon *)handle;
    if (!d) return;
    g_mutex_lock(&d->lock);
    d->audio_done_cb       = cb;
    d->audio_done_userdata = userdata;
    g_mutex_unlock(&d->lock);
}

static const VoxAsrBackend kGemma4AsrBackend = {
    .name                     = "gemma4",
    .get_state                = gemma_get_state,
    .start_recording          = gemma_start_recording,
    .stop_recording           = gemma_stop_recording,
    .toggle_recording         = gemma_toggle_recording,
    .cancel_recording         = gemma_cancel_recording,
    .max_duration_secs        = gemma_max_duration_secs,
    .set_language             = gemma_set_language,
    .check_health             = gemma_check_health,
    .daemon_start             = gemma_daemon_start,
    .daemon_reload            = gemma_daemon_reload,
    .daemon_stop              = gemma_daemon_stop,
    .daemon_get_mascot_audio  = gemma_daemon_get_mascot_audio,
    .daemon_set_audio_done_cb = gemma_daemon_set_audio_done_cb,
};

const VoxAsrBackend *vox_asr_backend(void) {
    return &kGemma4AsrBackend;
}
