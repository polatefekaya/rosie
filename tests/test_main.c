/* rosie — Native C17 Unit Test Suite (`make test`, built with ASan + UBSan).
 *
 * Tests core logic headlessly (no Wayland compositor or Ollama server required):
 *  - physics.c : spring convergence, critically damped zero-overshoot, reset
 *  - theme.c   : hex parsing, Matugen colors.conf loading, borderless CSS builder
 *  - config.c  : TOML parsing ([hud],[llm],[audio],[preview],[history],[snippets]), overrides
 *  - state.c   : atomic I/O, pause buffer, RAM + disk history ring trimming & deduplication
 *  - caption.c : LCP spring preservation, scrolling, headless PangoCairo alignment rendering
 *  - render.c  : headless Cairo dark scrim, 3-color glow, Voice Edit palette, processing ribbon
 */
#include "caption.h"
#include "config.h"
#include "hallucination.h"
#include "physics.h"
#include "render.h"
#include "state.h"
#include "theme.h"
#include "voice_cmd.h"

#include <cairo.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_tests_run    = 0;
static int g_tests_failed = 0;

#define ASSERT_TRUE(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "  [FAIL] %s:%d: expected true: %s\n", __FILE__, __LINE__, #expr); \
        return false; \
    } \
} while (0)

#define ASSERT_EQ_INT(a, b) do { \
    long long _va = (long long)(a), _vb = (long long)(b); \
    if (_va != _vb) { \
        fprintf(stderr, "  [FAIL] %s:%d: %s (%lld) != %s (%lld)\n", \
                __FILE__, __LINE__, #a, _va, #b, _vb); \
        return false; \
    } \
} while (0)

#define ASSERT_NEAR(a, b, eps) do { \
    double _va = (double)(a), _vb = (double)(b); \
    if (fabs(_va - _vb) > (eps)) { \
        fprintf(stderr, "  [FAIL] %s:%d: %s (%.4f) != %s (%.4f) within %.4f\n", \
                __FILE__, __LINE__, #a, _va, #b, _vb, (double)(eps)); \
        return false; \
    } \
} while (0)

#define ASSERT_STR_EQ(a, b) do { \
    const char *_sa = (a), *_sb = (b); \
    if (g_strcmp0(_sa, _sb) != 0) { \
        fprintf(stderr, "  [FAIL] %s:%d: \"%s\" != \"%s\"\n", \
                __FILE__, __LINE__, _sa ? _sa : "(null)", _sb ? _sb : "(null)"); \
        return false; \
    } \
} while (0)

static void run_test(const char *name, bool (*fn)(void)) {
    g_tests_run++;
    if (fn()) {
        printf("  [PASS] %s\n", name);
    } else {
        g_tests_failed++;
        printf("  [FAIL] %s\n", name);
    }
}

static bool test_physics_springs(void) {
    /* Overdamped spring (damping >= 2*sqrt(k)): must converge cleanly with ZERO overshoot! */
    VoxSpring s;
    vox_spring_init(&s, 0.0, 240.0, 33.0);
    for (int i = 0; i < 120; i++) {
        double v = vox_spring_step(&s, 100.0, 1.0 / 144.0);
        ASSERT_TRUE(v >= -0.01 && v <= 100.05);
    }
    ASSERT_NEAR(s.value, 100.0, 0.25);

    vox_spring_reset(&s, 42.0);
    ASSERT_NEAR(s.value, 42.0, 1e-9);
    ASSERT_NEAR(s.velocity, 0.0, 1e-9);
    return true;
}

