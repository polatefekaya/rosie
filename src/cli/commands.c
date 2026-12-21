/* Implementation of voxglow CLI subcommands (postprocess, pause, notice, history, doctor, init). */
#include "commands.h"

#include "asr/asr.h"
#include "compositor/compositor.h"
#include "config.h"
#include "llm/llm.h"
#include "state.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char *read_all_stdin(void) {
    g_autoptr(GString) buf = g_string_new(NULL);
    char chunk[4096];
    size_t n = 0;
    while ((n = fread(chunk, 1, sizeof(chunk), stdin)) > 0) {
        g_string_append_len(buf, chunk, (gssize)n);
    }
    g_strstrip(buf->str);
    return g_string_free(g_steal_pointer(&buf), FALSE);
}

int vox_cmd_postprocess(const char *config_path) {
    VoxPaths paths = {0};
    VoxConfig cfg = {0};
    vox_paths_init(&paths);
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    vox_config_load(&cfg, cfg_file, NULL, NULL);

    g_autofree char *raw = read_all_stdin();

    /* If paused via double-tap Right Ctrl, buffer this segment and skip pasting for now. */
    if (vox_is_paused(&paths)) {
        if (raw && *raw) {
            vox_append_pause_buffer(&paths, raw);
        }
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return 0;
    }

    /* Stitch any previously buffered segments with the final segment. */
    g_autofree char *buffered = vox_read_trimmed(paths.pause_buffer);
    g_unlink(paths.pause_buffer);

    g_autofree char *full_input = NULL;
    if (buffered && raw && *raw) {
        full_input = g_strdup_printf("%s %s", buffered, raw);
    } else if (buffered) {
        full_input = g_strdup(buffered);
    } else if (raw && *raw) {
        full_input = g_strdup(raw);
    }

    if (!full_input || !*full_input) {
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return 0;
    }

    /* Detect focused app for App-Aware Rewriting (fast ~2ms IPC query). */
    VoxWindowContext wctx = {0};
    if (cfg.app_aware) {
        vox_compositor_query_active(&wctx);
    } else {
        wctx.profile = "prose";
    }

    g_autofree char *cleaned = vox_llm_backend()->cleanup(&cfg, full_input, wctx.profile);
    const char *final_text = (cleaned && *cleaned) ? cleaned : full_input;

    vox_write_atomic(paths.last_text, final_text);
    vox_history_append(&paths, final_text, wctx.profile);
    fputs(final_text, stdout);
    fflush(stdout);

    vox_compositor_clear(&wctx);
    vox_config_clear(&cfg);
    vox_paths_clear(&paths);
    return 0;
}

static void pause_toggle_now(const VoxPaths *paths) {
    const VoxAsrBackend *asr = vox_asr_backend();
    VoxAsrState st = asr->get_state(paths);
    if (st == VOX_ASR_RECORDING) {
        vox_write_atomic(paths->paused_flag, "1");
        asr->stop_recording();
    } else if (vox_is_paused(paths)) {
        /* Wait briefly if ASR is still finishing transcription of the paused segment. */
        for (int i = 0; i < 60; i++) {
            if (asr->get_state(paths) == VOX_ASR_IDLE) break;
            g_usleep(100000);
        }
        g_unlink(paths->paused_flag);
        asr->start_recording();
    }
}

static void paste_text_via_wayland(const char *text) {
    if (!text || !*text) return;
    /* Copy to clipboard with wl-copy, then simulate Ctrl+V with wtype. */
    int in_fd = -1;
    const char *copy_argv[] = {"wl-copy", NULL};
    if (g_spawn_async_with_pipes(NULL, (char **)copy_argv, NULL,
                                 G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                                 NULL, NULL, NULL, &in_fd, NULL, NULL, NULL)) {
        size_t len = strlen(text);
        ssize_t ignored = write(in_fd, text, len);
        (void)ignored;
        close(in_fd);
    }
    const char *type_argv[] = {"wtype", "-M", "ctrl", "-k", "v", "-m", "ctrl", NULL};
    g_spawn_sync(NULL, (char **)type_argv, NULL,
                 G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                 NULL, NULL, NULL, NULL, NULL, NULL);
}

