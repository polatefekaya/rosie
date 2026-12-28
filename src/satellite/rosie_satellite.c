/* Standalone Zero-GTK Pure-C17 Reference Satellite (`src/satellite/rosie_satellite.c`).
 *
 * Designed for headless laptops, Raspberry Pi Zero 2 W, and DIY smart-speaker / SPI LCD pucks.
 * Compiles standalone with ONLY `src/core/` (ZERO GTK, ZERO Wayland, ZERO Vulkan, ZERO GPU):
 *
 *   gcc -std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow \
 *       -Werror=implicit-function-declaration -O2 -Isrc \
 *       src/satellite/rosie_satellite.c \
 *       src/core/rosie_base.c src/core/rosie_pqc.c src/core/rosie_vwp.c \
 *       src/core/rosie_pq_session.c src/core/rosie_glow.c \
 *       -lm -lpthread -o build/rosie-satellite
 *
 * Optional live TLS 1.3 + WebSocket build (still zero GTK/GPU): add `-DROSIE_HAS_TLS=1`
 * plus `src/core/rosie_tls.c src/core/rosie_ws.c` and link mbedTLS.
 *
 * Usage:
 *   rosie-satellite --self-test [--room living-room] [--token pin1234] [--bgra-out orb.bgra]
 *   rosie-satellite --room kitchen --server 192.168.1.42:7878 --token <token> --cert-pin <64-hex>
 */
#include "core/rosie_base.h"
#include "core/rosie_config.h"
#include "core/rosie_glow.h"
#include "core/rosie_pq_session.h"
#include "core/rosie_pqc.h"
#include "core/rosie_privacy.h"
#include "core/rosie_vwp.h"

#ifdef ROSIE_HAS_TLS
#include "core/rosie_tls.h"
#include "core/rosie_ws.h"
#endif

#include <ctype.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- Hardware SPI LCD / Framebuffer Display Hook ---------- */

typedef void (*RosieSatDisplayHook)(const uint8_t        *bgra,
                                    int                   w,
                                    int                   h,
                                    const VwpOrbStateMsg *orb,
                                    void                 *user);

typedef struct {
    char                room[48];
    char                server[128];
    char                token[128];
    char                pq_pin[128];
    char                cert_pin[65];
    char                hw_class[32];
    char                bgra_out_path[256];
    uint16_t            display_w;
    uint16_t            display_h;
    bool                self_test;
    bool                insecure_dev;
    bool                probe_live;
    bool                ansi_color;
    RosieSatDisplayHook display_hook;
    void               *display_user;
} SatConfig;

static bool is_valid_hex64(const char *s) {
    if (!s || strlen(s) != 64u) return false;
    for (size_t i = 0; i < 64u; i++) {
        if (!isxdigit((unsigned char)s[i])) return false;
    }
    return true;
}

/* ---------- Orb Palette & Living Glow Framebuffer Renderer ---------- */

static const char *halo_name(uint8_t halo) {
    switch ((RosiePrivacyHalo)halo) {
        case ROSIE_HALO_OWNER:     return "OWNER";
        case ROSIE_HALO_TRUSTED:   return "TRUSTED";
        case ROSIE_HALO_INCOGNITO: return "INCOGNITO";
        case ROSIE_HALO_APPROVAL:  return "APPROVAL";
        case ROSIE_HALO_LOCKED:    return "LOCKED";
        default:                   return "UNKNOWN";
    }
}

static const char *orb_phase_name(uint8_t phase) {
    switch (phase) {
        case 0u: return "IDLE";
        case 1u: return "LISTENING";
        case 2u: return "THINKING";
        case 3u: return "SPEAKING";
        case 4u: return "APPROVAL";
        default: return "ACTIVE";
    }
}

static void pick_orb_palette(uint8_t halo, RosieGlowRgb out[3]) {
    switch ((RosiePrivacyHalo)halo) {
        case ROSIE_HALO_TRUSTED:
            out[0] = (RosieGlowRgb){ 0.24, 0.80, 0.72 };
            out[1] = (RosieGlowRgb){ 0.26, 0.62, 0.96 };
            out[2] = (RosieGlowRgb){ 0.42, 0.90, 0.68 };
            break;
        case ROSIE_HALO_INCOGNITO:
            out[0] = (RosieGlowRgb){ 0.62, 0.34, 0.96 };
            out[1] = (RosieGlowRgb){ 0.40, 0.28, 0.78 };
            out[2] = (RosieGlowRgb){ 0.80, 0.46, 0.98 };
            break;
        case ROSIE_HALO_APPROVAL:
            out[0] = (RosieGlowRgb){ 1.00, 0.68, 0.20 };
            out[1] = (RosieGlowRgb){ 0.98, 0.38, 0.28 };
            out[2] = (RosieGlowRgb){ 1.00, 0.84, 0.34 };
            break;
        case ROSIE_HALO_LOCKED:
            out[0] = (RosieGlowRgb){ 0.96, 0.24, 0.30 };
            out[1] = (RosieGlowRgb){ 0.72, 0.16, 0.24 };
            out[2] = (RosieGlowRgb){ 0.98, 0.44, 0.36 };
            break;
        case ROSIE_HALO_OWNER:
        default:
            out[0] = (RosieGlowRgb){ 0.96, 0.42, 0.68 };
            out[1] = (RosieGlowRgb){ 0.60, 0.46, 0.98 };
            out[2] = (RosieGlowRgb){ 0.28, 0.76, 0.98 };
            break;
    }
}

/* Render one `VwpOrbStateMsg` into a premultiplied BGRA8 buffer using `rosie_glow_render_bgra`.
 * Clamps dimensions to [32..512] (matching `rosie_glow.c`'s 512-column fast gradient cache). */
static bool sat_render_orb_bgra(const VwpOrbStateMsg *orb,
                                double                anim_time,
                                uint8_t              *bgra_out,
                                int                   w,
                                int                   h) {
    if (!orb || !bgra_out || w < 32 || h < 32 || w > 512 || h > 512) return false;

    double rms_lo = (double)orb->rms_lo_u8 / 255.0;
    double rms_hi = (double)orb->rms_hi_u8 / 255.0;
    double voice  = (rms_lo > rms_hi) ? rms_lo : rms_hi;

    RosieGlowParams gp = {0};
    gp.surf_w         = (double)w;
    gp.surf_h         = (double)h;
    gp.pill_w         = (double)w * (0.46 + 0.12 * voice);
    gp.pill_h         = (double)h * (0.30 + 0.10 * voice);
    gp.pill_cx        = (double)w * 0.5;
    gp.pill_cy        = (double)h * 0.5;
    gp.position       = ROSIE_POS_CENTER;
    gp.glow_intensity = 1.25;
    gp.enter_progress = 1.0;
    gp.voice_level    = voice;
    gp.anim_time      = anim_time;
    gp.edit_mode      = (orb->halo == (uint8_t)ROSIE_HALO_APPROVAL);

    switch (orb->phase) {
        case 0u: gp.mode = ROSIE_GLOW_PAUSED;       break;
        case 1u: gp.mode = ROSIE_GLOW_RECORDING;    break;
        case 2u: gp.mode = ROSIE_GLOW_TRANSCRIBING; break;
        case 3u: gp.mode = ROSIE_GLOW_DONE;         break;
        case 4u: gp.mode = ROSIE_GLOW_WARNING;      break;
        default: gp.mode = ROSIE_GLOW_RECORDING;    break;
    }
    pick_orb_palette(orb->halo, gp.palette);

    rosie_glow_render_bgra(bgra_out, w, h, &gp);
    return true;
}