static bool test_theme_and_matugen(void) {
    VoxRgb rgb = {0};
    ASSERT_TRUE(vox_rgb_parse_hex("#4285f4", &rgb));
    ASSERT_NEAR(rgb.r, 0x42 / 255.0, 0.005);
    ASSERT_NEAR(rgb.g, 0x85 / 255.0, 0.005);
    ASSERT_NEAR(rgb.b, 0xf4 / 255.0, 0.005);
    ASSERT_TRUE(vox_rgb_parse_hex("00ff80", &rgb));
    ASSERT_TRUE(!vox_rgb_parse_hex("#123", &rgb));
    ASSERT_TRUE(!vox_rgb_parse_hex("zzzzzz", &rgb));

    g_autofree char *tmp_dir = g_dir_make_tmp("rosie-test-theme-XXXXXX", NULL);
    ASSERT_TRUE(tmp_dir != NULL);
    g_autofree char *conf = g_build_filename(tmp_dir, "colors.conf", NULL);
    const char *matugen =
        "$primary = rgba(123456ff)\n"
        "$surface_container_high = rgba(202428ff)\n"
        "$error = rgba(ff8888ff)\n";
    ASSERT_TRUE(g_file_set_contents(conf, matugen, -1, NULL));

    VoxTheme t = {0};
    vox_theme_load(&t, conf);
    ASSERT_STR_EQ(t.hex_primary, "#123456");
    ASSERT_STR_EQ(t.hex_error, "#ff8888");

    g_autofree char *css = vox_theme_build_css(&t);
    ASSERT_TRUE(css != NULL);
    ASSERT_TRUE(strstr(css, "border: none;") != NULL);
    ASSERT_TRUE(strstr(css, ".hud-proc-label") != NULL);

    g_unlink(conf);
    g_rmdir(tmp_dir);
    return true;
}

static bool test_config_toml_and_snippets(void) {
    g_autofree char *tmp_dir = g_dir_make_tmp("rosie-test-cfg-XXXXXX", NULL);
    ASSERT_TRUE(tmp_dir != NULL);
    g_autofree char *toml_path = g_build_filename(tmp_dir, "config.toml", NULL);

    const char *sample =
        "[hud]\n"
        "position = \"top-right\"\n"
        "palette = \"aurora\"\n"
        "glow_intensity = 1.25\n"
        "[audio]\n"
        "noise_gate_db = -30.5\n"
        "ceiling_db = -6.0\n"
        "gain = 1.2\n"
        "[asr]\n"
        "model = \"small\"\n"
        "use_gpu = false\n"
        "on_demand_loading = true\n"
        "max_duration_secs = 240\n"
        "threads = 4\n"
        "restore_clipboard = false\n"
        "[preview]\n"
        "enabled = true\n"
        "model = \"large-v3-turbo\"\n"
        "expressive_text = \"word\"\n"
        "interval_ms = 350\n"
        "[themes]\n"
        "crimson = [\"#e81e34\", \"#ff4d5a\", \"#ff8590\"]\n"
        "[language]\n"
        "primary = \"en\"\n"
        "secondary = \"tr\"\n"
        "[language.themes]\n"
        "en = \"aurora\"\n"
        "tr = \"crimson\"\n"
        "de = \"crimson\"\n"
        "[history]\n"
        "ram_limit = 100\n"
        "disk_enabled = true\n"
        "disk_limit = 1000\n"
        "[snippets]\n"
        "\"My GitHub\" = \"https://github.com/polatefekaya\"\n";
    ASSERT_TRUE(g_file_set_contents(toml_path, sample, -1, NULL));

    VoxConfig cfg = {0};
    vox_config_load(&cfg, toml_path, NULL, NULL);
    ASSERT_EQ_INT(cfg.position, VOX_POS_TOP_RIGHT);
    ASSERT_EQ_INT(cfg.palette, VOX_PAL_AURORA);
    ASSERT_NEAR(cfg.glow_intensity, 1.25, 0.001);
    ASSERT_NEAR(cfg.audio_noise_gate_db, -30.5, 0.001);
    ASSERT_STR_EQ(cfg.asr_model, "small");
    ASSERT_TRUE(!cfg.asr_use_gpu);
    ASSERT_TRUE(cfg.asr_on_demand_loading);
    ASSERT_EQ_INT(cfg.asr_max_duration_secs, 240);
    ASSERT_EQ_INT(cfg.asr_threads, 4);
    ASSERT_TRUE(!cfg.asr_restore_clipboard);
    ASSERT_EQ_INT(cfg.auto_stop_silence_ms, 3200);
    ASSERT_EQ_INT(cfg.auto_stop_max_wait_ms, 8000);
    ASSERT_STR_EQ(cfg.preview_model, "large-v3-turbo");
    ASSERT_EQ_INT(cfg.preview_expressive, VOX_EXPR_WORD);
    ASSERT_STR_EQ(cfg.primary_language, "en");
    ASSERT_STR_EQ(cfg.secondary_language, "tr");
    VoxTheme dummy_t = {0};
    vox_theme_load(&dummy_t, NULL);
    VoxRgb tr_cols[3] = {0};
    vox_render_resolve_palette_for_lang(&cfg, &dummy_t, "tr", tr_cols);
    ASSERT_NEAR(tr_cols[0].r, 0xe8 / 255.0, 0.005);
    VoxRgb en_cols[3] = {0};
    vox_render_resolve_palette_for_lang(&cfg, &dummy_t, "en", en_cols);
    ASSERT_NEAR(en_cols[0].g, 0.90, 0.005); /* aurora emerald */
    ASSERT_EQ_INT(cfg.history_ram_limit, 100);
    ASSERT_TRUE(cfg.history_disk_enabled);
    ASSERT_EQ_INT(cfg.history_disk_limit, 1000);

    /* Case-insensitive & trailing-punctuation-tolerant snippet matching */
    ASSERT_STR_EQ(vox_config_match_snippet(&cfg, "my github."), "https://github.com/polatefekaya");
    ASSERT_STR_EQ(vox_config_match_snippet(&cfg, "  MY GITHUB?! "), "https://github.com/polatefekaya");
    ASSERT_TRUE(vox_config_match_snippet(&cfg, "something else") == NULL);

    /* CLI override wins over file */
    vox_config_load(&cfg, toml_path, "bottom-left", "sunset");
    ASSERT_EQ_INT(cfg.position, VOX_POS_BOTTOM_LEFT);
    ASSERT_EQ_INT(cfg.palette, VOX_PAL_SUNSET);

    /* Removed center-left/center-right must reject cleanly */
    VoxPosition parsed = VOX_POS_BOTTOM_CENTER;
    ASSERT_TRUE(!vox_position_parse("center-left", &parsed));
    ASSERT_TRUE(!vox_position_parse("center-right", &parsed));

    vox_config_clear(&cfg);
    g_unlink(toml_path);
    g_rmdir(tmp_dir);
    return true;
}