int vox_cmd_pause(const char *config_path, const char *action) {
    VoxPaths paths = {0};
    VoxConfig cfg = {0};
    vox_paths_init(&paths);
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    vox_config_load(&cfg, cfg_file, NULL, NULL);

    const VoxAsrBackend *asr = vox_asr_backend();

    if (g_strcmp0(action, "rctrl-tap") == 0) {
        VoxAsrState st = asr->get_state(&paths);
        if (st != VOX_ASR_RECORDING && !vox_is_paused(&paths)) {
            g_unlink(paths.tap_timestamp);
        } else {
            int64_t now_ms = g_get_monotonic_time() / 1000LL;
            g_autofree char *prev_s = vox_read_trimmed(paths.tap_timestamp);
            int64_t prev_ms = prev_s ? g_ascii_strtoll(prev_s, NULL, 10) : 0;
            int64_t delta = now_ms - prev_ms;
            if (prev_ms > 0 && delta > 0 && delta <= cfg.double_tap_ms) {
                g_unlink(paths.tap_timestamp);
                pause_toggle_now(&paths);
            } else {
                char buf[32];
                snprintf(buf, sizeof(buf), "%" G_GINT64_FORMAT, now_ms);
                vox_write_atomic(paths.tap_timestamp, buf);
            }
        }
    } else if (g_strcmp0(action, "pause-toggle") == 0) {
        pause_toggle_now(&paths);
    } else if (g_strcmp0(action, "toggle") == 0) {
        VoxAsrState st = asr->get_state(&paths);
        if (vox_is_paused(&paths) && st == VOX_ASR_IDLE) {
            /* Finish paused session immediately by cleaning & pasting buffered text. */
            g_unlink(paths.paused_flag);
            g_unlink(paths.tap_timestamp);
            g_autofree char *buf = vox_read_trimmed(paths.pause_buffer);
            g_unlink(paths.pause_buffer);
            if (buf) {
                VoxWindowContext wctx = {0};
                if (cfg.app_aware) vox_compositor_query_active(&wctx);
                else               wctx.profile = "prose";
                g_autofree char *cleaned = vox_llm_backend()->cleanup(&cfg, buf, wctx.profile);
                const char *final_text = (cleaned && *cleaned) ? cleaned : buf;
                vox_write_atomic(paths.last_text, final_text);
                vox_history_append(&paths, final_text, wctx.profile);
                paste_text_via_wayland(final_text);
                vox_compositor_clear(&wctx);
            }
            vox_compositor_reset_submap();
        } else {
            g_unlink(paths.paused_flag);
            g_unlink(paths.tap_timestamp);
            asr->toggle_recording();
        }
    } else if (g_strcmp0(action, "cancel") == 0) {
        g_unlink(paths.paused_flag);
        g_unlink(paths.pause_buffer);
        g_unlink(paths.tap_timestamp);
        asr->cancel_recording();
        vox_compositor_reset_submap();
    } else {
        fprintf(stderr, "Usage: voxglow pause {rctrl-tap|pause-toggle|toggle|cancel}\n");
        vox_config_clear(&cfg);
        vox_paths_clear(&paths);
        return 1;
    }

    vox_config_clear(&cfg);
    vox_paths_clear(&paths);
    return 0;
}

int vox_cmd_notice(const char *summary, const char *body, const char *urgency) {
    VoxPaths paths = {0};
    vox_paths_init(&paths);

    const char *s = summary ? summary : g_getenv("SWAYNC_SUMMARY");
    const char *b = body    ? body    : g_getenv("SWAYNC_BODY");
    const char *u = urgency ? urgency : g_getenv("SWAYNC_URGENCY");

    g_autoptr(JsonBuilder) jb = json_builder_new();
    json_builder_begin_object(jb);
    json_builder_set_member_name(jb, "summary");
    json_builder_add_string_value(jb, s ? s : "");
    json_builder_set_member_name(jb, "body");
    json_builder_add_string_value(jb, b ? b : "");
    json_builder_set_member_name(jb, "urgency");
    json_builder_add_string_value(jb, u ? u : "Normal");
    json_builder_end_object(jb);

    g_autoptr(JsonNode) root = json_builder_get_root(jb);
    g_autoptr(JsonGenerator) gen = json_generator_new();
    json_generator_set_root(gen, root);
    g_autofree char *json = json_generator_to_data(gen, NULL);

    bool ok = vox_write_atomic(paths.last_notice, json);
    vox_paths_clear(&paths);
    return ok ? 0 : 1;
}

int vox_cmd_history(void) {
    VoxPaths paths = {0};
    vox_paths_init(&paths);
    g_autofree char *raw = NULL;
    if (!g_file_get_contents(paths.history_file, &raw, NULL, NULL) || !*raw) {
        puts("No dictations recorded in this session yet (history is RAM-only).");
        vox_paths_clear(&paths);
        return 0;
    }

    g_auto(GStrv) lines = g_strsplit(raw, "\n", -1);
    for (size_t i = 0; lines && lines[i]; i++) {
        if (!*lines[i]) continue;
        g_autoptr(JsonParser) p = json_parser_new();
        if (!json_parser_load_from_data(p, lines[i], -1, NULL)) continue;
        JsonObject *o = json_node_get_object(json_parser_get_root(p));
        const char *prof = json_object_has_member(o, "profile") ? json_object_get_string_member(o, "profile") : "prose";
        const char *text = json_object_has_member(o, "text")    ? json_object_get_string_member(o, "text")    : "";
        printf("[%s] %s\n", prof, text);
    }
    vox_paths_clear(&paths);
    return 0;
}

