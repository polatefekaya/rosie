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
#include "core/rosie_net_profile.h"
#include "core/rosie_base.h"

#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/log.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
#ifdef ROSIE_HAS_DMABUF_VAAPI
#include <drm_fourcc.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavutil/hwcontext_drm.h>
#endif

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct RosieVideoEnc {
    VwpScreenCodec     codec_id;
    bool               use_vaapi;
    bool               use_10bit;
    bool               use_multi_slice;
    bool               use_chroma_444;
    uint8_t            net_profile;
    char               enc_name[32];
    int32_t            width;
    int32_t            height;
    int32_t            fps;
    int32_t            bitrate_kbps;
    int32_t            vaapi_opened_kbps;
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

#ifdef ROSIE_HAS_DMABUF_VAAPI
    /* Cached zero-copy GPU DMA-BUF -> VA-API VPP (`scale_vaapi`) pipeline */
    AVBufferRef       *drm_dev;
    AVBufferRef       *drm_frames;
    AVBufferRef       *va_in_frames;
    AVFilterGraph     *vpp_graph;
    AVFilterContext   *vpp_src;
    AVFilterContext   *vpp_sink;
    AVFrame           *vpp_drm_f;
    AVFrame           *vpp_va_in;
    AVFrame           *vpp_va_nv;
    int32_t            vpp_src_w;
    int32_t            vpp_src_h;
    uint32_t           vpp_fourcc;
#endif
};

static const char *vaapi_render_node(void) {
    const char *env = getenv("ROSIE_VAAPI_DEVICE");
    if (env && *env && access(env, R_OK | W_OK) == 0) return env;
    if (access("/dev/dri/renderD128", R_OK | W_OK) == 0) return "/dev/dri/renderD128";
    if (access("/dev/dri/renderD129", R_OK | W_OK) == 0) return "/dev/dri/renderD129";
    return NULL;
}

static void ff_release_dmabuf_vpp(RosieVideoEnc *e) {
    if (!e) return;
#ifdef ROSIE_HAS_DMABUF_VAAPI
    if (e->vpp_va_nv)    av_frame_free(&e->vpp_va_nv);
    if (e->vpp_va_in)    av_frame_free(&e->vpp_va_in);
    if (e->vpp_drm_f)    av_frame_free(&e->vpp_drm_f);
    if (e->vpp_graph)    avfilter_graph_free(&e->vpp_graph);
    e->vpp_src  = NULL;
    e->vpp_sink = NULL;
    if (e->va_in_frames) av_buffer_unref(&e->va_in_frames);
    if (e->drm_frames)   av_buffer_unref(&e->drm_frames);
    if (e->drm_dev)      av_buffer_unref(&e->drm_dev);
    e->vpp_src_w  = 0;
    e->vpp_src_h  = 0;
    e->vpp_fourcc = 0u;
#else
    (void)e;
#endif
}