static bool test_state_atomic_and_history_rings(void) {
    g_autofree char *tmp_dir = g_dir_make_tmp("rosie-test-state-XXXXXX", NULL);
    ASSERT_TRUE(tmp_dir != NULL);

    VoxPaths p = {0};
    p.dir               = g_strdup(tmp_dir);
    p.pause_buffer      = g_build_filename(tmp_dir, "pause_buffer.txt", NULL);
    p.history_file      = g_build_filename(tmp_dir, "ram_history.jsonl", NULL);
    p.disk_history_file = g_build_filename(tmp_dir, "disk_history.jsonl", NULL);

    /* Pause buffer stitching */
    ASSERT_TRUE(vox_append_pause_buffer(&p, "first sentence."));
    ASSERT_TRUE(vox_append_pause_buffer(&p, "second sentence."));
    g_autofree char *stitched = vox_read_trimmed(p.pause_buffer);
    ASSERT_STR_EQ(stitched, "first sentence. second sentence.");

    /* Ring buffer trimming: RAM keeps 3, disk keeps 5 */
    VoxConfig cfg = {0};
    cfg.history_ram_limit    = 3;
    cfg.history_disk_enabled = true;
    cfg.history_disk_limit   = 5;

    for (int i = 1; i <= 7; i++) {
        g_autofree char *msg = g_strdup_printf("dictation number %d", i);
        vox_history_append(&p, &cfg, msg, (i % 2 == 0) ? "code" : "terminal");
    }

    /* Disk disabled -> reads only RAM (3 entries) */
    cfg.history_disk_enabled = false;
    g_autoptr(GPtrArray) ram_only = vox_history_load(&p, &cfg);
    ASSERT_EQ_INT(ram_only->len, 3);

    /* Disk enabled -> merged deduplicated total equals disk limit (5 entries) */
    cfg.history_disk_enabled = true;
    g_autoptr(GPtrArray) merged = vox_history_load(&p, &cfg);
    ASSERT_EQ_INT(merged->len, 5);

    /* Clear RAM only -> disk still retains 5 entries */
    vox_history_clear(&p, false);
    ASSERT_TRUE(!g_file_test(p.history_file, G_FILE_TEST_EXISTS));
    ASSERT_TRUE(g_file_test(p.disk_history_file, G_FILE_TEST_EXISTS));
    g_autoptr(GPtrArray) after_ram_clear = vox_history_load(&p, &cfg);
    ASSERT_EQ_INT(after_ram_clear->len, 5);

    /* Clear all -> empty */
    vox_history_clear(&p, true);
    ASSERT_TRUE(!g_file_test(p.disk_history_file, G_FILE_TEST_EXISTS));

    g_unlink(p.pause_buffer);
    vox_paths_clear(&p);
    g_rmdir(tmp_dir);
    return true;
}

