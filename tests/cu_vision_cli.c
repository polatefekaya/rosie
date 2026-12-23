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
        }
    }

    if (!rosie_gemma_preload(&cfg, true)) {
        fprintf(stderr, "rosie-cu-vision-cli: failed to preload multimodal model\n");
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
            printf("{\"ok\":%s,\"encode_ms\":%.1f,\"total_ms\":%.1f,\"prompt_tokens\":%zu,\"text\":",
                   resp ? "true" : "false", enc_ms, tot_ms, st.prompt_tokens);
            print_json_escaped(resp ? resp : "");
            printf("}\n");
            fflush(stdout);

            free(resp);
            free(rgb); free(sys_txt); free(usr_txt);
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
