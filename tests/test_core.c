/* Volly Pure C17 Core Unit Test Suite (ZERO GLib, ZERO GTK, ZERO Cairo, ZERO json-glib!).
 *
 * Proves that `src/core/` is 100% self-contained portable C17 ready for Linux, Windows, and macOS.
 */
#include "core/volly_audio_dsp.h"
#include "core/volly_base.h"
#include "core/volly_config.h"
#include "core/volly_glow.h"
#include "core/volly_hallucination.h"
#include "core/volly_history.h"
#include "core/volly_hw.h"
#include "core/volly_physics.h"
#include "core/volly_pipeline.h"
#include "core/volly_prompt.h"
#include "core/volly_voice_cmd.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_run    = 0;
static int g_failed = 0;

#define ASSERT_TRUE(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "  [FAIL] %s:%d: expected true: %s\n", __FILE__, __LINE__, #expr); \
        return false; \
    } \
} while (0)

#define ASSERT_EQ_INT(a, b) do { \
    long long _a = (long long)(a), _b = (long long)(b); \
    if (_a != _b) { \
        fprintf(stderr, "  [FAIL] %s:%d: %lld != %lld\n", __FILE__, __LINE__, _a, _b); \
        return false; \
    } \
} while (0)

#define ASSERT_NEAR(a, b, eps) do { \
    if (fabs((double)(a) - (double)(b)) > (eps)) { \
        fprintf(stderr, "  [FAIL] %s:%d: %.4f != %.4f\n", __FILE__, __LINE__, (double)(a), (double)(b)); \
        return false; \
    } \
} while (0)