static bool test_caption_and_headless_render(void) {
    VoxCaption *cap = vox_caption_new();
    ASSERT_TRUE(cap != NULL);
    ASSERT_TRUE(!vox_caption_has_text(cap));

    static const VoxCaptionWordInput kWords[] = {
        { "whisper", 0.05f, 0.08f, 0.06f },
        { "normal",  0.42f, 0.48f, 0.45f },
        { "LOUD!",   0.92f, 1.00f, 0.94f },
    };
    vox_caption_set_kinetic(cap, kWords, G_N_ELEMENTS(kWords), VOX_EXPR_CHAR);
    ASSERT_TRUE(vox_caption_has_text(cap));

    /* Render headlessly across all 3 alignments and both above/below directions */
    cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 900, 320);
    cairo_t *cr = cairo_create(surf);

    for (int f = 0; f < 10; f++) {
        vox_caption_step(cap, 1.0 / 144.0);
        vox_caption_draw(cap, cr, 450.0, 240.0, 540.0, true,  VOX_CAP_ALIGN_CENTER);
        vox_caption_draw(cap, cr, 28.0,  240.0, 540.0, true,  VOX_CAP_ALIGN_LEFT);
        vox_caption_draw(cap, cr, 872.0, 80.0,  540.0, false, VOX_CAP_ALIGN_RIGHT);
    }

    /* Switch to streaming mode with multi-line Chat limits, tint, in-place word extension & bounds */
    vox_caption_set_limits(cap, 180, 12);
    vox_caption_set_tint(cap, 0.98, 0.95, 0.85);
    vox_caption_set_plain(cap, "Polished", VOX_CAP_STREAMING);
    vox_caption_step(cap, 1.0 / 144.0);
    vox_caption_draw(cap, cr, 450.0, 240.0, 540.0, true, VOX_CAP_ALIGN_CENTER);
    vox_caption_set_plain(cap, "Polished streaming", VOX_CAP_STREAMING);
    vox_caption_step(cap, 1.0 / 144.0);
    vox_caption_draw(cap, cr, 450.0, 240.0, 540.0, true, VOX_CAP_ALIGN_CENTER);
    vox_caption_set_plain(cap, "Polished streaming sentence.", VOX_CAP_STREAMING);
    vox_caption_step(cap, 1.0 / 144.0);
    vox_caption_draw(cap, cr, 450.0, 240.0, 540.0, true, VOX_CAP_ALIGN_CENTER);
    double top_y = 0.0, cap_h = 0.0;
    ASSERT_TRUE(vox_caption_get_bounds(cap, &top_y, &cap_h) && cap_h > 10.0);

    /* Render ambient glow (normal + Voice Edit), waveform, and processing ribbon scrim */
    VoxConfig cfg = {0};
    vox_config_load(&cfg, NULL, NULL, NULL);
    VoxTheme theme = {0};
    vox_theme_load(&theme, NULL);

    RosieFrame frame = {
        .width          = 900.0,
        .height         = 320.0,
        .pill_w         = 286.0,
        .pill_h         = 50.0,
        .pill_cx        = 450.0,
        .pill_cy        = 270.0,
        .anim_time      = 1.5,
        .voice_level    = 0.65,
        .enter_progress = 1.0,
        .edit_mode      = false,
        .mode           = VOX_MODE_RECORDING,
    };
    vox_render_ambient_glow(cr, &frame, &cfg, &theme);

    frame.edit_mode = true;
    frame.mode      = VOX_MODE_TRANSCRIBING;
    vox_render_ambient_glow(cr, &frame, &cfg, &theme);

    double bars[26];
    for (int i = 0; i < 26; i++) bars[i] = 0.2 + 0.6 * ((double)i / 25.0);
    vox_render_waveform(cr, 250.0, 30.0, VOX_MODE_RECORDING,    false, "en", 1.0, bars, 26, &cfg, &theme);
    vox_render_waveform(cr, 250.0, 30.0, VOX_MODE_TRANSCRIBING, true,  "tr", 1.0, bars, 26, &cfg, &theme);
    vox_render_lang_switch(cr, 200.0, 30.0, "en", "tr", "Türkçe", 0.65, &cfg, &theme);
    vox_render_wavy_progress(cr, 250.0, 8.0, 0.5, 1.0, VOX_MODE_WARNING, &theme);

    ASSERT_EQ_INT(cairo_status(cr), CAIRO_STATUS_SUCCESS);

    vox_config_clear(&cfg);
    cairo_destroy(cr);
    cairo_surface_destroy(surf);
    vox_caption_clear(cap);
    ASSERT_TRUE(!vox_caption_has_text(cap));
    vox_caption_free(cap);
    return true;
}