/* Downsample the BGRA living-orb buffer into a compact terminal ASCII/ANSI orb preview. */
static void sat_render_ascii_orb(const uint8_t        *bgra,
                                 int                   w,
                                 int                   h,
                                 const VwpOrbStateMsg *orb,
                                 bool                  ansi_color) {
    static const char kRamp[] = " .:-=+*#%@";
    const int cols = 28;
    const int rows = 11;

    printf("  [ORB] phase=%s halo=%s lo=%u hi=%u caption=\"%s\"\n",
           orb_phase_name(orb->phase), halo_name(orb->halo),
           (unsigned)orb->rms_lo_u8, (unsigned)orb->rms_hi_u8,
           orb->caption[0] ? orb->caption : "");

    for (int ry = 0; ry < rows; ry++) {
        printf("    ");
        int sy = (ry * h) / rows;
        for (int rx = 0; rx < cols; rx++) {
            int sx = (rx * w) / cols;
            const uint8_t *px = bgra + ((size_t)sy * (size_t)w + (size_t)sx) * 4u;
            uint8_t b = px[0], g = px[1], r = px[2], a = px[3];
            /* Circular mask around the orb center for a clean round puck preview */
            double nx = ((double)rx + 0.5) / (double)cols * 2.0 - 1.0;
            double ny = ((double)ry + 0.5) / (double)rows * 2.0 - 1.0;
            if (nx * nx + ny * ny > 1.05) {
                putchar(' ');
                continue;
            }
            unsigned luma = (unsigned)((r * 30u + g * 59u + b * 11u) / 100u);
            unsigned lvl  = (luma > (unsigned)a) ? luma : (unsigned)a;
            size_t idx = (size_t)((lvl * (sizeof(kRamp) - 2u)) / 255u);
            char ch = kRamp[idx];
            if (ansi_color && ch != ' ') {
                printf("\x1b[38;2;%u;%u;%um%c\x1b[0m",
                       (unsigned)r, (unsigned)g, (unsigned)b, ch);
            } else {
                putchar(ch);
            }
        }
        putchar('\n');
    }
}

/* Example SPI LCD / file sink hook invoked whenever a new BGRA orb frame is rasterized. */
static void sat_default_display_hook(const uint8_t        *bgra,
                                     int                   w,
                                     int                   h,
                                     const VwpOrbStateMsg *orb,
                                     void                 *user) {
    const SatConfig *cfg = (const SatConfig *)user;
    if (!cfg || !bgra || !orb) return;

    if (cfg->bgra_out_path[0]) {
        size_t bytes = (size_t)w * (size_t)h * 4u;
        FILE *fp = fopen(cfg->bgra_out_path, "wb");
        if (fp) {
            (void)fwrite(bgra, 1u, bytes, fp);
            fclose(fp);
        }
    }
    sat_render_ascii_orb(bgra, w, h, orb, cfg->ansi_color);
}

/* ---------- In-Process VWP1.2 Hybrid PQ-E2EE Loopback Self-Test ---------- */

#define SAT_CHECK(cond, msg)                                                 \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "[FAIL] %s (line %d)\n", (msg), __LINE__);       \
            goto fail;                                                       \
        }                                                                    \
    } while (0)

static bool send_enc_roundtrip(RosiePqSession *tx,
                               RosiePqSession *rx,
                               uint32_t        outer_seq,
                               const VwpBuf   *plain_in,
                               VwpBuf         *wire_out,
                               VwpBuf         *plain_out) {
    if (!rosie_pq_session_wrap_frame(tx, outer_seq, plain_in->data, plain_in->len, wire_out)) {
        return false;
    }
    if (!rosie_pq_session_unwrap_frame(rx, wire_out->data, wire_out->len, plain_out)) {
        return false;
    }
    return plain_out->len == plain_in->len &&
           memcmp(plain_out->data, plain_in->data, plain_in->len) == 0;
}