static void ff_release_codec_only(RosieVideoEnc *e) {
    if (!e) return;
    ff_release_dmabuf_vpp(e);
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
    /* Fine-grained 0.5..500 Mbps bitrate-to-CQP curve (fallback if driver rejects VBR). */
    if (codec == VWP_SCODEC_AV1) {
        if (bitrate_kbps >= 200000) return 24;
        if (bitrate_kbps >= 100000) return 32;
        if (bitrate_kbps >= 50000)  return 40;
        if (bitrate_kbps >= 24000)  return 48;
        if (bitrate_kbps >= 16000)  return 58;
        if (bitrate_kbps >= 10000)  return 70;
        if (bitrate_kbps >= 6000)   return 82;
        if (bitrate_kbps >= 3000)   return 96;
        return 112;
    }
    if (bitrate_kbps >= 200000) return 10;
    if (bitrate_kbps >= 100000) return 12;
    if (bitrate_kbps >= 50000)  return 14;
    if (bitrate_kbps >= 24000)  return 16;
    if (bitrate_kbps >= 16000)  return 18;
    if (bitrate_kbps >= 10000)  return 20;
    if (bitrate_kbps >= 6000)   return 23;
    if (bitrate_kbps >= 3000)   return 26;
    return 30;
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

    ctx->width           = width;
    ctx->height          = height;
    ctx->time_base       = (AVRational){ 1, fps > 0 ? fps : 60 };
    ctx->framerate       = (AVRational){ fps > 0 ? fps : 60, 1 };
    ctx->gop_size        = 3600; /* On-demand IDR only (30s@120fps / 60s@60fps) -> zero periodic IDR Wi-Fi spikes! */
    ctx->max_b_frames    = 0;
    ctx->refs            = 1;    /* 1-ref zero-reorder DPB (sps_max_num_reorder_pics=0 on MediaTek/Qualcomm VPUs!) */
    ctx->color_primaries = AVCOL_PRI_BT709;
    ctx->color_trc       = AVCOL_TRC_BT709;
    ctx->colorspace      = AVCOL_SPC_BT709;
    ctx->color_range     = AVCOL_RANGE_MPEG;
    ctx->bit_rate     = is_vaapi ? 0 : (int64_t)bitrate_kbps * 1000LL;
    ctx->rc_max_rate  = is_vaapi ? 0 : (int64_t)bitrate_kbps * 1250LL;
    ctx->rc_buffer_size = is_vaapi ? 0 : (int)(bitrate_kbps * 500);
    ctx->thread_count = is_vaapi ? 1 : 4;
    /* Keep SPS/PPS/VPS inline + signal LOW_DELAY so mobile VPUs emit frames with 0-frame DPB hold! */
    ctx->flags       &= ~AV_CODEC_FLAG_GLOBAL_HEADER;
    ctx->flags       |= AV_CODEC_FLAG_LOW_DELAY;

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
        bool want_10 = e->use_10bit &&
                       (strcmp(enc_name, "hevc_vaapi") == 0 || strcmp(enc_name, "av1_vaapi") == 0);
        AVHWFramesContext *fc = (AVHWFramesContext *)hw_frames->data;
        fc->format            = AV_PIX_FMT_VAAPI;
        fc->sw_format         = want_10 ? AV_PIX_FMT_P010LE : AV_PIX_FMT_NV12;
        fc->width             = width;
        fc->height            = height;
        fc->initial_pool_size = 6;
        if (av_hwframe_ctx_init(hw_frames) < 0) {
            if (want_10) {
                /* Driver rejected P010 -> fall back cleanly to 8-bit NV12 */
                want_10       = false;
                e->use_10bit  = false;
                av_buffer_unref(&hw_frames);
                hw_frames = av_hwframe_ctx_alloc(hw_dev);
                if (!hw_frames) {
                    av_buffer_unref(&hw_dev);
                    avcodec_free_context(&ctx);
                    return false;
                }
                fc = (AVHWFramesContext *)hw_frames->data;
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
            } else {
                av_buffer_unref(&hw_frames);
                av_buffer_unref(&hw_dev);
                avcodec_free_context(&ctx);
                return false;
            }
        }
        ctx->pix_fmt        = AV_PIX_FMT_VAAPI;
        ctx->hw_frames_ctx  = av_buffer_ref(hw_frames);
        /* True hardware VBR with data-driven HRD VBV bounds from `RosieNetProfileSpec` table
         * so LAN gets crisp detail while Remote Wi-Fi / Cellular emit compact, zero-bufferbloat IDRs! */
        int64_t br_bps      = (int64_t)bitrate_kbps * 1000LL;
        int64_t max_bps     = (br_bps * 115LL) / 100LL;
        int64_t vbv_bits    = 0;
        int64_t max_frame_b = 0;
        rosie_net_profile_vbv_bounds(rosie_net_profile_get(e->net_profile),
                                     bitrate_kbps, fps, &vbv_bits, &max_frame_b);
        ctx->bit_rate       = br_bps;
        ctx->rc_max_rate    = max_bps;
        ctx->rc_buffer_size = (int)vbv_bits;
        if (e->use_multi_slice) {
            ctx->slices = 4;
            (void)av_opt_set_int(ctx->priv_data, "slices", 4, 0);
        }
        (void)av_opt_set(ctx->priv_data, "rc_mode", "VBR", 0);
        (void)av_opt_set_int(ctx->priv_data, "max_frame_size", max_frame_b, 0);
        (void)av_opt_set_int(ctx->priv_data, "idr_interval", 0, 0);
        (void)av_opt_set_int(ctx->priv_data, "async_depth", 1, 0);
        /* Best-effort Periodic Intra-Refresh on drivers that expose it (silently ignored otherwise) */
        (void)av_opt_set_int(ctx->priv_data, "intra_refresh", 1, 0);
        if (strcmp(enc_name, "h264_vaapi") == 0) {
            (void)av_opt_set(ctx->priv_data, "profile", "constrained_baseline", 0);
            (void)av_opt_set_int(ctx->priv_data, "aud", 1, 0);
        } else if (strcmp(enc_name, "hevc_vaapi") == 0) {
            (void)av_opt_set(ctx->priv_data, "profile", want_10 ? "main10" : "main", 0);
            (void)av_opt_set_int(ctx->priv_data, "aud", 1, 0);
        } else if (strcmp(enc_name, "av1_vaapi") == 0) {
            (void)av_opt_set(ctx->priv_data, "profile", "main", 0);
        }
    } else if (strcmp(enc_name, "libx264") == 0) {
        ctx->pix_fmt = e->use_chroma_444 ? AV_PIX_FMT_YUV444P : AV_PIX_FMT_YUV420P;
        if (e->use_multi_slice) {
            ctx->slices = 4;
            (void)av_opt_set_int(ctx->priv_data, "slices", 4, 0);
        }
        (void)av_opt_set(ctx->priv_data, "preset", "ultrafast", 0);
        (void)av_opt_set(ctx->priv_data, "tune", "zerolatency", 0);
        (void)av_opt_set(ctx->priv_data, "x264-params",
                         e->use_multi_slice ? "repeat-headers=1:annexb=1:bframes=0:slices=4"
                                            : "repeat-headers=1:annexb=1:bframes=0", 0);
    } else {
        /* NVENC / QSV / AMF */
        ctx->pix_fmt = e->use_chroma_444 ? AV_PIX_FMT_YUV444P : AV_PIX_FMT_NV12;
        if (e->use_multi_slice) {
            ctx->slices = 4;
            (void)av_opt_set_int(ctx->priv_data, "slices", 4, 0);
        }
        (void)av_opt_set(ctx->priv_data, "preset", "p1", 0);
        (void)av_opt_set(ctx->priv_data, "tune", "ull", 0);
        (void)av_opt_set(ctx->priv_data, "zerolatency", "1", 0);
        (void)av_opt_set(ctx->priv_data, "repeat-headers", "1", 0);
    }

    if (avcodec_open2(ctx, codec, NULL) < 0) {
        if (is_vaapi) {
            /* Graceful fallback to CQP if a VA-API driver rejects VBR mode */
            int qp = vaapi_cqp_for_bitrate(e->codec_id, bitrate_kbps);
            ctx->bit_rate       = 0;
            ctx->rc_max_rate    = 0;
            ctx->rc_buffer_size = 0;
            ctx->global_quality = qp;
            (void)av_opt_set(ctx->priv_data, "rc_mode", "CQP", 0);
            (void)av_opt_set_int(ctx->priv_data, "qp", qp, 0);
            if (avcodec_open2(ctx, codec, NULL) < 0) {
                avcodec_free_context(&ctx);
                if (hw_frames) av_buffer_unref(&hw_frames);
                if (hw_dev)    av_buffer_unref(&hw_dev);
                return false;
            }
        } else {
            avcodec_free_context(&ctx);
            if (hw_frames) av_buffer_unref(&hw_frames);
            if (hw_dev)    av_buffer_unref(&hw_dev);
            return false;
        }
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

    sw->format = is_vaapi
               ? (e->use_10bit ? AV_PIX_FMT_P010LE : AV_PIX_FMT_NV12)
               : ((ctx->pix_fmt == AV_PIX_FMT_YUV444P) ? AV_PIX_FMT_YUV444P :
                  ((ctx->pix_fmt == AV_PIX_FMT_NV12)   ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P));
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
    e->fps               = fps;
    e->bitrate_kbps      = bitrate_kbps;
    e->vaapi_opened_kbps = bitrate_kbps;
    e->pts               = 0;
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
    if (fps > 120) fps = 120;
    if (bitrate_kbps < 500) bitrate_kbps = 500;
    if (bitrate_kbps > 500000) bitrate_kbps = 500000;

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
    if (bitrate_kbps > 500000) bitrate_kbps = 500000;
    int32_t opened = e->vaapi_opened_kbps > 0 ? e->vaapi_opened_kbps : bitrate_kbps;
    e->bitrate_kbps = bitrate_kbps;
    /* Update live VBR bitrate in-place with profile-driven VBV; never tear down VA-API on minor nudges! */
    if (e->ctx->bit_rate > 0 || !e->use_vaapi) {
        int64_t br_bps = (int64_t)bitrate_kbps * 1000LL;
        int64_t vbv_bits = 0, max_frame_b = 0;
        rosie_net_profile_vbv_bounds(rosie_net_profile_get(e->net_profile),
                                     bitrate_kbps, e->fps, &vbv_bits, &max_frame_b);
        e->ctx->bit_rate       = br_bps;
        e->ctx->rc_max_rate    = (br_bps * 115LL) / 100LL;
        e->ctx->rc_buffer_size = (int)vbv_bits;
    }
    /* On VA-API, NEVER tear down on gentle AIMD upward ramps (avoids mid-stream IDR hiccups!).
     * Only reopen hardware RC on genuine congestion backoff (<= 70% of opened rate) or an
     * explicit large upward jump (>= 2x opened rate, e.g., user cranking the bitrate slider). */
    if (e->use_vaapi && e->enc_name[0] != '\0') {
        bool heavy_backoff = ((int64_t)bitrate_kbps * 100LL <= (int64_t)opened * 70LL);
        bool major_step_up = ((int64_t)bitrate_kbps >= (int64_t)opened * 2LL);
        if (heavy_backoff || major_step_up) {
            char saved_name[32];
            rosie_strlcpy(saved_name, e->enc_name, sizeof(saved_name));
            int32_t sw = e->width, sh = e->height, sfps = e->fps;
            ff_release_codec_only(e);
            (void)try_open_encoder(e, saved_name, true, sw, sh, sfps, bitrate_kbps);
        }
    }
}