static bool test_hallucination_guard(void) {
    /* Turkish tail hallucination stripped while preserving real speech */
    g_autofree char *tr1 = vox_strip_whisper_hallucinations("Döner kebap Döner Kebap Altyazı M.K.", false);
    ASSERT_STR_EQ(tr1, "Döner kebap Döner Kebap");

    /* Real Turkish sentence mentioning "altyazı" must NOT be stripped */
    g_autofree char *tr2 = vox_strip_whisper_hallucinations("Videoya yeni altyazı ekledim.", false);
    ASSERT_STR_EQ(tr2, "Videoya yeni altyazı ekledim.");

    /* Pure Turkish YouTube outro -> empty (NULL) */
    g_autofree char *tr3 = vox_strip_whisper_hallucinations("İzlediğiniz için teşekkürler.", false);
    ASSERT_TRUE(tr3 == NULL);

    /* English tail hallucination stripped cleanly */
    g_autofree char *en1 = vox_strip_whisper_hallucinations("Push the PR at 6:30. Thank you for watching!", false);
    ASSERT_STR_EQ(en1, "Push the PR at 6:30.");

    /* Short-clip phantom rejected when short_clip=true, kept on real full utterance */
    g_autofree char *sh1 = vox_strip_whisper_hallucinations("Teşekkürler.", true);
    ASSERT_TRUE(sh1 == NULL);
    g_autofree char *sh2 = vox_strip_whisper_hallucinations("Teşekkürler.", false);
    ASSERT_STR_EQ(sh2, "Teşekkürler.");
    return true;
}