static int run_self_test(const SatConfig *cfg) {
    int rc = 1;
    RosiePqSession srv = {0};
    RosiePqSession cli = {0};
    RosiePqSession mitm = {0};

    VwpBuf frame_plain = {0};
    VwpBuf frame_wire  = {0};
    VwpBuf frame_dec   = {0};
    VwpBuf frame_init  = {0};
    uint8_t *bgra      = NULL;
    VwpVaultRespMsg vresp_dec = {0};

    vwp_buf_init(&frame_plain, 512u);
    vwp_buf_init(&frame_wire,  1536u);
    vwp_buf_init(&frame_dec,   512u);
    vwp_buf_init(&frame_init,  1536u);

    const char *pin = cfg->token[0] ? cfg->token : "rosie-sat-pin-4829";
    printf("rosie-satellite self-test (VWP1.2 Hybrid X25519+ML-KEM-768 E2EE)\n");
    printf("  room=\"%s\" hw=\"%s\" display=%ux%u\n",
           cfg->room, cfg->hw_class, (unsigned)cfg->display_w, (unsigned)cfg->display_h);

    /* 1. 1-RTT Hybrid PQ Handshake over VWP_MSG_PQ_INIT frames */
    uint8_t srv_pk[ROSIE_HYBRID_PK_BYTES];
    uint8_t srv_nonce[ROSIE_PQ_NONCE_BYTES];
    uint8_t cli_ct[ROSIE_HYBRID_CT_BYTES];
    uint8_t cli_nonce[ROSIE_PQ_NONCE_BYTES];

    SAT_CHECK(rosie_pq_session_server_init(&srv, srv_pk, srv_nonce), "server_init");
    SAT_CHECK(vwp_encode_pq_init_server(&frame_init, 1u, srv_pk, srv_nonce), "encode pq_init server");

    VwpHeader hdr = {0};
    VwpPqInitMsg pq_srv_msg = {0};
    SAT_CHECK(vwp_decode_header(frame_init.data, frame_init.len, &hdr) &&
              hdr.type == VWP_MSG_PQ_INIT, "decode pq_init server hdr");
    SAT_CHECK(vwp_decode_pq_init(frame_init.data + VWP_HDR_SIZE,
                                 frame_init.len - VWP_HDR_SIZE, &pq_srv_msg), "decode pq_init server");
    SAT_CHECK(pq_srv_msg.kind == VWP_PQ_INIT_SERVER && pq_srv_msg.data_len == VWP_PQ_PK_BYTES,
              "pq_init server kind/len");

    SAT_CHECK(rosie_pq_session_client_finish(&cli, pq_srv_msg.data, pq_srv_msg.nonce,
                                             cli_ct, cli_nonce, pin), "client_finish");
    SAT_CHECK(vwp_encode_pq_init_client(&frame_init, 2u, cli_ct, cli_nonce), "encode pq_init client");

    VwpPqInitMsg pq_cli_msg = {0};
    SAT_CHECK(vwp_decode_header(frame_init.data, frame_init.len, &hdr) &&
              hdr.type == VWP_MSG_PQ_INIT, "decode pq_init client hdr");
    SAT_CHECK(vwp_decode_pq_init(frame_init.data + VWP_HDR_SIZE,
                                 frame_init.len - VWP_HDR_SIZE, &pq_cli_msg), "decode pq_init client");
    SAT_CHECK(pq_cli_msg.kind == VWP_PQ_INIT_CLIENT && pq_cli_msg.data_len == VWP_PQ_CT_BYTES,
              "pq_init client kind/len");

    SAT_CHECK(rosie_pq_session_server_finish(&srv, pq_cli_msg.data, pq_cli_msg.nonce, pin),
              "server_finish");
    SAT_CHECK(rosie_ct_memeq(srv.session_id, cli.session_id, ROSIE_SHA256_BYTES),
              "matching PQ session_id");
    SAT_CHECK(rosie_ct_memeq(srv.tx_key, cli.rx_key, ROSIE_AES256_KEY_BYTES) &&
              rosie_ct_memeq(cli.tx_key, srv.rx_key, ROSIE_AES256_KEY_BYTES),
              "directional traffic keys");
    SAT_CHECK(!rosie_pq_session_needs_rekey(&cli, 0) && !rosie_pq_session_needs_rekey(&srv, 0),
              "fresh session does not need rekey");
    printf("  [OK] 1-RTT Hybrid X25519+ML-KEM-768 handshake (pk=%uB ct=%uB)\n",
           VWP_PQ_PK_BYTES, VWP_PQ_CT_BYTES);

    /* 2. Client -> Server: Encrypted VWP_MSG_SAT_HELLO */
    VwpSatHelloMsg sh = {0};
    rosie_strlcpy(sh.room, cfg->room, sizeof(sh.room));
    rosie_strlcpy(sh.hw_class, cfg->hw_class, sizeof(sh.hw_class));
    sh.sat_caps  = VWP_SAT_CAP_MIC | VWP_SAT_CAP_SPEAKER | VWP_SAT_CAP_DISPLAY | VWP_SAT_CAP_WAKE;
    sh.display_w = cfg->display_w;
    sh.display_h = cfg->display_h;

    SAT_CHECK(vwp_encode_sat_hello(&frame_plain, 10u, &sh), "encode SAT_HELLO");
    SAT_CHECK(send_enc_roundtrip(&cli, &srv, 10u, &frame_plain, &frame_wire, &frame_dec),
              "PQ roundtrip SAT_HELLO");

    VwpSatHelloMsg sh_dec = {0};
    SAT_CHECK(vwp_decode_header(frame_dec.data, frame_dec.len, &hdr) &&
              hdr.type == VWP_MSG_SAT_HELLO, "SAT_HELLO inner hdr");
    SAT_CHECK(vwp_decode_sat_hello(frame_dec.data + VWP_HDR_SIZE,
                                   frame_dec.len - VWP_HDR_SIZE, &sh_dec), "decode SAT_HELLO");
    SAT_CHECK(rosie_str_eq(sh_dec.room, sh.room) &&
              rosie_str_eq(sh_dec.hw_class, sh.hw_class) &&
              sh_dec.sat_caps == sh.sat_caps &&
              sh_dec.display_w == sh.display_w &&
              sh_dec.display_h == sh.display_h, "SAT_HELLO field match");
    printf("  [OK] VWP_MSG_SAT_HELLO encrypted roundtrip (wire=%zuB)\n", frame_wire.len);

    /* Replay & bit-flip rejection check on the wire frame we just unwrapped */
    SAT_CHECK(!rosie_pq_session_unwrap_frame(&srv, frame_wire.data, frame_wire.len, &frame_dec),
              "replay attack must be rejected");
    frame_wire.data[frame_wire.len - 1u] ^= 0x01u;
    SAT_CHECK(!rosie_pq_session_unwrap_frame(&srv, frame_wire.data, frame_wire.len, &frame_dec),
              "tampered tag must be rejected");

    /* 3. Server -> Client: Encrypted VWP_MSG_SPEAKER_CTX */
    VwpSpeakerCtxMsg sctx = {0};
    rosie_strlcpy(sctx.speaker_name, "Polat", sizeof(sctx.speaker_name));
    sctx.role          = (uint8_t)ROSIE_ROLE_OWNER;
    sctx.halo          = (uint8_t)ROSIE_HALO_OWNER;
    sctx.is_co_speaker = false;
    rosie_strlcpy(sctx.lang, "en", sizeof(sctx.lang));

    SAT_CHECK(vwp_encode_speaker_ctx(&frame_plain, 11u, &sctx), "encode SPEAKER_CTX");
    SAT_CHECK(send_enc_roundtrip(&srv, &cli, 11u, &frame_plain, &frame_wire, &frame_dec),
              "PQ roundtrip SPEAKER_CTX");
    VwpSpeakerCtxMsg sctx_dec = {0};
    SAT_CHECK(vwp_decode_header(frame_dec.data, frame_dec.len, &hdr) &&
              hdr.type == VWP_MSG_SPEAKER_CTX, "SPEAKER_CTX inner hdr");
    SAT_CHECK(vwp_decode_speaker_ctx(frame_dec.data + VWP_HDR_SIZE,
                                     frame_dec.len - VWP_HDR_SIZE, &sctx_dec), "decode SPEAKER_CTX");
    SAT_CHECK(rosie_str_eq(sctx_dec.speaker_name, "Polat") &&
              sctx_dec.role == sctx.role &&
              sctx_dec.halo == sctx.halo &&
              sctx_dec.is_co_speaker == false &&
              rosie_str_eq(sctx_dec.lang, "en"), "SPEAKER_CTX field match");

    /* 4. Server -> Client: Encrypted VWP_MSG_ORB_STATE + BGRA & ASCII Orb Render */
    VwpOrbStateMsg orb = {0};
    orb.phase     = 1u; /* LISTENING */
    orb.halo      = (uint8_t)ROSIE_HALO_OWNER;
    orb.rms_lo_u8 = 184u;
    orb.rms_hi_u8 = 92u;
    rosie_strlcpy(orb.caption, "Listening in living-room...", sizeof(orb.caption));

    SAT_CHECK(vwp_encode_orb_state(&frame_plain, 12u, &orb), "encode ORB_STATE");
    SAT_CHECK(send_enc_roundtrip(&srv, &cli, 12u, &frame_plain, &frame_wire, &frame_dec),
              "PQ roundtrip ORB_STATE");
    VwpOrbStateMsg orb_dec = {0};
    SAT_CHECK(vwp_decode_header(frame_dec.data, frame_dec.len, &hdr) &&
              hdr.type == VWP_MSG_ORB_STATE, "ORB_STATE inner hdr");
    SAT_CHECK(vwp_decode_orb_state(frame_dec.data + VWP_HDR_SIZE,
                                   frame_dec.len - VWP_HDR_SIZE, &orb_dec), "decode ORB_STATE");
    SAT_CHECK(orb_dec.phase == orb.phase && orb_dec.halo == orb.halo &&
              orb_dec.rms_lo_u8 == orb.rms_lo_u8 && orb_dec.rms_hi_u8 == orb.rms_hi_u8 &&
              rosie_str_eq(orb_dec.caption, orb.caption), "ORB_STATE field match");
    printf("  [OK] VWP_MSG_ORB_STATE encrypted roundtrip (inner=%zuB wire=%zuB)\n",
           frame_plain.len, frame_wire.len);

    int rw = (int)ROSIE_CLAMP(cfg->display_w, 32u, 512u);
    int rh = (int)ROSIE_CLAMP(cfg->display_h, 32u, 512u);
    bgra = (uint8_t *)malloc((size_t)rw * (size_t)rh * 4u);
    SAT_CHECK(bgra != NULL, "alloc BGRA framebuffer");
    SAT_CHECK(sat_render_orb_bgra(&orb_dec, 1.25, bgra, rw, rh), "render BGRA orb");

    /* Confirm non-blank glow pixels were written for SPI LCD output */
    uint64_t alpha_sum = 0u;
    size_t px_count = (size_t)rw * (size_t)rh;
    for (size_t i = 0; i < px_count; i++) {
        alpha_sum += bgra[i * 4u + 3u];
    }
    SAT_CHECK(alpha_sum > 0u, "non-blank BGRA orb texture");
    if (cfg->display_hook) {
        cfg->display_hook(bgra, rw, rh, &orb_dec, cfg->display_user);
    }

    /* 5. Server <-> Client: Encrypted VWP_MSG_APPROVAL_REQ & VWP_MSG_APPROVAL_RESP */
    VwpApprovalReqMsg areq = {0};
    areq.req_id = 77u;
    rosie_strlcpy(areq.action, "delete_file", sizeof(areq.action));
    rosie_strlcpy(areq.target, "/vault/private/old_keys.bak", sizeof(areq.target));
    rosie_strlcpy(areq.detail, "Tier-2 destructive file deletion requires confirmation", sizeof(areq.detail));
    rosie_strlcpy(areq.tier2_code, "4829", sizeof(areq.tier2_code));

    SAT_CHECK(vwp_encode_approval_req(&frame_plain, 13u, &areq), "encode APPROVAL_REQ");
    SAT_CHECK(send_enc_roundtrip(&srv, &cli, 13u, &frame_plain, &frame_wire, &frame_dec),
              "PQ roundtrip APPROVAL_REQ");
    VwpApprovalReqMsg areq_dec = {0};
    SAT_CHECK(vwp_decode_header(frame_dec.data, frame_dec.len, &hdr) &&
              hdr.type == VWP_MSG_APPROVAL_REQ, "APPROVAL_REQ inner hdr");
    SAT_CHECK(vwp_decode_approval_req(frame_dec.data + VWP_HDR_SIZE,
                                      frame_dec.len - VWP_HDR_SIZE, &areq_dec), "decode APPROVAL_REQ");
    SAT_CHECK(areq_dec.req_id == 77u &&
              rosie_str_eq(areq_dec.action, areq.action) &&
              rosie_str_eq(areq_dec.target, areq.target) &&
              rosie_str_eq(areq_dec.detail, areq.detail) &&
              rosie_str_eq(areq_dec.tier2_code, "4829"), "APPROVAL_REQ field match");

    VwpApprovalRespMsg aresp = {0};
    aresp.req_id   = areq_dec.req_id;
    aresp.approved = true;
    rosie_strlcpy(aresp.code, areq_dec.tier2_code, sizeof(aresp.code));

    SAT_CHECK(vwp_encode_approval_resp(&frame_plain, 14u, &aresp), "encode APPROVAL_RESP");
    SAT_CHECK(send_enc_roundtrip(&cli, &srv, 14u, &frame_plain, &frame_wire, &frame_dec),
              "PQ roundtrip APPROVAL_RESP");
    VwpApprovalRespMsg aresp_dec = {0};
    SAT_CHECK(vwp_decode_header(frame_dec.data, frame_dec.len, &hdr) &&
              hdr.type == VWP_MSG_APPROVAL_RESP, "APPROVAL_RESP inner hdr");
    SAT_CHECK(vwp_decode_approval_resp(frame_dec.data + VWP_HDR_SIZE,
                                       frame_dec.len - VWP_HDR_SIZE, &aresp_dec), "decode APPROVAL_RESP");
    SAT_CHECK(aresp_dec.req_id == 77u && aresp_dec.approved &&
              rosie_str_eq(aresp_dec.code, "4829"), "APPROVAL_RESP field match");
    printf("  [OK] VWP_MSG_APPROVAL_REQ/RESP encrypted roundtrip (req_id=%u code=%s)\n",
           (unsigned)aresp_dec.req_id, aresp_dec.code);

    /* 6. Client <-> Server: Encrypted VWP_MSG_VAULT_QUERY & VWP_MSG_VAULT_RESP */
    VwpVaultQueryMsg vq = {0};
    vq.req_id = 91u;
    rosie_strlcpy(vq.query, "Q4 roadmap meeting action items", sizeof(vq.query));
    SAT_CHECK(vwp_encode_vault_query(&frame_plain, 15u, &vq), "encode VAULT_QUERY");
    SAT_CHECK(send_enc_roundtrip(&cli, &srv, 15u, &frame_plain, &frame_wire, &frame_dec),
              "PQ roundtrip VAULT_QUERY");
    VwpVaultQueryMsg vq_dec = {0};
    SAT_CHECK(vwp_decode_header(frame_dec.data, frame_dec.len, &hdr) &&
              hdr.type == VWP_MSG_VAULT_QUERY, "VAULT_QUERY inner hdr");
    SAT_CHECK(vwp_decode_vault_query(frame_dec.data + VWP_HDR_SIZE,
                                     frame_dec.len - VWP_HDR_SIZE, &vq_dec), "decode VAULT_QUERY");
    SAT_CHECK(vq_dec.req_id == 91u && rosie_str_eq(vq_dec.query, vq.query), "VAULT_QUERY match");

    VwpVaultRespMsg vresp = {
        .req_id  = 91u,
        .ok      = true,
        .results = "1. Ship VWP1.2 PQ-E2EE\n2. Test Pi Zero 2 W satellite",
    };
    SAT_CHECK(vwp_encode_vault_resp(&frame_plain, 16u, &vresp), "encode VAULT_RESP");
    SAT_CHECK(send_enc_roundtrip(&srv, &cli, 16u, &frame_plain, &frame_wire, &frame_dec),
              "PQ roundtrip VAULT_RESP");
    SAT_CHECK(vwp_decode_header(frame_dec.data, frame_dec.len, &hdr) &&
              hdr.type == VWP_MSG_VAULT_RESP, "VAULT_RESP inner hdr");
    SAT_CHECK(vwp_decode_vault_resp(frame_dec.data + VWP_HDR_SIZE,
                                    frame_dec.len - VWP_HDR_SIZE, &vresp_dec), "decode VAULT_RESP");
    SAT_CHECK(vresp_dec.req_id == 91u && vresp_dec.ok &&
              vresp_dec.results && rosie_str_eq(vresp_dec.results, vresp.results),
              "VAULT_RESP field match");

    /* 7. Wrong-PIN MITM check: mismatched device PIN must derive different keys and reject */
    uint8_t m_pk[ROSIE_HYBRID_PK_BYTES], m_snonce[ROSIE_PQ_NONCE_BYTES];
    uint8_t m_ct[ROSIE_HYBRID_CT_BYTES], m_cnonce[ROSIE_PQ_NONCE_BYTES];
    RosiePqSession m_srv = {0};
    SAT_CHECK(rosie_pq_session_server_init(&m_srv, m_pk, m_snonce), "mitm srv init");
    SAT_CHECK(rosie_pq_session_client_finish(&mitm, m_pk, m_snonce, m_ct, m_cnonce, "wrong-pin"),
              "mitm cli finish");
    SAT_CHECK(rosie_pq_session_server_finish(&m_srv, m_ct, m_cnonce, "right-pin"),
              "mitm srv finish");
    SAT_CHECK(!send_enc_roundtrip(&mitm, &m_srv, 1u, &frame_plain, &frame_wire, &frame_dec),
              "wrong-PIN MITM must fail GCM authentication");
    rosie_pq_session_clear(&m_srv);
    printf("  [OK] Replay, bit-flip, and wrong-PIN MITM defenses verified\n");

    printf("PASS: rosie-satellite VWP1.2 PQ-E2EE self-test complete.\n");
    rc = 0;

fail:
    vwp_vault_resp_clear(&vresp_dec);
    free(bgra);
    vwp_buf_clear(&frame_plain);
    vwp_buf_clear(&frame_wire);
    vwp_buf_clear(&frame_dec);
    vwp_buf_clear(&frame_init);
    rosie_pq_session_clear(&srv);
    rosie_pq_session_clear(&cli);
    rosie_pq_session_clear(&mitm);
    return rc;
}