#ifdef ROSIE_HAS_DMABUF_VAAPI
static enum AVPixelFormat drm_fourcc_to_av_swfmt(uint32_t fourcc) {
    switch (fourcc) {
    case DRM_FORMAT_XRGB8888: return AV_PIX_FMT_BGR0;
    case DRM_FORMAT_ARGB8888: return AV_PIX_FMT_BGRA;
    case DRM_FORMAT_XBGR8888: return AV_PIX_FMT_RGB0;
    case DRM_FORMAT_ABGR8888: return AV_PIX_FMT_RGBA;
    case DRM_FORMAT_NV12:     return AV_PIX_FMT_NV12;
    default:                  return AV_PIX_FMT_NONE;
    }
}

static void dmabuf_desc_noop_free(void *opaque, uint8_t *data) {
    (void)opaque;
    (void)data;
}

static bool ensure_dmabuf_vpp(RosieVideoEnc *e, int32_t src_w, int32_t src_h, uint32_t fourcc) {
    if (!e || !e->use_vaapi || !e->hw_dev) return false;
    if (e->vpp_graph && e->vpp_src_w == src_w && e->vpp_src_h == src_h && e->vpp_fourcc == fourcc) {
        return true;
    }
    ff_release_dmabuf_vpp(e);

    enum AVPixelFormat sw_fmt = drm_fourcc_to_av_swfmt(fourcc);
    if (sw_fmt == AV_PIX_FMT_NONE) return false;

    const char *node = vaapi_render_node();
    if (!node || av_hwdevice_ctx_create(&e->drm_dev, AV_HWDEVICE_TYPE_DRM, node, NULL, 0) < 0) {
        ff_release_dmabuf_vpp(e);
        return false;
    }

    e->drm_frames = av_hwframe_ctx_alloc(e->drm_dev);
    if (!e->drm_frames) {
        ff_release_dmabuf_vpp(e);
        return false;
    }
    AVHWFramesContext *dfc = (AVHWFramesContext *)e->drm_frames->data;
    dfc->format    = AV_PIX_FMT_DRM_PRIME;
    dfc->sw_format = sw_fmt;
    dfc->width     = src_w;
    dfc->height    = src_h;
    if (av_hwframe_ctx_init(e->drm_frames) < 0) {
        ff_release_dmabuf_vpp(e);
        return false;
    }

    if (av_hwframe_ctx_create_derived(&e->va_in_frames, AV_PIX_FMT_VAAPI,
                                      e->hw_dev, e->drm_frames, 0) < 0) {
        ff_release_dmabuf_vpp(e);
        return false;
    }

    e->vpp_graph = avfilter_graph_alloc();
    if (!e->vpp_graph) {
        ff_release_dmabuf_vpp(e);
        return false;
    }
    e->vpp_graph->nb_threads = 1;

    const AVFilter *f_buf  = avfilter_get_by_name("buffer");
    const AVFilter *f_scl  = avfilter_get_by_name("scale_vaapi");
    const AVFilter *f_sink = avfilter_get_by_name("buffersink");
    if (!f_buf || !f_scl || !f_sink) {
        ff_release_dmabuf_vpp(e);
        return false;
    }

    e->vpp_src = avfilter_graph_alloc_filter(e->vpp_graph, f_buf, "in");
    if (!e->vpp_src) {
        ff_release_dmabuf_vpp(e);
        return false;
    }

    AVBufferSrcParameters *par = av_buffersrc_parameters_alloc();
    if (!par) {
        ff_release_dmabuf_vpp(e);
        return false;
    }
    par->format              = AV_PIX_FMT_VAAPI;
    par->width               = src_w;
    par->height              = src_h;
    par->time_base           = (AVRational){ 1, e->fps > 0 ? e->fps : 60 };
    par->sample_aspect_ratio = (AVRational){ 1, 1 };
    par->hw_frames_ctx       = e->va_in_frames;
    int prc = av_buffersrc_parameters_set(e->vpp_src, par);
    av_free(par);
    if (prc < 0 || avfilter_init_str(e->vpp_src, NULL) < 0) {
        ff_release_dmabuf_vpp(e);
        return false;
    }

    char scl_args[160];
    snprintf(scl_args, sizeof(scl_args), "w=%d:h=%d:format=%s:out_color_matrix=bt709",
             e->width, e->height, e->use_10bit ? "p010" : "nv12");
    AVFilterContext *scl_ctx = NULL;
    if (avfilter_graph_create_filter(&scl_ctx, f_scl, "vpp", scl_args, NULL, e->vpp_graph) < 0) {
        ff_release_dmabuf_vpp(e);
        return false;
    }
    scl_ctx->hw_device_ctx = av_buffer_ref(e->hw_dev);

    if (avfilter_graph_create_filter(&e->vpp_sink, f_sink, "out", NULL, NULL, e->vpp_graph) < 0) {
        ff_release_dmabuf_vpp(e);
        return false;
    }
    if (avfilter_link(e->vpp_src, 0, scl_ctx, 0) < 0 ||
        avfilter_link(scl_ctx, 0, e->vpp_sink, 0) < 0 ||
        avfilter_graph_config(e->vpp_graph, NULL) < 0) {
        ff_release_dmabuf_vpp(e);
        return false;
    }

    e->vpp_drm_f = av_frame_alloc();
    e->vpp_va_in = av_frame_alloc();
    e->vpp_va_nv = av_frame_alloc();
    if (!e->vpp_drm_f || !e->vpp_va_in || !e->vpp_va_nv) {
        ff_release_dmabuf_vpp(e);
        return false;
    }

    e->vpp_src_w  = src_w;
    e->vpp_src_h  = src_h;
    e->vpp_fourcc = fourcc;
    return true;
}

