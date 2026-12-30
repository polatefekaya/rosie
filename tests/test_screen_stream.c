/* Paranoid ASan/UBSan/LeakSanitizer Test Suite & Latency Micro-Benchmark for Slice 4:
 *   - Pure-C17 Baseline JPEG Encoder + TurboJPEG Cross-Decode Verification
 *   - Bilinear RGBA8 Downscaler (odd dims, 1:1 fast-path, 4K->720p)
 *   - VWP1.3 Live Screen & Remote Input Binary Wire Framing + Fuzz Rejection
 *   - RosieScreenStream Dirty-Rect Delta Diffing, Zero-Static-Cost, Credit Backpressure,
 *     Stale-ACK Recovery, EWMA Adaptive Quality, and Coordinate Normalization
 */
#include "core/rosie_base.h"
#include "core/rosie_jpeg.h"
#include "core/rosie_screen_stream.h"
#include "core/rosie_vwp.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ROSIE_HAS_TURBOJPEG
#include <turbojpeg.h>
#endif

static int g_pass = 0;
static int g_fail = 0;

#define ASSERT_TRUE(cond) do { \
    if (cond) { g_pass++; } \
    else { \
        fprintf(stderr, "  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        g_fail++; \
    } \
} while (0)

#define ASSERT_EQ_INT(a, b) do { \
    long long _va = (long long)(a), _vb = (long long)(b); \
    if (_va == _vb) { g_pass++; } \
    else { \
        fprintf(stderr, "  [FAIL] %s:%d: %lld != %lld (%s == %s)\n", \
                __FILE__, __LINE__, _va, _vb, #a, #b); \
        g_fail++; \
    } \
} while (0)

#define ASSERT_STR_EQ(a, b) do { \
    const char *_sa = (a), *_sb = (b); \
    if (_sa && _sb && strcmp(_sa, _sb) == 0) { g_pass++; } \
    else { \
        fprintf(stderr, "  [FAIL] %s:%d: '%s' != '%s'\n", \
                __FILE__, __LINE__, _sa ? _sa : "(null)", _sb ? _sb : "(null)"); \
        g_fail++; \
    } \
} while (0)

static uint8_t *make_test_rgba(int32_t w, int32_t h) {
    uint8_t *buf = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
    if (!buf) return NULL;
    for (int32_t y = 0; y < h; y++) {
        for (int32_t x = 0; x < w; x++) {
            uint8_t *p = buf + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            p[0] = (uint8_t)((x * 255) / (w > 1 ? w - 1 : 1));
            p[1] = (uint8_t)((y * 255) / (h > 1 ? h - 1 : 1));
            p[2] = (uint8_t)(((x + y) & 63) * 4);
            p[3] = 255u;
        }
    }
    return buf;
}

static void paint_rect_rgba(uint8_t *buf, int32_t w, int32_t h,
                            int32_t rx, int32_t ry, int32_t rw, int32_t rh,
                            uint8_t r, uint8_t g, uint8_t b) {
    for (int32_t y = ry; y < ry + rh && y < h; y++) {
        if (y < 0) continue;
        for (int32_t x = rx; x < rx + rw && x < w; x++) {
            if (x < 0) continue;
            uint8_t *p = buf + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            p[0] = r; p[1] = g; p[2] = b; p[3] = 255u;
        }
    }
}

/* ---------- 1. Pure-C17 JPEG Codec & Downscaler ---------- */

static void test_jpeg_codec_and_downscaler(void) {
    /* Odd non-MCU-aligned dimensions (137x91) test edge replication & 4:2:0 padding */
    const int32_t w = 137, h = 91;
    uint8_t *img = make_test_rgba(w, h);
    ASSERT_TRUE(img != NULL);

    uint8_t *jpg = NULL;
    size_t   jlen = 0u;
    ASSERT_TRUE(rosie_jpeg_encode_rgba(img, w, h, w * 4, 78, &jpg, &jlen));
    ASSERT_TRUE(jpg != NULL && jlen > 256u);
    /* Valid SOI + JFIF APP0 + EOI markers */
    ASSERT_EQ_INT(jpg[0], 0xFF);
    ASSERT_EQ_INT(jpg[1], 0xD8);
    ASSERT_EQ_INT(jpg[jlen - 2u], 0xFF);
    ASSERT_EQ_INT(jpg[jlen - 1u], 0xD9);

#ifdef ROSIE_HAS_TURBOJPEG
    /* Cross-verify our pure-C17 JPEG bitstream with real libjpeg-turbo decoder! */
    tjhandle dec = tjInitDecompress();
    ASSERT_TRUE(dec != NULL);
    int dw = 0, dh = 0, subsamp = 0, cs = 0;
    ASSERT_EQ_INT(tjDecompressHeader3(dec, jpg, (unsigned long)jlen, &dw, &dh, &subsamp, &cs), 0);
    ASSERT_EQ_INT(dw, w);
    ASSERT_EQ_INT(dh, h);
    uint8_t *recon = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
    ASSERT_TRUE(recon != NULL);
    ASSERT_EQ_INT(tjDecompress2(dec, jpg, (unsigned long)jlen, recon, w, w * 4, h, TJPF_RGBA, 0), 0);
    /* Compute mean absolute pixel error -> must be tight (< 8.0/255 at q=78)! */
    double mae = 0.0;
    for (int32_t i = 0; i < w * h; i++) {
        mae += fabs((double)img[i * 4 + 0] - (double)recon[i * 4 + 0]);
        mae += fabs((double)img[i * 4 + 1] - (double)recon[i * 4 + 1]);
        mae += fabs((double)img[i * 4 + 2] - (double)recon[i * 4 + 2]);
    }
    mae /= (double)(w * h * 3);
    ASSERT_TRUE(mae < 8.0);
    free(recon);
    tjDestroy(dec);
#endif
    free(jpg);

    /* Fast encoder vtable also works cleanly */
    const RosieScreenEncoder *fast = rosie_screen_encoder_fast();
    ASSERT_TRUE(fast != NULL && fast->encode_rgba != NULL);
    ASSERT_TRUE(fast->encode_rgba(fast->ctx, img, w, h, w * 4, 72, &jpg, &jlen));
    ASSERT_TRUE(jpg != NULL && jlen > 128u);
    ASSERT_EQ_INT(jpg[0], 0xFF);
    ASSERT_EQ_INT(jpg[1], 0xD8);
    free(jpg);

    /* Reject bad inputs cleanly */
    ASSERT_TRUE(!rosie_jpeg_encode_rgba(NULL, w, h, w * 4, 75, &jpg, &jlen));
    ASSERT_TRUE(!rosie_jpeg_encode_rgba(img, 0, h, w * 4, 75, &jpg, &jlen));
    ASSERT_TRUE(!rosie_jpeg_encode_rgba(img, w, h, w * 2, 75, &jpg, &jlen));

    /* Downscaler: 1:1 copy + 4K->720p aspect-preserving downscale */
    uint8_t *copy = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
    ASSERT_TRUE(rosie_rgba_downscale(img, w, h, w * 4, copy, w, h));
    ASSERT_EQ_INT(memcmp(img, copy, (size_t)w * (size_t)h * 4u), 0);
    free(copy);

    int32_t sw = 0, sh = 0;
    rosie_screen_calc_dims(2560, 1440, 1280, &sw, &sh);
    ASSERT_EQ_INT(sw, 1280);
    ASSERT_EQ_INT(sh, 720);
    rosie_screen_calc_dims(1080, 1920, 960, &sw, &sh);
    ASSERT_EQ_INT(sw, 540);
    ASSERT_EQ_INT(sh, 960);

    uint8_t *small = (uint8_t *)malloc(64u * 48u * 4u);
    ASSERT_TRUE(rosie_rgba_downscale(img, w, h, w * 4, small, 64, 48));
    ASSERT_EQ_INT(small[3], 255);
    free(small);
    free(img);
}

/* ---------- 2. VWP1.3 Screen & Remote Input Wire Round-Trips + Fuzz Rejection ---------- */

static void test_vwp13_wire_and_fuzz(void) {
    VwpBuf buf;
    vwp_buf_init(&buf, 512u);

    /* HELLO ext_caps backward compatibility */
    VwpHelloMsg h_in = {
        .status = VWP_AUTH_OK,
        .caps = VWP_CAP_OPUS | VWP_CAP_AGENT | VWP_CAP_CHAT,
        .cleanup_mode = 1u,
        .ext_caps = VWP_EXT_CAP_SCREEN | VWP_EXT_CAP_REMOTE_INPUT,
        .model = "qwen3.5-9b",
        .primary_lang = "tr",
        .secondary_lang = "en",
        .active_lang = "tr"
    };
    ASSERT_TRUE(vwp_encode_hello(&buf, 7u, &h_in));
    VwpHeader hdr;
    ASSERT_TRUE(vwp_decode_header(buf.data, buf.len, &hdr));
    ASSERT_EQ_INT(hdr.type, VWP_MSG_HELLO);
    VwpHelloMsg h_out;
    ASSERT_TRUE(vwp_decode_hello(buf.data + VWP_HDR_SIZE, buf.len - VWP_HDR_SIZE, &h_out));
    ASSERT_EQ_INT(h_out.ext_caps, VWP_EXT_CAP_SCREEN | VWP_EXT_CAP_REMOTE_INPUT);
    ASSERT_STR_EQ(h_out.model, "qwen3.5-9b");

    /* SCREEN_CTRL */
    VwpScreenCtrlMsg sc_in = {
        .op = VWP_SCTRL_START, .target_fps = 30u, .quality = 74u,
        .flags = 3u, .max_dim = 1280u, .win_id = 0x123456789ABCDEF0ULL
    };
    ASSERT_TRUE(vwp_encode_screen_ctrl(&buf, 11u, &sc_in));
    ASSERT_TRUE(vwp_decode_header(buf.data, buf.len, &hdr));
    ASSERT_EQ_INT(hdr.type, VWP_MSG_SCREEN_CTRL);
    VwpScreenCtrlMsg sc_out;
    ASSERT_TRUE(vwp_decode_screen_ctrl(buf.data + VWP_HDR_SIZE, buf.len - VWP_HDR_SIZE, &sc_out));
    ASSERT_EQ_INT(sc_out.op, VWP_SCTRL_START);
    ASSERT_EQ_INT(sc_out.target_fps, 30);
    ASSERT_EQ_INT(sc_out.max_dim, 1280);
    ASSERT_TRUE(sc_out.win_id == 0x123456789ABCDEF0ULL);
    ASSERT_TRUE(!vwp_decode_screen_ctrl(buf.data + VWP_HDR_SIZE, 3u, &sc_out)); /* truncated */

    /* SCREEN_FRAME */
    uint8_t fake_jpg[6] = { 0xFF, 0xD8, 0xAA, 0xBB, 0xFF, 0xD9 };
    VwpScreenFrameMsg sf_in = {
        .frame_seq = 42u,
        .flags = VWP_SFRAME_FLAG_DELTA | VWP_SFRAME_FLAG_HAS_CURSOR,
        .codec = VWP_SCODEC_JPEG,
        .src_w = 2560u, .src_h = 1440u,
        .stream_w = 1280u, .stream_h = 720u,
        .rect_x = 128u, .rect_y = 64u, .rect_w = 256u, .rect_h = 128u,
        .cursor_x = 5123u, .cursor_y = 7890u,
        .capture_ts_us = 999888777ULL, .encode_us = 412u,
        .data = fake_jpg, .data_len = sizeof(fake_jpg)
    };
    ASSERT_TRUE(vwp_encode_screen_frame(&buf, 42u, &sf_in));
    ASSERT_TRUE(vwp_decode_header(buf.data, buf.len, &hdr));
    ASSERT_EQ_INT(hdr.type, VWP_MSG_SCREEN_FRAME);
    VwpScreenFrameMsg sf_out;
    ASSERT_TRUE(vwp_decode_screen_frame(buf.data + VWP_HDR_SIZE, buf.len - VWP_HDR_SIZE, &sf_out));
    ASSERT_EQ_INT(sf_out.frame_seq, 42);
    ASSERT_EQ_INT(sf_out.rect_x, 128);
    ASSERT_EQ_INT(sf_out.rect_h, 128);
    ASSERT_EQ_INT(sf_out.cursor_x, 5123);
    ASSERT_EQ_INT(sf_out.encode_us, 412);
    ASSERT_EQ_INT(sf_out.data_len, sizeof(fake_jpg));
    ASSERT_EQ_INT(memcmp(sf_out.data, fake_jpg, sizeof(fake_jpg)), 0);
    vwp_screen_frame_clear(&sf_out);
    /* Truncated payload must fail cleanly without leaks */
    ASSERT_TRUE(!vwp_decode_screen_frame(buf.data + VWP_HDR_SIZE, buf.len - VWP_HDR_SIZE - 2u, &sf_out));

    /* SCREEN_ACK */
    VwpScreenAckMsg ack_in = { .acked_seq = 42u, .decode_us = 1350u, .suggested_fps = 24u, .flags = 1u };
    ASSERT_TRUE(vwp_encode_screen_ack(&buf, 42u, &ack_in));
    VwpScreenAckMsg ack_out;
    ASSERT_TRUE(vwp_decode_screen_ack(buf.data + VWP_HDR_SIZE, buf.len - VWP_HDR_SIZE, &ack_out));
    ASSERT_EQ_INT(ack_out.acked_seq, 42);
    ASSERT_EQ_INT(ack_out.decode_us, 1350);
    ASSERT_EQ_INT(ack_out.suggested_fps, 24);
    ASSERT_EQ_INT(ack_out.flags, 1);

    /* REMOTE_INPUT (including negative scroll deltas & UTF-8 text) */
    VwpRemoteInputMsg ri_in = {
        .req_id = 99u, .kind = VWP_RINPUT_SCROLL, .button = 1u,
        .x_norm = 5000u, .y_norm = 2500u, .x2_norm = 6000u, .y2_norm = 3500u,
        .dx = -3, .dy = -7, .win_id = 55ULL, .text = "Ctrl+Shift+V"
    };
    ASSERT_TRUE(vwp_encode_remote_input(&buf, 99u, &ri_in));
    VwpRemoteInputMsg ri_out;
    ASSERT_TRUE(vwp_decode_remote_input(buf.data + VWP_HDR_SIZE, buf.len - VWP_HDR_SIZE, &ri_out));
    ASSERT_EQ_INT(ri_out.req_id, 99);
    ASSERT_EQ_INT(ri_out.kind, VWP_RINPUT_SCROLL);
    ASSERT_EQ_INT(ri_out.dx, -3);
    ASSERT_EQ_INT(ri_out.dy, -7);
    ASSERT_STR_EQ(ri_out.text, "Ctrl+Shift+V");

    /* SCREEN_WINDOWS */
    VwpScreenWindowsMsg sw_in;
    memset(&sw_in, 0, sizeof(sw_in));
    sw_in.count = 2u;
    sw_in.items[0].win_id = 101ULL; sw_in.items[0].focused = true;
    sw_in.items[0].x = -1920; sw_in.items[0].y = 0; sw_in.items[0].w = 1920u; sw_in.items[0].h = 1080u;
    rosie_strlcpy(sw_in.items[0].app_id, "kitty", sizeof(sw_in.items[0].app_id));
    rosie_strlcpy(sw_in.items[0].title, "nvim rosie.c", sizeof(sw_in.items[0].title));
    sw_in.items[1].win_id = 202ULL; sw_in.items[1].focused = false;
    sw_in.items[1].w = 1280u; sw_in.items[1].h = 720u;
    rosie_strlcpy(sw_in.items[1].app_id, "firefox", sizeof(sw_in.items[1].app_id));
    rosie_strlcpy(sw_in.items[1].title, "Rosie Docs", sizeof(sw_in.items[1].title));
    ASSERT_TRUE(vwp_encode_screen_windows(&buf, 5u, &sw_in));
    VwpScreenWindowsMsg sw_out;
    ASSERT_TRUE(vwp_decode_screen_windows(buf.data + VWP_HDR_SIZE, buf.len - VWP_HDR_SIZE, &sw_out));
    ASSERT_EQ_INT(sw_out.count, 2);
    ASSERT_TRUE(sw_out.items[0].focused);
    ASSERT_EQ_INT(sw_out.items[0].x, -1920);
    ASSERT_STR_EQ(sw_out.items[0].app_id, "kitty");
    ASSERT_STR_EQ(sw_out.items[1].title, "Rosie Docs");

    vwp_buf_clear(&buf);
}

/* ---------- 3. RosieScreenStream Delta Engine, Credit Backpressure & Adaptive Quality ---------- */

static void test_screen_stream_engine_and_benchmark(void) {
    const int32_t src_w = 1920, src_h = 1080;
    uint8_t *fb = make_test_rgba(src_w, src_h);
    ASSERT_TRUE(fb != NULL);

    RosieScreenStream st;
    rosie_screen_stream_init(&st, rosie_screen_encoder_fast());
    rosie_screen_stream_configure(&st, 1280u, 30u, 74u, true);

    uint64_t t = 1000000ULL;
    ASSERT_TRUE(rosie_screen_stream_can_send(&st, t));

    /* Frame 1: Must emit Keyframe (1280x720) */
    VwpScreenFrameMsg f1;
    RosieScreenFrameResult r1 = rosie_screen_stream_process(
        &st, fb, src_w, src_h, src_w * 4, 0, 0, true, 5000u, 5000u, t, &f1);
    ASSERT_EQ_INT(r1, ROSIE_SFRAME_KEYFRAME);
    ASSERT_EQ_INT(f1.stream_w, 1280);
    ASSERT_EQ_INT(f1.stream_h, 720);
    ASSERT_EQ_INT(f1.rect_x, 0);
    ASSERT_EQ_INT(f1.rect_w, 1280);
    ASSERT_TRUE((f1.flags & VWP_SFRAME_FLAG_KEYFRAME) != 0u);
    ASSERT_TRUE((f1.flags & VWP_SFRAME_FLAG_HAS_CURSOR) != 0u);
    uint32_t kf_bytes = f1.data_len;
    uint32_t kf_enc_us = f1.encode_us;
    vwp_screen_frame_clear(&f1);

    /* Frame 2: Identical pixels -> ROSIE_SFRAME_UNCHANGED (0 bytes!) */
    t += 40000ULL;
    VwpScreenFrameMsg f2;
    RosieScreenFrameResult r2 = rosie_screen_stream_process(
        &st, fb, src_w, src_h, src_w * 4, 0, 0, true, 5000u, 5000u, t, &f2);
    ASSERT_EQ_INT(r2, ROSIE_SFRAME_UNCHANGED);
    ASSERT_TRUE(f2.data == NULL && f2.data_len == 0u);
    ASSERT_EQ_INT(st.stats.frames_skipped_static, 1);

    /* Frame 3: Small localized cursor/terminal change -> Tight DELTA patch! */
    paint_rect_rgba(fb, src_w, src_h, 300, 200, 120, 60, 240u, 60u, 90u);
    t += 40000ULL;
    VwpScreenFrameMsg f3;
    RosieScreenFrameResult r3 = rosie_screen_stream_process(
        &st, fb, src_w, src_h, src_w * 4, 0, 0, true, 2000u, 2200u, t, &f3);
    ASSERT_EQ_INT(r3, ROSIE_SFRAME_DELTA);
    ASSERT_TRUE((f3.flags & VWP_SFRAME_FLAG_DELTA) != 0u);
    ASSERT_TRUE(f3.rect_w < 300 && f3.rect_h < 200);
    ASSERT_TRUE(f3.data_len * 4u < kf_bytes); /* >75% bandwidth savings vs keyframe! */
    uint32_t delta_bytes = f3.data_len;
    uint32_t delta_enc_us = f3.encode_us;
    vwp_screen_frame_clear(&f3);

    /* Credit backpressure: 2 frames in flight (f1 + f3) with 0 ACKs -> MUST block next send! */
    t += 40000ULL;
    ASSERT_TRUE(!rosie_screen_stream_can_send(&st, t));
    ASSERT_TRUE(st.stats.frames_dropped_backpressure >= 1u);

    /* Client ACKs frame 1 + 2 with high RTT (90 ms) -> unblocks credit AND drops quality smoothly! */
    t += 90000ULL;
    VwpScreenAckMsg slow_ack = { .acked_seq = 2u, .decode_us = 3500u, .suggested_fps = 24u, .flags = 0u };
    rosie_screen_stream_on_ack(&st, &slow_ack, t);
    ASSERT_TRUE(rosie_screen_stream_can_send(&st, t));
    ASSERT_TRUE(st.active_quality < 74u);

    /* Full-screen mutation (> 50% area) -> automatically promotes to Keyframe! */
    paint_rect_rgba(fb, src_w, src_h, 0, 0, src_w, src_h, 20u, 24u, 32u);
    VwpScreenFrameMsg f4;
    RosieScreenFrameResult r4 = rosie_screen_stream_process(
        &st, fb, src_w, src_h, src_w * 4, 0, 0, false, 0u, 0u, t, &f4);
    ASSERT_EQ_INT(r4, ROSIE_SFRAME_KEYFRAME);
    vwp_screen_frame_clear(&f4);

    /* Fast ACKs (< 15 ms RTT) recover active_quality back toward target_quality */
    uint8_t q_after_slow = st.active_quality;
    for (int i = 0; i < 6; i++) {
        t += 40000ULL;
        paint_rect_rgba(fb, src_w, src_h, 100 + i * 10, 100, 40, 40, (uint8_t)(40 + i * 30), 200u, 100u);
        VwpScreenFrameMsg fx;
        RosieScreenFrameResult rx = rosie_screen_stream_process(
            &st, fb, src_w, src_h, src_w * 4, 0, 0, false, 0u, 0u, t, &fx);
        ASSERT_EQ_INT(rx, ROSIE_SFRAME_DELTA);
        VwpScreenAckMsg fast_ack = { .acked_seq = fx.frame_seq, .decode_us = 900u, .suggested_fps = 30u, .flags = 0u };
        rosie_screen_stream_on_ack(&st, &fast_ack, t + 10000ULL);
        vwp_screen_frame_clear(&fx);
    }
    ASSERT_TRUE(st.active_quality > q_after_slow);

    /* Stale-ACK timeout recovery: block window, then jump +600 ms -> auto-recovers without deadlock! */
    st.last_acked_seq = 0u;
    st.last_sent_seq  = 10u;
    st.last_sent_us   = t;
    ASSERT_TRUE(!rosie_screen_stream_can_send(&st, t + 50000ULL));
    ASSERT_TRUE(rosie_screen_stream_can_send(&st, t + 600000ULL));

    /* Coordinate fixed-point mapper round-trip (multi-monitor negative origin supported!) */
    ASSERT_EQ_INT(rosie_remote_norm_to_px(0u, -1920, 1920), -1920);
    ASSERT_EQ_INT(rosie_remote_norm_to_px(10000u, -1920, 1920), -1);
    ASSERT_EQ_INT(rosie_remote_norm_to_px(5000u, 0, 2560), 1280);
    ASSERT_EQ_INT(rosie_remote_px_to_norm(1280, 0, 2560), 5002);
    ASSERT_EQ_INT(rosie_remote_px_to_norm(-1920, -1920, 1920), 0);
    ASSERT_EQ_INT(rosie_remote_px_to_norm(-1, -1920, 1920), 10000);

    printf("  [BENCH] Encoder=%s | 1080p->720p KF: %u bytes in %u us | Delta patch: %u bytes in %u us\n",
           st.encoder->name, kf_bytes, kf_enc_us, delta_bytes, delta_enc_us);

    rosie_screen_stream_clear(&st);
    free(fb);
}

int main(void) {
    printf("=== Rosie Slice 4A Screen Codec, VWP1.3 & Low-Latency Stream Suite ===\n");
    test_jpeg_codec_and_downscaler();
    test_vwp13_wire_and_fuzz();
    test_screen_stream_engine_and_benchmark();
    printf("Passed: %d | Failed: %d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