/* ---------- Optional Live TLS 1.3 + WebSocket + VWP1.2 Hybrid PQ-E2EE Satellite Mode ---------- */

#ifdef ROSIE_HAS_TLS
static volatile sig_atomic_t g_sat_stop = 0;

static void sat_on_signal(int sig) {
    (void)sig;
    g_sat_stop = 1;
}

static bool parse_host_port(const char *spec, char *host_out, size_t host_cap, int *port_out) {
    if (!spec || !spec[0] || !host_out || host_cap < 2u || !port_out) return false;
    if (spec[0] == '[') {
        const char *rb = strchr(spec + 1, ']');
        if (!rb || rb == spec + 1) return false;
        size_t hlen = (size_t)(rb - (spec + 1));
        if (hlen >= host_cap) hlen = host_cap - 1u;
        memcpy(host_out, spec + 1, hlen);
        host_out[hlen] = '\0';
        if (rb[1] == '\0') {
            *port_out = ROSIE_DEFAULT_PORT;
            return true;
        }
        if (rb[1] != ':' || !rb[2]) return false;
        int p = atoi(rb + 2);
        if (p <= 0 || p > 65535) return false;
        *port_out = p;
        return true;
    }
    const char *first_colon = strchr(spec, ':');
    const char *last_colon  = strrchr(spec, ':');
    /* Bare IPv6 literal with multiple colons and no brackets: treat whole string as host */
    if (!last_colon || last_colon == spec || first_colon != last_colon) {
        rosie_strlcpy(host_out, spec, host_cap);
        *port_out = ROSIE_DEFAULT_PORT;
        return true;
    }
    size_t hlen = (size_t)(last_colon - spec);
    if (hlen >= host_cap) hlen = host_cap - 1u;
    memcpy(host_out, spec, hlen);
    host_out[hlen] = '\0';
    int p = atoi(last_colon + 1);
    if (p <= 0 || p > 65535) return false;
    *port_out = p;
    return true;
}

