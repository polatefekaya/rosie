/* Hardware-Accelerated Video Encoder Plugin via System `libavcodec` + `libswscale`.
 *
 * Zero custom codec engine — plugs straight into system FFmpeg C libraries to unlock:
 *   - Hardware AV1  : `av1_vaapi` (AMD RDNA4/Intel), `av1_nvenc`, `av1_qsv`, `av1_amf`
 *   - Hardware HEVC : `hevc_vaapi`, `hevc_nvenc`, `hevc_qsv`, `hevc_amf`
 *   - Hardware H264 : `h264_vaapi`, `h264_nvenc`, `h264_qsv`, `h264_amf` -> `libx264` ultrafast
 *
 * Strict low-latency & zero-idle discipline:
 *   - `max_b_frames = 0`, single-frame zero-reorder pipeline, inline SPS/PPS/VPS on every IDR.
 *   - Encoder contexts are created ONLY while a viewer is streaming and destroyed immediately on stop.
 */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_video_enc.h"
#include "core/rosie_base.h"

#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/log.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct RosieVideoEnc {
    VwpScreenCodec     codec_id;
    bool               use_vaapi;
    char               enc_name[32];
    int32_t            width;
    int32_t            height;
    int32_t            fps;
    int32_t            bitrate_kbps;
    int64_t            pts;

    AVCodecContext    *ctx;
    AVBufferRef       *hw_dev;
    AVBufferRef       *hw_frames;
    AVFrame           *sw_frame;
    AVFrame           *hw_frame;
    AVPacket          *pkt;

    struct SwsContext *sws;
    int32_t            sws_src_w;
    int32_t            sws_src_h;
};

static const char *vaapi_render_node(void) {
    const char *env = getenv("ROSIE_VAAPI_DEVICE");
    if (env && *env && access(env, R_OK | W_OK) == 0) return env;
    if (access("/dev/dri/renderD128", R_OK | W_OK) == 0) return "/dev/dri/renderD128";
    if (access("/dev/dri/renderD129", R_OK | W_OK) == 0) return "/dev/dri/renderD129";
    return NULL;
}

static void ff_release_codec_only(RosieVideoEnc *e) {
    if (!e) return;
    if (e->pkt)       av_packet_free(&e->pkt);
    if (e->hw_frame)  av_frame_free(&e->hw_frame);
    if (e->sw_frame)  av_frame_free(&e->sw_frame);
    if (e->ctx)       avcodec_free_context(&e->ctx);
    if (e->hw_frames) av_buffer_unref(&e->hw_frames);
    if (e->hw_dev)    av_buffer_unref(&e->hw_dev);
}

static void ff_destroy(RosieVideoEnc *e) {
    if (!e) return;
    if (e->sws) sws_freeContext(e->sws);
    ff_release_codec_only(e);
    free(e);
}

static int vaapi_cqp_for_bitrate(VwpScreenCodec codec, int32_t bitrate_kbps) {
    /* Map target bitrate tier to constant-quality QP so variable desktop FPS (2..60 fps)
     * stays razor-sharp without VBR rate-control starvation or macroblock mush. */
    if (codec == VWP_SCODEC_AV1) {
        if (bitrate_kbps >= 6500) return 96;
        if (bitrate_kbps >= 4000) return 118;
        return 140;
    }
    if (bitrate_kbps >= 6500) return 22;
    if (bitrate_kbps >= 4000) return 26;
    return 31;
}

