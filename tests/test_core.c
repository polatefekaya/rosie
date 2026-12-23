/* Volly Pure C17 Core Unit Test Suite (ZERO GLib, ZERO GTK, ZERO Cairo, ZERO json-glib!).
 *
 * Proves that `src/core/` is 100% self-contained portable C17 ready for Linux, Windows, and macOS.
 */
#include "core/volly_audio_dsp.h"
#include "core/volly_base.h"
#include "core/volly_codec.h"
#include "core/volly_config.h"
#include "core/volly_glow.h"
#include "core/volly_mascot.h"
#include "core/volly_hallucination.h"
#include "core/volly_history.h"
#include "core/volly_hw.h"
#include "core/volly_physics.h"
#include "core/volly_pipeline.h"
#include "core/volly_prompt.h"
#include "core/volly_qr.h"
#include "core/volly_remote.h"
#include "core/volly_screen.h"
#include "core/volly_server.h"
#include "core/volly_sound.h"
#include "core/volly_synth.h"
#include "core/volly_tls.h"
#include "core/volly_voice_cmd.h"
#include "core/volly_vwp.h"
#include "core/volly_ws.h"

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
    const char *_sa = (a), *_sb = (b); \
    if (!volly_str_eq(_sa, _sb)) { \
        fprintf(stderr, "  [FAIL] %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, \
                _sa ? _sa : "(null)", _sb ? _sb : "(null)"); \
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

    /* 3. Verify all 5 zones of the responsive pause-based background chunker */
    {
        /* Helper tone generator */
        const size_t max_n = (size_t)sr * 32;
        float *buf = (float *)calloc(max_n, sizeof(float));
        ASSERT_TRUE(buf != NULL);

        /* Zone 0: 2.0 s speech + 1.0 s silence (3.0 s total < 3.5 s) -> MUST NOT split */
        for (size_t i = 0; i < (size_t)sr * 2; i++) buf[i] = 0.25f * sinf((float)i * 0.17f);
        VollyChunkDecision d0 = volly_audio_chunker_check(buf, (size_t)sr * 3, 0, sr, -32.0);
        ASSERT_TRUE(!d0.should_split);

        /* Zone 1: 3.5 s speech + 1.1 s thinking stop (4.6 s) -> splits on "thinking-pause" */
        for (size_t i = 0; i < (size_t)(sr * 35 / 10); i++) buf[i] = 0.25f * sinf((float)i * 0.17f);
        memset(buf + (size_t)(sr * 35 / 10), 0, (size_t)(sr * 15 / 10) * sizeof(float));
        VollyChunkDecision d1 = volly_audio_chunker_check(buf, (size_t)(sr * 46 / 10), 0, sr, -32.0);
        ASSERT_TRUE(d1.should_split);
        ASSERT_TRUE(d1.reason && strcmp(d1.reason, "thinking-pause") == 0);
        ASSERT_TRUE(d1.split_sample >= (size_t)(sr * 35 / 10) && d1.split_sample <= (size_t)(sr * 46 / 10));

        /* Zone 2: 7.0 s speech + 0.7 s silence (7.7 s) -> splits on "sentence-pause" */
        for (size_t i = 0; i < (size_t)sr * 7; i++) buf[i] = 0.25f * sinf((float)i * 0.17f);
        memset(buf + (size_t)sr * 7, 0, (size_t)sr * 1 * sizeof(float));
        VollyChunkDecision d2 = volly_audio_chunker_check(buf, (size_t)(sr * 77 / 10), 0, sr, -32.0);
        ASSERT_TRUE(d2.should_split);
        ASSERT_TRUE(d2.reason && strcmp(d2.reason, "sentence-pause") == 0);
        ASSERT_TRUE(d2.split_sample >= (size_t)sr * 7 && d2.split_sample <= (size_t)(sr * 77 / 10));

        /* Zone 3: 22.5 s continuous speech with ONLY a 240 ms micro-breath at 22.0s -> "aggressive-breath" */
        for (size_t i = 0; i < (size_t)sr * 23; i++) buf[i] = 0.25f * sinf((float)i * 0.17f);
        memset(buf + (size_t)sr * 22, 0, (size_t)(sr * 24 / 100) * sizeof(float));
        VollyChunkDecision d3 = volly_audio_chunker_check(buf, (size_t)sr * 23, 0, sr, -32.0);
        ASSERT_TRUE(d3.should_split);
        ASSERT_TRUE(d3.reason && strcmp(d3.reason, "aggressive-breath") == 0);
        ASSERT_TRUE(d3.split_sample >= (size_t)sr * 22 && d3.split_sample <= (size_t)(sr * 223 / 10));

        /* Zone 4: 29.0 s nonstop wall-of-sound (with tiny dip at 26.0 s) -> "hard-cap" at valley */
        for (size_t i = 0; i < (size_t)sr * 29; i++) buf[i] = 0.25f * sinf((float)i * 0.17f);
        for (size_t i = (size_t)sr * 26; i < (size_t)sr * 26 + (size_t)(sr / 10); i++) buf[i] *= 0.2f;
        VollyChunkDecision d4 = volly_audio_chunker_check(buf, (size_t)sr * 29, 0, sr, -32.0);
        ASSERT_TRUE(d4.should_split);
        ASSERT_TRUE(d4.reason && strcmp(d4.reason, "hard-cap") == 0);
        ASSERT_TRUE(d4.split_sample >= (size_t)(sr * 259 / 10) && d4.split_sample <= (size_t)(sr * 262 / 10));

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

    /* 9. Incremental per-chunk polish + pre-LLM trailing/standalone "send it" detection */
    cfg.cleanup_mode = VOLLY_CLEANUP_POLISHED;
    g_mock_cleanup_calls = 0;
    bool chunk_send = false;
    char *bg_chunk = volly_pipeline_polish_chunk(&cfg, "um fix the login bug", "prose", &kMock, NULL, NULL, &chunk_send);
    ASSERT_TRUE(bg_chunk != NULL);
    ASSERT_TRUE(!chunk_send);
    ASSERT_EQ_INT(g_mock_cleanup_calls, 1);

    /* Trailing "send it" is stripped BEFORE LLM polish so Polished mode can NEVER swallow it! */
    bool trail_send = false;
    char *tail_with_send = volly_pipeline_polish_chunk(&cfg, "And it's not sending it. Send it.", "prose", &kMock, NULL, NULL, &trail_send);
    ASSERT_TRUE(tail_with_send != NULL);
    ASSERT_TRUE(trail_send);
    ASSERT_EQ_INT(g_mock_cleanup_calls, 2);
    ASSERT_TRUE(strstr(tail_with_send, "Send it") == NULL);

    /* Standalone "send it" skips LLM completely (0 ms) and sets send_triggered = true! */
    bool solo_send = false;
    char *tail_send = volly_pipeline_polish_chunk(&cfg, "send it", "prose", &kMock, NULL, NULL, &solo_send);
    ASSERT_TRUE(tail_send == NULL);
    ASSERT_TRUE(solo_send);
    ASSERT_EQ_INT(g_mock_cleanup_calls, 2);

    char *stitched = volly_join_transcript_chunks(bg_chunk, tail_with_send);
    free(bg_chunk);
    free(tail_with_send);
    ASSERT_TRUE(stitched != NULL);

    VollyPipelineInput in8 = {
        .cfg = &cfg, .raw_transcript = stitched, .submit_armed = trail_send, .skip_llm_cleanup = true, .llm = &kMock,
    };
    VollyPipelineResult r8;
    volly_pipeline_process_transcript(&in8, &r8);
    free(stitched);
    ASSERT_EQ_INT(r8.action, VOLLY_PIPE_DELIVER);
    ASSERT_TRUE(r8.auto_submit);
    ASSERT_EQ_INT(g_mock_cleanup_calls, 2); /* ZERO full-session re-polish at end! */
    ASSERT_TRUE(strstr(r8.final_text, "Send it") == NULL);
    volly_pipeline_result_clear(&r8);

    volly_config_clear(&cfg);
    return true;
}

static bool test_core_vwp_and_codecs(void) {
    /* 1. [server] & [remote] TOML config parsing */
    char *rt = volly_user_runtime_dir();
    char *tmp = volly_fs_join(rt, "volly-core-test-net.toml");
    free(rt);
    const char *toml =
        "[server]\nenabled = true\nbind = \"127.0.0.1\"\nport = 8989\ntoken = \"abc123\"\n"
        "allow_wake_from_idle = false\npause_in_game_mode = true\n"
        "[remote]\nenabled = true\nhost = \"192.168.1.50\"\nport = 8989\ntoken = \"abc123\"\n"
        "cert_pin = \"deadbeef\"\ncodec = \"opus\"\nauto_fallback = true\n";
    ASSERT_TRUE(volly_fs_write_atomic(tmp, toml, strlen(toml)));
    VollyConfig cfg = {0};
    volly_config_load(&cfg, tmp, NULL, NULL);
    volly_fs_unlink(tmp);
    free(tmp);

    ASSERT_TRUE(cfg.server_enabled);
    ASSERT_STR_EQ(cfg.server_bind, "127.0.0.1");
    ASSERT_EQ_INT(cfg.server_port, 8989);
    ASSERT_STR_EQ(cfg.server_token, "abc123");
    ASSERT_TRUE(!cfg.server_allow_wake_from_idle);
    ASSERT_TRUE(cfg.server_pause_in_game_mode);
    ASSERT_TRUE(cfg.remote_enabled);
    ASSERT_STR_EQ(cfg.remote_host, "192.168.1.50");
    ASSERT_EQ_INT(cfg.remote_port, 8989);
    ASSERT_STR_EQ(cfg.remote_cert_pin, "deadbeef");
    ASSERT_EQ_INT(cfg.remote_codec, VOLLY_NET_CODEC_OPUS);
    ASSERT_TRUE(cfg.remote_auto_fallback);
    volly_config_clear(&cfg);

    /* 2. VWP1 binary protocol round-trip for ALL frame types */
    VwpBuf buf;
    vwp_buf_init(&buf, 256);
    VwpHeader hdr;

    ASSERT_TRUE(vwp_encode_auth(&buf, 7, "secret_token_256", "Pixel 9 Pro"));
    ASSERT_TRUE(vwp_decode_header(buf.data, buf.len, &hdr));
    ASSERT_EQ_INT(hdr.type, VWP_MSG_AUTH);
    ASSERT_EQ_INT(hdr.seq, 7);
    VwpAuthMsg am;
    ASSERT_TRUE(vwp_decode_auth(buf.data + VWP_HDR_SIZE, buf.len - VWP_HDR_SIZE, &am));
    ASSERT_STR_EQ(am.token, "secret_token_256");
    ASSERT_STR_EQ(am.device_name, "Pixel 9 Pro");

    VwpStartMsg sm_in = {
        .codec = VWP_CODEC_OPUS, .cleanup_mode = VOLLY_CLEANUP_POLISHED,
        .preview_enabled = 1, .commands_enabled = 1, .sample_rate = 16000,
        .lang = "tr", .app_profile = "chat", .edit_selection = "eski metin",
        .cursor_context = "I am here, I guess."
    };
    ASSERT_TRUE(vwp_encode_start(&buf, 42, VWP_FLAG_EDIT | VWP_FLAG_TRAILING_SEND | VWP_FLAG_DESKTOP_MIC, &sm_in));
    ASSERT_TRUE(vwp_decode_header(buf.data, buf.len, &hdr));
    ASSERT_EQ_INT(hdr.flags, VWP_FLAG_EDIT | VWP_FLAG_TRAILING_SEND | VWP_FLAG_DESKTOP_MIC);
    VwpStartMsg sm_out;
    ASSERT_TRUE(vwp_decode_start(buf.data + VWP_HDR_SIZE, buf.len - VWP_HDR_SIZE, &sm_out));
    ASSERT_EQ_INT(sm_out.codec, VWP_CODEC_OPUS);
    ASSERT_STR_EQ(sm_out.lang, "tr");
    ASSERT_STR_EQ(sm_out.edit_selection, "eski metin");
    ASSERT_STR_EQ(sm_out.cursor_context, "I am here, I guess.");
    vwp_start_clear(&sm_out);

    VwpPreviewWord pw[2] = { { .loudness = 40, .text = "hello" }, { .loudness = 230, .text = "VOLLY" } };
    ASSERT_TRUE(vwp_encode_preview(&buf, 9, 1, pw, 2));
    ASSERT_TRUE(vwp_decode_header(buf.data, buf.len, &hdr));
    VwpPreviewMsg pm;
    ASSERT_TRUE(vwp_decode_preview(buf.data + VWP_HDR_SIZE, buf.len - VWP_HDR_SIZE, &pm));
    ASSERT_EQ_INT(pm.committed_words, 1);
    ASSERT_EQ_INT(pm.word_count, 2);
    ASSERT_EQ_INT(pm.words[1].loudness, 230);
    ASSERT_STR_EQ(pm.words[1].text, "VOLLY");
    vwp_preview_clear(&pm);

    VwpFinalMsg fm_in = {
        .action = VOLLY_PIPE_DELIVER, .auto_submit = true, .desktop_delivered = true,
        .history_tag = "chat", .next_lang = "",
        .final_text = "Ship it now.", .paste_text = "Ship it now. "
    };
    ASSERT_TRUE(vwp_encode_final(&buf, 11, &fm_in));
    ASSERT_TRUE(vwp_decode_header(buf.data, buf.len, &hdr));
    VwpFinalMsg fm_out;
    ASSERT_TRUE(vwp_decode_final(hdr.flags, buf.data + VWP_HDR_SIZE, buf.len - VWP_HDR_SIZE, &fm_out));
    ASSERT_TRUE(fm_out.auto_submit);
    ASSERT_TRUE(fm_out.desktop_delivered);
    ASSERT_STR_EQ(fm_out.final_text, "Ship it now.");
    ASSERT_STR_EQ(fm_out.paste_text, "Ship it now. ");
    vwp_final_clear(&fm_out);

    /* Truncated/corrupt frame must fail safely without OOB */
    ASSERT_TRUE(!vwp_decode_header(buf.data, 4, &hdr));
    ASSERT_TRUE(!vwp_decode_final(0, buf.data + VWP_HDR_SIZE, 2, &fm_out));
    vwp_buf_clear(&buf);

    /* 3. Pairing URI parser */
    char host[64], tok[128], pin[65];
    int port = 0;
    ASSERT_TRUE(volly_remote_parse_pair_uri(
        "volly://192.168.1.42:7878?t=tok999&fp=0123456789abcdef",
        host, sizeof(host), &port, tok, sizeof(tok), pin, sizeof(pin)
    ));
    ASSERT_STR_EQ(host, "192.168.1.42");
    ASSERT_EQ_INT(port, 7878);
    ASSERT_STR_EQ(tok, "tok999");
    ASSERT_STR_EQ(pin, "0123456789abcdef");

    /* 4. Audio codecs: PCM16 lossless + Opus (libopus) 20 ms 16 kHz voice frame round-trip */
    float pcm_in[VOLLY_NET_FRAME_SAMPLES];
    float pcm_out[VOLLY_NET_FRAME_SAMPLES];
    uint8_t pkt[VOLLY_NET_MAX_PACKET_BYTES];
    for (int i = 0; i < VOLLY_NET_FRAME_SAMPLES; i++) {
        pcm_in[i] = 0.45f * sinf(2.0f * 3.14159265f * 440.0f * (float)i / 16000.0f);
    }

    VollyAudioEncoder *p_enc = volly_audio_enc_create(VWP_CODEC_PCM16, 16000);
    VollyAudioDecoder *p_dec = volly_audio_dec_create(VWP_CODEC_PCM16, 16000);
    ASSERT_TRUE(p_enc && p_dec);
    int pn = volly_audio_enc_frame(p_enc, pcm_in, VOLLY_NET_FRAME_SAMPLES, pkt, sizeof(pkt));
    ASSERT_EQ_INT(pn, VOLLY_NET_FRAME_SAMPLES * 2);
    int dn = volly_audio_dec_frame(p_dec, pkt, (size_t)pn, pcm_out, VOLLY_NET_FRAME_SAMPLES);
    ASSERT_EQ_INT(dn, VOLLY_NET_FRAME_SAMPLES);
    ASSERT_NEAR(pcm_out[50], pcm_in[50], 0.0005);
    volly_audio_enc_destroy(p_enc);
    volly_audio_dec_destroy(p_dec);

    if (volly_codec_has_opus()) {
        ASSERT_EQ_INT(volly_codec_negotiate(VOLLY_NET_CODEC_AUTO, "192.168.1.5", VWP_CAP_PCM16 | VWP_CAP_OPUS),
                      VWP_CODEC_PCM16);
        ASSERT_EQ_INT(volly_codec_negotiate(VOLLY_NET_CODEC_AUTO, "desktop.ts.net", VWP_CAP_PCM16 | VWP_CAP_OPUS),
                      VWP_CODEC_OPUS);

        VollyAudioEncoder *o_enc = volly_audio_enc_create(VWP_CODEC_OPUS, 16000);
        VollyAudioDecoder *o_dec = volly_audio_dec_create(VWP_CODEC_OPUS, 16000);
        ASSERT_TRUE(o_enc && o_dec);
        /* Encode 3 consecutive frames so Opus settles, verify tiny packet & valid PCM decode */
        int on = 0, od = 0;
        for (int f = 0; f < 3; f++) {
            on = volly_audio_enc_frame(o_enc, pcm_in, VOLLY_NET_FRAME_SAMPLES, pkt, sizeof(pkt));
            ASSERT_TRUE(on > 0 && on < 200);
            od = volly_audio_dec_frame(o_dec, pkt, (size_t)on, pcm_out, VOLLY_NET_FRAME_SAMPLES);
            ASSERT_EQ_INT(od, VOLLY_NET_FRAME_SAMPLES);
        }
        double energy = 0.0;
        for (int i = 0; i < VOLLY_NET_FRAME_SAMPLES; i++) energy += (double)pcm_out[i] * (double)pcm_out[i];
        ASSERT_TRUE(energy > 1.0); /* real decoded 440 Hz tone, not silence */
        volly_audio_enc_destroy(o_enc);
        volly_audio_dec_destroy(o_dec);
    }
    return true;
}

static bool test_core_ws_framing(void) {
    /* Official RFC 6455 §1.3 Sec-WebSocket-Accept vector */
    char accept[64] = "";
    ASSERT_TRUE(volly_ws_compute_accept("dGhlIHNhbXBsZSBub25jZQ==", accept, sizeof(accept)));
    ASSERT_STR_EQ(accept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");

    /* Client-masked binary frame -> Server reader unmasks identically (even fed byte-by-byte!) */
    const uint8_t payload[10] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
    uint8_t wire[64];
    size_t n = volly_ws_encode_frame(wire, sizeof(wire), VOLLY_WS_OP_BINARY, true, payload, sizeof(payload));
    ASSERT_EQ_INT(n, 2 + 4 + 10);

    VollyWsReader r;
    volly_ws_reader_init(&r, true);
    for (size_t i = 0; i < n - 1; i++) {
        ASSERT_TRUE(volly_ws_reader_push(&r, &wire[i], 1));
        ASSERT_EQ_INT(volly_ws_reader_next(&r), VOLLY_WS_MSG_NONE);
    }
    ASSERT_TRUE(volly_ws_reader_push(&r, &wire[n - 1], 1));
    ASSERT_EQ_INT(volly_ws_reader_next(&r), VOLLY_WS_MSG_BINARY);
    ASSERT_EQ_INT(r.msg_len, sizeof(payload));
    ASSERT_TRUE(memcmp(r.msg_buf, payload, sizeof(payload)) == 0);
    volly_ws_reader_clear(&r);
    return true;
}

typedef struct {
    char   ram_hist[512];
    char   active_lang[16];
    char   next_transcript[256];
    bool   got_final;
    bool   final_auto_submit;
    char   final_text[256];
    char   final_tag[32];
    bool   got_lang;
    char   synced_lang[16];
    bool   got_hist;
    int    hist_count;
    bool   hist_has_phone;
    bool   hist_has_edit;
    int    stage_count;
} NetE2EState;

static void e2e_get_cfg(VollyConfig *out_cfg, void *ud) {
    (void)ud;
    volly_config_load(out_cfg, NULL, NULL, NULL);
    out_cfg->commands_enabled       = true;
    out_cfg->commands_trailing_send = true;
    out_cfg->asr_trailing_space     = true;
    out_cfg->cleanup_mode           = VOLLY_CLEANUP_POLISHED;
}

static char *e2e_mock_asr(
    const VollyConfig *cfg, const float *pcm, size_t n_samples,
    const char *lang, const char *app_profile, bool is_edit, int max_tokens,
    const atomic_bool *cancel, VollyPipelineStreamCb on_partial, void *cb_ud, void *ud
) {
    (void)cfg; (void)pcm; (void)lang; (void)app_profile; (void)is_edit; (void)max_tokens; (void)cancel;
    NetE2EState *st = (NetE2EState *)ud;
    if (n_samples == 0) return NULL;
    if (on_partial) on_partial("partial...", cb_ud);
    return volly_strdup(st->next_transcript);
}

static void e2e_get_hist(char *ram_out, size_t rcap, char *disk_out, size_t dcap, void *ud) {
    NetE2EState *st = (NetE2EState *)ud;
    volly_strlcpy(ram_out, st->ram_hist, rcap);
    if (dcap > 0) disk_out[0] = '\0';
}

static void e2e_get_lang(char *out, size_t cap, void *ud) {
    NetE2EState *st = (NetE2EState *)ud;
    volly_strlcpy(out, st->active_lang, cap);
}

static void e2e_set_lang(const char *lang, void *ud) {
    NetE2EState *st = (NetE2EState *)ud;
    volly_strlcpy(st->active_lang, lang, sizeof(st->active_lang));
}

static void e2e_on_stage(const VwpStageMsg *sm, void *ud) {
    (void)sm;
    ((NetE2EState *)ud)->stage_count++;
}

static void e2e_on_final(const VwpFinalMsg *fm, void *ud) {
    NetE2EState *st = (NetE2EState *)ud;
    st->final_auto_submit = fm->auto_submit;
    volly_strlcpy(st->final_text, fm->final_text ? fm->final_text : "", sizeof(st->final_text));
    volly_strlcpy(st->final_tag, fm->history_tag, sizeof(st->final_tag));
    st->got_final = true;
}

static void e2e_on_lang(const char *lang, void *ud) {
    NetE2EState *st = (NetE2EState *)ud;
    volly_strlcpy(st->synced_lang, lang, sizeof(st->synced_lang));
    st->got_lang = true;
}

static void e2e_on_hist(const VwpHistDataMsg *hd, void *ud) {
    NetE2EState *st = (NetE2EState *)ud;
    st->hist_count = hd->count;
    for (uint16_t i = 0; i < hd->count; i++) {
        if (!hd->items[i].text) continue;
        if (volly_str_eq(hd->items[i].text, "Hello from remote phone")) st->hist_has_phone = true;
        if (volly_str_eq(hd->items[i].text, "Rewritten selection."))    st->hist_has_edit  = true;
    }
    st->got_hist = true;
}

static bool test_core_tls13_server_client_e2e(void) {
    if (!volly_tls_available()) return true; /* skip cleanly if compiled without mbedTLS */

    char *rt = volly_user_runtime_dir();
    char *cert_dir = volly_fs_join(rt, "volly-core-test-tls-certs");
    char *hist_ram = volly_fs_join(rt, "volly-core-test-net-hist.jsonl");
    free(rt);
    volly_fs_unlink(hist_ram);

    NetE2EState st;
    memset(&st, 0, sizeof(st));
    volly_strlcpy(st.ram_hist, hist_ram, sizeof(st.ram_hist));
    volly_strlcpy(st.active_lang, "en", sizeof(st.active_lang));
    volly_strlcpy(st.next_transcript, "Hello from remote phone send it", sizeof(st.next_transcript));

    char token[65] = "";
    ASSERT_TRUE(volly_tls_generate_token(token));

    static const VollyPipelineLlmOps kMockLlm = {
        .cleanup   = mock_llm_cleanup,
        .transform = mock_llm_transform,
    };
    VollyServerHooks hooks = {
        .get_config        = e2e_get_cfg,
        .transcribe_audio  = e2e_mock_asr,
        .llm_ops           = &kMockLlm,
        .get_history_paths = e2e_get_hist,
        .get_active_lang   = e2e_get_lang,
        .set_active_lang   = e2e_set_lang,
        .cert_dir_override = cert_dir,
        .userdata          = &st,
    };

    VollyServer *srv = volly_server_start("127.0.0.1", 0, token, &hooks);
    ASSERT_TRUE(srv != NULL);

    VollyServerStatus sst;
    volly_server_get_status(srv, &sst);
    ASSERT_TRUE(sst.running && sst.port > 0 && strlen(sst.cert_fingerprint) == 64);

    /* 1. Negative security test: wrong SHA-256 cert pin MUST be rejected! */
    VollyRemoteParams bad_pin_p;
    memset(&bad_pin_p, 0, sizeof(bad_pin_p));
    volly_strlcpy(bad_pin_p.host, "127.0.0.1", sizeof(bad_pin_p.host));
    bad_pin_p.port = sst.port;
    volly_strlcpy(bad_pin_p.token, token, sizeof(bad_pin_p.token));
    volly_strlcpy(bad_pin_p.cert_pin,
                  "0000000000000000000000000000000000000000000000000000000000000000",
                  sizeof(bad_pin_p.cert_pin));
    VollyRemoteClient *bad_pin_cli = volly_remote_create(&bad_pin_p, NULL);
    ASSERT_TRUE(bad_pin_cli != NULL);
    ASSERT_TRUE(!volly_remote_wait_ready(bad_pin_cli, 400));
    volly_remote_destroy(bad_pin_cli);

    /* 2. Negative security test: wrong auth token MUST be rejected! */
    VollyRemoteParams bad_tok_p = bad_pin_p;
    volly_strlcpy(bad_tok_p.cert_pin, sst.cert_fingerprint, sizeof(bad_tok_p.cert_pin));
    volly_strlcpy(bad_tok_p.token, "wrong_token", sizeof(bad_tok_p.token));
    VollyRemoteClient *bad_tok_cli = volly_remote_create(&bad_tok_p, NULL);
    ASSERT_TRUE(bad_tok_cli != NULL);
    ASSERT_TRUE(!volly_remote_wait_ready(bad_tok_cli, 400));
    volly_remote_destroy(bad_tok_cli);

    /* 3. Authenticated TLS 1.3 client with exact cert pin + Opus (if available) */
    VollyRemoteParams p;
    memset(&p, 0, sizeof(p));
    volly_strlcpy(p.host, "127.0.0.1", sizeof(p.host));
    p.port = sst.port;
    volly_strlcpy(p.token, token, sizeof(p.token));
    volly_strlcpy(p.cert_pin, sst.cert_fingerprint, sizeof(p.cert_pin));
    volly_strlcpy(p.device_name, "test-client", sizeof(p.device_name));
    p.codec_pref = volly_codec_has_opus() ? VOLLY_NET_CODEC_OPUS : VOLLY_NET_CODEC_PCM16;

    VollyRemoteCallbacks cbs = {
        .on_stage     = e2e_on_stage,
        .on_final     = e2e_on_final,
        .on_lang_sync = e2e_on_lang,
        .on_history   = e2e_on_hist,
        .userdata     = &st,
    };
    VollyRemoteClient *cli = volly_remote_create(&p, &cbs);
    ASSERT_TRUE(cli != NULL);
    ASSERT_TRUE(volly_remote_wait_ready(cli, 3000));

    VollyRemoteStatus rst;
    volly_remote_get_status(cli, &rst);
    ASSERT_TRUE(rst.authenticated);
    ASSERT_STR_EQ(rst.tls_version, "TLSv1.3");

    /* 4. Live audio dictation with trailing "send it" -> instant auto_submit! */
    float voice[4800]; /* 300 ms 440 Hz tone */
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(voice); i++) {
        voice[i] = 0.35f * sinf(2.0f * 3.14159265f * 440.0f * (float)i / 16000.0f);
    }
    VollyRemoteSessionOpts sopts = {
        .cleanup_mode = VOLLY_CLEANUP_MINIMAL, .preview_enabled = false,
        .commands_enabled = true, .trailing_space = true, .trailing_send = true,
        .lang = "en", .app_profile = "chat",
    };
    ASSERT_TRUE(volly_remote_start_session(cli, &sopts) > 0);
    ASSERT_TRUE(volly_remote_feed_pcm(cli, voice, VOLLY_ARRAY_LEN(voice)));
    ASSERT_TRUE(volly_remote_stop_session(cli, false, false));

    for (int i = 0; i < 150 && !st.got_final; i++) volly_sleep_ms(10);
    ASSERT_TRUE(st.got_final);
    ASSERT_TRUE(st.final_auto_submit);
    ASSERT_STR_EQ(st.final_text, "Hello from remote phone");

    /* 5. Remote Voice Edit over TLS 1.3 */
    st.got_final = false;
    volly_strlcpy(st.next_transcript, "make it formal", sizeof(st.next_transcript));
    VollyRemoteSessionOpts eopts = sopts;
    eopts.edit_selection = "hey bro";
    ASSERT_TRUE(volly_remote_start_session(cli, &eopts) > 0);
    ASSERT_TRUE(volly_remote_feed_pcm(cli, voice, VOLLY_ARRAY_LEN(voice)));
    ASSERT_TRUE(volly_remote_stop_session(cli, false, false));
    for (int i = 0; i < 150 && !st.got_final; i++) volly_sleep_ms(10);
    ASSERT_TRUE(st.got_final);
    ASSERT_STR_EQ(st.final_tag, "edit");
    ASSERT_STR_EQ(st.final_text, "Rewritten selection.");

    /* 6. Remote Language Toggle & Sync */
    ASSERT_TRUE(volly_remote_lang_op(cli, VWP_LANG_TOGGLE, ""));
    for (int i = 0; i < 100 && !st.got_lang; i++) volly_sleep_ms(10);
    ASSERT_TRUE(st.got_lang);
    ASSERT_STR_EQ(st.synced_lang, "tr");
    ASSERT_STR_EQ(st.active_lang, "tr");

    /* 7. Remote History Delta Sync */
    ASSERT_TRUE(volly_remote_request_history(cli, 0, 10));
    for (int i = 0; i < 100 && !st.got_hist; i++) volly_sleep_ms(10);
    ASSERT_TRUE(st.got_hist && st.hist_count >= 2);
    ASSERT_TRUE(st.hist_has_phone && st.hist_has_edit);

    volly_remote_destroy(cli);
    volly_server_stop(srv);
    volly_fs_unlink(hist_ram);
    free(hist_ram);
    free(cert_dir);
    return true;
}

static bool verify_qr_structure(const VollyQr *qr) {
    int sz = qr->size;
    if (sz != qr->version * 4 + 17) return false;
    /* 1. All 3 finder 7x7 patterns (top-left, top-right, bottom-left) */
    const int fx[3] = { 3, sz - 4, 3 };
    const int fy[3] = { 3, 3, sz - 4 };
    for (int f = 0; f < 3; f++) {
        for (int dy = -3; dy <= 3; dy++) {
            for (int dx = -3; dx <= 3; dx++) {
                int adx = dx < 0 ? -dx : dx;
                int ady = dy < 0 ? -dy : dy;
                int d = adx > ady ? adx : ady;
                bool expect = (d != 2);
                if (volly_qr_get(qr, fx[f] + dx, fy[f] + dy) != expect) return false;
            }
        }
    }
    /* 2. Timing patterns */
    for (int i = 8; i < sz - 8; i++) {
        bool expect = ((i % 2) == 0);
        if (volly_qr_get(qr, 6, i) != expect) return false;
        if (volly_qr_get(qr, i, 6) != expect) return false;
    }
    /* 3. Mandatory dark module */
    if (!volly_qr_get(qr, 8, sz - 8)) return false;

    /* 4. Both copies of 15-bit BCH format info must match & have valid EC-L BCH */
    uint32_t fmt1 = 0, fmt2 = 0;
    for (int i = 0; i <= 5; i++) if (volly_qr_get(qr, 8, i)) fmt1 |= (1u << i);
    if (volly_qr_get(qr, 8, 7)) fmt1 |= (1u << 6);
    if (volly_qr_get(qr, 8, 8)) fmt1 |= (1u << 7);
    if (volly_qr_get(qr, 7, 8)) fmt1 |= (1u << 8);
    for (int i = 9; i < 15; i++) if (volly_qr_get(qr, 14 - i, 8)) fmt1 |= (1u << i);

    for (int i = 0; i < 8; i++)  if (volly_qr_get(qr, sz - 1 - i, 8)) fmt2 |= (1u << i);
    for (int i = 8; i < 15; i++) if (volly_qr_get(qr, 8, sz - 15 + i)) fmt2 |= (1u << i);
    if (fmt1 != fmt2) return false;

    uint32_t unmasked = fmt1 ^ 0x5412u;
    uint32_t ec_level = (unmasked >> 13) & 3u;
    if (ec_level != 1u) return false; /* EC Level L = 0b01 */
    uint32_t rem = unmasked;
    for (int b = 14; b >= 10; b--) {
        if ((rem >> b) & 1u) rem ^= (0x537u << (b - 10));
    }
    if (rem != 0) return false; /* BCH syndrome must be 0! */

    /* 5. For version >= 7, verify both 18-bit Golay version blocks match & decode to qr->version */
    if (qr->version >= 7) {
        uint32_t v1 = 0, v2 = 0;
        for (int i = 0; i < 18; i++) {
            int a = sz - 11 + (i % 3);
            int b = i / 3;
            if (volly_qr_get(qr, a, b)) v1 |= (1u << i);
            if (volly_qr_get(qr, b, a)) v2 |= (1u << i);
        }
        if (v1 != v2) return false;
        if ((int)(v1 >> 12) != qr->version) return false;
        uint32_t vrem = v1;
        for (int b = 17; b >= 12; b--) {
            if ((vrem >> b) & 1u) vrem ^= (0x1F25u << (b - 12));
        }
        if (vrem != 0) return false;
    }
    return true;
}

static bool test_core_qr_encoder(void) {
    VollyQr qr;
    /* Version 1 short payload */
    ASSERT_TRUE(volly_qr_encode_str("hello volly", &qr));
    ASSERT_EQ_INT(qr.version, 1);
    ASSERT_EQ_INT(qr.size, 21);
    ASSERT_TRUE(verify_qr_structure(&qr));

    /* Realistic full 161-byte volly:// pairing URI (Version 8-L) */
    const char *uri =
        "volly://192.168.1.110:7878"
        "?t=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
        "&fp=fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";
    ASSERT_TRUE(volly_qr_encode_str(uri, &qr));
    ASSERT_TRUE(qr.version >= 7 && qr.version <= 9);
    ASSERT_TRUE(verify_qr_structure(&qr));

    /* Long 260-byte Tailscale hostname URI (Version 10..12-L, 16-bit byte length header) */
    char long_uri[270];
    memset(long_uri, 'a', 260);
    long_uri[260] = '\0';
    memcpy(long_uri, "volly://workstation.tail12345.ts.net:7878?t=", 44);
    ASSERT_TRUE(volly_qr_encode_str(long_uri, &qr));
    ASSERT_TRUE(qr.version >= 10 && qr.version <= 12);
    ASSERT_TRUE(verify_qr_structure(&qr));

    /* UTF-8 terminal art renderer */
    char *art = volly_qr_render_utf8(&qr, 2);
    ASSERT_TRUE(art != NULL && strlen(art) > 500);
    free(art);

    /* Boundary rejections: empty or >367 bytes */
    ASSERT_TRUE(!volly_qr_encode_str("", &qr));
    uint8_t huge[400];
    memset(huge, 'x', sizeof(huge));
    ASSERT_TRUE(!volly_qr_encode(huge, sizeof(huge), &qr));
    return true;
}

static bool test_core_pairing_probe_and_rotation(void) {
    /* 1. URI builder + parser edge cases (quoted clipboard, whitespace, invalid ports) */
    char uri[256], host[64], tok[128], pin[65];
    int port = 0;
    ASSERT_TRUE(volly_remote_build_pair_uri("10.0.0.5", 8443, "tok_abc", "aabbcc", uri, sizeof(uri)));
    ASSERT_STR_EQ(uri, "volly://10.0.0.5:8443?t=tok_abc&fp=aabbcc");

    char quoted[300];
    snprintf(quoted, sizeof(quoted), "  \"%s\"\r\n ", uri);
    ASSERT_TRUE(volly_remote_parse_pair_uri(quoted, host, sizeof(host), &port, tok, sizeof(tok), pin, sizeof(pin)));
    ASSERT_STR_EQ(host, "10.0.0.5");
    ASSERT_EQ_INT(port, 8443);
    ASSERT_STR_EQ(tok, "tok_abc");
    ASSERT_STR_EQ(pin, "aabbcc");

    ASSERT_TRUE(!volly_remote_parse_pair_uri("http://10.0.0.5:8443?t=x", host, sizeof(host), &port, tok, sizeof(tok), pin, sizeof(pin)));
    ASSERT_TRUE(!volly_remote_parse_pair_uri("volly://10.0.0.5:99999?t=x", host, sizeof(host), &port, tok, sizeof(tok), pin, sizeof(pin)));
    ASSERT_TRUE(!volly_remote_parse_pair_uri("volly://10.0.0.5:0?t=x", host, sizeof(host), &port, tok, sizeof(tok), pin, sizeof(pin)));
    ASSERT_TRUE(!volly_remote_parse_pair_uri("volly://10.0.0.5:7878?fp=onlypin", host, sizeof(host), &port, tok, sizeof(tok), pin, sizeof(pin)));

    /* 1b. Pair host auto-selection: explicit public_host > Tailscale 100.64.0.0/10 > LAN */
    char pair_host[128] = "";
    volly_net_best_pair_host("  volly.example.ts.net  ", true, pair_host, sizeof(pair_host));
    ASSERT_STR_EQ(pair_host, "volly.example.ts.net");
    volly_net_best_pair_host("100.88.1.2", false, pair_host, sizeof(pair_host));
    ASSERT_STR_EQ(pair_host, "100.88.1.2");

    char ts_ip[64] = "";
    bool has_ts = volly_net_tailscale_ipv4(ts_ip, sizeof(ts_ip));
    if (has_ts) {
        ASSERT_TRUE(strncmp(ts_ip, "100.", 4) == 0);
        volly_net_best_pair_host("", true, pair_host, sizeof(pair_host));
        ASSERT_STR_EQ(pair_host, ts_ip);
    }
    volly_net_best_pair_host("", false, pair_host, sizeof(pair_host));
    ASSERT_TRUE(pair_host[0] != '\0');

    if (!volly_tls_available()) return true;

    /* 2. Cert persistence: calling ensure_server_cert twice returns IDENTICAL SHA-256 pin */
    char *rt = volly_user_runtime_dir();
    char *cdir = volly_fs_join(rt, "volly-core-test-probe-certs");
    free(rt);
    char cp1[512], kp1[512], fp1[65], fp2[65];
    ASSERT_TRUE(volly_tls_ensure_server_cert(cdir, cp1, sizeof(cp1), kp1, sizeof(kp1), fp1));
    ASSERT_TRUE(volly_tls_ensure_server_cert(cdir, cp1, sizeof(cp1), kp1, sizeof(kp1), fp2));
    ASSERT_STR_EQ(fp1, fp2);

    /* 3. Live volly_remote_probe() + hot token rotation without server restart */
    char tok1[65], tok2[65];
    ASSERT_TRUE(volly_tls_generate_token(tok1));
    ASSERT_TRUE(volly_tls_generate_token(tok2));

    VollyServerHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    hooks.get_config        = e2e_get_cfg;
    hooks.cert_dir_override = cdir;

    VollyServer *srv = volly_server_start("127.0.0.1", 0, tok1, &hooks);
    ASSERT_TRUE(srv != NULL);
    VollyServerStatus sst;
    volly_server_get_status(srv, &sst);

    VollyRemoteParams p;
    memset(&p, 0, sizeof(p));
    volly_strlcpy(p.host, "127.0.0.1", sizeof(p.host));
    p.port = sst.port;
    volly_strlcpy(p.token, tok1, sizeof(p.token));
    volly_strlcpy(p.cert_pin, sst.cert_fingerprint, sizeof(p.cert_pin));

    VollyRemoteProbeResult pr;
    ASSERT_TRUE(volly_remote_probe(&p, 2500, &pr));
    ASSERT_TRUE(pr.ok && pr.rtt_ms >= 0.0);
    ASSERT_STR_EQ(pr.tls_version, "TLSv1.3");
    ASSERT_STR_EQ(pr.server_model, "gemma4:e4b");

    /* Wrong pin fails closed */
    VollyRemoteParams bad_p = p;
    volly_strlcpy(bad_p.cert_pin, "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", sizeof(bad_p.cert_pin));
    ASSERT_TRUE(!volly_remote_probe(&bad_p, 1500, &pr));
    ASSERT_TRUE(!pr.ok && strstr(pr.error, "pin") != NULL);

    /* Hot-rotate token -> old token rejected, new token accepted immediately! */
    volly_server_set_token(srv, tok2);
    ASSERT_TRUE(!volly_remote_probe(&p, 1500, &pr));
    ASSERT_TRUE(!pr.ok);

    volly_strlcpy(p.token, tok2, sizeof(p.token));
    ASSERT_TRUE(volly_remote_probe(&p, 2500, &pr));
    ASSERT_TRUE(pr.ok);

    volly_server_stop(srv);
    free(cdir);
    return true;
}

typedef struct {
    bool        game_mode_active;
    atomic_int  preview_count;
    atomic_int  error_code;
    atomic_bool c1_done;
    atomic_bool c2_done;
    char        c1_text[128];
    char        c2_text[128];
} MultiClientState;

static bool mc_is_game_mode(void *ud) {
    return ((MultiClientState *)ud)->game_mode_active;
}

static char *mc_mock_asr(
    const VollyConfig *cfg, const float *pcm, size_t n_samples,
    const char *lang, const char *app_profile, bool is_edit, int max_tokens,
    const atomic_bool *cancel, VollyPipelineStreamCb on_partial, void *cb_ud, void *ud
) {
    (void)cfg; (void)pcm; (void)n_samples; (void)app_profile; (void)is_edit;
    (void)max_tokens; (void)cancel; (void)on_partial; (void)cb_ud; (void)ud;
    if (volly_str_ieq(lang, "tr")) return volly_strdup("merhaba volly");
    return volly_strdup("hello from desktop");
}

static void mc_on_preview(const VwpPreviewMsg *pm, void *ud) {
    MultiClientState *ms = (MultiClientState *)ud;
    if (pm && pm->word_count > 0) atomic_fetch_add(&ms->preview_count, 1);
}

static void mc_on_error(uint16_t code, const char *msg, void *ud) {
    (void)msg;
    atomic_store(&((MultiClientState *)ud)->error_code, (int)code);
}

static void mc_on_final_1(const VwpFinalMsg *fm, void *ud) {
    MultiClientState *ms = (MultiClientState *)ud;
    volly_strlcpy(ms->c1_text, fm->final_text ? fm->final_text : "", sizeof(ms->c1_text));
    atomic_store(&ms->c1_done, true);
}

static void mc_on_final_2(const VwpFinalMsg *fm, void *ud) {
    MultiClientState *ms = (MultiClientState *)ud;
    volly_strlcpy(ms->c2_text, fm->final_text ? fm->final_text : "", sizeof(ms->c2_text));
    atomic_store(&ms->c2_done, true);
}

static bool test_core_net_multi_client_preview_and_game_pause(void) {
    if (!volly_tls_available()) return true;

    char *rt = volly_user_runtime_dir();
    char *cdir = volly_fs_join(rt, "volly-core-test-mc-certs");
    free(rt);

    MultiClientState ms;
    memset(&ms, 0, sizeof(ms));

    char tok[65];
    ASSERT_TRUE(volly_tls_generate_token(tok));

    static const VollyPipelineLlmOps kMockLlm = {
        .cleanup   = mock_llm_cleanup,
        .transform = mock_llm_transform,
    };
    VollyServerHooks hooks = {
        .get_config          = e2e_get_cfg,
        .transcribe_audio    = mc_mock_asr,
        .llm_ops             = &kMockLlm,
        .is_game_mode_active = mc_is_game_mode,
        .cert_dir_override   = cdir,
        .userdata            = &ms,
    };
    VollyServer *srv = volly_server_start("127.0.0.1", 0, tok, &hooks);
    ASSERT_TRUE(srv != NULL);
    VollyServerStatus sst;
    volly_server_get_status(srv, &sst);

    VollyRemoteParams p1;
    memset(&p1, 0, sizeof(p1));
    volly_strlcpy(p1.host, "127.0.0.1", sizeof(p1.host));
    p1.port = sst.port;
    volly_strlcpy(p1.token, tok, sizeof(p1.token));
    volly_strlcpy(p1.cert_pin, sst.cert_fingerprint, sizeof(p1.cert_pin));
    volly_strlcpy(p1.device_name, "phone-1", sizeof(p1.device_name));
    p1.codec_pref = VOLLY_NET_CODEC_PCM16;

    VollyRemoteParams p2 = p1;
    volly_strlcpy(p2.device_name, "laptop-2", sizeof(p2.device_name));
    p2.codec_pref = volly_codec_has_opus() ? VOLLY_NET_CODEC_OPUS : VOLLY_NET_CODEC_PCM16;

    VollyRemoteCallbacks cb1 = { .on_preview = mc_on_preview, .on_final = mc_on_final_1, .on_error = mc_on_error, .userdata = &ms };
    VollyRemoteCallbacks cb2 = { .on_final = mc_on_final_2, .userdata = &ms };

    VollyRemoteClient *c1 = volly_remote_create(&p1, &cb1);
    VollyRemoteClient *c2 = volly_remote_create(&p2, &cb2);
    ASSERT_TRUE(c1 && c2);
    ASSERT_TRUE(volly_remote_wait_ready(c1, 3000));
    ASSERT_TRUE(volly_remote_wait_ready(c2, 3000));

    volly_server_get_status(srv, &sst);
    ASSERT_EQ_INT(sst.connected_clients, 2);

    /* Stream 0.9s audio simultaneously from BOTH clients with independent per-session lang overrides! */
    float voice[14400];
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(voice); i++) {
        voice[i] = 0.30f * sinf(2.0f * 3.14159265f * 440.0f * (float)i / 16000.0f);
    }
    VollyRemoteSessionOpts o1 = { .cleanup_mode = VOLLY_CLEANUP_MINIMAL, .preview_enabled = true, .lang = "en", .app_profile = "chat" };
    VollyRemoteSessionOpts o2 = { .cleanup_mode = VOLLY_CLEANUP_MINIMAL, .preview_enabled = false, .lang = "tr", .app_profile = "prose" };

    ASSERT_TRUE(volly_remote_start_session(c1, &o1) > 0);
    ASSERT_TRUE(volly_remote_start_session(c2, &o2) > 0);
    ASSERT_TRUE(volly_remote_feed_pcm(c1, voice, VOLLY_ARRAY_LEN(voice)));
    ASSERT_TRUE(volly_remote_feed_pcm(c2, voice, VOLLY_ARRAY_LEN(voice)));
    ASSERT_TRUE(volly_remote_stop_session(c1, false, false));
    ASSERT_TRUE(volly_remote_stop_session(c2, false, false));

    for (int i = 0; i < 200 && (!atomic_load(&ms.c1_done) || !atomic_load(&ms.c2_done)); i++) {
        volly_sleep_ms(10);
    }
    ASSERT_TRUE(atomic_load(&ms.c1_done) && atomic_load(&ms.c2_done));
    ASSERT_STR_EQ(ms.c1_text, "hello from desktop");
    ASSERT_STR_EQ(ms.c2_text, "merhaba volly");

    /* Cancel mid-session must succeed cleanly */
    ASSERT_TRUE(volly_remote_start_session(c1, &o1) > 0);
    ASSERT_TRUE(volly_remote_feed_pcm(c1, voice, 1600));
    ASSERT_TRUE(volly_remote_cancel_session(c1));

    /* Game Mode pause: server returns VWP_AUTH_GAME_PAUSED error cleanly! */
    ms.game_mode_active = true;
    atomic_store(&ms.error_code, 0);
    ASSERT_TRUE(volly_remote_start_session(c1, &o1) > 0);
    ASSERT_TRUE(volly_remote_feed_pcm(c1, voice, 3200));
    ASSERT_TRUE(volly_remote_stop_session(c1, false, false));
    for (int i = 0; i < 150 && atomic_load(&ms.error_code) == 0; i++) volly_sleep_ms(10);
    ASSERT_EQ_INT(atomic_load(&ms.error_code), VWP_AUTH_GAME_PAUSED);

    volly_remote_destroy(c1);
    volly_remote_destroy(c2);
    volly_server_stop(srv);
    free(cdir);
    return true;
}

static bool test_core_mascot_rig(void) {
    VollyMascotEngine eng;
    volly_mascot_init(&eng, 0);

    VollyMascotInput inp = {
        .state = VOLLY_MASCOT_LISTENING,
        .voice_level = 0.85,
        .voice_peak = 0.90,
        .band_energy = { 0.8, 0.6, 0.9, 0.5, 0.7 },
    };
    VollyMascotPose pose;
    for (int f = 0; f < 60; f++) volly_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);
    ASSERT_TRUE(pose.bloom_open > 0.80);
    ASSERT_TRUE(pose.petals[0].alpha > 0.90);
    ASSERT_TRUE(pose.petals[0].glyph_mode < 0.10);

    volly_mascot_jiggle_kick(&eng, 1.0);
    volly_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);

    inp.state = VOLLY_MASCOT_POLISHING;
    for (int f = 0; f < 60; f++) volly_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);
    ASSERT_TRUE(pose.polish_morph > 0.80);

    inp.state = VOLLY_MASCOT_EDITING;
    inp.voice_level = 0.0;
    inp.voice_peak  = 0.0;
    for (int f = 0; f < 60; f++) volly_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);
    ASSERT_TRUE(pose.edit_morph > 0.80);
    ASSERT_EQ_INT(pose.mood, VOLLY_MOOD_EDIT);

    inp.state = VOLLY_MASCOT_PAUSED;
    for (int f = 0; f < 60; f++) volly_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);
    ASSERT_TRUE(pose.pause_morph > 0.80);
    ASSERT_TRUE(pose.petals[0].glyph_mode > 0.85);
    ASSERT_TRUE(pose.petals[2].alpha < 0.15);

    inp.state = VOLLY_MASCOT_SENT;
    for (int f = 0; f < 60; f++) volly_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);
    ASSERT_TRUE(pose.sent_morph > 0.80);
    ASSERT_TRUE(pose.petals[0].glyph_mode > 0.85);
    ASSERT_TRUE(pose.petals[1].glyph_mode > 0.85);

    inp.state = VOLLY_MASCOT_CANCELLED;
    for (int f = 0; f < 60; f++) volly_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);
    ASSERT_TRUE(pose.cancel_morph > 0.80);

    inp.state = VOLLY_MASCOT_ALERT;
    for (int f = 0; f < 60; f++) volly_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);
    ASSERT_TRUE(pose.alert_morph > 0.80);
    ASSERT_TRUE(volly_mascot_mood_name(pose.mood) != NULL);

    /* Autonomous idle mood progression + wake trigger */
    inp.state = VOLLY_MASCOT_IDLE;
    volly_mascot_trigger_wake(&eng);
    volly_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);
    ASSERT_EQ_INT(pose.mood, VOLLY_MOOD_WAKE_PERK);

    /* Zero white-flash direct color interpolation across Crimson -> Sage -> Gold -> Amber! */
    volly_mascot_init(&eng, 42);
    VollyMascotInput cin = { .state = VOLLY_MASCOT_LISTENING, .voice_level = 0.35 };
    for (int f = 0; f < 30; f++) volly_mascot_step(&eng, &cin, 1.0 / 60.0, &pose);
    ASSERT_NEAR(pose.color_w[VOLLY_MPAL_ROSE], 1.0, 0.01);

    cin.state = VOLLY_MASCOT_SENT;
    for (int f = 0; f < 45; f++) {
        volly_mascot_step(&eng, &cin, 1.0 / 60.0, &pose);
        double wsum = 0.0;
        for (int c = 0; c < VOLLY_MPAL_COUNT; c++) wsum += pose.color_w[c];
        ASSERT_NEAR(wsum, 1.0, 1e-6);
        /* Chalk (white) weight MUST remain 0.0 throughout Crimson -> Sage! */
        ASSERT_TRUE(pose.color_w[VOLLY_MPAL_CHALK] < 1e-6);
        ASSERT_TRUE(pose.accent_rgb[0] <= 0.90 && pose.accent_rgb[1] <= 0.80 && pose.accent_rgb[2] <= 0.64);
    }
    ASSERT_NEAR(pose.color_w[VOLLY_MPAL_SAGE], 1.0, 0.02);

    cin.state = VOLLY_MASCOT_EDITING;
    for (int f = 0; f < 45; f++) {
        volly_mascot_step(&eng, &cin, 1.0 / 60.0, &pose);
        ASSERT_TRUE(pose.color_w[VOLLY_MPAL_CHALK] < 1e-6);
    }
    ASSERT_NEAR(pose.color_w[VOLLY_MPAL_GOLD], 1.0, 0.02);

    /* Real 5-band Goertzel vocal spectral analyzer: 190 Hz hum vs 3700 Hz sibilant */
    float pcm_low[512], pcm_high[512];
    for (size_t i = 0; i < 512; i++) {
        pcm_low[i]  = 0.15f * sinf(2.0f * 3.14159265f * 190.0f  * (float)i / 16000.0f);
        pcm_high[i] = 0.15f * sinf(2.0f * 3.14159265f * 3700.0f * (float)i / 16000.0f);
    }
    VollyMascotAudioFrame af_low, af_high;
    volly_mascot_analyze_pcm(pcm_low,  512, 16000, 1.0, &af_low);
    volly_mascot_analyze_pcm(pcm_high, 512, 16000, 1.0, &af_high);
    ASSERT_TRUE(af_low.band_energy[0]  > af_low.band_energy[4]  * 3.0);
    ASSERT_TRUE(af_high.band_energy[4] > af_high.band_energy[0] * 3.0);
    ASSERT_TRUE(af_high.voice_brightness > af_low.voice_brightness + 0.4);

    /* Over-engineered Listening sub-moods: Whisper -> Conversational -> Flowing Cadence -> Surge -> Waiting */
    volly_mascot_init(&eng, 99);
    VollyMascotInput lin = { .state = VOLLY_MASCOT_LISTENING, .voice_level = 0.10, .voice_peak = 0.14 };
    for (int f = 0; f < 20; f++) volly_mascot_step(&eng, &lin, 1.0 / 60.0, &pose);
    ASSERT_EQ_INT(pose.mood, VOLLY_MOOD_WHISPER);

    /* Rapid syllable bursts (~5.5 Hz) trigger VOLLY_MOOD_RAPID + travelling wave */
    for (int f = 0; f < 75; f++) {
        double t = (double)f / 60.0;
        double burst = (fmod(t, 0.18) < 0.05) ? 1.0 : 0.0;
        lin.voice_level      = 0.30 + 0.15 * burst;
        lin.voice_peak       = 0.15 + 0.55 * burst;
        lin.voice_brightness = 0.55;
        lin.band_energy[f % VOLLY_ROSE_PETALS] = 0.70 * burst;
        volly_mascot_step(&eng, &lin, 1.0 / 60.0, &pose);
    }
    ASSERT_EQ_INT(pose.mood, VOLLY_MOOD_RAPID);

    /* Silence > 0.8s transitions smoothly to VOLLY_MOOD_WAITING, then > 5.2s to VOLLY_MOOD_PEEKING */
    memset(&lin, 0, sizeof(lin));
    lin.state = VOLLY_MASCOT_LISTENING;
    for (int f = 0; f < 70; f++) volly_mascot_step(&eng, &lin, 1.0 / 60.0, &pose);
    ASSERT_EQ_INT(pose.mood, VOLLY_MOOD_WAITING);
    for (int f = 0; f < 280; f++) volly_mascot_step(&eng, &lin, 1.0 / 60.0, &pose);
    ASSERT_TRUE(pose.mood == VOLLY_MOOD_PEEKING || pose.mood == VOLLY_MOOD_BLINK);

    /* Aperture Blink trigger in Idle enters VOLLY_MOOD_BLINK cleanly */
    volly_mascot_init(&eng, 123);
    VollyMascotInput bin = { .state = VOLLY_MASCOT_IDLE };
    volly_mascot_step(&eng, &bin, 1.0 / 60.0, &pose);
    volly_mascot_trigger_blink(&eng, true);
    for (int f = 0; f < 3; f++) volly_mascot_step(&eng, &bin, 1.0 / 60.0, &pose);
    ASSERT_EQ_INT(pose.mood, VOLLY_MOOD_BLINK);

    /* Loud vocal emphasis in Playful mode triggers exact 72-degree (2*PI/5) celebratory twirl */
    volly_mascot_init(&eng, 77);
    VollyMascotInput sinp = { .state = VOLLY_MASCOT_LISTENING, .personality = VOLLY_PERSONALITY_PLAYFUL };
    volly_mascot_step(&eng, &sinp, 1.0 / 60.0, &pose);
    sinp.voice_level = 0.85; sinp.voice_peak = 0.92; sinp.band_energy[2] = 0.90;
    volly_mascot_step(&eng, &sinp, 1.0 / 60.0, &pose);
    ASSERT_TRUE(eng.twirl_target > 1.2);

    /* Voice Edit live scribbling stylus reacts to voice level */
    VollyMascotInput ein = { .state = VOLLY_MASCOT_EDITING, .voice_level = 0.55, .voice_peak = 0.65 };
    for (int f = 0; f < 25; f++) volly_mascot_step(&eng, &ein, 1.0 / 60.0, &pose);
    ASSERT_EQ_INT(pose.mood, VOLLY_MOOD_SCRIBBLE);

    /* Hidden [debug] mascot_hud & mascot_color + built-in "rose" palette parsing */
    VollyPalette rpal = VOLLY_PAL_GEMINI;
    ASSERT_TRUE(volly_palette_parse("rose", &rpal) && rpal == VOLLY_PAL_ROSE);
    ASSERT_STR_EQ(volly_palette_name(VOLLY_PAL_ROSE), "rose");
    VollyMascotHudMode mhm = VOLLY_MASCOT_HUD_OFF;
    ASSERT_TRUE(volly_mascot_hud_parse("playful", &mhm) && mhm == VOLLY_MASCOT_HUD_PLAYFUL);
    ASSERT_TRUE(volly_mascot_hud_parse("calm",    &mhm) && mhm == VOLLY_MASCOT_HUD_CALM);
    ASSERT_TRUE(volly_mascot_hud_parse("off",     &mhm) && mhm == VOLLY_MASCOT_HUD_OFF);
    ASSERT_STR_EQ(volly_mascot_hud_name(VOLLY_MASCOT_HUD_PLAYFUL), "playful");
    VollyMascotColorMode mcm = VOLLY_MASCOT_COLOR_THEME;
    ASSERT_TRUE(volly_mascot_color_parse("rose",  &mcm) && mcm == VOLLY_MASCOT_COLOR_ROSE);
    ASSERT_TRUE(volly_mascot_color_parse("ink",   &mcm) && mcm == VOLLY_MASCOT_COLOR_INK);
    ASSERT_TRUE(volly_mascot_color_parse("theme", &mcm) && mcm == VOLLY_MASCOT_COLOR_THEME);
    ASSERT_STR_EQ(volly_mascot_color_name(VOLLY_MASCOT_COLOR_INK), "ink");
    return true;
}