static bool ff_encode_gpu(RosieVideoEnc       *e,
                          const RosieGpuFrame *gpu,
                          bool                 force_idr,
                          uint8_t            **out_buf,
                          size_t              *out_len,
                          bool                *is_idr_out) {
    if (!e || !e->ctx || !e->use_vaapi || !gpu || !out_buf || !out_len) return false;
    if (gpu->kind != ROSIE_GPU_FRAME_DMABUF || gpu->dmabuf_fd < 0 ||
        gpu->width <= 0 || gpu->height <= 0) {
        return false;
    }
    *out_buf = NULL;
    *out_len = 0u;
    if (is_idr_out) *is_idr_out = false;

    if (!ensure_dmabuf_vpp(e, gpu->width, gpu->height, gpu->drm_fourcc)) {
        return false;
    }

    AVDRMFrameDescriptor desc;
    memset(&desc, 0, sizeof(desc));
    desc.nb_objects = 1;
    desc.objects[0].fd = gpu->dmabuf_fd;
    desc.objects[0].size = (size_t)gpu->dmabuf_stride * (size_t)gpu->height + (size_t)gpu->dmabuf_offset;
    desc.objects[0].format_modifier = gpu->drm_modifier;
    desc.nb_layers = 1;
    desc.layers[0].format = gpu->drm_fourcc;
    desc.layers[0].nb_planes = 1;
    desc.layers[0].planes[0].object_index = 0;
    desc.layers[0].planes[0].offset = (ptrdiff_t)gpu->dmabuf_offset;
    desc.layers[0].planes[0].pitch  = (ptrdiff_t)gpu->dmabuf_stride;

    AVFrame *drm_f = e->vpp_drm_f;
    AVFrame *va_in = e->vpp_va_in;
    AVFrame *va_nv = e->vpp_va_nv;
    if (!drm_f || !va_in || !va_nv) return false;
    av_frame_unref(drm_f);
    av_frame_unref(va_in);
    av_frame_unref(va_nv);

    drm_f->format        = AV_PIX_FMT_DRM_PRIME;
    drm_f->width         = gpu->width;
    drm_f->height        = gpu->height;
    drm_f->hw_frames_ctx = av_buffer_ref(e->drm_frames);
    drm_f->buf[0]        = av_buffer_create((uint8_t *)&desc, sizeof(desc), dmabuf_desc_noop_free, NULL, 0);
    if (!drm_f->buf[0]) {
        av_frame_unref(va_nv);
        av_frame_unref(va_in);
        av_frame_unref(drm_f);
        return false;
    }
    drm_f->data[0]       = drm_f->buf[0]->data;

    va_in->format        = AV_PIX_FMT_VAAPI;
    va_in->hw_frames_ctx = av_buffer_ref(e->va_in_frames);

    bool ok = false;
    if (av_hwframe_map(va_in, drm_f, AV_HWFRAME_MAP_READ) == 0) {
        va_in->width  = gpu->width;
        va_in->height = gpu->height;
        va_in->pts    = e->pts;
        if (av_buffersrc_add_frame_flags(e->vpp_src, va_in, AV_BUFFERSRC_FLAG_PUSH) >= 0 &&
            av_buffersink_get_frame(e->vpp_sink, va_nv) >= 0) {
            va_nv->pts       = e->pts++;
            va_nv->pict_type = force_idr ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
#if LIBAVUTIL_VERSION_MAJOR >= 58
            if (force_idr) va_nv->flags |= AV_FRAME_FLAG_KEY;
            else           va_nv->flags &= ~AV_FRAME_FLAG_KEY;
#endif
            if (avcodec_send_frame(e->ctx, va_nv) == 0) {
                av_packet_unref(e->pkt);
                if (avcodec_receive_packet(e->ctx, e->pkt) == 0 && e->pkt->size > 0) {
                    bool is_key = (e->pkt->flags & AV_PKT_FLAG_KEY) != 0;
                    if (force_idr && !is_key && e->enc_name[0] != '\0') {
                        /* Genuine zero-copy mid-GOP IDR reopen (e.g. av1_vaapi on RDNA4) */
                        char saved_name[32];
                        rosie_strlcpy(saved_name, e->enc_name, sizeof(saved_name));
                        int32_t saved_w   = e->width;
                        int32_t saved_h   = e->height;
                        int32_t saved_fps = e->fps;
                        int32_t saved_br  = e->bitrate_kbps;
                        av_frame_unref(va_nv);
                        av_frame_unref(va_in);
                        ff_release_codec_only(e);
                        if (try_open_encoder(e, saved_name, true, saved_w, saved_h, saved_fps, saved_br) &&
                            ensure_dmabuf_vpp(e, gpu->width, gpu->height, gpu->drm_fourcc)) {
                            drm_f = e->vpp_drm_f;
                            va_in = e->vpp_va_in;
                            va_nv = e->vpp_va_nv;
                            av_frame_unref(drm_f);
                            drm_f->format        = AV_PIX_FMT_DRM_PRIME;
                            drm_f->width         = gpu->width;
                            drm_f->height        = gpu->height;
                            drm_f->hw_frames_ctx = av_buffer_ref(e->drm_frames);
                            drm_f->buf[0]        = av_buffer_create((uint8_t *)&desc, sizeof(desc),
                                                                    dmabuf_desc_noop_free, NULL, 0);
                            drm_f->data[0]       = drm_f->buf[0] ? drm_f->buf[0]->data : NULL;
                            va_in->format        = AV_PIX_FMT_VAAPI;
                            va_in->hw_frames_ctx = av_buffer_ref(e->va_in_frames);
                            if (drm_f->data[0] && av_hwframe_map(va_in, drm_f, AV_HWFRAME_MAP_READ) == 0) {
                                va_in->width  = gpu->width;
                                va_in->height = gpu->height;
                                va_in->pts    = e->pts;
                                if (av_buffersrc_add_frame_flags(e->vpp_src, va_in, AV_BUFFERSRC_FLAG_PUSH) >= 0 &&
                                    av_buffersink_get_frame(e->vpp_sink, va_nv) >= 0) {
                                    va_nv->pts       = e->pts++;
                                    va_nv->pict_type = AV_PICTURE_TYPE_I;
#if LIBAVUTIL_VERSION_MAJOR >= 58
                                    va_nv->flags |= AV_FRAME_FLAG_KEY;
#endif
                                    if (avcodec_send_frame(e->ctx, va_nv) == 0) {
                                        av_packet_unref(e->pkt);
                                        if (avcodec_receive_packet(e->ctx, e->pkt) == 0 && e->pkt->size > 0) {
                                            is_key = (e->pkt->flags & AV_PKT_FLAG_KEY) != 0;
                                        }
                                    }
                                }
                            }
                        }
                    }

                    if (e->pkt && e->pkt->size > 0) {
                        size_t extra = 0u;
                        if (is_key && e->ctx->extradata && e->ctx->extradata_size > 0 &&
                            (e->codec_id == VWP_SCODEC_H264 || e->codec_id == VWP_SCODEC_HEVC)) {
                            if ((size_t)e->pkt->size < (size_t)e->ctx->extradata_size ||
                                memcmp(e->pkt->data, e->ctx->extradata, (size_t)e->ctx->extradata_size) != 0) {
                                extra = (size_t)e->ctx->extradata_size;
                            }
                        }
                        size_t total = extra + (size_t)e->pkt->size;
                        uint8_t *buf = (uint8_t *)malloc(total);
                        if (buf) {
                            if (extra > 0u) memcpy(buf, e->ctx->extradata, extra);
                            memcpy(buf + extra, e->pkt->data, (size_t)e->pkt->size);
                            *out_buf = buf;
                            *out_len = total;
                            if (is_idr_out) *is_idr_out = is_key;
                            ok = true;
                        }
                        av_packet_unref(e->pkt);
                    }
                }
            }
        }
    }

    if (e->vpp_va_nv) av_frame_unref(e->vpp_va_nv);
    if (e->vpp_va_in) av_frame_unref(e->vpp_va_in);
    if (e->vpp_drm_f) av_frame_unref(e->vpp_drm_f);
    return ok;
}
#endif /* ROSIE_HAS_DMABUF_VAAPI */