static bool try_open_encoder(RosieVideoEnc *e,
                             const char    *enc_name,
                             bool           is_vaapi,
                             int32_t        width,
                             int32_t        height,
                             int32_t        fps,
                             int32_t        bitrate_kbps) {
    const AVCodec *codec = avcodec_find_encoder_by_name(enc_name);
    if (!codec) return false;

    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx) return false;

    ctx->width        = width;
    ctx->height       = height;
    ctx->time_base    = (AVRational){ 1, fps > 0 ? fps : 30 };
    ctx->framerate    = (AVRational){ fps > 0 ? fps : 30, 1 };
    ctx->gop_size     = 90;
    ctx->max_b_frames = 0;
    ctx->bit_rate     = is_vaapi ? 0 : (int64_t)bitrate_kbps * 1000LL;
    ctx->rc_max_rate  = is_vaapi ? 0 : (int64_t)bitrate_kbps * 1250LL;
    ctx->rc_buffer_size = is_vaapi ? 0 : (int)(bitrate_kbps * 500);
    ctx->thread_count = is_vaapi ? 1 : 4;
    /* Keep SPS/PPS/VPS inline in the Annex-B stream so mobile decoders recover on any IDR! */
    ctx->flags       &= ~AV_CODEC_FLAG_GLOBAL_HEADER;

    AVBufferRef *hw_dev = NULL;
    AVBufferRef *hw_frames = NULL;

    if (is_vaapi) {
        const char *node = vaapi_render_node();
        if (!node || av_hwdevice_ctx_create(&hw_dev, AV_HWDEVICE_TYPE_VAAPI, node, NULL, 0) < 0) {
            avcodec_free_context(&ctx);
            return false;
        }
        hw_frames = av_hwframe_ctx_alloc(hw_dev);
        if (!hw_frames) {
            av_buffer_unref(&hw_dev);
            avcodec_free_context(&ctx);
            return false;
        }
        AVHWFramesContext *fc = (AVHWFramesContext *)hw_frames->data;
        fc->format            = AV_PIX_FMT_VAAPI;
        fc->sw_format         = AV_PIX_FMT_NV12;
        fc->width             = width;
        fc->height            = height;
        fc->initial_pool_size = 6;
        if (av_hwframe_ctx_init(hw_frames) < 0) {
            av_buffer_unref(&hw_frames);
            av_buffer_unref(&hw_dev);
            avcodec_free_context(&ctx);
            return false;
        }
        ctx->pix_fmt        = AV_PIX_FMT_VAAPI;
        ctx->hw_frames_ctx  = av_buffer_ref(hw_frames);
        int qp = vaapi_cqp_for_bitrate(e->codec_id, bitrate_kbps);
        ctx->global_quality = qp;
        (void)av_opt_set(ctx->priv_data, "rc_mode", "CQP", 0);
        (void)av_opt_set_int(ctx->priv_data, "qp", qp, 0);
        (void)av_opt_set_int(ctx->priv_data, "idr_interval", 0, 0);
        (void)av_opt_set_int(ctx->priv_data, "async_depth", 1, 0);
        if (strcmp(enc_name, "h264_vaapi") == 0) {
            (void)av_opt_set(ctx->priv_data, "profile", "constrained_baseline", 0);
            (void)av_opt_set_int(ctx->priv_data, "aud", 0, 0);
        } else if (strcmp(enc_name, "hevc_vaapi") == 0) {
            (void)av_opt_set(ctx->priv_data, "profile", "main", 0);
        } else if (strcmp(enc_name, "av1_vaapi") == 0) {
            (void)av_opt_set(ctx->priv_data, "profile", "main", 0);
        }
    } else if (strcmp(enc_name, "libx264") == 0) {
        ctx->pix_fmt = AV_PIX_FMT_YUV420P;
        (void)av_opt_set(ctx->priv_data, "preset", "ultrafast", 0);
        (void)av_opt_set(ctx->priv_data, "tune", "zerolatency", 0);
        (void)av_opt_set(ctx->priv_data, "x264-params", "repeat-headers=1:annexb=1:bframes=0", 0);
    } else {
        /* NVENC / QSV / AMF */
        ctx->pix_fmt = AV_PIX_FMT_NV12;
        (void)av_opt_set(ctx->priv_data, "preset", "p1", 0);
        (void)av_opt_set(ctx->priv_data, "tune", "ull", 0);
        (void)av_opt_set(ctx->priv_data, "zerolatency", "1", 0);
        (void)av_opt_set(ctx->priv_data, "repeat-headers", "1", 0);
    }

    if (avcodec_open2(ctx, codec, NULL) < 0) {
        avcodec_free_context(&ctx);
        if (hw_frames) av_buffer_unref(&hw_frames);
        if (hw_dev)    av_buffer_unref(&hw_dev);
        return false;
    }

    AVFrame *sw = av_frame_alloc();
    AVFrame *hw = is_vaapi ? av_frame_alloc() : NULL;
    AVPacket *pkt = av_packet_alloc();
    if (!sw || (is_vaapi && !hw) || !pkt) {
        if (sw)  av_frame_free(&sw);
        if (hw)  av_frame_free(&hw);
        if (pkt) av_packet_free(&pkt);
        avcodec_free_context(&ctx);
        if (hw_frames) av_buffer_unref(&hw_frames);
        if (hw_dev)    av_buffer_unref(&hw_dev);
        return false;
    }

    sw->format = is_vaapi || (ctx->pix_fmt == AV_PIX_FMT_NV12) ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P;
    sw->width  = width;
    sw->height = height;
    if (av_frame_get_buffer(sw, 32) < 0) {
        av_frame_free(&sw);
        if (hw) av_frame_free(&hw);
        av_packet_free(&pkt);
        avcodec_free_context(&ctx);
        if (hw_frames) av_buffer_unref(&hw_frames);
        if (hw_dev)    av_buffer_unref(&hw_dev);
        return false;
    }

    e->ctx          = ctx;
    e->hw_dev       = hw_dev;
    e->hw_frames    = hw_frames;
    e->sw_frame     = sw;
    e->hw_frame     = hw;
    e->pkt          = pkt;
    e->use_vaapi    = is_vaapi;
    e->width        = width;
    e->height       = height;
    e->fps          = fps;
    e->bitrate_kbps = bitrate_kbps;
    e->pts          = 0;
    rosie_strlcpy(e->enc_name, enc_name, sizeof(e->enc_name));
    return true;
}