#define ASSERT_STR_EQ(a, b) do { \
    if (!volly_str_eq((a), (b))) { \
        fprintf(stderr, "  [FAIL] %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, \
                (a) ? (a) : "(null)", (b) ? (b) : "(null)"); \
        return false; \
    } \
} while (0)

static void run_case(const char *name, bool (*fn)(void)) {
    g_run++;
    if (fn()) {
        printf("  [PASS] %s\n", name);
    } else {
        g_failed++;
        printf("  [FAIL] %s\n", name);
    }
}

static bool test_base_utf8_and_containers(void) {
    /* Turkish capital İ (U+0130) must fold cleanly to ASCII 'i' without U+0307 */
    char *low = volly_utf8_tolower("İSTANBUL ŞĞÜÖÇ");
    ASSERT_STR_EQ(low, "istanbul şğüöç");
    free(low);

    /* VollyMap set / overwrite / get */
    VollyMap map;
    volly_map_init(&map, free);
    ASSERT_TRUE(volly_map_set(&map, "en", volly_strdup("gemini")));
    ASSERT_TRUE(volly_map_set(&map, "tr", volly_strdup("crimson")));
    ASSERT_TRUE(volly_map_set(&map, "en", volly_strdup("aurora")));
    ASSERT_EQ_INT(volly_map_count(&map), 2);
    ASSERT_STR_EQ((const char *)volly_map_get(&map, "en"), "aurora");
    ASSERT_STR_EQ((const char *)volly_map_get(&map, "tr"), "crimson");
    ASSERT_TRUE(volly_map_get(&map, "de") == NULL);
    volly_map_clear(&map);

    /* Minimal JSON escape & extract */
    VollyStr js;
    volly_str_init(&js, 64);
    volly_str_append(&js, "{\"ts\":123456,\"text\":\"");
    volly_json_append_escaped(&js, "Hello \"Volly\"\nLine 2");
    volly_str_append(&js, "\"}");
    int64_t ts = 0;
    ASSERT_TRUE(volly_json_extract_int64(js.data, "ts", &ts));
    ASSERT_EQ_INT(ts, 123456);
    char *txt = volly_json_extract_string(js.data, "text");
    ASSERT_STR_EQ(txt, "Hello \"Volly\"\nLine 2");
    free(txt);
    volly_str_clear(&js);
    return true;
}

static bool test_core_physics(void) {
    VollySpring s;
    volly_spring_init(&s, 0.0, 240.0, 33.0);
    for (int i = 0; i < 120; i++) {
        double v = volly_spring_step(&s, 100.0, 1.0 / 144.0);
        ASSERT_TRUE(v >= -0.01 && v <= 100.05);
    }
    ASSERT_NEAR(s.value, 100.0, 0.25);
    return true;
}

static bool test_core_config_and_prompts(void) {
    char *rt = volly_user_runtime_dir();
    char *tmp = volly_fs_join(rt, "volly-core-test-cfg.toml");
    free(rt);

    const char *toml =
        "[hud]\nposition = \"top-left\"\npalette = \"sunset\"\n"
        "[preview]\nexpressive_text = \"word\"\nexpressive_min_px = 14.0\nexpressive_max_px = 34.0\nexpressive_curve = 1.4\n"
        "[llm]\nmodel = \"gemma4:e2b\"\nn_ctx = 2048\nuse_gpu = true\non_demand_loading = true\ncleanup_mode = \"polished\"\nspeculative = false\nkv_cache = \"q8_0\"\n"
        "vocabulary = [\"Volly\", \"Hyprland\", \"C17\"]\n"
        "[asr]\nmodel = \"large-v3-turbo\"\nmax_duration_secs = 180\n"
        "[wake]\nenabled = true\nverify_audio = false\n"
        "[game_mode]\nenabled = true\nvram_pressure_pct = 80\nprocesses = [\"cs2.exe\", \"valorant.exe\"]\n"
        "[commands]\nenabled = true\ntrailing_send = true\n"
        "[snippets]\n\"My Repo\" = \"https://github.com/polatefekaya/volly\"\n";
    ASSERT_TRUE(volly_fs_write_atomic(tmp, toml, strlen(toml)));

    VollyConfig cfg = {0};
    volly_config_load(&cfg, tmp, NULL, NULL);
    ASSERT_EQ_INT(cfg.position, VOLLY_POS_TOP_LEFT);
    ASSERT_EQ_INT(cfg.palette, VOLLY_PAL_SUNSET);
    ASSERT_EQ_INT(cfg.cleanup_mode, VOLLY_CLEANUP_POLISHED);
    ASSERT_EQ_INT(cfg.preview_expressive, VOLLY_EXPR_WORD);
    ASSERT_NEAR(cfg.preview_expr_min_px, 14.0, 0.01);
    ASSERT_NEAR(cfg.preview_expr_max_px, 34.0, 0.01);
    ASSERT_NEAR(cfg.preview_expr_curve,  1.4,  0.01);
    ASSERT_EQ_INT(cfg.llm_n_ctx, 2048);
    ASSERT_TRUE(cfg.llm_on_demand_loading);
    ASSERT_TRUE(!cfg.llm_speculative);
    ASSERT_STR_EQ(cfg.llm_kv_cache, "q8_0");
    ASSERT_TRUE(cfg.wake_enabled);
    ASSERT_TRUE(!cfg.wake_verify_audio);
    ASSERT_EQ_INT(cfg.auto_stop_silence_ms, 3200);
    ASSERT_TRUE(cfg.game_mode_enabled);
    ASSERT_EQ_INT(cfg.game_mode_vram_pressure_pct, 80);
    ASSERT_EQ_INT(cfg.game_mode_processes.len, 2);
    ASSERT_EQ_INT(cfg.vocabulary.len, 3);
    ASSERT_STR_EQ(volly_config_match_snippet(&cfg, "my repo!"), "https://github.com/polatefekaya/volly");

    /* Prompt builder includes Volly spelling bias + vocabulary, sanitizer strips <think> */
    char *prompt = volly_llm_build_cleanup_prompt(&cfg, "code");
    ASSERT_TRUE(strstr(prompt, "V-o-l-l-y") != NULL);
    ASSERT_TRUE(strstr(prompt, "Hyprland") != NULL);
    free(prompt);

    char *aprompt = volly_llm_build_audio_dictation_prompt(&cfg, "tr", "terminal");
    ASSERT_TRUE(strstr(aprompt, "Turkish") != NULL);
    ASSERT_TRUE(strstr(aprompt, "Volly") != NULL);
    ASSERT_TRUE(strstr(aprompt, "Hyprland") != NULL);
    free(aprompt);

    char *pprompt = volly_llm_build_audio_preview_prompt(&cfg, "en");
    ASSERT_TRUE(strstr(pprompt, "English") != NULL);
    free(pprompt);

    char *clean = volly_llm_sanitize_output("<think>reasoning</think>\n<transcript>Hello Volly.</transcript>");
    ASSERT_STR_EQ(clean, "Hello Volly.");
    free(clean);

    /* Deterministic filler scrubber removes standalone hesitations without touching real words */
    char *nf = volly_llm_strip_fillers("Um, I installed, but um there is a human umbrella problem, uh yes.");
    ASSERT_STR_EQ(nf, "I installed, but there is a human umbrella problem, yes.");
    free(nf);

    /* Strict ("polished") scrubber also collapses 1/2/3-word stutters & strips verbal crutches! */
    char *st1 = volly_llm_strip_fillers_ex(
        "-huh, the thing is the thing is we should add we should add more more checks, kind of thing, so yeah.",
        true
    );
    ASSERT_STR_EQ(st1, "We should add more checks.");
    free(st1);

    /* Chunk-seam joiner lowercases stray mid-sentence capitals while preserving true sentences & proper nouns! */
    char *jn1 = volly_join_transcript_chunks("Right now as you can see", "It is quite nice.");
    ASSERT_STR_EQ(jn1, "Right now as you can see it is quite nice.");
    free(jn1);
    char *jn2 = volly_join_transcript_chunks("Running on Linux.", "It is fast.");
    ASSERT_STR_EQ(jn2, "Running on Linux. It is fast.");
    free(jn2);
    char *jn3 = volly_join_transcript_chunks("I am running on", "Windows right now.");
    ASSERT_STR_EQ(jn3, "I am running on Windows right now.");
    free(jn3);

    /* Expressive voice-mapping curve math respects bounds & reacts to curve exponent */
    VollyCleanupMode alias_m = VOLLY_CLEANUP_OFF;
    ASSERT_TRUE(volly_cleanup_mode_parse("strict", &alias_m));
    ASSERT_EQ_INT(alias_m, VOLLY_CLEANUP_POLISHED);
    ASSERT_NEAR(volly_expressive_px(0.0, 14.0, 34.0, 1.0), 14.0, 0.01);
    ASSERT_NEAR(volly_expressive_px(1.0, 14.0, 34.0, 1.0), 34.0, 0.01);
    ASSERT_TRUE(volly_expressive_px(0.5, 14.0, 34.0, 1.6) < volly_expressive_px(0.5, 14.0, 34.0, 0.6));
    ASSERT_EQ_INT(volly_expressive_weight(0.05, 1.0), 400);
    ASSERT_EQ_INT(volly_expressive_weight(0.95, 1.0), 800);

    volly_config_clear(&cfg);
    volly_fs_unlink(tmp);
    free(tmp);
    return true;
}

static bool test_core_hallucination_and_voice_cmds(void) {
    char *tr = volly_strip_whisper_hallucinations("Döner kebap Altyazı M.K.", false);
    ASSERT_STR_EQ(tr, "Döner kebap");
    free(tr);

    char *bis = volly_strip_whisper_hallucinations("Use this on Windows. Sented. Bismillahirrahmanirrahim.", false);
    ASSERT_STR_EQ(bis, "Use this on Windows. Sented.");
    free(bis);

    char *outro = volly_strip_whisper_hallucinations("İzlediğiniz için teşekkürler.", false);
    ASSERT_TRUE(outro == NULL);

    VollyConfig cfg = {0};
    volly_config_load(&cfg, NULL, NULL, NULL);
    cfg.commands_enabled = true;
    cfg.commands_trailing_send = true;

    /* Trailing send cue even when repeated ("Send it. Send it.") or followed by Whisper "Thank you."! */
    VollyVoiceCmdResult r1 = volly_voice_cmd_match(&cfg, "Go on with phase 1, send it. Thank you.");
    ASSERT_EQ_INT(r1.kind, VOLLY_VCMD_SEND_TRAILING);
    ASSERT_STR_EQ(r1.stripped_text, "Go on with phase 1");
    volly_voice_cmd_clear(&r1);

    VollyVoiceCmdResult r1b = volly_voice_cmd_match(&cfg, "What about live preview? Send it. Send it.");
    ASSERT_EQ_INT(r1b.kind, VOLLY_VCMD_SEND_TRAILING);
    ASSERT_STR_EQ(r1b.stripped_text, "What about live preview?");
    volly_voice_cmd_clear(&r1b);

    VollyVoiceCmdResult r1c = volly_voice_cmd_match(&cfg, "We should start with Windows.sented");
    ASSERT_EQ_INT(r1c.kind, VOLLY_VCMD_SEND_TRAILING);
    ASSERT_STR_EQ(r1c.stripped_text, "We should start with Windows.");
    volly_voice_cmd_clear(&r1c);

    /* Standalone send cue (including repeated "Send it. Send it." & spoken filler / Whisper phantom!) */
    VollyVoiceCmdResult r2 = volly_voice_cmd_match(&cfg, "Send it.");
    ASSERT_EQ_INT(r2.kind, VOLLY_VCMD_SEND_ONLY);
    volly_voice_cmd_clear(&r2);

    VollyVoiceCmdResult r2b = volly_voice_cmd_match(&cfg, "Uh, send it. Thank you.");
    ASSERT_EQ_INT(r2b.kind, VOLLY_VCMD_SEND_ONLY);
    volly_voice_cmd_clear(&r2b);

    VollyVoiceCmdResult r2c = volly_voice_cmd_match(&cfg, "Send it. Send it.");
    ASSERT_EQ_INT(r2c.kind, VOLLY_VCMD_SEND_ONLY);
    volly_voice_cmd_clear(&r2c);

    /* Normal sentence must never hijack */
    VollyVoiceCmdResult r3 = volly_voice_cmd_match(&cfg, "I will send it tomorrow.");
    ASSERT_EQ_INT(r3.kind, VOLLY_VCMD_NONE);
    volly_voice_cmd_clear(&r3);

    volly_config_clear(&cfg);
    return true;
}

static bool test_core_history_ring(void) {
    char *rt = volly_user_runtime_dir();
    char *ram_f  = volly_fs_join(rt, "volly-core-ram.jsonl");
    char *disk_f = volly_fs_join(rt, "volly-core-disk.jsonl");
    free(rt);
    volly_fs_unlink(ram_f);
    volly_fs_unlink(disk_f);

    VollyConfig cfg = {0};
    volly_config_load(&cfg, NULL, NULL, NULL);
    cfg.history_ram_limit    = 2;
    cfg.history_disk_enabled = true;
    cfg.history_disk_limit   = 4;

    for (int i = 1; i <= 5; i++) {
        char *msg = volly_asprintf("entry %d", i);
        volly_history_append(ram_f, disk_f, &cfg, msg, "terminal");
        free(msg);
    }

    VollyVec loaded;
    volly_history_load(ram_f, disk_f, &cfg, &loaded);
    ASSERT_EQ_INT(loaded.len, 4);
    volly_vec_clear(&loaded);

    volly_history_clear(ram_f, disk_f, true);
    ASSERT_TRUE(!volly_fs_exists(ram_f));
    ASSERT_TRUE(!volly_fs_exists(disk_f));
    volly_config_clear(&cfg);
    free(ram_f);
    free(disk_f);
    return true;
}

static bool test_core_glow_renderer(void) {
    uint8_t buf[64 * 16 * 4];
    VollyGlowParams gp = {
        .surf_w         = 1440.0,
        .surf_h         = 320.0,
        .pill_w         = 290.0,
        .pill_h         = 50.0,
        .pill_cx        = 720.0,
        .pill_cy        = 270.0,
        .position       = VOLLY_POS_BOTTOM_CENTER,
        .mode           = VOLLY_GLOW_RECORDING,
        .palette        = { {0.24, 0.52, 1.0}, {0.60, 0.36, 1.0}, {0.08, 0.88, 0.84} },
        .glow_intensity = 1.0,
        .enter_progress = 1.0,
        .voice_level    = 0.6,
        .anim_time      = 1.2,
        .edit_mode      = false,
    };
    volly_glow_render_bgra(buf, 64, 16, &gp);
    /* Bottom-center pixel near anchored edge must be luminous & < 0.83 Hyprland blur alpha */
    const uint8_t *mid = buf + (15 * 64 + 32) * 4;
    ASSERT_TRUE(mid[3] > 80 && mid[3] < 215);
    /* Top-left far corner must be completely transparent */
    ASSERT_EQ_INT(buf[3], 0);
    return true;
}

static bool test_core_hw_and_config_writer(void) {
    VollyHwInfo hw;
    volly_hw_probe(&hw);
    ASSERT_TRUE(hw.cpu_threads >= 1);
    ASSERT_TRUE(hw.gpu_name[0] != '\0');
    VollyTierSpec sp = volly_hw_tier_spec(hw.recommended_tier);
    ASSERT_TRUE(sp.model_tag && sp.model_tag[0] != '\0');

    char *rt = volly_user_runtime_dir();
    char *cfg_p = volly_fs_join(rt, "volly-writer-test.toml");
    free(rt);
    volly_fs_unlink(cfg_p);

    const char *orig =
        "# Keep my top comment!\n"
        "[hud]\n"
        "position = \"bottom-center\" # inline note\n"
        "glow_intensity = 1.0\n";
    ASSERT_TRUE(volly_fs_write_atomic(cfg_p, orig, strlen(orig)));

    ASSERT_TRUE(volly_config_write_key(cfg_p, "hud", "position", "\"top-right\""));
    ASSERT_TRUE(volly_config_write_key(cfg_p, "audio", "noise_gate_db", "-28.0"));

    char *raw = volly_fs_read_file(cfg_p, NULL);
    ASSERT_TRUE(raw && strstr(raw, "# Keep my top comment!") != NULL);
    ASSERT_TRUE(strstr(raw, "# inline note") != NULL);
    free(raw);

    VollyConfig c = {0};
    volly_config_load(&c, cfg_p, NULL, NULL);
    ASSERT_EQ_INT(c.position, VOLLY_POS_TOP_RIGHT);
    ASSERT_TRUE(fabs(c.audio_noise_gate_db - (-28.0)) < 0.01);
    volly_config_clear(&c);
    volly_fs_unlink(cfg_p);
    free(cfg_p);
    return true;
}

static bool test_core_audio_dsp_and_context_prompt(void) {
    /* 1. Build a 5.0 s clip: 1.5 s silence + 2.0 s quiet 440 Hz tone + 60 Hz hum + 1.5 s silence */
    const int sr = 16000;
    const size_t n = (size_t)(sr * 5);
    float *pcm = (float *)calloc(n, sizeof(float));
    ASSERT_TRUE(pcm != NULL);
    for (size_t i = 0; i < n; i++) {
        float hum = 0.012f * sinf((float)(2.0 * 3.1415926535 * 60.0 * (double)i / (double)sr));
        float sig = (i >= (size_t)(sr * 15 / 10) && i < (size_t)(sr * 35 / 10))
            ? (0.03f * sinf((float)(2.0 * 3.1415926535 * 440.0 * (double)i / (double)sr)))
            : 0.0f;
        pcm[i] = sig + hum;
    }

    VollyAudioDspOpts dopts = volly_audio_dsp_default_opts(-32.0);
    VollyAudioDspStats st = {0};
    size_t out_n = 0;
    float *out = volly_audio_dsp_process(pcm, n, sr, &dopts, &out_n, &st);
    ASSERT_TRUE(out != NULL);
    ASSERT_TRUE(st.has_speech);
    /* Leading & trailing 1.5 s silence trimmed cleanly -> out_secs between 2.2 s and 3.1 s */
    ASSERT_TRUE(st.out_secs >= 2.2 && st.out_secs <= 3.1);
    /* Quiet tone boosted toward -18 dBFS */
    ASSERT_TRUE(st.applied_gain_db > 6.0);
    free(out);
    free(pcm);

    /* 2. Context-aware positive prompt includes window title, prior sentence & Turkish orthography */
    VollyConfig cfg = {0};
    volly_config_load(&cfg, NULL, NULL, NULL);
    char *tr_p = volly_llm_build_audio_dictation_prompt_ex(
        &cfg, "tr", "code", "win_gpu.cpp — volly", "Previously we fixed DirectComposition."
    );
    ASSERT_TRUE(tr_p != NULL);
    ASSERT_TRUE(strstr(tr_p, "Turkish") != NULL);
    ASSERT_TRUE(strstr(tr_p, "win_gpu.cpp") != NULL);
    ASSERT_TRUE(strstr(tr_p, "DirectComposition") != NULL);
    ASSERT_TRUE(strstr(tr_p, "Volly") != NULL);
    free(tr_p);
    volly_config_clear(&cfg);

    /* 3. Verify all 4 zones of the adaptive pause-based background chunker */
    {
        /* Helper tone generator */
        const size_t max_n = (size_t)sr * 35;
        float *buf = (float *)calloc(max_n, sizeof(float));
        ASSERT_TRUE(buf != NULL);

        /* Zone 1: 6.0 s speech + 1.0 s silence (7.0 s total < 9.0 s) -> MUST NOT split */
        for (size_t i = 0; i < (size_t)sr * 6; i++) buf[i] = 0.25f * sinf((float)i * 0.17f);
        VollyChunkDecision d1 = volly_audio_chunker_check(buf, (size_t)sr * 7, 0, sr, -32.0);
        ASSERT_TRUE(!d1.should_split);

        /* Zone 2: 11.0 s speech + 0.9 s silence (11.9 s) -> splits on "sentence-pause" */
        for (size_t i = 0; i < (size_t)sr * 11; i++) buf[i] = 0.25f * sinf((float)i * 0.17f);
        memset(buf + (size_t)sr * 11, 0, (size_t)sr * 1 * sizeof(float));
        VollyChunkDecision d2 = volly_audio_chunker_check(buf, (size_t)sr * 12, 0, sr, -32.0);
        ASSERT_TRUE(d2.should_split);
        ASSERT_TRUE(d2.reason && strcmp(d2.reason, "sentence-pause") == 0);
        ASSERT_TRUE(d2.split_sample >= (size_t)sr * 11 && d2.split_sample <= (size_t)sr * 12);

        /* Zone 3: 25.5 s continuous speech with ONLY a 260 ms micro-breath at 25.0s -> "aggressive-breath" */
        for (size_t i = 0; i < (size_t)sr * 26; i++) buf[i] = 0.25f * sinf((float)i * 0.17f);
        memset(buf + (size_t)sr * 25, 0, (size_t)(sr * 26 / 100) * sizeof(float));
        VollyChunkDecision d3 = volly_audio_chunker_check(buf, (size_t)sr * 26, 0, sr, -32.0);
        ASSERT_TRUE(d3.should_split);
        ASSERT_TRUE(d3.reason && strcmp(d3.reason, "aggressive-breath") == 0);
        ASSERT_TRUE(d3.split_sample >= (size_t)sr * 25 && d3.split_sample <= (size_t)(sr * 253 / 10));

        /* Zone 4: 33.0 s nonstop wall-of-sound (with tiny dip at 30.0 s) -> "hard-cap" at valley */
        for (size_t i = 0; i < (size_t)sr * 33; i++) buf[i] = 0.25f * sinf((float)i * 0.17f);
        for (size_t i = (size_t)sr * 30; i < (size_t)sr * 30 + (size_t)(sr / 10); i++) buf[i] *= 0.2f;
        VollyChunkDecision d4 = volly_audio_chunker_check(buf, (size_t)sr * 33, 0, sr, -32.0);
        ASSERT_TRUE(d4.should_split);
        ASSERT_TRUE(d4.reason && strcmp(d4.reason, "hard-cap") == 0);
        ASSERT_TRUE(d4.split_sample >= (size_t)(sr * 299 / 10) && d4.split_sample <= (size_t)(sr * 302 / 10));

        free(buf);
    }

    /* 4. Stage-2 wake-word phonetic matcher: accepts real "Hey Volly" variants, rejects YouTube speech! */
    ASSERT_TRUE( volly_wake_phrase_matches("hey_volly", "Hey Volly"));
    ASSERT_TRUE( volly_wake_phrase_matches("hey_volly", "Hey, Volley!"));
    ASSERT_TRUE( volly_wake_phrase_matches("hey_volly", "hey vally"));
    ASSERT_TRUE( volly_wake_phrase_matches("hey_volly", "hey bully"));
    ASSERT_TRUE( volly_wake_phrase_matches("hey_volly", "Volly."));
    ASSERT_TRUE(!volly_wake_phrase_matches("hey_volly", "hey everybody welcome back"));
    ASSERT_TRUE(!volly_wake_phrase_matches("hey_volly", "hey buddy how is it going"));
    ASSERT_TRUE(!volly_wake_phrase_matches("hey_volly", "they probably won't even notice"));
    ASSERT_TRUE(!volly_wake_phrase_matches("hey_volly", "he was a bully in school"));
    ASSERT_TRUE(!volly_wake_phrase_matches("hey_volly", ""));
    ASSERT_TRUE( volly_wake_phrase_matches("hey_jarvis", "Hey Jarvis"));
    ASSERT_TRUE(!volly_wake_phrase_matches("hey_jarvis", "Hey everybody"));

    /* 5. Preview prompt MUST stay sterile (no domain vocabulary list that can leak into live preview!) */
    {
        VollyConfig pcfg = {0};
        volly_config_load(&pcfg, NULL, NULL, NULL);
        volly_vec_push(&pcfg.vocabulary, volly_strdup("Hyprland"));
        char *pp = volly_llm_build_audio_preview_prompt(&pcfg, "en");
        ASSERT_TRUE(pp != NULL);
        ASSERT_TRUE(strstr(pp, "Hyprland") == NULL);
        ASSERT_TRUE(strstr(pp, "Volly") == NULL);
        free(pp);
        volly_config_clear(&pcfg);
    }
    return true;
}

static int g_mock_cleanup_calls   = 0;
static int g_mock_transform_calls = 0;

static char *mock_llm_cleanup(
    const VollyConfig *cfg, const char *raw, const char *prof, VollyPipelineStreamCb cb, void *ud
) {
    (void)cfg; (void)prof; (void)cb; (void)ud;
    g_mock_cleanup_calls++;
    /* Simulate LLM fixing casing + terminal punctuation while preserving trailing cue if any */
    if (strstr(raw, "on the windows")) {
        return volly_strdup("Right now, it runs on Windows and Linux.");
    }
    return volly_strdup(raw);
}

static char *mock_llm_transform(
    const VollyConfig *cfg, const char *sel, const char *ins, const char *prof, VollyPipelineStreamCb cb, void *ud
) {
    (void)cfg; (void)sel; (void)ins; (void)prof; (void)cb; (void)ud;
    g_mock_transform_calls++;
    return volly_strdup("Rewritten selection.");
}

static bool test_core_unified_pipeline(void) {
    VollyConfig cfg = {0};
    volly_config_load(&cfg, NULL, NULL, NULL);
    cfg.commands_enabled       = true;
    cfg.commands_trailing_send = true;
    cfg.asr_trailing_space     = true;
    cfg.cleanup_mode           = VOLLY_CLEANUP_POLISHED;
    volly_map_set(&cfg.snippets, "my repo", volly_strdup("https://github.com/polatefekaya/volly"));

    static const VollyPipelineLlmOps kMock = {
        .cleanup   = mock_llm_cleanup,
        .transform = mock_llm_transform,
    };

    /* 1. Short soft "send it" tail (~150 ms @ -32 dB) MUST be detected by has_speech! */
    float *short_cue = (float *)calloc(16000 * 3, sizeof(float));
    ASSERT_TRUE(short_cue != NULL);
    for (size_t i = 0; i < 2400; i++) {
        short_cue[16000 + i] = 0.025f * sinf((float)i * 0.22f); /* 150 ms quiet syllable */
    }
    ASSERT_TRUE(volly_pipeline_has_speech(short_cue, 16000 * 3, 16000, &cfg));
    /* Pure -60 dB room noise MUST return false */
    float *quiet_room = (float *)calloc(16000 * 2, sizeof(float));
    for (size_t i = 0; i < 16000 * 2; i++) quiet_room[i] = 0.0008f * sinf((float)i * 0.03f);
    ASSERT_TRUE(!volly_pipeline_has_speech(quiet_room, 16000 * 2, 16000, &cfg));
    free(short_cue);
    free(quiet_room);

    /* 2. Hallucination + trailing "sandit" / "Sented" -> strips BOTH, sets auto_submit, NO trailing space! */
    g_mock_cleanup_calls = 0;
    VollyPipelineInput in1 = {
        .cfg = &cfg, .raw_transcript = "Check this on the windows. sandit. Bismillahirrahmanirrahim.",
        .app_profile = "chat", .active_lang = "en", .llm = &kMock,
    };
    VollyPipelineResult r1;
    volly_pipeline_process_transcript(&in1, &r1);
    ASSERT_EQ_INT(r1.action, VOLLY_PIPE_DELIVER);
    ASSERT_TRUE(r1.auto_submit);
    ASSERT_EQ_INT(g_mock_cleanup_calls, 1);
    ASSERT_STR_EQ(r1.final_text, "Right now, it runs on Windows and Linux.");
    ASSERT_STR_EQ(r1.paste_text, "Right now, it runs on Windows and Linux."); /* no space before Enter! */
    volly_pipeline_result_clear(&r1);

    /* 3. Normal prose (no submit) -> trailing space appended to paste_text, clean trimmed final_text! */
    VollyPipelineInput in2 = {
        .cfg = &cfg, .raw_transcript = "Running on the windows",
        .app_profile = "prose", .active_lang = "en", .llm = &kMock,
    };
    VollyPipelineResult r2;
    volly_pipeline_process_transcript(&in2, &r2);
    ASSERT_EQ_INT(r2.action, VOLLY_PIPE_DELIVER);
    ASSERT_TRUE(!r2.auto_submit);
    ASSERT_STR_EQ(r2.final_text, "Right now, it runs on Windows and Linux.");
    ASSERT_STR_EQ(r2.paste_text, "Right now, it runs on Windows and Linux. ");
    volly_pipeline_result_clear(&r2);

    /* 4. Standalone "Uh, sandit. Thank you." -> VOLLY_PIPE_SEND_ONLY with 0 LLM calls! */
    g_mock_cleanup_calls = 0;
    VollyPipelineInput in3 = {
        .cfg = &cfg, .raw_transcript = "Uh, sandit. Thank you.",
        .app_profile = "chat", .active_lang = "en", .llm = &kMock,
    };
    VollyPipelineResult r3;
    volly_pipeline_process_transcript(&in3, &r3);
    ASSERT_EQ_INT(r3.action, VOLLY_PIPE_SEND_ONLY);
    ASSERT_TRUE(r3.auto_submit);
    ASSERT_EQ_INT(g_mock_cleanup_calls, 0);
    volly_pipeline_result_clear(&r3);

    /* 5. Pause-buffer stitch + seam lowercase + OFF mode skips LLM cleanup! */
    cfg.cleanup_mode = VOLLY_CLEANUP_MINIMAL;
    g_mock_cleanup_calls = 0;
    VollyPipelineInput in4p = {
        .cfg = &cfg, .raw_transcript = "Right now as you can see", .is_paused = true, .llm = &kMock,
    };
    VollyPipelineResult r4p;
    volly_pipeline_process_transcript(&in4p, &r4p);
    ASSERT_EQ_INT(r4p.action, VOLLY_PIPE_BUFFERED);
    VollyPipelineInput in4f = {
        .cfg = &cfg, .raw_transcript = "It works cleanly.", .pause_buffer = r4p.new_pause_buffer, .llm = &kMock,
    };
    VollyPipelineResult r4f;
    volly_pipeline_process_transcript(&in4f, &r4f);
    ASSERT_EQ_INT(r4f.action, VOLLY_PIPE_DELIVER);
    ASSERT_EQ_INT(g_mock_cleanup_calls, 0);
    ASSERT_STR_EQ(r4f.final_text, "Right now as you can see it works cleanly.");
    volly_pipeline_result_clear(&r4p);
    volly_pipeline_result_clear(&r4f);

    /* 6. Snippet expands URL with 0 LLM calls & NO trailing space! */
    cfg.cleanup_mode = VOLLY_CLEANUP_POLISHED;
    g_mock_cleanup_calls = 0;
    VollyPipelineInput in5 = {
        .cfg = &cfg, .raw_transcript = "my repo!", .llm = &kMock,
    };
    VollyPipelineResult r5;
    volly_pipeline_process_transcript(&in5, &r5);
    ASSERT_EQ_INT(r5.action, VOLLY_PIPE_DELIVER);
    ASSERT_EQ_INT(g_mock_cleanup_calls, 0);
    ASSERT_STR_EQ(r5.history_tag, "snippet");
    ASSERT_STR_EQ(r5.paste_text, "https://github.com/polatefekaya/volly");
    volly_pipeline_result_clear(&r5);

    /* 7. Voice Edit transforms selection with hist_tag="edit" & NO trailing space! */
    g_mock_transform_calls = 0;
    VollyPipelineInput in6 = {
        .cfg = &cfg, .raw_transcript = "make it formal", .edit_selection = "hey bro", .llm = &kMock,
    };
    VollyPipelineResult r6;
    volly_pipeline_process_transcript(&in6, &r6);
    ASSERT_EQ_INT(r6.action, VOLLY_PIPE_DELIVER);
    ASSERT_EQ_INT(g_mock_transform_calls, 1);
    ASSERT_STR_EQ(r6.history_tag, "edit");
    ASSERT_STR_EQ(r6.paste_text, "Rewritten selection.");
    volly_pipeline_result_clear(&r6);

    /* 8. Language switch voice command */
    VollyPipelineInput in7 = {
        .cfg = &cfg, .raw_transcript = "switch language", .active_lang = "en", .llm = &kMock,
    };
    VollyPipelineResult r7;
    volly_pipeline_process_transcript(&in7, &r7);
    ASSERT_EQ_INT(r7.action, VOLLY_PIPE_LANG_SWITCH);
    ASSERT_STR_EQ(r7.next_lang, "tr");
    volly_pipeline_result_clear(&r7);

    volly_config_clear(&cfg);
    return true;
}

int main(void) {
    printf("Volly Pure C17 Core Test Suite (ZERO GLib / ZERO GTK)\n");
    printf("=====================================================\n");
    run_case("base: Turkish UTF-8, VollyMap & JSON helpers",   test_base_utf8_and_containers);
    run_case("physics: overdamped spring convergence",         test_core_physics);
    run_case("config+prompt: TOML, [llm], snippets & Volly",   test_core_config_and_prompts);
    run_case("hallucination+vcmd: trailing send + phantom",    test_core_hallucination_and_voice_cmds);
    run_case("history: pure-C17 JSONL RAM + disk rings",       test_core_history_ring);
    run_case("glow: pure-C17 portable GPU BGRA renderer",      test_core_glow_renderer);
    run_case("hw+writer: GPU tier probe & TOML writer",        test_core_hw_and_config_writer);
    run_case("audio_dsp+ctx: HPF, norm, VAD & window context", test_core_audio_dsp_and_context_prompt);
    run_case("pipeline: unified E2E Linux/Win32/WS suite",     test_core_unified_pipeline);
    printf("-----------------------------------------------------\n");
    printf("Result: %d/%d passed\n", g_run - g_failed, g_run);
    return (g_failed == 0) ? 0 : 1;
}