int vox_cmd_doctor(const char *config_path) {
    VoxPaths paths = {0};
    VoxConfig cfg = {0};
    vox_paths_init(&paths);
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    vox_config_load(&cfg, cfg_file, NULL, NULL);

    printf("voxglow doctor (C17 native)\n");
    printf("===========================\n");
    printf("  Build backends : ASR=%s | LLM=%s\n", vox_asr_backend()->name, vox_llm_backend()->name);
    printf("  Compositor     : %s\n", vox_compositor_name());
    printf("  Config file    : %s (%s)\n", cfg_file,
           g_file_test(cfg_file, G_FILE_TEST_EXISTS) ? "loaded" : "using defaults");
    printf("  HUD layout     : position=%s | palette=%s | intensity=%.2f\n",
           vox_position_name(cfg.position), vox_palette_name(cfg.palette), cfg.glow_intensity);
    printf("  App-aware LLM  : %s | vocabulary terms: %u\n",
           cfg.app_aware ? "enabled" : "disabled", cfg.vocabulary ? cfg.vocabulary->len : 0U);

    char detail[256] = {0};
    bool asr_ok = vox_asr_backend()->check_health(detail, sizeof(detail));
    printf("  [%s] ASR        : %s\n", asr_ok ? "OK" : "FAIL", detail);

    detail[0] = '\0';
    bool llm_ok = vox_llm_backend()->check_health(&cfg, detail, sizeof(detail));
    printf("  [%s] LLM        : %s\n", llm_ok ? "OK" : "FAIL", detail);

    g_autofree char *wtype = g_find_program_in_path("wtype");
    g_autofree char *wlcopy = g_find_program_in_path("wl-copy");
    printf("  [%s] Wayland    : wtype=%s | wl-copy=%s\n",
           (wtype && wlcopy) ? "OK" : "WARN",
           wtype ? wtype : "missing",
           wlcopy ? wlcopy : "missing");

    vox_config_clear(&cfg);
    vox_paths_clear(&paths);
    return (asr_ok && llm_ok) ? 0 : 1;
}

int vox_cmd_init(const char *config_path) {
    g_autofree char *cfg_file = config_path ? g_strdup(config_path) : vox_config_default_path();
    g_autofree char *dir = g_path_get_dirname(cfg_file);
    g_mkdir_with_parents(dir, 0755);

    if (g_file_test(cfg_file, G_FILE_TEST_EXISTS)) {
        printf("Config already exists: %s\n", cfg_file);
    } else {
        const char *starter =
            "# voxglow configuration (~/.config/voxglow/config.toml)\n\n"
            "[hud]\n"
            "# Positions: bottom-center | bottom-left | bottom-right | top-center | top-left | top-right | center-left | center-right | center\n"
            "position = \"bottom-center\"\n"
            "# Palettes (max 3 colors): gemini | matugen | aurora | sunset | custom\n"
            "palette = \"gemini\"\n"
            "glow_intensity = 1.0\n"
            "edge_margin_px = 26\n"
            "side_margin_px = 28\n"
            "auto_hide_secs = 4.0\n"
            "double_tap_ms = 420\n\n"
            "[llm]\n"
            "url = \"" VOXGLOW_DEFAULT_LLM_URL "\"\n"
            "model = \"" VOXGLOW_DEFAULT_LLM_MODEL "\"\n"
            "timeout_ms = 9000\n"
            "disable_thinking = true\n"
            "app_aware = true\n"
            "vocabulary = [\"Hyprland\", \"CachyOS\", \"Wayland\", \"Matugen\", \"Voxtype\"]\n";
        if (vox_write_atomic(cfg_file, starter)) {
            printf("Created starter config: %s\n", cfg_file);
        } else {
            fprintf(stderr, "Failed to write %s\n", cfg_file);
            return 1;
        }
    }

    printf("\nDetected compositor : %s\n", vox_compositor_name());
    printf("Compiled backends   : ASR=%s | LLM=%s\n", vox_asr_backend()->name, vox_llm_backend()->name);
    printf("Next steps:\n");
    printf("  1. Test visually    : voxglow preview\n");
    printf("  2. Verify pipeline  : voxglow doctor\n");
    printf("  3. Enable service   : systemctl --user enable --now voxglow.service\n");
    return 0;
}