static bool ff_set_10bit(RosieVideoEnc *e, bool enable_10bit) {
    if (!e || !e->ctx || !e->use_vaapi) return false;
    bool target = enable_10bit && (e->codec_id == VWP_SCODEC_AV1 || e->codec_id == VWP_SCODEC_HEVC);
    if (e->use_10bit == target) return e->use_10bit;
    if (!e->enc_name[0]) return false;

    char saved_name[32];
    rosie_strlcpy(saved_name, e->enc_name, sizeof(saved_name));
    int32_t sw = e->width, sh = e->height, sfps = e->fps, sbr = e->bitrate_kbps;
    bool prev_10 = e->use_10bit;
    e->use_10bit = target;
    if (e->sws) {
        sws_freeContext(e->sws);
        e->sws = NULL;
    }
    ff_release_codec_only(e);
    if (!try_open_encoder(e, saved_name, true, sw, sh, sfps, sbr)) {
        e->use_10bit = prev_10;
        (void)try_open_encoder(e, saved_name, true, sw, sh, sfps, sbr);
        return false;
    }
    return e->use_10bit;
}

static void ff_set_net_profile(RosieVideoEnc *e, uint8_t profile_id) {
    if (!e || !e->ctx) return;
    uint8_t norm = (uint8_t)rosie_net_profile_get(profile_id)->id;
    if (e->net_profile == norm) return;
    e->net_profile = norm;
    int64_t vbv_bits = 0, max_frame_b = 0;
    rosie_net_profile_vbv_bounds(rosie_net_profile_get(norm),
                                 e->bitrate_kbps, e->fps, &vbv_bits, &max_frame_b);
    if (e->use_vaapi && e->enc_name[0] != '\0') {
        char saved_name[32];
        rosie_strlcpy(saved_name, e->enc_name, sizeof(saved_name));
        int32_t sw = e->width, sh = e->height, sfps = e->fps, sbr = e->bitrate_kbps;
        ff_release_codec_only(e);
        (void)try_open_encoder(e, saved_name, true, sw, sh, sfps, sbr);
    } else if (e->ctx->bit_rate > 0) {
        e->ctx->rc_buffer_size = (int)vbv_bits;
    }
}

