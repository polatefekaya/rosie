/* Rosie Persistent Local Multimodal Vision & Text Cortex Worker (`build/rosie-cu-vision-cli`).
 *
 * Keeps ONE resident Gemma 4 E4B + libmtmd vision projector in VRAM across hundreds of
 * official open-source benchmark tasks (OSWorld-G, ScreenSpot-v2, ScreenSpot-Pro, OSWorld)
 * with ZERO model reload overhead between requests!
 *
 * Wire protocol (line-oriented on stdin -> JSON line on stdout):
 *   VISION <w> <h> <max_tokens> <rgb_file_path> <sys_b64_or_file> <user_prompt_file>
 *   TEXT <max_tokens> <sys_file> <user_prompt_file>
 *   QUIT
 */
#include "core/rosie_base.h"
#include "core/rosie_config.h"
#include "core/rosie_gemma_ctx.h"
#include "core/rosie_screen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *read_text_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0 || sz > 1024 * 1024) { fclose(f); return NULL; }
    fseek(f, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)sz + 1u);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    buf[rd] = '\0';
    fclose(f);
    return buf;
}

static void print_json_escaped(const char *s) {
    putchar('"');
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
            if (*p == '"') fputs("\\\"", stdout);
            else if (*p == '\\') fputs("\\\\", stdout);
            else if (*p == '\n') fputs("\\n", stdout);
            else if (*p == '\r') fputs("\\r", stdout);
            else if (*p == '\t') fputs("\\t", stdout);
            else if (*p < 0x20) printf("\\u%04x", *p);
            else putchar(*p);
        }
    }
    putchar('"');
}

typedef struct {
    int64_t last_emit_us;
    size_t  last_len;
} CliStreamState;

static void cli_on_stream_partial(const char *partial, void *ud) {
    if (!partial || !*partial) return;
    CliStreamState *st = (CliStreamState *)ud;
    size_t len = strlen(partial);
    int64_t now = rosie_time_monotonic_us();
    if (st && st->last_emit_us > 0 && (now - st->last_emit_us) < 22000LL &&
        len >= st->last_len && (len - st->last_len) < 12u) {
        return;
    }
    if (st) {
        st->last_emit_us = now;
        st->last_len = len;
    }
    fputs("{\"partial\":true,\"text\":", stdout);
    print_json_escaped(partial);
    fputs("}\n", stdout);
    fflush(stdout);
}