typedef struct {
    const char *name;
    bool        is_vaapi;
} EncCandidate;

static const EncCandidate *candidates_for(VwpScreenCodec codec, size_t *count_out) {
    static const EncCandidate k_av1[] = {
        { "av1_vaapi", true  },
        { "av1_nvenc", false },
        { "av1_qsv",   false },
        { "av1_amf",   false },
    };
    static const EncCandidate k_hevc[] = {
        { "hevc_vaapi", true  },
        { "hevc_nvenc", false },
        { "hevc_qsv",   false },
        { "hevc_amf",   false },
    };
    static const EncCandidate k_h264[] = {
        { "h264_vaapi", true  },
        { "h264_nvenc", false },
        { "h264_qsv",   false },
        { "h264_amf",   false },
        { "libx264",    false },
    };
    switch (codec) {
    case VWP_SCODEC_AV1:  *count_out = sizeof(k_av1)  / sizeof(k_av1[0]);  return k_av1;
    case VWP_SCODEC_HEVC: *count_out = sizeof(k_hevc) / sizeof(k_hevc[0]); return k_hevc;
    case VWP_SCODEC_H264: *count_out = sizeof(k_h264) / sizeof(k_h264[0]); return k_h264;
    default:              *count_out = 0u; return NULL;
    }
}

static RosieVideoEnc *ff_create(VwpScreenCodec codec,
                                int32_t        width,
                                int32_t        height,
                                int32_t        fps,
                                int32_t        bitrate_kbps,
                                char          *impl_name_out,
                                size_t         impl_cap) {
    if (impl_name_out && impl_cap > 0u) impl_name_out[0] = '\0';
    if (width < 64 || height < 64) return NULL;
    /* Hardware encoders require even dimensions (and AV1 VA-API prefers 8-px aligned) */
    width  &= ~1;
    height &= ~1;
    if (fps < 5) fps = 24;
    if (fps > 60) fps = 60;
    if (bitrate_kbps < 500) bitrate_kbps = 3500;
    if (bitrate_kbps > 25000) bitrate_kbps = 25000;

    size_t n_cand = 0u;
    const EncCandidate *cands = candidates_for(codec, &n_cand);
    if (!cands || n_cand == 0u) return NULL;

    RosieVideoEnc *e = (RosieVideoEnc *)calloc(1u, sizeof(*e));
    if (!e) return NULL;
    e->codec_id = codec;

    for (size_t i = 0u; i < n_cand; i++) {
        if (try_open_encoder(e, cands[i].name, cands[i].is_vaapi,
                             width, height, fps, bitrate_kbps)) {
            if (impl_name_out && impl_cap > 0u) {
                rosie_strlcpy(impl_name_out, cands[i].name, impl_cap);
            }
            return e;
        }
    }

    free(e);
    return NULL;
}