static bool ff_set_multi_slice(RosieVideoEnc *e, bool enable) {
    if (!e || !e->ctx) return false;
    bool target = enable && (e->codec_id == VWP_SCODEC_H264 || e->codec_id == VWP_SCODEC_HEVC);
    if (e->use_multi_slice == target) return e->use_multi_slice;
    if (!e->enc_name[0]) return false;

    char saved_name[32];
    rosie_strlcpy(saved_name, e->enc_name, sizeof(saved_name));
    int32_t sw = e->width, sh = e->height, sfps = e->fps, sbr = e->bitrate_kbps;
    bool is_va = e->use_vaapi;
    bool prev = e->use_multi_slice;
    e->use_multi_slice = target;
    ff_release_codec_only(e);
    if (!try_open_encoder(e, saved_name, is_va, sw, sh, sfps, sbr)) {
        e->use_multi_slice = prev;
        (void)try_open_encoder(e, saved_name, is_va, sw, sh, sfps, sbr);
        return false;
    }
    return e->use_multi_slice;
}

static bool ff_set_chroma_444(RosieVideoEnc *e, bool enable) {
    if (!e || !e->ctx) return false;
    /* VA-API hardware surfaces are NV12/P010; 4:4:4 crisp-text works on NVENC/libx264 and
     * falls back gracefully to NV12 on VA-API (returns false so telemetry stays honest!). */
    if (e->use_vaapi) {
        e->use_chroma_444 = false;
        return false;
    }
    if (e->use_chroma_444 == enable) return e->use_chroma_444;
    if (!e->enc_name[0]) return false;

    char saved_name[32];
    rosie_strlcpy(saved_name, e->enc_name, sizeof(saved_name));
    int32_t sw = e->width, sh = e->height, sfps = e->fps, sbr = e->bitrate_kbps;
    bool prev = e->use_chroma_444;
    e->use_chroma_444 = enable;
    if (e->sws) {
        sws_freeContext(e->sws);
        e->sws = NULL;
    }
    ff_release_codec_only(e);
    if (!try_open_encoder(e, saved_name, false, sw, sh, sfps, sbr)) {
        e->use_chroma_444 = prev;
        (void)try_open_encoder(e, saved_name, false, sw, sh, sfps, sbr);
        return false;
    }
    return e->use_chroma_444;
}

static const RosieVideoEncBackend k_ffmpeg_video_enc = {
    .name            = "ffmpeg-hw-video",
    .probe_codecs    = ff_probe_codecs,
    .create          = ff_create,
    .encode_rgba     = ff_encode_rgba,
#ifdef ROSIE_HAS_DMABUF_VAAPI
    .encode_gpu      = ff_encode_gpu,
#else
    .encode_gpu      = NULL,
#endif
    .set_bitrate     = ff_set_bitrate,
    .set_10bit       = ff_set_10bit,
    .set_net_profile = ff_set_net_profile,
    .set_multi_slice = ff_set_multi_slice,
    .set_chroma_444  = ff_set_chroma_444,
    .destroy         = ff_destroy,
};

const RosieVideoEncBackend *rosie_video_enc_backend(void) {
    return &k_ffmpeg_video_enc;
}