int main(int argc, char **argv) {
    RosieConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    rosie_config_load(&cfg, NULL, NULL, NULL);
    cfg.llm_disable_thinking = true;
    cfg.llm_on_demand_loading = false;
    cfg.asr_on_demand_loading = false;

    for (int i = 1; i + 1 < argc; i++) {
        if (strcmp(argv[i], "--model") == 0) {
            free(cfg.llm_gguf_path);
            cfg.llm_gguf_path = rosie_strdup(argv[++i]);
        } else if (strcmp(argv[i], "--mmproj") == 0) {
            free(cfg.llm_mmproj_path);
            cfg.llm_mmproj_path = rosie_strdup(argv[++i]);
        } else if (strcmp(argv[i], "--ctx") == 0) {
            cfg.llm_n_ctx = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--vision-max-tokens") == 0) {
            cfg.agent_vision_max_tokens = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--gpu-layers") == 0) {
            const char *gv = argv[++i];
            if (rosie_str_ieq(gv, "auto"))      cfg.llm_gpu_layers = -2;
            else if (rosie_str_ieq(gv, "all"))  cfg.llm_gpu_layers = -1;
            else                                cfg.llm_gpu_layers = atoi(gv);
        } else if (strcmp(argv[i], "--ram-offload") == 0) {
            cfg.llm_ram_offload = (atoi(argv[++i]) != 0);
        } else if (strcmp(argv[i], "--vram-reserve-mb") == 0) {
            cfg.llm_vram_reserve_mb = atoi(argv[++i]);
        }
    }

    bool want_mmproj = (cfg.llm_mmproj_path != NULL && cfg.llm_mmproj_path[0] != '\0');
    if (!rosie_gemma_preload(&cfg, want_mmproj)) {
        fprintf(stderr, "rosie-cu-vision-cli: failed to preload model\n");
        rosie_config_clear(&cfg);
        return 1;
    }

    printf("{\"ready\":true}\n");
    fflush(stdout);

    char line[2048];
    while (fgets(line, sizeof(line), stdin)) {
        if (strncmp(line, "QUIT", 4) == 0) break;

        if (strncmp(line, "VISION ", 7) == 0) {
            int w = 0, h = 0, max_tok = 64;
            char rgb_path[512] = "", sys_path[512] = "", usr_path[512] = "";
            if (sscanf(line + 7, "%d %d %d %511s %511s %511s", &w, &h, &max_tok, rgb_path, sys_path, usr_path) != 6) {
                printf("{\"ok\":false,\"error\":\"bad-args\"}\n");
                fflush(stdout);
                continue;
            }
            size_t need = (size_t)w * (size_t)h * 3u;
            uint8_t *rgb = (uint8_t *)malloc(need);
            FILE *rf = rgb ? fopen(rgb_path, "rb") : NULL;
            size_t got = rf ? fread(rgb, 1, need, rf) : 0u;
            if (rf) fclose(rf);

            char *sys_txt = read_text_file(sys_path);
            char *usr_txt = read_text_file(usr_path);
            if (!rgb || got != need || !sys_txt || !usr_txt) {
                free(rgb); free(sys_txt); free(usr_txt);
                printf("{\"ok\":false,\"error\":\"read-failed\"}\n");
                fflush(stdout);
                continue;
            }

            RosieScreenImage img = { .rgb = rgb, .width = w, .height = h };
            double enc_ms = 0.0, tot_ms = 0.0;
            char *resp = rosie_gemma_generate_vision(&cfg, sys_txt, usr_txt, &img, 0.0f, max_tok, &enc_ms, &tot_ms);
            RosieGemmaLastStats st;
            rosie_gemma_get_last_stats(&st);
            printf("{\"ok\":%s,\"encode_ms\":%.1f,\"total_ms\":%.1f,\"prompt_tokens\":%zu,"
                   "\"coord_entropy\":%.4f,\"coord_max_entropy\":%.4f,\"coord_min_margin\":%.4f,\"coord_tokens\":%zu,\"text\":",
                   resp ? "true" : "false", enc_ms, tot_ms, st.prompt_tokens,
                   st.coord_entropy, st.coord_max_entropy, st.coord_min_margin, st.coord_tokens);
            print_json_escaped(resp ? resp : "");
            printf("}\n");
            fflush(stdout);

            free(resp);
            free(rgb); free(sys_txt); free(usr_txt);
        } else if (strncmp(line, "VISION_CONT ", 12) == 0) {
            int w = 0, h = 0, max_tok = 48;
            char rgb_path[512] = "", usr_path[512] = "";
            if (sscanf(line + 12, "%d %d %d %511s %511s", &w, &h, &max_tok, rgb_path, usr_path) != 5) {
                printf("{\"ok\":false,\"error\":\"bad-args\"}\n");
                fflush(stdout);
                continue;
            }
            size_t need = (size_t)w * (size_t)h * 3u;
            uint8_t *rgb = (uint8_t *)malloc(need);
            FILE *rf = rgb ? fopen(rgb_path, "rb") : NULL;
            size_t got = rf ? fread(rgb, 1, need, rf) : 0u;
            if (rf) fclose(rf);
            char *usr_txt = read_text_file(usr_path);
            if (!rgb || got != need || !usr_txt) {
                free(rgb); free(usr_txt);
                printf("{\"ok\":false,\"error\":\"read-failed\"}\n");
                fflush(stdout);
                continue;
            }
            RosieScreenImage img = { .rgb = rgb, .width = w, .height = h };
            double enc_ms = 0.0, tot_ms = 0.0;
            char *resp = rosie_gemma_generate_vision_continue(&cfg, usr_txt, &img, 0.0f, max_tok, &enc_ms, &tot_ms);
            RosieGemmaLastStats st;
            rosie_gemma_get_last_stats(&st);
            printf("{\"ok\":%s,\"encode_ms\":%.1f,\"total_ms\":%.1f,\"prompt_tokens\":%zu,"
                   "\"coord_entropy\":%.4f,\"coord_max_entropy\":%.4f,\"coord_min_margin\":%.4f,\"coord_tokens\":%zu,\"text\":",
                   resp ? "true" : "false", enc_ms, tot_ms, st.prompt_tokens,
                   st.coord_entropy, st.coord_max_entropy, st.coord_min_margin, st.coord_tokens);
            print_json_escaped(resp ? resp : "");
            printf("}\n");
            fflush(stdout);
            free(resp); free(rgb); free(usr_txt);
        } else if (strncmp(line, "VISION_PROPOSE ", 15) == 0) {
            int max_props = 8, max_tok = 36;
            (void)sscanf(line + 15, "%d %d", &max_props, &max_tok);
            if (max_props < 1) max_props = 1;
            if (max_props > 8) max_props = 8;
            char bufs[8][256];
            memset(bufs, 0, sizeof(bufs));
            size_t n_got = rosie_gemma_generate_vision_proposals(&cfg, (size_t)max_props, max_tok, bufs);
            printf("{\"ok\":%s,\"proposals\":[", n_got > 0u ? "true" : "false");
            for (size_t pi = 0; pi < n_got; pi++) {
                if (pi > 0u) putchar(',');
                print_json_escaped(bufs[pi]);
            }
            printf("]}\n");
            fflush(stdout);
        } else if (strncmp(line, "VISION2 ", 8) == 0) {
            int w1 = 0, h1 = 0, w2 = 0, h2 = 0, max_tok = 64;
            char rgb1_path[512] = "", rgb2_path[512] = "", sys_path[512] = "", usr_path[512] = "";
            if (sscanf(line + 8, "%d %d %511s %d %d %511s %d %511s %511s",
                       &w1, &h1, rgb1_path, &w2, &h2, rgb2_path, &max_tok, sys_path, usr_path) != 9) {
                printf("{\"ok\":false,\"error\":\"bad-args\"}\n");
                fflush(stdout);
                continue;
            }
            size_t need1 = (size_t)w1 * (size_t)h1 * 3u;
            size_t need2 = (size_t)w2 * (size_t)h2 * 3u;
            uint8_t *rgb1 = (uint8_t *)malloc(need1);
            uint8_t *rgb2 = (uint8_t *)malloc(need2);
            FILE *f1 = rgb1 ? fopen(rgb1_path, "rb") : NULL;
            FILE *f2 = rgb2 ? fopen(rgb2_path, "rb") : NULL;
            size_t g1 = f1 ? fread(rgb1, 1, need1, f1) : 0u;
            size_t g2 = f2 ? fread(rgb2, 1, need2, f2) : 0u;
            if (f1) fclose(f1);
            if (f2) fclose(f2);
            char *sys_txt = read_text_file(sys_path);
            char *usr_txt = read_text_file(usr_path);
            if (!rgb1 || !rgb2 || g1 != need1 || g2 != need2 || !sys_txt || !usr_txt) {
                free(rgb1); free(rgb2); free(sys_txt); free(usr_txt);
                printf("{\"ok\":false,\"error\":\"read-failed\"}\n");
                fflush(stdout);
                continue;
            }
            RosieScreenImage imgs[2] = {
                { .rgb = rgb1, .width = w1, .height = h1 },
                { .rgb = rgb2, .width = w2, .height = h2 },
            };
            double enc_ms = 0.0, tot_ms = 0.0;
            char *resp = rosie_gemma_generate_vision_multi(&cfg, sys_txt, usr_txt, imgs, 2u, 0.0f, max_tok, &enc_ms, &tot_ms);
            RosieGemmaLastStats st;
            rosie_gemma_get_last_stats(&st);
            printf("{\"ok\":%s,\"encode_ms\":%.1f,\"total_ms\":%.1f,\"prompt_tokens\":%zu,"
                   "\"coord_entropy\":%.4f,\"coord_max_entropy\":%.4f,\"coord_min_margin\":%.4f,\"coord_tokens\":%zu,\"text\":",
                   resp ? "true" : "false", enc_ms, tot_ms, st.prompt_tokens,
                   st.coord_entropy, st.coord_max_entropy, st.coord_min_margin, st.coord_tokens);
            print_json_escaped(resp ? resp : "");
            printf("}\n");
            fflush(stdout);
            free(resp); free(rgb1); free(rgb2); free(sys_txt); free(usr_txt);
        } else if (strncmp(line, "VISION_EX ", 10) == 0) {
            int w = 0, h = 0, max_tok = 380, temp_x100 = 0, allow_think = 0;
            char rgb_path[512] = "", sys_path[512] = "", usr_path[512] = "";
            if (sscanf(line + 10, "%d %d %d %d %d %511s %511s %511s",
                       &w, &h, &max_tok, &temp_x100, &allow_think, rgb_path, sys_path, usr_path) != 8) {
                printf("{\"ok\":false,\"error\":\"bad-args\"}\n");
                fflush(stdout);
                continue;
            }
            size_t need = (size_t)w * (size_t)h * 3u;
            uint8_t *rgb = (uint8_t *)malloc(need);
            FILE *rf = rgb ? fopen(rgb_path, "rb") : NULL;
            size_t got = rf ? fread(rgb, 1, need, rf) : 0u;
            if (rf) fclose(rf);

            char *sys_txt = read_text_file(sys_path);
            char *usr_txt = read_text_file(usr_path);
            if (!rgb || got != need || !sys_txt || !usr_txt) {
                free(rgb); free(sys_txt); free(usr_txt);
                printf("{\"ok\":false,\"error\":\"read-failed\"}\n");
                fflush(stdout);
                continue;
            }
            bool prev_no_think = cfg.llm_disable_thinking;
            cfg.llm_disable_thinking = (allow_think == 0);
            float temp = (temp_x100 > 0) ? ((float)temp_x100 / 100.0f) : 0.0f;
            RosieScreenImage img = { .rgb = rgb, .width = w, .height = h };
            double enc_ms = 0.0, tot_ms = 0.0;
            char *resp = rosie_gemma_generate_vision(&cfg, sys_txt, usr_txt, &img, temp, max_tok, &enc_ms, &tot_ms);
            cfg.llm_disable_thinking = prev_no_think;
            RosieGemmaLastStats st;
            rosie_gemma_get_last_stats(&st);
            printf("{\"ok\":%s,\"encode_ms\":%.1f,\"total_ms\":%.1f,\"prompt_tokens\":%zu,\"text\":",
                   resp ? "true" : "false", enc_ms, tot_ms, st.prompt_tokens);
            print_json_escaped(resp ? resp : "");
            printf("}\n");
            fflush(stdout);
            free(resp);
            free(rgb); free(sys_txt); free(usr_txt);
        } else if (strncmp(line, "TEXT_STREAM ", 12) == 0 || strncmp(line, "TEXT_EX ", 8) == 0) {
            bool do_stream = (strncmp(line, "TEXT_STREAM ", 12) == 0);
            const char *args = do_stream ? (line + 12) : (line + 8);
            int max_tok = 440, temp_x100 = 0, allow_think = 0;
            char sys_path[512] = "", usr_path[512] = "";
            if (sscanf(args, "%d %d %d %511s %511s",
                       &max_tok, &temp_x100, &allow_think, sys_path, usr_path) != 5) {
                printf("{\"ok\":false,\"error\":\"bad-args\"}\n");
                fflush(stdout);
                continue;
            }
            char *sys_txt = read_text_file(sys_path);
            char *usr_txt = read_text_file(usr_path);
            if (!sys_txt || !usr_txt) {
                free(sys_txt); free(usr_txt);
                printf("{\"ok\":false,\"error\":\"read-failed\"}\n");
                fflush(stdout);
                continue;
            }
            bool prev_no_think = cfg.llm_disable_thinking;
            cfg.llm_disable_thinking = (allow_think == 0);
            float temp = (temp_x100 > 0) ? ((float)temp_x100 / 100.0f) : 0.0f;
            RosieGemmaLastStats st;
            CliStreamState sst = {0};
            char *resp = rosie_gemma_generate_text(
                &cfg, sys_txt, usr_txt, temp, max_tok,
                do_stream ? cli_on_stream_partial : NULL,
                do_stream ? &sst : NULL
            );
            if ((!resp || !*resp) && allow_think != 0) {
                /* Defense-in-depth: if reasoning exhausted max_tok inside `<think>`, retry cleanly non-thinking! */
                free(resp);
                cfg.llm_disable_thinking = true;
                memset(&sst, 0, sizeof(sst));
                resp = rosie_gemma_generate_text(
                    &cfg, sys_txt, usr_txt, temp, max_tok,
                    do_stream ? cli_on_stream_partial : NULL,
                    do_stream ? &sst : NULL
                );
            }
            cfg.llm_disable_thinking = prev_no_think;
            rosie_gemma_get_last_stats(&st);
            printf("{\"ok\":%s,\"encode_ms\":%.1f,\"total_ms\":%.1f,\"text\":",
                   resp ? "true" : "false", st.encode_ms, st.total_ms);
            print_json_escaped(resp ? resp : "");
            printf("}\n");
            fflush(stdout);
            free(resp); free(sys_txt); free(usr_txt);
        } else if (strncmp(line, "TEXT ", 5) == 0) {
            int max_tok = 64;
            char sys_path[512] = "", usr_path[512] = "";
            if (sscanf(line + 5, "%d %511s %511s", &max_tok, sys_path, usr_path) != 3) {
                printf("{\"ok\":false,\"error\":\"bad-args\"}\n");
                fflush(stdout);
                continue;
            }
            char *sys_txt = read_text_file(sys_path);
            char *usr_txt = read_text_file(usr_path);
            if (!sys_txt || !usr_txt) {
                free(sys_txt); free(usr_txt);
                printf("{\"ok\":false,\"error\":\"read-failed\"}\n");
                fflush(stdout);
                continue;
            }
            RosieGemmaLastStats st;
            char *resp = rosie_gemma_generate_text(&cfg, sys_txt, usr_txt, 0.0f, max_tok, NULL, NULL);
            rosie_gemma_get_last_stats(&st);
            printf("{\"ok\":%s,\"encode_ms\":%.1f,\"total_ms\":%.1f,\"text\":",
                   resp ? "true" : "false", st.encode_ms, st.total_ms);
            print_json_escaped(resp ? resp : "");
            printf("}\n");
            fflush(stdout);
            free(resp); free(sys_txt); free(usr_txt);
        }
    }

    rosie_config_clear(&cfg);
    return 0;
}