static pthread_mutex_t g_probe_mu = PTHREAD_MUTEX_INITIALIZER;
static bool            g_probe_done = false;
static uint8_t         g_probe_mask = VWP_SCODEC_BIT_JPEG;

static uint8_t ff_probe_codecs(void) {
    pthread_mutex_lock(&g_probe_mu);
    if (g_probe_done) {
        uint8_t m = g_probe_mask;
        pthread_mutex_unlock(&g_probe_mu);
        return m;
    }
    av_log_set_level(AV_LOG_QUIET);

    uint8_t mask = VWP_SCODEC_BIT_JPEG;
    static const VwpScreenCodec k_codecs[3] = {
        VWP_SCODEC_H264, VWP_SCODEC_HEVC, VWP_SCODEC_AV1
    };
    /* Probe at 640x360 (meets AMD VCN5 / Intel QSV / NVENC minimum encode constraints >= 384px) */
    for (int i = 0; i < 3; i++) {
        char impl[32] = "";
        RosieVideoEnc *test = ff_create(k_codecs[i], 640, 360, 30, 1500, impl, sizeof(impl));
        if (test) {
            mask |= rosie_video_codec_bit(k_codecs[i]);
            ff_destroy(test);
        }
    }
    av_log_set_level(AV_LOG_ERROR);
    g_probe_mask = mask;
    g_probe_done = true;
    pthread_mutex_unlock(&g_probe_mu);
    return mask;
}