/* Poll for the next WebSocket binary frame within `timeout_ms`.
 * Returns: 1 = binary frame ready in `wsr->msg_buf[0..wsr->msg_len]`, 0 = timeout, -1 = closed/error. */
static int sat_ws_recv_binary(RosieTlsConn *conn, RosieWsReader *wsr, int timeout_ms) {
    int64_t deadline = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000LL;
    for (;;) {
        RosieWsEvent ev = rosie_ws_poll_read(conn, wsr);
        if (ev == ROSIE_WS_MSG_BINARY) {
            return 1;
        }
        if (ev == ROSIE_WS_MSG_PING) {
            (void)rosie_ws_send_frame(conn, ROSIE_WS_OP_PONG, true,
                                      wsr->ctrl_buf, wsr->ctrl_len, 1000);
            continue;
        }
        if (ev == ROSIE_WS_MSG_PONG) {
            continue;
        }
        if (ev == ROSIE_WS_MSG_CLOSE || ev == ROSIE_WS_MSG_ERR) {
            return -1;
        }
        int64_t rem_us = deadline - rosie_time_monotonic_us();
        if (rem_us <= 0 || g_sat_stop) return 0;
        int wait_ms = (int)(rem_us / 1000LL);
        if (wait_ms > 50) wait_ms = 50;
        if (wait_ms < 1)  wait_ms = 1;
        if (!rosie_tls_has_pending(conn)) {
            (void)rosie_sock_wait_io(rosie_tls_fd(conn), true, false, wait_ms);
        }
    }
}

static bool sat_send_pq_wrapped(RosieTlsConn   *conn,
                                RosiePqSession *pq,
                                uint32_t        outer_seq,
                                const VwpBuf   *plain,
                                VwpBuf         *wire_scratch) {
    if (!rosie_pq_session_wrap_frame(pq, outer_seq, plain->data, plain->len, wire_scratch)) {
        return false;
    }
    return rosie_ws_send_frame(conn, ROSIE_WS_OP_BINARY, true,
                               wire_scratch->data, wire_scratch->len, 3000);
}

