/* Rosie Production C17 Visual Grounding Harness CLI (`build/rosie-cu-ground-prod`).
 *
 * ZERO benchmark-specific code or heuristics! Directly invokes Rosie's EXACT production
 * C17 grounding pipeline (identical to `src/cu/agent_linux.c`):
 *   - `--mode specialist` : `rosie_vision_specialist_ground()` (`src/cu/vision_specialist.c`
 *                           Tool-Cortex v5.3: native-aspect Stage-1 + VISION2 Context Zoom +
 *                           Optical Contrast Lens + Adaptive Parallax + 3-Scale Fusion)
 *   - `--mode gemma4`     : C17 `PP-OCRv4` ONNX (`src/cu/ocr_onnx.c`) + `rosie_cu_ground_run()`
 *                           (`src/core/rosie_cu_ground.c` on local Gemma 4 E4B)
 *   - `--mode hybrid`     : Exact production `agent_linux.c` cascade (PP-OCRv4 -> Gemma 4 OCR-SoM
 *                           fast-path when OCR matches -> `rosie_vision_specialist_ground()`)
 *
 * Protocol (line-buffered stdin/stdout):
 *   Startup -> {"ready":true,"mode":"...","model":"..."}
 *   Request -> GROUND <W> <H> <rgb_path> <instr_path>
 *   Reply   -> {"ok":true,"absent":false,"x":123,"y":456,"mode":"v5-zoom-fast","ms":640.2}
 *   Exit    -> QUIT
 */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_base.h"
#include "core/rosie_config.h"
#include "core/rosie_cu_ground.h"
#include "core/rosie_cu_scene.h"
#include "core/rosie_gemma_ctx.h"
#include "cu/vision_specialist.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const RosieCuOcrBackend *rosie_cu_ocr_backend(void);

static bool gemma_ask_single(void *ctx,
                             const uint8_t *rgb, int32_t width, int32_t height,
                             const char *sys_prompt, const char *user_prompt,
                             int max_tokens,
                             char *out_buf, size_t out_cap) {
    const RosieConfig *cfg = (const RosieConfig *)ctx;
    if (!cfg || !rgb || width <= 0 || height <= 0 || !sys_prompt || !out_buf || out_cap == 0u) {
        return false;
    }
    RosieScreenImage img = { .rgb = (uint8_t *)(uintptr_t)rgb, .width = width, .height = height };
    char *resp = rosie_gemma_generate_vision(
        cfg, sys_prompt, user_prompt ? user_prompt : "",
        &img, 0.0f, max_tokens > 0 ? max_tokens : 56, NULL, NULL
    );
    if (!resp) return false;
    rosie_strlcpy(out_buf, resp, out_cap);
    free(resp);
    return true;
}

static uint8_t *read_file_bytes(const char *path, size_t *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz <= 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 1u);
    if (!buf) { fclose(f); return NULL; }
    size_t nr = fread(buf, 1u, (size_t)sz, f);
    fclose(f);
    buf[nr] = 0;
    if (len_out) *len_out = nr;
    return buf;
}

typedef struct {
    const RosieCuOcrBackend *be;
    RosieCuOcr              *ocr;
} CliOcrCtx;

static size_t cli_propose_text_candidates(void *ctx,
                                          const uint8_t *screen_rgb, int32_t W, int32_t H,
                                          const char *instruction,
                                          float *xs_out, float *ys_out, size_t max_out) {
    CliOcrCtx *oc = (CliOcrCtx *)ctx;
    if (!oc || !oc->be || !oc->ocr) return 0u;
    return rosie_cu_ocr_propose_candidates(oc->be, oc->ocr, screen_rgb, W, H, instruction, xs_out, ys_out, max_out);
}

static size_t cli_find_text_anchors(void *ctx,
                                    const uint8_t *screen_rgb, int32_t W, int32_t H,
                                    const char *instruction,
                                    RosieCuTextAnchor *anchors_out, size_t max_out) {
    CliOcrCtx *oc = (CliOcrCtx *)ctx;
    if (!oc || !oc->be || !oc->ocr) return 0u;
    return rosie_cu_ocr_find_anchors(oc->be, oc->ocr, screen_rgb, W, H, instruction, anchors_out, max_out);
}