static bool test_core_milestone11(void) {
    /* 1. Pure-C17 tactile modal-resonator synth: all 6 cues click-free, bounded, non-silent */
    float pcm[VOLLY_SFX_MAX_SAMPLES];
    for (int k = 0; k <= (int)VOLLY_SFX_TRANSLATE; k++) {
        size_t n = volly_synth_render((VollySfxKind)k, pcm, VOLLY_SFX_MAX_SAMPLES, VOLLY_SFX_SAMPLE_RATE, 0.7);
        ASSERT_TRUE(n > 500 && n <= VOLLY_SFX_MAX_SAMPLES);
        double energy = 0.0, peak = 0.0;
        for (size_t i = 0; i < n; i++) {
            double a = fabs((double)pcm[i]);
            if (a > peak) peak = a;
            energy += a * a;
        }
        ASSERT_TRUE(energy > 0.05);
        ASSERT_TRUE(peak <= 0.95);
        ASSERT_TRUE(fabs((double)pcm[0]) < 0.01);
        ASSERT_TRUE(fabs((double)pcm[n - 1]) < 0.01);
    }
    ASSERT_EQ_INT(volly_synth_render(VOLLY_SFX_WAKE, pcm, VOLLY_SFX_MAX_SAMPLES, VOLLY_SFX_SAMPLE_RATE, 0.0), 0);

    /* 2. Per-App Rules ([apps.<class>]), Translate target & Vocab/Snippet TOML helpers */
    char *rt = volly_user_runtime_dir();
    char *tmp = volly_fs_join(rt, "volly-m11-test.toml");
    free(rt);
    const char *toml =
        "[audio]\nsound_effects = true\nsound_volume = 0.55\n"
        "[llm]\nscreen_context = true\n"
        "[language]\nprimary = \"en\"\nsecondary = \"tr\"\n"
        "[translate]\ntarget = \"auto\"\n"
        "[apps.discord]\ntone = \"casual\"\ndrop_end_period = true\ntrailing_space = false\n"
        "[apps.ghostty]\ncleanup_mode = \"minimal\"\ntone = \"technical\"\n";
    ASSERT_TRUE(volly_fs_write_atomic(tmp, toml, strlen(toml)));

    ASSERT_TRUE(volly_config_add_vocab(tmp, "Hyprland"));
    ASSERT_TRUE(volly_config_add_vocab(tmp, "PipeWire"));
    ASSERT_TRUE(volly_config_add_vocab(tmp, "hyprland")); /* case-insensitive dedup */
    ASSERT_TRUE(volly_config_add_snippet(tmp, "my mail", "hello@volly.dev"));

    VollyConfig cfg = {0};
    volly_config_load(&cfg, tmp, NULL, NULL);
    ASSERT_TRUE(cfg.audio_sound_effects);
    ASSERT_NEAR(cfg.audio_sound_volume, 0.55, 0.01);
    ASSERT_TRUE(cfg.llm_screen_context);
    ASSERT_EQ_INT(cfg.vocabulary.len, 2);
    ASSERT_STR_EQ(volly_config_match_snippet(&cfg, "My Mail!"), "hello@volly.dev");

    /* Auto translate flips primary <-> secondary cleanly */
    ASSERT_STR_EQ(volly_config_resolve_translate_target(&cfg, "en"), "tr");
    ASSERT_STR_EQ(volly_config_resolve_translate_target(&cfg, "tr"), "en");

    /* Per-App Rule matching & pipeline drop_end_period / trailing_space override */
    const VollyAppRule *dr = volly_config_match_app_rule(&cfg, "Discord", "#general");
    ASSERT_TRUE(dr != NULL);
    ASSERT_STR_EQ(dr->tone, "casual");
    ASSERT_EQ_INT(dr->drop_end_period, 1);
    ASSERT_EQ_INT(dr->trailing_space, 0);

    VollyPipelineInput pin = {
        .cfg            = &cfg,
        .raw_transcript = "Sounds good to me.",
        .app_profile    = "chat",
        .app_id         = "discord",
        .active_lang    = "en",
        .skip_llm_cleanup = true,
    };
    VollyPipelineResult pr;
    volly_pipeline_process_transcript(&pin, &pr);
    ASSERT_EQ_INT(pr.action, VOLLY_PIPE_DELIVER);
    ASSERT_STR_EQ(pr.final_text, "Sounds good to me");
    ASSERT_STR_EQ(pr.paste_text, "Sounds good to me"); /* trailing_space = false honored! */
    volly_pipeline_result_clear(&pr);

    /* Ellipsis and '?' are NEVER stripped by drop_end_period! */
    pin.raw_transcript = "Are you coming?";
    volly_pipeline_process_transcript(&pin, &pr);
    ASSERT_STR_EQ(pr.final_text, "Are you coming?");
    volly_pipeline_result_clear(&pr);

    /* 3. Voice command "remember word <X>" & "kelime ekle <X>" */
    cfg.commands_enabled = true;
    VollyVoiceCmdResult v1 = volly_voice_cmd_match(&cfg, "Remember word Antigravity.");
    ASSERT_EQ_INT(v1.kind, VOLLY_VCMD_REMEMBER_WORD);
    ASSERT_STR_EQ(v1.stripped_text, "Antigravity");
    volly_voice_cmd_clear(&v1);

    VollyVoiceCmdResult v2 = volly_voice_cmd_match(&cfg, "Kelime ekle Hyprland");
    ASSERT_EQ_INT(v2.kind, VOLLY_VCMD_REMEMBER_WORD);
    ASSERT_STR_EQ(v2.stripped_text, "Hyprland");
    volly_voice_cmd_clear(&v2);

    pin.raw_transcript = "Remember word PipeWire";
    volly_pipeline_process_transcript(&pin, &pr);
    ASSERT_EQ_INT(pr.action, VOLLY_PIPE_REMEMBER_WORD);
    ASSERT_STR_EQ(pr.final_text, "PipeWire");
    volly_pipeline_result_clear(&pr);

    /* 4. One-pass translate prompt & styled screen-vision prompt */
    char *tp = volly_llm_build_audio_translate_prompt(&cfg, "en", "chat", "casual", NULL);
    ASSERT_TRUE(tp && strstr(tp, "English") && strstr(tp, "casual"));
    free(tp);
    char *sp = volly_llm_build_audio_dictation_prompt_styled(&cfg, "en", "code", "hud.c", NULL, "technical", true);
    ASSERT_TRUE(sp && strstr(sp, "spelling reference") && strstr(sp, "technical"));
    free(sp);

    /* 5. Remove vocab & snippet cleanly */
    ASSERT_TRUE(volly_config_remove_vocab(tmp, "PipeWire"));
    ASSERT_TRUE(volly_config_remove_snippet(tmp, "my mail"));
    volly_config_load(&cfg, tmp, NULL, NULL);
    ASSERT_EQ_INT(cfg.vocabulary.len, 1);
    ASSERT_TRUE(volly_config_match_snippet(&cfg, "my mail") == NULL);

    volly_fs_unlink(tmp);
    free(tmp);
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
    run_case("mascot: pure-C17 reactive rig & spring physics", test_core_mascot_rig);
    run_case("hw+writer: GPU tier probe & TOML writer",        test_core_hw_and_config_writer);
    run_case("audio_dsp+ctx: HPF, norm, VAD & window context", test_core_audio_dsp_and_context_prompt);
    run_case("pipeline: unified E2E Linux/Win32/WS suite",     test_core_unified_pipeline);
    run_case("vwp+codecs: VWP1 binary protocol & PCM16/Opus",  test_core_vwp_and_codecs);
    run_case("ws: RFC 6455 accept vector & masked framing",    test_core_ws_framing);
    run_case("net_e2e: TLS 1.3 cert-pin server<->client E2E",  test_core_tls13_server_client_e2e);
    run_case("qr: ISO 18004 v1..v12 BCH/Golay & UTF-8 art",    test_core_qr_encoder);
    run_case("pair+probe: URI, cert persist, probe & rotate",  test_core_pairing_probe_and_rotation);
    run_case("net_multi: 2 concurrent clients, cancel & game", test_core_net_multi_client_preview_and_game_pause);
    run_case("m11: synth SFX, translate, app rules & vocab",   test_core_milestone11);
    printf("-----------------------------------------------------\n");
    printf("Result: %d/%d passed\n", g_run - g_failed, g_run);
    return (g_failed == 0) ? 0 : 1;
}