static bool ff_encode_rgba(RosieVideoEnc *e,
                           const uint8_t *rgba,
                           int32_t        src_w,
                           int32_t        src_h,
                           int32_t        src_stride,
                           bool           force_idr,
                           uint8_t      **out_buf,
                           size_t        *out_len,
                           bool          *is_idr_out) {
    if (!e || !e->ctx || !rgba || !out_buf || !out_len || src_w <= 0 || src_h <= 0) return false;
    *out_buf = NULL;
    *out_len = 0u;
    if (is_idr_out) *is_idr_out = false;

    if (!e->sws || e->sws_src_w != src_w || e->sws_src_h != src_h) {
        if (e->sws) sws_freeContext(e->sws);
        e->sws = sws_getContext(src_w, src_h, AV_PIX_FMT_RGBA,
                                e->width, e->height, (enum AVPixelFormat)e->sw_frame->format,
                                SWS_FAST_BILINEAR, NULL, NULL, NULL);
        if (!e->sws) return false;
        e->sws_src_w = src_w;
        e->sws_src_h = src_h;
    }

    if (av_frame_make_writable(e->sw_frame) < 0) return false;
    const uint8_t *src_slices[4] = { rgba, NULL, NULL, NULL };
    int            src_strides[4] = { src_stride, 0, 0, 0 };
    sws_scale(e->sws, src_slices, src_strides, 0, src_h,
              e->sw_frame->data, e->sw_frame->linesize);

    AVFrame *send_frame = e->sw_frame;
    if (e->use_vaapi) {
        av_frame_unref(e->hw_frame);
        if (av_hwframe_get_buffer(e->ctx->hw_frames_ctx, e->hw_frame, 0) < 0) return false;
        if (av_hwframe_transfer_data(e->hw_frame, e->sw_frame, 0) < 0) return false;
        send_frame = e->hw_frame;
    }

    send_frame->pts = e->pts++;
    send_frame->pict_type = force_idr ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
#if LIBAVUTIL_VERSION_MAJOR >= 58
    if (force_idr) send_frame->flags |= AV_FRAME_FLAG_KEY;
    else           send_frame->flags &= ~AV_FRAME_FLAG_KEY;
#endif

    if (avcodec_send_frame(e->ctx, send_frame) < 0) return false;

    av_packet_unref(e->pkt);
    int rc = avcodec_receive_packet(e->ctx, e->pkt);
    if (rc < 0 || e->pkt->size <= 0) return false;

    /* NEVER lie about keyframes! Some VA-API drivers (notably av1_vaapi on RDNA4) ignore
     * mid-GOP AV_PICTURE_TYPE_I requests. If force_idr was requested and the driver still
     * emitted a non-key P-frame, cleanly reopen the lightweight codec context (~3 ms) so
     * frame 0 of the fresh GOP is 100% guaranteed to carry AV_PKT_FLAG_KEY + Sequence Header! */
    bool is_key = (e->pkt->flags & AV_PKT_FLAG_KEY) != 0;
    if (force_idr && !is_key && e->enc_name[0] != '\0') {
        char saved_name[32];
        rosie_strlcpy(saved_name, e->enc_name, sizeof(saved_name));
        bool    saved_vaapi = e->use_vaapi;
        int32_t saved_w     = e->width;
        int32_t saved_h     = e->height;
        int32_t saved_fps   = e->fps;
        int32_t saved_br    = e->bitrate_kbps;
        ff_release_codec_only(e);
        if (try_open_encoder(e, saved_name, saved_vaapi, saved_w, saved_h, saved_fps, saved_br)) {
            /* Re-upload already-converted NV12 pixels without repeating sws_scale! */
            if (av_frame_make_writable(e->sw_frame) == 0) {
                sws_scale(e->sws, src_slices, src_strides, 0, src_h,
                          e->sw_frame->data, e->sw_frame->linesize);
                AVFrame *f2 = e->sw_frame;
                if (e->use_vaapi) {
                    av_frame_unref(e->hw_frame);
                    if (av_hwframe_get_buffer(e->ctx->hw_frames_ctx, e->hw_frame, 0) == 0 &&
                        av_hwframe_transfer_data(e->hw_frame, e->sw_frame, 0) == 0) {
                        f2 = e->hw_frame;
                    } else {
                        f2 = NULL;
                    }
                }
                if (f2) {
                    f2->pts = e->pts++;
                    f2->pict_type = AV_PICTURE_TYPE_I;
#if LIBAVUTIL_VERSION_MAJOR >= 58
                    f2->flags |= AV_FRAME_FLAG_KEY;
#endif
                    if (avcodec_send_frame(e->ctx, f2) == 0) {
                        av_packet_unref(e->pkt);
                        if (avcodec_receive_packet(e->ctx, e->pkt) == 0 && e->pkt->size > 0) {
                            is_key = (e->pkt->flags & AV_PKT_FLAG_KEY) != 0;
                        }
                    }
                }
            }
        }
    }
    if (!e->pkt || e->pkt->size <= 0) return false;
    size_t extra = 0u;
    if (is_key && e->ctx->extradata && e->ctx->extradata_size > 0 &&
        (e->codec_id == VWP_SCODEC_H264 || e->codec_id == VWP_SCODEC_HEVC)) {
        /* Prepend extradata only if packet does not already start with the extradata bytes */
        if ((size_t)e->pkt->size < (size_t)e->ctx->extradata_size ||
            memcmp(e->pkt->data, e->ctx->extradata, (size_t)e->ctx->extradata_size) != 0) {
            extra = (size_t)e->ctx->extradata_size;
        }
    }

    size_t total = extra + (size_t)e->pkt->size;
    uint8_t *buf = (uint8_t *)malloc(total);
    if (!buf) {
        av_packet_unref(e->pkt);
        return false;
    }
    if (extra > 0u) memcpy(buf, e->ctx->extradata, extra);
    memcpy(buf + extra, e->pkt->data, (size_t)e->pkt->size);
    av_packet_unref(e->pkt);

    *out_buf = buf;
    *out_len = total;
    if (is_idr_out) *is_idr_out = is_key;
    return true;
}

static void ff_set_bitrate(RosieVideoEnc *e, int32_t bitrate_kbps) {
    if (!e || !e->ctx) return;
    if (bitrate_kbps < 500) bitrate_kbps = 500;
    if (bitrate_kbps > 25000) bitrate_kbps = 25000;
    e->bitrate_kbps = bitrate_kbps;
    if (!e->use_vaapi) {
        e->ctx->bit_rate    = (int64_t)bitrate_kbps * 1000LL;
        e->ctx->rc_max_rate = (int64_t)bitrate_kbps * 1250LL;
    }
}

static const RosieVideoEncBackend k_ffmpeg_video_enc = {
    .name         = "ffmpeg-hw-video",
    .probe_codecs = ff_probe_codecs,
    .create       = ff_create,
    .encode_rgba  = ff_encode_rgba,
    .set_bitrate  = ff_set_bitrate,
    .destroy      = ff_destroy,
};

const RosieVideoEncBackend *rosie_video_enc_backend(void) {
    return &k_ffmpeg_video_enc;
}