static bool cli_gemma_route_geometry(void *ctx, const char *sys_prompt, const char *instruction,
                                     char *plan_json_out, size_t out_cap) {
    const RosieConfig *cfg = (const RosieConfig *)ctx;
    if (!cfg || !sys_prompt || !instruction || !plan_json_out || out_cap < 16u) return false;
    RosieConfig c = *cfg;
    c.llm_disable_thinking = true;
    char *resp = rosie_gemma_generate_text(&c, sys_prompt, instruction, 0.0f, 72, NULL, NULL);
    if (!resp) return false;
    rosie_strlcpy(plan_json_out, resp, out_cap);
    free(resp);
    return plan_json_out[0] != '\0';
}

static bool cli_gemma_expand_prior_img(void *ctx, const uint8_t *rgb, int32_t w, int32_t h,
                                       const char *instruction, char *hint_out, size_t hint_cap) {
    const RosieConfig *cfg = (const RosieConfig *)ctx;
    if (!cfg || !rgb || w <= 0 || h <= 0 || !instruction || !hint_out || hint_cap < 8u) return false;
    static const char *const k_sys_cue =
        "You are a UI visual assistant. Given a screenshot and a user request, name the exact visible "
        "text label, icon glyph, or visual feature of the target control on screen. "
        "Reply ONLY with a concise phrase (max 8 words), plain text, NO coordinates and NO JSON.";
    char usr[512];
    snprintf(usr, sizeof(usr), "What visible UI label or icon on this screenshot matches: %s", instruction);
    RosieScreenImage img = { .rgb = (uint8_t *)(uintptr_t)rgb, .width = w, .height = h };
    RosieConfig c = *cfg;
    c.llm_disable_thinking = true;
    char *resp = rosie_gemma_generate_vision(&c, k_sys_cue, usr, &img, 0.0f, 28, NULL, NULL);
    if (!resp) return false;
    rosie_strlcpy(hint_out, resp, hint_cap);
    free(resp);
    return hint_out[0] != '\0';
}