static int run_live_client(const SatConfig *cfg) {
    int rc = 1;
    char host[128] = {0};
    int port = ROSIE_DEFAULT_PORT;
    if (!parse_host_port(cfg->server, host, sizeof(host), &port)) {
        fprintf(stderr, "rosie-satellite: invalid --server '%s' (expected host:port)\n", cfg->server);
        return 2;
    }
    if (!cfg->cert_pin[0] && !cfg->insecure_dev) {
        fprintf(stderr,
                "rosie-satellite: --cert-pin <64-hex> is required for live TLS "
                "(or pass --insecure-dev explicitly for local development)\n");
        return 2;
    }
    if (!rosie_net_init()) {
        fprintf(stderr, "rosie-satellite: network init failed\n");
        return 1;
    }

    RosieTlsClientCtx *tctx = rosie_tls_client_ctx_create();
    if (!tctx) {
        fprintf(stderr, "rosie-satellite: TLS client context creation failed\n");
        return 1;
    }
    RosieSocket fd = rosie_sock_connect(host, port, 5000);
    if (fd == ROSIE_INVALID_SOCKET) {
        fprintf(stderr, "rosie-satellite: failed to connect to %s:%d\n", host, port);
        rosie_tls_client_ctx_destroy(tctx);
        return 1;
    }

    const char *pin = cfg->cert_pin[0] ? cfg->cert_pin : NULL;
    RosieTlsConn *conn = rosie_tls_connect_new(tctx, fd, host, pin);
    if (!conn) {
        /* rosie_tls_connect_new() unconditionally takes ownership of fd and closes it on failure. */
        fprintf(stderr, "rosie-satellite: TLS connection setup failed\n");
        rosie_tls_client_ctx_destroy(tctx);
        return 1;
    }
    int hs = rosie_tls_handshake_blocking(conn, 5000);
    if (hs != ROSIE_TLS_OK) {
        fprintf(stderr, "rosie-satellite: TLS handshake failed (%s)\n",
                hs == ROSIE_TLS_PIN_FAIL ? "certificate pin mismatch" : "TLS error");
        rosie_tls_close(conn);
        rosie_tls_client_ctx_destroy(tctx);
        return 1;
    }
    const char *tls_ver = rosie_tls_conn_version(conn);
    char peer_fp[65] = "";
    (void)rosie_tls_conn_peer_fingerprint(conn, peer_fp);
    const char *pq_pin = cfg->pq_pin[0] ? cfg->pq_pin : (cfg->token[0] ? cfg->token : NULL);

    RosieWsReader wsr = {0};
    rosie_ws_reader_init(&wsr, false);
    RosiePqSession pq = {0};
    RosiePqSession pq_prev = {0};
    bool pq_prev_valid = false;
    bool rekey_inflight = false;
    VwpBuf plain = {0}, wire = {0}, dec = {0};
    uint8_t *bgra = NULL;
    vwp_buf_init(&plain, 512u);
    vwp_buf_init(&wire,  1536u);
    vwp_buf_init(&dec,   512u);

    if (!rosie_ws_client_handshake(conn, host, port, "/vwp1", &wsr, 5000)) {
        fprintf(stderr, "rosie-satellite: WebSocket upgrade (/vwp1) failed\n");
        goto cleanup;
    }
    printf("rosie-satellite: connected %s:%d (%s, pin=%s)\n",
           host, port, tls_ver && tls_ver[0] ? tls_ver : "TLS",
           pin ? "pinned" : "insecure-dev");

    /* 2. H-01: Live 1-RTT Hybrid X25519 + ML-KEM-768 PQ-E2EE Handshake BEFORE VWP_MSG_AUTH,
     *    channel-bound to the server's TLS certificate SHA-256 fingerprint. */
    uint32_t seq = 1u;
    VwpHeader hdr = {0};
    if (!vwp_encode_simple(&wire, VWP_MSG_PQ_INIT, 0u, seq++) ||
        !rosie_ws_send_frame(conn, ROSIE_WS_OP_BINARY, true, wire.data, wire.len, 3000)) {
        fprintf(stderr, "rosie-satellite: failed to send VWP_MSG_PQ_INIT request\n");
        goto cleanup;
    }
    if (sat_ws_recv_binary(conn, &wsr, 5000) != 1) {
        fprintf(stderr, "rosie-satellite: timed out waiting for server VWP_MSG_PQ_INIT\n");
        goto cleanup;
    }
    VwpPqInitMsg pq_srv = {0};
    if (!vwp_decode_header(wsr.msg_buf, wsr.msg_len, &hdr) ||
        hdr.type != VWP_MSG_PQ_INIT ||
        !vwp_decode_pq_init(wsr.msg_buf + VWP_HDR_SIZE, wsr.msg_len - VWP_HDR_SIZE, &pq_srv) ||
        pq_srv.kind != (uint8_t)VWP_PQ_INIT_SERVER ||
        pq_srv.data_len != VWP_PQ_PK_BYTES) {
        fprintf(stderr, "rosie-satellite: invalid server VWP_MSG_PQ_INIT\n");
        goto cleanup;
    }

    uint8_t cli_ct[ROSIE_HYBRID_CT_BYTES];
    uint8_t cli_nonce[ROSIE_PQ_NONCE_BYTES];
    if (!rosie_pq_session_client_finish_ex(&pq, pq_srv.data, pq_srv.nonce,
                                           cli_ct, cli_nonce, pq_pin,
                                           (const uint8_t *)peer_fp, strlen(peer_fp))) {
        fprintf(stderr, "rosie-satellite: PQ client_finish failed\n");
        goto cleanup;
    }
    if (!vwp_encode_pq_init_client(&wire, seq++, cli_ct, cli_nonce) ||
        !rosie_ws_send_frame(conn, ROSIE_WS_OP_BINARY, true, wire.data, wire.len, 3000)) {
        rosie_secure_zero(cli_ct, sizeof(cli_ct));
        rosie_secure_zero(cli_nonce, sizeof(cli_nonce));
        fprintf(stderr, "rosie-satellite: failed to send client VWP_MSG_PQ_INIT\n");
        goto cleanup;
    }
    rosie_secure_zero(cli_ct, sizeof(cli_ct));
    rosie_secure_zero(cli_nonce, sizeof(cli_nonce));
    printf("  [OK] Live 1-RTT Hybrid X25519+ML-KEM-768 PQ-E2EE established (pk=%uB ct=%uB)\n",
           VWP_PQ_PK_BYTES, VWP_PQ_CT_BYTES);

    /* 3. Authenticate via PQ-encrypted VWP_MSG_AUTH -> verify PQ-encrypted VWP_MSG_HELLO */
    uint32_t auth_seq = seq++;
    if (!vwp_encode_auth(&plain, auth_seq, cfg->token, cfg->room) ||
        !sat_send_pq_wrapped(conn, &pq, auth_seq, &plain, &wire)) {
        fprintf(stderr, "rosie-satellite: failed to send PQ-encrypted VWP_MSG_AUTH\n");
        goto cleanup;
    }
    if (plain.data && plain.len > 0u) rosie_secure_zero(plain.data, plain.len);
    if (sat_ws_recv_binary(conn, &wsr, 5000) != 1) {
        fprintf(stderr, "rosie-satellite: timed out waiting for VWP_MSG_HELLO\n");
        goto cleanup;
    }
    if (!rosie_pq_session_unwrap_frame(&pq, wsr.msg_buf, wsr.msg_len, &dec)) {
        fprintf(stderr, "rosie-satellite: PQ-E2EE unwrap failed on VWP_MSG_HELLO\n");
        goto cleanup;
    }
    VwpHelloMsg hm = {0};
    if (!vwp_decode_header(dec.data, dec.len, &hdr) ||
        hdr.type != VWP_MSG_HELLO ||
        !vwp_decode_hello(dec.data + VWP_HDR_SIZE, dec.len - VWP_HDR_SIZE, &hm)) {
        fprintf(stderr, "rosie-satellite: malformed VWP_MSG_HELLO\n");
        goto cleanup;
    }
    if (hm.status != VWP_AUTH_OK) {
        fprintf(stderr, "rosie-satellite: auth rejected (status=%u)\n", (unsigned)hm.status);
        goto cleanup;
    }
    printf("  [OK] PQ-encrypted VWP_MSG_AUTH verified (model=\"%s\" lang=\"%s\")\n",
           hm.model, hm.active_lang);

    /* 4. Send PQ-encrypted VWP_MSG_SAT_HELLO, receive & decrypt VWP_MSG_ORB_STATE, render live orb */
    VwpSatHelloMsg sh = {0};
    rosie_strlcpy(sh.room, cfg->room, sizeof(sh.room));
    rosie_strlcpy(sh.hw_class, cfg->hw_class, sizeof(sh.hw_class));
    sh.sat_caps  = VWP_SAT_CAP_MIC | VWP_SAT_CAP_SPEAKER | VWP_SAT_CAP_DISPLAY | VWP_SAT_CAP_WAKE;
    sh.display_w = cfg->display_w;
    sh.display_h = cfg->display_h;

    uint32_t sh_seq = seq++;
    if (!vwp_encode_sat_hello(&plain, sh_seq, &sh) ||
        !sat_send_pq_wrapped(conn, &pq, sh_seq, &plain, &wire)) {
        fprintf(stderr, "rosie-satellite: failed to send PQ-encrypted SAT_HELLO\n");
        goto cleanup;
    }

    VwpOrbStateMsg orb = {0};
    bool got_orb = false;
    int64_t orb_deadline = rosie_time_monotonic_us() + 5000000LL;
    while (!got_orb && rosie_time_monotonic_us() < orb_deadline) {
        int r = sat_ws_recv_binary(conn, &wsr, 1500);
        if (r < 0) {
            fprintf(stderr, "rosie-satellite: connection closed while awaiting ORB_STATE\n");
            goto cleanup;
        }
        if (r == 0) continue;
        if (!rosie_pq_session_unwrap_frame(&pq, wsr.msg_buf, wsr.msg_len, &dec)) {
            fprintf(stderr, "rosie-satellite: PQ-E2EE unwrap failed on server frame\n");
            goto cleanup;
        }
        if (vwp_decode_header(dec.data, dec.len, &hdr) && hdr.type == VWP_MSG_ORB_STATE &&
            vwp_decode_orb_state(dec.data + VWP_HDR_SIZE, dec.len - VWP_HDR_SIZE, &orb)) {
            got_orb = true;
        }
    }
    if (!got_orb) {
        fprintf(stderr, "rosie-satellite: timed out waiting for PQ-encrypted ORB_STATE\n");
        goto cleanup;
    }

    int rw = (int)ROSIE_CLAMP(cfg->display_w, 32u, 512u);
    int rh = (int)ROSIE_CLAMP(cfg->display_h, 32u, 512u);
    bgra = (uint8_t *)malloc((size_t)rw * (size_t)rh * 4u);
    if (bgra && sat_render_orb_bgra(&orb, 0.5, bgra, rw, rh) && cfg->display_hook) {
        cfg->display_hook(bgra, rw, rh, &orb, cfg->display_user);
    }
    printf("  [OK] PQ-encrypted SAT_HELLO -> ORB_STATE (phase=%s halo=%s caption=\"%s\")\n",
           orb_phase_name(orb.phase), halo_name(orb.halo), orb.caption);

    /* 5. Send PQ-encrypted VWP_MSG_PING -> verify decrypted VWP_MSG_PONG RTT in ms */
    int64_t ping_t0_us = rosie_time_monotonic_us();
    uint32_t ping_seq = seq++;
    if (!vwp_encode_ping(&plain, ping_seq, ping_t0_us) ||
        !sat_send_pq_wrapped(conn, &pq, ping_seq, &plain, &wire)) {
        fprintf(stderr, "rosie-satellite: failed to send PQ-encrypted PING\n");
        goto cleanup;
    }

    bool got_pong = false;
    double rtt_ms = 0.0;
    int64_t pong_deadline = rosie_time_monotonic_us() + 5000000LL;
    while (!got_pong && rosie_time_monotonic_us() < pong_deadline) {
        int r = sat_ws_recv_binary(conn, &wsr, 1500);
        if (r < 0) {
            fprintf(stderr, "rosie-satellite: connection closed while awaiting PONG\n");
            goto cleanup;
        }
        if (r == 0) continue;
        if (!rosie_pq_session_unwrap_frame(&pq, wsr.msg_buf, wsr.msg_len, &dec)) {
            fprintf(stderr, "rosie-satellite: PQ-E2EE unwrap failed on PONG frame\n");
            goto cleanup;
        }
        VwpPingPongMsg pm = {0};
        if (vwp_decode_header(dec.data, dec.len, &hdr) && hdr.type == VWP_MSG_PONG &&
            vwp_decode_pong(dec.data + VWP_HDR_SIZE, dec.len - VWP_HDR_SIZE, &pm) &&
            pm.client_us == ping_t0_us) {
            int64_t dt_us = rosie_time_monotonic_us() - pm.client_us;
            rtt_ms = (dt_us >= 0) ? ((double)dt_us / 1000.0) : 0.0;
            got_pong = true;
        }
    }
    if (!got_pong) {
        fprintf(stderr, "rosie-satellite: timed out waiting for PQ-encrypted PONG\n");
        goto cleanup;
    }
    printf("  [OK] PQ-encrypted PING -> PONG round-trip RTT: %.2f ms\n", rtt_ms);
    printf("PASS: rosie-satellite live VWP1.2 Hybrid PQ-E2EE verified "
           "(server=%s:%d room=\"%s\" rtt=%.2fms)\n",
           host, port, cfg->room, rtt_ms);

    if (cfg->probe_live) {
        rc = 0;
        goto cleanup;
    }

    /* 6. Steady-state live loop: render incoming encrypted ORB_STATE frames + keepalive */
    g_sat_stop = 0;
    signal(SIGINT, sat_on_signal);
    signal(SIGTERM, sat_on_signal);
    int64_t last_ping_us = rosie_time_monotonic_us();
    double anim_t = 0.5;
    while (!g_sat_stop) {
        /* M69 #2: Poll rosie_pq_session_needs_rekey() and initiate encrypted in-band rekey. */
        if (!rekey_inflight && rosie_pq_session_needs_rekey(&pq, 0)) {
            uint32_t rk_seq = seq++;
            if (!vwp_encode_simple(&plain, VWP_MSG_PQ_INIT, 0u, rk_seq) ||
                !sat_send_pq_wrapped(conn, &pq, rk_seq, &plain, &wire)) {
                fprintf(stderr, "rosie-satellite: failed to send encrypted PQ rekey request\n");
                goto cleanup;
            }
            rekey_inflight = true;
        }

        int r = sat_ws_recv_binary(conn, &wsr, 250);
        if (r < 0) break;
        if (r == 1) {
            bool unwrapped = rosie_pq_session_unwrap_frame(&pq, wsr.msg_buf, wsr.msg_len, &dec);
            if (unwrapped) {
                if (pq_prev_valid) {
                    rosie_pq_session_clear(&pq_prev);
                    pq_prev_valid = false;
                }
            } else if (pq_prev_valid) {
                unwrapped = rosie_pq_session_unwrap_frame(&pq_prev, wsr.msg_buf, wsr.msg_len, &dec);
            }
            if (!unwrapped) {
                fprintf(stderr, "rosie-satellite: PQ-E2EE unwrap error in live loop\n");
                goto cleanup;
            }
            if (vwp_decode_header(dec.data, dec.len, &hdr)) {
                if (hdr.type == VWP_MSG_PQ_INIT) {
                    size_t plen = dec.len - VWP_HDR_SIZE;
                    if (plen > 0u && rekey_inflight) {
                        VwpPqInitMsg rk_srv = {0};
                        if (!vwp_decode_pq_init(dec.data + VWP_HDR_SIZE, plen, &rk_srv) ||
                            rk_srv.kind != (uint8_t)VWP_PQ_INIT_SERVER ||
                            rk_srv.data_len != VWP_PQ_PK_BYTES) {
                            fprintf(stderr, "rosie-satellite: invalid encrypted PQ rekey challenge\n");
                            goto cleanup;
                        }
                        RosiePqSession next_pq = {0};
                        uint8_t rk_ct[ROSIE_HYBRID_CT_BYTES];
                        uint8_t rk_nonce[ROSIE_PQ_NONCE_BYTES];
                        if (!rosie_pq_session_client_finish_ex(&next_pq, rk_srv.data, rk_srv.nonce,
                                                               rk_ct, rk_nonce, pq_pin,
                                                               (const uint8_t *)peer_fp, strlen(peer_fp))) {
                            rosie_pq_session_clear(&next_pq);
                            fprintf(stderr, "rosie-satellite: PQ rekey client_finish failed\n");
                            goto cleanup;
                        }
                        uint32_t rk_cseq = seq++;
                        bool rk_sent = vwp_encode_pq_init_client(&plain, rk_cseq, rk_ct, rk_nonce) &&
                                       sat_send_pq_wrapped(conn, &pq, rk_cseq, &plain, &wire);
                        rosie_secure_zero(rk_ct, sizeof(rk_ct));
                        rosie_secure_zero(rk_nonce, sizeof(rk_nonce));
                        if (!rk_sent) {
                            rosie_pq_session_clear(&next_pq);
                            fprintf(stderr, "rosie-satellite: failed to send encrypted PQ rekey response\n");
                            goto cleanup;
                        }
                        rosie_pq_session_clear(&pq_prev);
                        pq_prev       = pq;
                        pq_prev_valid = true;
                        pq            = next_pq;
                        rosie_pq_session_clear(&next_pq);
                        rekey_inflight = false;
                        printf("  [OK] Encrypted in-band PQ-E2EE rekey completed\n");
                    }
                } else if (hdr.type == VWP_MSG_ORB_STATE) {
                    VwpOrbStateMsg next_orb = {0};
                    if (vwp_decode_orb_state(dec.data + VWP_HDR_SIZE, dec.len - VWP_HDR_SIZE, &next_orb)) {
                        anim_t += 0.25;
                        if (bgra && sat_render_orb_bgra(&next_orb, anim_t, bgra, rw, rh) && cfg->display_hook) {
                            cfg->display_hook(bgra, rw, rh, &next_orb, cfg->display_user);
                        }
                    }
                }
            }
        }
        int64_t now_us = rosie_time_monotonic_us();
        if ((now_us - last_ping_us) >= 10000000LL) {
            last_ping_us = now_us;
            uint32_t kp_seq = seq++;
            if (!vwp_encode_ping(&plain, kp_seq, now_us) ||
                !sat_send_pq_wrapped(conn, &pq, kp_seq, &plain, &wire)) {
                break;
            }
        }
    }
    rc = 0;

cleanup:
    free(bgra);
    rosie_pq_session_clear(&pq);
    rosie_pq_session_clear(&pq_prev);
    vwp_buf_clear(&plain);
    vwp_buf_clear(&wire);
    vwp_buf_clear(&dec);
    rosie_ws_reader_clear(&wsr);
    rosie_tls_close(conn);
    rosie_tls_client_ctx_destroy(tctx);
    return rc;
}
#endif