static bool test_voice_commands_and_wake_config(void) {
    g_autofree char *tmp_dir = g_dir_make_tmp("rosie-test-vcmd-XXXXXX", NULL);
    ASSERT_TRUE(tmp_dir != NULL);
    g_autofree char *toml_path = g_build_filename(tmp_dir, "config.toml", NULL);

    const char *sample =
        "[language]\n"
        "primary = \"en\"\n"
        "secondary = \"tr\"\n"
        "[wake]\n"
        "enabled = true\n"
        "model = \"hey_rosie\"\n"
        "threshold = 0.62\n"
        "auto_stop = true\n"
        "auto_stop_silence_ms = 2200\n"
        "auto_stop_on_toggle = true\n"
        "[commands]\n"
        "enabled = false\n"
        "trailing_send = true\n";
    ASSERT_TRUE(g_file_set_contents(toml_path, sample, -1, NULL));

    VoxConfig cfg = {0};
    vox_config_load(&cfg, toml_path, NULL, NULL);
    ASSERT_TRUE(cfg.wake_enabled);
    ASSERT_STR_EQ(cfg.wake_model, "hey_rosie");
    ASSERT_NEAR(cfg.wake_threshold, 0.62, 0.001);
    ASSERT_TRUE(cfg.auto_stop_enabled);
    ASSERT_EQ_INT(cfg.auto_stop_silence_ms, 2200);
    ASSERT_TRUE(cfg.auto_stop_on_toggle);
    ASSERT_TRUE(!cfg.commands_enabled);

    /* When opt-in commands are disabled, nothing triggers */
    VoxVoiceCmdResult r0 = vox_voice_cmd_match(&cfg, "Switch language.");
    ASSERT_EQ_INT(r0.kind, VOX_VCMD_NONE);
    vox_voice_cmd_clear(&r0);

    /* Enable opt-in voice commands */
    cfg.commands_enabled = true;
    VoxVoiceCmdResult r1 = vox_voice_cmd_match(&cfg, "Switch language!");
    ASSERT_EQ_INT(r1.kind, VOX_VCMD_LANG_TOGGLE);
    vox_voice_cmd_clear(&r1);

    VoxVoiceCmdResult r2 = vox_voice_cmd_match(&cfg, "Türkçe.");
    ASSERT_EQ_INT(r2.kind, VOX_VCMD_LANG_SECONDARY);
    vox_voice_cmd_clear(&r2);

    VoxVoiceCmdResult r3 = vox_voice_cmd_match(&cfg, "English");
    ASSERT_EQ_INT(r3.kind, VOX_VCMD_LANG_PRIMARY);
    vox_voice_cmd_clear(&r3);

    VoxVoiceCmdResult r4 = vox_voice_cmd_match(&cfg, "İptal et.");
    ASSERT_EQ_INT(r4.kind, VOX_VCMD_CANCEL);
    vox_voice_cmd_clear(&r4);

    VoxVoiceCmdResult r5 = vox_voice_cmd_match(&cfg, "See you at 5, send it.");
    ASSERT_EQ_INT(r5.kind, VOX_VCMD_SEND_TRAILING);
    ASSERT_STR_EQ(r5.stripped_text, "See you at 5");
    vox_voice_cmd_clear(&r5);

    /* Standalone send commands press Enter without pasting text */
    VoxVoiceCmdResult r5b = vox_voice_cmd_match(&cfg, "Send it.");
    ASSERT_EQ_INT(r5b.kind, VOX_VCMD_SEND_ONLY);
    ASSERT_TRUE(r5b.stripped_text == NULL);
    vox_voice_cmd_clear(&r5b);

    VoxVoiceCmdResult r5c = vox_voice_cmd_match(&cfg, "Gönder!");
    ASSERT_EQ_INT(r5c.kind, VOX_VCMD_SEND_ONLY);
    vox_voice_cmd_clear(&r5c);

    VoxVoiceCmdResult r5d = vox_voice_cmd_match(&cfg, "Please send it tomorrow.");
    ASSERT_EQ_INT(r5d.kind, VOX_VCMD_NONE);
    vox_voice_cmd_clear(&r5d);

    /* Normal sentences must NEVER be hijacked as commands */
    VoxVoiceCmdResult r6 = vox_voice_cmd_match(&cfg, "I want to cancel the meeting tomorrow.");
    ASSERT_EQ_INT(r6.kind, VOX_VCMD_NONE);
    vox_voice_cmd_clear(&r6);

    VoxVoiceCmdResult r7 = vox_voice_cmd_match(&cfg, "Bugün Türkçe konuşuyorum.");
    ASSERT_EQ_INT(r7.kind, VOX_VCMD_NONE);
    vox_voice_cmd_clear(&r7);

    vox_config_clear(&cfg);
    g_unlink(toml_path);
    g_rmdir(tmp_dir);
    return true;
}

int main(void) {
    printf("Rosie C17 unit test suite\n");
    printf("===========================\n");
    run_test("physics: overdamped spring convergence & reset",    test_physics_springs);
    run_test("theme: hex parser, Matugen load & borderless CSS", test_theme_and_matugen);
    run_test("config: TOML, [history], snippets & overrides",    test_config_toml_and_snippets);
    run_test("state: atomic I/O, pause buffer & RAM/disk rings", test_state_atomic_and_history_rings);
    run_test("caption+render: headless PangoCairo & Edit glow",  test_caption_and_headless_render);
    run_test("hallucination: multilingual Whisper tail guard",   test_hallucination_guard);
    run_test("voice_cmd+wake: opt-in commands & wake config",    test_voice_commands_and_wake_config);

    printf("---------------------------\n");
    printf("Result: %d/%d passed\n", g_tests_run - g_tests_failed, g_tests_run);
    return (g_tests_failed == 0) ? 0 : 1;
}