int main(int argc, char **argv) {
    const char *mode_arg = "specialist"; /* "specialist" | "gemma4" | "hybrid" */
    const char *model_spec = "auto";
    const char *cfg_path = NULL;
    int ov_max_side = -1, ov_max_tok = -1;
    int ov_entropy = -1, ov_cascade = -1, ov_ocr_prop = -1, ov_ocr_anc = -1, ov_quad = -1;
    int ov_micro_zoom = -1, ov_geom_router = -1;
    int ov_foveal = -1, ov_beam = -1, ov_backtrack = -1, ov_prior = -1;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) mode_arg = argv[++i];
        else if (strcmp(argv[i], "--model") == 0 && i + 1 < argc) model_spec = argv[++i];
        else if (strcmp(argv[i], "--config") == 0 && i + 1 < argc) cfg_path = argv[++i];
        else if (strcmp(argv[i], "--max-side") == 0 && i + 1 < argc) ov_max_side = atoi(argv[++i]);
        else if (strcmp(argv[i], "--max-tokens") == 0 && i + 1 < argc) ov_max_tok = atoi(argv[++i]);
        else if (strcmp(argv[i], "--entropy-gate") == 0 && i + 1 < argc) ov_entropy = atoi(argv[++i]);
        else if (strcmp(argv[i], "--cascade") == 0 && i + 1 < argc) ov_cascade = atoi(argv[++i]);
        else if (strcmp(argv[i], "--ocr-propose") == 0 && i + 1 < argc) ov_ocr_prop = atoi(argv[++i]);
        else if (strcmp(argv[i], "--ocr-anchor") == 0 && i + 1 < argc) ov_ocr_anc = atoi(argv[++i]);
        else if (strcmp(argv[i], "--quadrants") == 0 && i + 1 < argc) ov_quad = atoi(argv[++i]);
        else if (strcmp(argv[i], "--micro-zoom") == 0 && i + 1 < argc) ov_micro_zoom = atoi(argv[++i]);
        else if (strcmp(argv[i], "--geom-router") == 0 && i + 1 < argc) ov_geom_router = atoi(argv[++i]);
        else if (strcmp(argv[i], "--foveal-kv") == 0 && i + 1 < argc) ov_foveal = atoi(argv[++i]);
        else if (strcmp(argv[i], "--beam-search") == 0 && i + 1 < argc) ov_beam = atoi(argv[++i]);
        else if (strcmp(argv[i], "--backtrack") == 0 && i + 1 < argc) ov_backtrack = atoi(argv[++i]);
        else if (strcmp(argv[i], "--prior-expand") == 0 && i + 1 < argc) ov_prior = atoi(argv[++i]);
    }

    bool use_spec  = (strcmp(mode_arg, "specialist") == 0 || strcmp(mode_arg, "hybrid") == 0);
    bool use_gemma = (strcmp(mode_arg, "gemma4") == 0 || strcmp(mode_arg, "hybrid") == 0);

    RosieConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    rosie_config_load(&cfg, cfg_path, NULL, NULL);
    if (ov_max_side >= 0)    cfg.agent_vision_max_side     = ov_max_side;
    if (ov_max_tok >= 0)     cfg.agent_vision_max_tokens   = ov_max_tok;
    if (ov_entropy >= 0)     cfg.agent_vision_entropy_gate = (ov_entropy != 0);
    if (ov_cascade >= 0)     cfg.agent_vision_cascade      = (ov_cascade != 0);
    if (ov_ocr_prop >= 0)    cfg.agent_vision_ocr_propose  = (ov_ocr_prop != 0);
    if (ov_ocr_anc >= 0)     cfg.agent_vision_ocr_anchor   = (ov_ocr_anc != 0);
    if (ov_quad >= 0)        cfg.agent_vision_4k_quadrants = (ov_quad != 0);
    if (ov_micro_zoom >= 0)  cfg.agent_vision_micro_zoom   = (ov_micro_zoom != 0);
    if (ov_geom_router >= 0) cfg.agent_vision_geom_router  = (ov_geom_router != 0);
    if (ov_foveal >= 0)      cfg.agent_vision_foveal_kv    = (ov_foveal != 0);
    if (ov_beam >= 0)        cfg.agent_vision_beam_search  = (ov_beam != 0);
    if (ov_backtrack >= 0)   cfg.agent_vision_backtrack    = (ov_backtrack != 0);
    if (ov_prior >= 0)       cfg.agent_vision_prior_expand = (ov_prior != 0);

    bool want_ocr = use_gemma || (use_spec && (cfg.agent_vision_ocr_propose || cfg.agent_vision_ocr_anchor));
    const RosieCuOcrBackend *ocr_be = want_ocr ? rosie_cu_ocr_backend() : NULL;
    RosieCuOcr *ocr = NULL;
    if (ocr_be && ocr_be->create) {
        const char *home = getenv("HOME");
        char odir[512];
        snprintf(odir, sizeof(odir), "%s/.local/share/rosie/models/ocr", home ? home : "");
        ocr = ocr_be->create(odir);
    }
    CliOcrCtx ocr_ctx = { .be = ocr_be, .ocr = ocr };

    RosieVisionSpecialist *vs = NULL;
    if (use_spec) {
        vs = rosie_vision_specialist_new();
        if (vs) {
            rosie_vision_specialist_configure(vs, &cfg);
            if (ocr && cfg.agent_vision_ocr_propose) {
                rosie_vision_specialist_set_text_proposer(vs, cli_propose_text_candidates, &ocr_ctx);
            }
            if (ocr && cfg.agent_vision_ocr_anchor) {
                rosie_vision_specialist_set_text_anchors(vs, cli_find_text_anchors, &ocr_ctx);
            }
            if (use_gemma) {
                rosie_vision_specialist_set_geom_router(vs, cli_gemma_route_geometry, &cfg);
                rosie_vision_specialist_set_prior_img_expander(vs, cli_gemma_expand_prior_img, &cfg);
            }
            rosie_vision_specialist_select(vs, model_spec);
        }
        if (!vs || !rosie_vision_specialist_available(vs)) {
            fprintf(stderr, "rosie-cu-ground-prod: specialist unavailable for spec='%s'\n", model_spec);
            rosie_vision_specialist_free(vs);
            if (ocr && ocr_be && ocr_be->destroy) ocr_be->destroy(ocr);
            rosie_config_clear(&cfg);
            return 2;
        }
    }

    RosieCuVisionBackend gemma_be = {
        .name            = "gemma4-production",
        .ask_vision      = gemma_ask_single,
        .ask_vision_pair = NULL,
    };

    const char *active_model = vs ? rosie_vision_specialist_model_name(vs) : "gemma4:e4b";
    printf("{\"ready\":true,\"mode\":\"%s\",\"model\":\"%s\",\"ocr\":%s}\n",
           mode_arg, active_model ? active_model : "", ocr ? "true" : "false");
    fflush(stdout);

    char line[2048];
    while (fgets(line, sizeof(line), stdin)) {
        if (strncmp(line, "QUIT", 4) == 0) break;
        int32_t W = 0, H = 0;
        char rgb_p[768] = "", instr_p[768] = "";
        if (sscanf(line, "GROUND %d %d %767s %767s", &W, &H, rgb_p, instr_p) != 4 ||
            W <= 0 || H <= 0) {
            printf("{\"ok\":false,\"absent\":false,\"x\":-1,\"y\":-1,\"mode\":\"bad-cmd\",\"ms\":0}\n");
            fflush(stdout);
            continue;
        }

        size_t rgb_n = 0u, ins_n = 0u;
        uint8_t *rgb = read_file_bytes(rgb_p, &rgb_n);
        uint8_t *ins = read_file_bytes(instr_p, &ins_n);
        if (!rgb || !ins || rgb_n < (size_t)W * (size_t)H * 3u) {
            free(rgb);
            free(ins);
            printf("{\"ok\":false,\"absent\":false,\"x\":-1,\"y\":-1,\"mode\":\"io-err\",\"ms\":0}\n");
            fflush(stdout);
            continue;
        }
        /* Strip trailing newline from instruction */
        while (ins_n > 0u && (ins[ins_n - 1u] == '\n' || ins[ins_n - 1u] == '\r')) {
            ins[--ins_n] = '\0';
        }
        const char *instruction = (const char *)ins;

        int64_t t0 = rosie_time_monotonic_us();
        bool ok = false;
        bool absent = false;
        int32_t gx = -1, gy = -1;
        char gmode[64] = "fail";

        if (use_gemma) {
            RosieSceneGraph *sc = (RosieSceneGraph *)calloc(1u, sizeof(RosieSceneGraph));
            if (sc) {
                rosie_scene_init(sc, 1u, W, H, "desktop", "screen", (uint64_t)t0);
                if (ocr && ocr_be && ocr_be->extract_roi) {
                    RosieCuRect full = { 0, 0, W, H };
                    (void)ocr_be->extract_roi(ocr, rgb, W, H, W * 3, full, sc);
                }
                uint32_t ranked[4];
                size_t n_match = rosie_cu_ground_rank_scene(sc, instruction, ranked, 4u);
                if (n_match > 0u || !use_spec) {
                    RosieGroundResult gr = rosie_cu_ground_run(
                        &gemma_be, &cfg, rgb, W, H, sc, instruction
                    );
                    if (gr.ok && !gr.target_absent &&
                        (gr.mode == ROSIE_GROUND_MODE_OCR_SOM || !use_spec)) {
                        ok = true;
                        gx = (int32_t)(gr.px + 0.5f);
                        gy = (int32_t)(gr.py + 0.5f);
                        rosie_strlcpy(gmode, rosie_cu_ground_mode_name(gr.mode), sizeof(gmode));
                    } else if (!use_spec) {
                        absent = gr.target_absent;
                        rosie_strlcpy(gmode, rosie_cu_ground_mode_name(gr.mode), sizeof(gmode));
                    }
                }
                free(sc);
            }
        }

        if (!ok && use_spec && vs) {
            ok = rosie_vision_specialist_ground(vs, rgb, W, H, instruction,
                                                &gx, &gy, gmode, sizeof(gmode));
        }

        double ms = (double)(rosie_time_monotonic_us() - t0) / 1000.0;
        printf("{\"ok\":%s,\"absent\":%s,\"x\":%d,\"y\":%d,\"mode\":\"%s\",\"ms\":%.1f}\n",
               ok ? "true" : "false", absent ? "true" : "false", gx, gy, gmode, ms);
        fflush(stdout);

        free(rgb);
        free(ins);
    }

    if (ocr && ocr_be && ocr_be->destroy) ocr_be->destroy(ocr);
    if (vs) rosie_vision_specialist_free(vs);
    if (use_gemma) rosie_gemma_unload();
    rosie_config_clear(&cfg);
    return 0;
}