/* ---------- CLI Argument Parsing & Entrypoint ---------- */

static void print_usage(const char *prog) {
    printf("Usage: %s [options]\n"
           "  --room <name>       Satellite room name (default: living-room)\n"
           "  --server <h:p>      Rosie server host:port (default: 127.0.0.1:%d)\n"
           "  --token <tok>       Auth token (or set ROSIE_TOKEN env var)\n"
           "  --pq-pin <pin>      Optional dedicated PQ-E2EE pairing PIN (or ROSIE_PQ_PIN env var)\n"
           "  --cert-pin <64-hex> Server TLS SHA-256 cert fingerprint (required for live TLS)\n"
           "  --insecure-dev      Allow unpinned TLS for local development only\n"
           "  --once              Exit 0 after verified live PQ-E2EE handshake & PING/PONG\n"
           "  --probe-live        Alias for --once\n"
           "  --hw <class>        Hardware class tag (default: rpi-zero2w)\n"
           "  --display <WxH>     Orb framebuffer size, 32..512 (default: 240x240)\n"
           "  --bgra-out <path>   Optional raw premultiplied BGRA8 output file for SPI LCD\n"
           "  --no-color          Disable 24-bit ANSI color in terminal orb preview\n"
           "  --self-test         Run in-process VWP1.2 PQ-E2EE + orb loopback test\n"
           "  -h, --help          Show this help message\n",
           prog, ROSIE_DEFAULT_PORT);
}

static bool parse_display_wh(const char *s, uint16_t *w_out, uint16_t *h_out) {
    if (!s) return false;
    const char *sep = strchr(s, 'x');
    if (!sep) sep = strchr(s, 'X');
    if (!sep || sep == s || !sep[1]) return false;
    int w = atoi(s);
    int h = atoi(sep + 1);
    if (w < 32 || w > 512 || h < 32 || h > 512) return false;
    *w_out = (uint16_t)w;
    *h_out = (uint16_t)h;
    return true;
}

int main(int argc, char **argv) {
    SatConfig cfg = {0};
    rosie_strlcpy(cfg.room,     "living-room", sizeof(cfg.room));
    snprintf(cfg.server, sizeof(cfg.server), "127.0.0.1:%d", ROSIE_DEFAULT_PORT);
    rosie_strlcpy(cfg.hw_class, "rpi-zero2w",  sizeof(cfg.hw_class));
    cfg.display_w    = 240u;
    cfg.display_h    = 240u;
    cfg.ansi_color   = true;
    cfg.display_hook = sat_default_display_hook;
    cfg.display_user = &cfg;

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if (strcmp(arg, "--self-test") == 0) {
            cfg.self_test = true;
        } else if (strcmp(arg, "--insecure-dev") == 0) {
            cfg.insecure_dev = true;
        } else if (strcmp(arg, "--once") == 0 || strcmp(arg, "--probe-live") == 0) {
            cfg.probe_live = true;
        } else if (strcmp(arg, "--no-color") == 0) {
            cfg.ansi_color = false;
        } else if (strcmp(arg, "--room") == 0 && i + 1 < argc) {
            rosie_strlcpy(cfg.room, argv[++i], sizeof(cfg.room));
        } else if (strcmp(arg, "--server") == 0 && i + 1 < argc) {
            rosie_strlcpy(cfg.server, argv[++i], sizeof(cfg.server));
        } else if (strcmp(arg, "--token") == 0 && i + 1 < argc) {
            rosie_strlcpy(cfg.token, argv[++i], sizeof(cfg.token));
        } else if (strcmp(arg, "--pq-pin") == 0 && i + 1 < argc) {
            rosie_strlcpy(cfg.pq_pin, argv[++i], sizeof(cfg.pq_pin));
        } else if (strcmp(arg, "--cert-pin") == 0 && i + 1 < argc) {
            const char *pin_arg = argv[++i];
            if (!is_valid_hex64(pin_arg)) {
                fprintf(stderr, "rosie-satellite: --cert-pin must be 64 hexadecimal characters\n");
                return 2;
            }
            rosie_strlcpy(cfg.cert_pin, pin_arg, sizeof(cfg.cert_pin));
        } else if (strcmp(arg, "--hw") == 0 && i + 1 < argc) {
            rosie_strlcpy(cfg.hw_class, argv[++i], sizeof(cfg.hw_class));
        } else if (strcmp(arg, "--bgra-out") == 0 && i + 1 < argc) {
            rosie_strlcpy(cfg.bgra_out_path, argv[++i], sizeof(cfg.bgra_out_path));
        } else if (strcmp(arg, "--display") == 0 && i + 1 < argc) {
            if (!parse_display_wh(argv[++i], &cfg.display_w, &cfg.display_h)) {
                fprintf(stderr, "rosie-satellite: invalid --display (use WxH in 32..512)\n");
                return 2;
            }
        } else {
            fprintf(stderr, "rosie-satellite: unknown or incomplete option '%s'\n", arg);
            print_usage(argv[0]);
            return 2;
        }
    }

    if (!cfg.token[0]) {
        const char *env_tok = rosie_env("ROSIE_TOKEN");
        if (env_tok && *env_tok) rosie_strlcpy(cfg.token, env_tok, sizeof(cfg.token));
    }
    if (!cfg.pq_pin[0]) {
        const char *env_pin = rosie_env("ROSIE_PQ_PIN");
        if (env_pin && *env_pin) rosie_strlcpy(cfg.pq_pin, env_pin, sizeof(cfg.pq_pin));
    }

    int rc = 0;
    if (cfg.self_test) {
        rc = run_self_test(&cfg);
    } else {
#ifdef ROSIE_HAS_TLS
        rc = run_live_client(&cfg);
#else
        printf("rosie-satellite: configured room=\"%s\" server=\"%s\" hw=\"%s\"\n"
               "  Built in zero-dependency standalone mode (no TLS transport linked).\n"
               "  Run with --self-test for in-process VWP1.2 PQ-E2EE loopback verification,\n"
               "  or compile with -DROSIE_HAS_TLS=1 + rosie_tls.c + rosie_ws.c for live TLS.\n",
               cfg.room, cfg.server, cfg.hw_class);
        rc = 0;
#endif
    }
    rosie_secure_zero(cfg.token, sizeof(cfg.token));
    rosie_secure_zero(cfg.pq_pin, sizeof(cfg.pq_pin));
    return rc;
}
