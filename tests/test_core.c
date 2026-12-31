/* Rosie Pure C17 Core Unit Test Suite (ZERO GLib, ZERO GTK, ZERO Cairo, ZERO json-glib!).
 *
 * Proves that `src/core/` is 100% self-contained portable C17 ready for Linux, Windows, and macOS.
 */
#include "core/rosie_audio_dsp.h"
#include "core/rosie_base.h"
#include "core/rosie_caption.h"
#include "core/rosie_codec.h"
#include "core/rosie_config.h"
#include "core/rosie_dock.h"
#include "core/rosie_glow.h"
#include "core/rosie_mascot.h"
#include "core/rosie_hallucination.h"
#include "core/rosie_history.h"
#include "core/rosie_http.h"
#include "core/rosie_hw.h"
#include "core/rosie_infer.h"
#include "core/rosie_model_registry.h"
#include "core/rosie_loopback.h"
#include "core/rosie_meeting.h"
#include "core/rosie_meeting_auto.h"
#include "core/rosie_meeting_dsp.h"
#include "core/rosie_meeting_ui.h"
#include "core/rosie_cu_retina.h"
#include "core/rosie_cu_tiles.h"
#include "core/rosie_cu_reid.h"
#include "core/rosie_cu_tracker.h"
#include "core/rosie_cu_scene.h"
#include "core/rosie_cu_memory.h"
#include "core/rosie_cu_exec.h"
#include "core/rosie_cu_aapt.h"
#include "core/rosie_cu_uijit.h"
#include "core/rosie_cu_cortex.h"
#include "core/rosie_cu_ground.h"
#include "core/rosie_cu_tools.h"
#include "core/rosie_cu_bridge.h"
#include "core/rosie_cu_bridges.h"
#include "core/rosie_cu_cdp.h"
#include "core/rosie_cu_presence.h"
#include "core/rosie_cu_pty.h"
#include "core/rosie_mcp.h"
#include "core/rosie_cu_term.h"
#include "core/rosie_cu_contracts.h"
#include "core/rosie_cu_desktop_ctx.h"
#include "core/rosie_memory.h"
#include "core/rosie_intent.h"
#include "core/rosie_agent.h"
#include "core/rosie_chat.h"
#include "core/rosie_tts.h"
#include "core/rosie_physics.h"
#include "core/rosie_pipeline.h"
#include "core/rosie_prompt.h"
#include "core/rosie_qr.h"
#include "core/rosie_remote.h"
#include "core/rosie_runtime.h"
#include "core/rosie_screen.h"
#include "core/rosie_server.h"
#include "core/rosie_shortcuts.h"
#include "core/rosie_skills.h"
#include "core/rosie_workflow.h"
#include "core/rosie_workflow_anchor.h"
#include "core/rosie_workflow_builder.h"
#include "core/rosie_workflow_recover.h"
#include "core/rosie_workflow_state.h"
#include "core/rosie_platform_parse.h"
#include "core/rosie_pqc.h"
#include "core/rosie_pq_session.h"
#include "core/rosie_authz.h"
#include "core/rosie_privacy.h"
#include "core/rosie_identity.h"
#include "core/rosie_os_actions.h"
#include "core/rosie_chat_store.h"
#include "core/rosie_vault_rag.h"
#include "core/rosie_iot.h"
#include "core/rosie_action_bus.h"
#include "core/rosie_hub_model.h"
#include "core/rosie_sound.h"
#include "core/rosie_speaker.h"
#include "core/rosie_synth.h"
#include "core/rosie_tls.h"
#include "core/rosie_voice_cmd.h"
#include "core/rosie_vwp.h"
#include "core/rosie_ws.h"

#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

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
    if (!rosie_str_eq(_sa, _sb)) { \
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
    char *low = rosie_utf8_tolower("İSTANBUL ŞĞÜÖÇ");
    ASSERT_STR_EQ(low, "istanbul şğüöç");
    free(low);

    /* RosieMap set / overwrite / get */
    RosieMap map;
    rosie_map_init(&map, free);
    ASSERT_TRUE(rosie_map_set(&map, "en", rosie_strdup("gemini")));
    ASSERT_TRUE(rosie_map_set(&map, "tr", rosie_strdup("crimson")));
    ASSERT_TRUE(rosie_map_set(&map, "en", rosie_strdup("aurora")));
    ASSERT_EQ_INT(rosie_map_count(&map), 2);
    ASSERT_STR_EQ((const char *)rosie_map_get(&map, "en"), "aurora");
    ASSERT_STR_EQ((const char *)rosie_map_get(&map, "tr"), "crimson");
    ASSERT_TRUE(rosie_map_get(&map, "de") == NULL);
    rosie_map_clear(&map);

    /* Minimal JSON escape & extract */
    RosieStr js;
    rosie_str_init(&js, 64);
    rosie_str_append(&js, "{\"ts\":123456,\"text\":\"");
    rosie_json_append_escaped(&js, "Hello \"Rosie\"\nLine 2");
    rosie_str_append(&js, "\"}");
    int64_t ts = 0;
    ASSERT_TRUE(rosie_json_extract_int64(js.data, "ts", &ts));
    ASSERT_EQ_INT(ts, 123456);
    char *txt = rosie_json_extract_string(js.data, "text");
    ASSERT_STR_EQ(txt, "Hello \"Rosie\"\nLine 2");
    free(txt);
    rosie_str_clear(&js);
    return true;
}

static bool test_core_physics(void) {
    RosieSpring s;
    rosie_spring_init(&s, 0.0, 240.0, 33.0);
    for (int i = 0; i < 120; i++) {
        double v = rosie_spring_step(&s, 100.0, 1.0 / 144.0);
        ASSERT_TRUE(v >= -0.01 && v <= 100.05);
    }
    ASSERT_NEAR(s.value, 100.0, 0.25);
    return true;
}

static bool test_core_config_and_prompts(void) {
    char *rt = rosie_user_runtime_dir();
    char *tmp = rosie_fs_join(rt, "rosie-core-test-cfg.toml");
    free(rt);

    const char *toml =
        "[hud]\nposition = \"top-left\"\npalette = \"sunset\"\n"
        "[preview]\nexpressive_text = \"word\"\nexpressive_min_px = 14.0\nexpressive_max_px = 34.0\nexpressive_curve = 1.4\n"
        "[llm]\nmodel = \"gemma4:e2b\"\nn_ctx = 2048\nuse_gpu = true\non_demand_loading = true\ncleanup_mode = \"polished\"\nspeculative = false\nkv_cache = \"q8_0\"\n"
        "vocabulary = [\"Rosie\", \"Hyprland\", \"C17\"]\n"
        "[asr]\nmodel = \"large-v3-turbo\"\nmax_duration_secs = 180\n"
        "[wake]\nenabled = true\nverify_audio = false\n"
        "[game_mode]\nenabled = true\nvram_pressure_pct = 80\nprocesses = [\"cs2.exe\", \"valorant.exe\"]\n"
        "[commands]\nenabled = true\ntrailing_send = true\n"
        "[snippets]\n\"My Repo\" = \"https://github.com/polatefekaya/rosie\"\n";
    ASSERT_TRUE(rosie_fs_write_atomic(tmp, toml, strlen(toml)));

    RosieConfig cfg = {0};
    rosie_config_load(&cfg, tmp, NULL, NULL);
    ASSERT_EQ_INT(cfg.position, ROSIE_POS_TOP_LEFT);
    ASSERT_EQ_INT(cfg.palette, ROSIE_PAL_SUNSET);
    ASSERT_EQ_INT(cfg.cleanup_mode, ROSIE_CLEANUP_POLISHED);
    ASSERT_EQ_INT(cfg.preview_expressive, ROSIE_EXPR_WORD);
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
    ASSERT_STR_EQ(rosie_config_match_snippet(&cfg, "my repo!"), "https://github.com/polatefekaya/rosie");

    /* Prompt builder includes Rosie spelling bias + vocabulary, sanitizer strips <think> */
    char *prompt = rosie_llm_build_cleanup_prompt(&cfg, "code");
    ASSERT_TRUE(strstr(prompt, "V-o-l-l-y") != NULL);
    ASSERT_TRUE(strstr(prompt, "Hyprland") != NULL);
    free(prompt);

    char *aprompt = rosie_llm_build_audio_dictation_prompt(&cfg, "tr", "terminal");
    ASSERT_TRUE(strstr(aprompt, "Turkish") != NULL);
    ASSERT_TRUE(strstr(aprompt, "Rosie") != NULL);
    ASSERT_TRUE(strstr(aprompt, "Hyprland") != NULL);
    free(aprompt);

    char *pprompt = rosie_llm_build_audio_preview_prompt(&cfg, "en");
    ASSERT_TRUE(strstr(pprompt, "English") != NULL);
    free(pprompt);

    char *clean = rosie_llm_sanitize_output("<think>reasoning</think>\n<transcript>Hello Rosie.</transcript>");
    ASSERT_STR_EQ(clean, "Hello Rosie.");
    free(clean);

    /* Deterministic filler scrubber removes standalone hesitations without touching real words */
    char *nf = rosie_llm_strip_fillers("Um, I installed, but um there is a human umbrella problem, uh yes.");
    ASSERT_STR_EQ(nf, "I installed, but there is a human umbrella problem, yes.");
    free(nf);

    /* Strict ("polished") scrubber also collapses 1/2/3-word stutters & strips verbal crutches! */
    char *st1 = rosie_llm_strip_fillers_ex(
        "-huh, the thing is the thing is we should add we should add more more checks, kind of thing, so yeah.",
        true
    );
    ASSERT_STR_EQ(st1, "We should add more checks.");
    free(st1);

    /* Chunk-seam joiner lowercases stray mid-sentence capitals while preserving true sentences & proper nouns! */
    char *jn1 = rosie_join_transcript_chunks("Right now as you can see", "It is quite nice.");
    ASSERT_STR_EQ(jn1, "Right now as you can see it is quite nice.");
    free(jn1);
    char *jn2 = rosie_join_transcript_chunks("Running on Linux.", "It is fast.");
    ASSERT_STR_EQ(jn2, "Running on Linux. It is fast.");
    free(jn2);
    char *jn3 = rosie_join_transcript_chunks("I am running on", "Windows right now.");
    ASSERT_STR_EQ(jn3, "I am running on Windows right now.");
    free(jn3);

    /* Expressive voice-mapping curve math respects bounds & reacts to curve exponent */
    RosieCleanupMode alias_m = ROSIE_CLEANUP_OFF;
    ASSERT_TRUE(rosie_cleanup_mode_parse("strict", &alias_m));
    ASSERT_EQ_INT(alias_m, ROSIE_CLEANUP_POLISHED);
    ASSERT_NEAR(rosie_expressive_px(0.0, 14.0, 34.0, 1.0), 14.0, 0.01);
    ASSERT_NEAR(rosie_expressive_px(1.0, 14.0, 34.0, 1.0), 34.0, 0.01);
    ASSERT_TRUE(rosie_expressive_px(0.5, 14.0, 34.0, 1.6) < rosie_expressive_px(0.5, 14.0, 34.0, 0.6));
    ASSERT_EQ_INT(rosie_expressive_weight(0.05, 1.0), 400);
    ASSERT_EQ_INT(rosie_expressive_weight(0.95, 1.0), 800);

    rosie_config_clear(&cfg);
    rosie_fs_unlink(tmp);
    free(tmp);
    return true;
}

static bool test_core_hallucination_and_voice_cmds(void) {
    char *tr = rosie_strip_whisper_hallucinations("Döner kebap Altyazı M.K.", false);
    ASSERT_STR_EQ(tr, "Döner kebap");
    free(tr);

    char *bis = rosie_strip_whisper_hallucinations("Use this on Windows. Sented. Bismillahirrahmanirrahim.", false);
    ASSERT_STR_EQ(bis, "Use this on Windows. Sented.");
    free(bis);

    char *outro = rosie_strip_whisper_hallucinations("İzlediğiniz için teşekkürler.", false);
    ASSERT_TRUE(outro == NULL);

    RosieConfig cfg = {0};
    rosie_config_load(&cfg, NULL, NULL, NULL);
    cfg.commands_enabled = true;
    cfg.commands_trailing_send = true;

    /* Trailing send cue even when repeated ("Send it. Send it.") or followed by Whisper "Thank you."! */
    RosieVoiceCmdResult r1 = rosie_voice_cmd_match(&cfg, "Go on with phase 1, send it. Thank you.");
    ASSERT_EQ_INT(r1.kind, ROSIE_VCMD_SEND_TRAILING);
    ASSERT_STR_EQ(r1.stripped_text, "Go on with phase 1");
    rosie_voice_cmd_clear(&r1);

    RosieVoiceCmdResult r1b = rosie_voice_cmd_match(&cfg, "What about live preview? Send it. Send it.");
    ASSERT_EQ_INT(r1b.kind, ROSIE_VCMD_SEND_TRAILING);
    ASSERT_STR_EQ(r1b.stripped_text, "What about live preview?");
    rosie_voice_cmd_clear(&r1b);

    RosieVoiceCmdResult r1c = rosie_voice_cmd_match(&cfg, "We should start with Windows.sented");
    ASSERT_EQ_INT(r1c.kind, ROSIE_VCMD_SEND_TRAILING);
    ASSERT_STR_EQ(r1c.stripped_text, "We should start with Windows.");
    rosie_voice_cmd_clear(&r1c);

    /* Standalone send cue (including repeated "Send it. Send it." & spoken filler / Whisper phantom!) */
    RosieVoiceCmdResult r2 = rosie_voice_cmd_match(&cfg, "Send it.");
    ASSERT_EQ_INT(r2.kind, ROSIE_VCMD_SEND_ONLY);
    rosie_voice_cmd_clear(&r2);

    RosieVoiceCmdResult r2b = rosie_voice_cmd_match(&cfg, "Uh, send it. Thank you.");
    ASSERT_EQ_INT(r2b.kind, ROSIE_VCMD_SEND_ONLY);
    rosie_voice_cmd_clear(&r2b);

    RosieVoiceCmdResult r2c = rosie_voice_cmd_match(&cfg, "Send it. Send it.");
    ASSERT_EQ_INT(r2c.kind, ROSIE_VCMD_SEND_ONLY);
    rosie_voice_cmd_clear(&r2c);

    /* Normal sentence must never hijack */
    RosieVoiceCmdResult r3 = rosie_voice_cmd_match(&cfg, "I will send it tomorrow.");
    ASSERT_EQ_INT(r3.kind, ROSIE_VCMD_NONE);
    rosie_voice_cmd_clear(&r3);

    rosie_config_clear(&cfg);
    return true;
}

static bool test_core_history_ring(void) {
    char *rt = rosie_user_runtime_dir();
    char *ram_f  = rosie_fs_join(rt, "rosie-core-ram.jsonl");
    char *disk_f = rosie_fs_join(rt, "rosie-core-disk.jsonl");
    free(rt);
    rosie_fs_unlink(ram_f);
    rosie_fs_unlink(disk_f);

    RosieConfig cfg = {0};
    rosie_config_load(&cfg, NULL, NULL, NULL);
    cfg.history_ram_limit    = 2;
    cfg.history_disk_enabled = true;
    cfg.history_disk_limit   = 4;

    for (int i = 1; i <= 5; i++) {
        char *msg = rosie_asprintf("entry %d", i);
        rosie_history_append(ram_f, disk_f, &cfg, msg, "terminal");
        free(msg);
    }

    RosieVec loaded;
    rosie_history_load(ram_f, disk_f, &cfg, &loaded);
    ASSERT_EQ_INT(loaded.len, 4);
    rosie_vec_clear(&loaded);

    rosie_history_clear(ram_f, disk_f, true);
    ASSERT_TRUE(!rosie_fs_exists(ram_f));
    ASSERT_TRUE(!rosie_fs_exists(disk_f));
    rosie_config_clear(&cfg);
    free(ram_f);
    free(disk_f);
    return true;
}

static bool test_core_glow_renderer(void) {
    uint8_t buf[64 * 16 * 4];
    RosieGlowParams gp = {
        .surf_w         = 1440.0,
        .surf_h         = 320.0,
        .pill_w         = 290.0,
        .pill_h         = 50.0,
        .pill_cx        = 720.0,
        .pill_cy        = 270.0,
        .position       = ROSIE_POS_BOTTOM_CENTER,
        .mode           = ROSIE_GLOW_RECORDING,
        .palette        = { {0.24, 0.52, 1.0}, {0.60, 0.36, 1.0}, {0.08, 0.88, 0.84} },
        .glow_intensity = 1.0,
        .enter_progress = 1.0,
        .voice_level    = 0.6,
        .anim_time      = 1.2,
        .edit_mode      = false,
    };
    rosie_glow_render_bgra(buf, 64, 16, &gp);
    /* Bottom-center pixel near anchored edge must be luminous & < 0.83 Hyprland blur alpha */
    const uint8_t *mid = buf + (15 * 64 + 32) * 4;
    ASSERT_TRUE(mid[3] > 80 && mid[3] < 215);
    /* Top-left far corner must be completely transparent */
    ASSERT_EQ_INT(buf[3], 0);
    return true;
}

static bool test_core_hw_and_config_writer(void) {
    RosieHwInfo hw;
    rosie_hw_probe(&hw);
    ASSERT_TRUE(hw.cpu_threads >= 1);
    ASSERT_TRUE(hw.cpu_physical_cores >= 1 && hw.cpu_physical_cores <= hw.cpu_threads);
    ASSERT_EQ_INT(rosie_hw_physical_cores(), hw.cpu_physical_cores);
    ASSERT_EQ_INT(rosie_hw_choose_onnx_threads(0, 8), 1);
    ASSERT_EQ_INT(rosie_hw_choose_onnx_threads(-4, 8), 1);
    ASSERT_EQ_INT(rosie_hw_choose_onnx_threads(1, 8), 1);
    ASSERT_EQ_INT(rosie_hw_choose_onnx_threads(2, 8), 2);
    ASSERT_EQ_INT(rosie_hw_choose_onnx_threads(4, 8), 4);
    ASSERT_EQ_INT(rosie_hw_choose_onnx_threads(6, 8), 6);
    ASSERT_EQ_INT(rosie_hw_choose_onnx_threads(8, 8), 8);
    ASSERT_EQ_INT(rosie_hw_choose_onnx_threads(16, 8), 8);
    ASSERT_EQ_INT(rosie_hw_choose_onnx_threads(64, 6), 6);
    ASSERT_TRUE(hw.gpu_name[0] != '\0');
    RosieTierSpec sp = rosie_hw_tier_spec(hw.recommended_tier);
    ASSERT_TRUE(sp.model_tag && sp.model_tag[0] != '\0');

    char *rt = rosie_user_runtime_dir();
    char *cfg_p = rosie_fs_join(rt, "rosie-writer-test.toml");
    free(rt);
    rosie_fs_unlink(cfg_p);

    const char *orig =
        "# Keep my top comment!\n"
        "[hud]\n"
        "position = \"bottom-center\" # inline note\n"
        "glow_intensity = 1.0\n";
    ASSERT_TRUE(rosie_fs_write_atomic(cfg_p, orig, strlen(orig)));

    ASSERT_TRUE(rosie_config_write_key(cfg_p, "hud", "position", "\"top-right\""));
    ASSERT_TRUE(rosie_config_write_key(cfg_p, "audio", "noise_gate_db", "-28.0"));

    char *raw = rosie_fs_read_file(cfg_p, NULL);
    ASSERT_TRUE(raw && strstr(raw, "# Keep my top comment!") != NULL);
    ASSERT_TRUE(strstr(raw, "# inline note") != NULL);
    free(raw);

    RosieConfig c = {0};
    rosie_config_load(&c, cfg_p, NULL, NULL);
    ASSERT_EQ_INT(c.position, ROSIE_POS_TOP_RIGHT);
    ASSERT_TRUE(fabs(c.audio_noise_gate_db - (-28.0)) < 0.01);
    rosie_config_clear(&c);
    rosie_fs_unlink(cfg_p);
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

    RosieAudioDspOpts dopts = rosie_audio_dsp_default_opts(-32.0);
    RosieAudioDspStats st = {0};
    size_t out_n = 0;
    float *out = rosie_audio_dsp_process(pcm, n, sr, &dopts, &out_n, &st);
    ASSERT_TRUE(out != NULL);
    ASSERT_TRUE(st.has_speech);
    /* Leading & trailing 1.5 s silence trimmed cleanly -> out_secs between 2.2 s and 3.1 s */
    ASSERT_TRUE(st.out_secs >= 2.2 && st.out_secs <= 3.1);
    /* Quiet tone boosted toward -18 dBFS */
    ASSERT_TRUE(st.applied_gain_db > 6.0);
    free(out);
    free(pcm);

    /* 2. Context-aware positive prompt includes window title, prior sentence & Turkish orthography */
    RosieConfig cfg = {0};
    rosie_config_load(&cfg, NULL, NULL, NULL);
    char *tr_p = rosie_llm_build_audio_dictation_prompt_ex(
        &cfg, "tr", "code", "win_gpu.cpp — rosie", "Previously we fixed DirectComposition."
    );
    ASSERT_TRUE(tr_p != NULL);
    ASSERT_TRUE(strstr(tr_p, "Turkish") != NULL);
    ASSERT_TRUE(strstr(tr_p, "win_gpu.cpp") != NULL);
    ASSERT_TRUE(strstr(tr_p, "DirectComposition") != NULL);
    ASSERT_TRUE(strstr(tr_p, "Rosie") != NULL);
    free(tr_p);
    rosie_config_clear(&cfg);

    /* 3. Verify all 5 zones of the responsive pause-based background chunker */
    {
        /* Helper tone generator */
        const size_t max_n = (size_t)sr * 32;
        float *buf = (float *)calloc(max_n, sizeof(float));
        ASSERT_TRUE(buf != NULL);

        /* Zone 0: 2.0 s speech + 1.0 s silence (3.0 s total < 3.5 s) -> MUST NOT split */
        for (size_t i = 0; i < (size_t)sr * 2; i++) buf[i] = 0.25f * sinf((float)i * 0.17f);
        RosieChunkDecision d0 = rosie_audio_chunker_check(buf, (size_t)sr * 3, 0, sr, -32.0);
        ASSERT_TRUE(!d0.should_split);

        /* Zone 1: 3.5 s speech + 1.1 s thinking stop (4.6 s) -> splits on "thinking-pause" */
        for (size_t i = 0; i < (size_t)(sr * 35 / 10); i++) buf[i] = 0.25f * sinf((float)i * 0.17f);
        memset(buf + (size_t)(sr * 35 / 10), 0, (size_t)(sr * 15 / 10) * sizeof(float));
        RosieChunkDecision d1 = rosie_audio_chunker_check(buf, (size_t)(sr * 46 / 10), 0, sr, -32.0);
        ASSERT_TRUE(d1.should_split);
        ASSERT_TRUE(d1.reason && strcmp(d1.reason, "thinking-pause") == 0);
        ASSERT_TRUE(d1.split_sample >= (size_t)(sr * 35 / 10) && d1.split_sample <= (size_t)(sr * 46 / 10));

        /* Zone 2: 7.0 s speech + 0.7 s silence (7.7 s) -> splits on "sentence-pause" */
        for (size_t i = 0; i < (size_t)sr * 7; i++) buf[i] = 0.25f * sinf((float)i * 0.17f);
        memset(buf + (size_t)sr * 7, 0, (size_t)sr * 1 * sizeof(float));
        RosieChunkDecision d2 = rosie_audio_chunker_check(buf, (size_t)(sr * 77 / 10), 0, sr, -32.0);
        ASSERT_TRUE(d2.should_split);
        ASSERT_TRUE(d2.reason && strcmp(d2.reason, "sentence-pause") == 0);
        ASSERT_TRUE(d2.split_sample >= (size_t)sr * 7 && d2.split_sample <= (size_t)(sr * 77 / 10));

        /* Zone 3: 22.5 s continuous speech with ONLY a 240 ms micro-breath at 22.0s -> "aggressive-breath" */
        for (size_t i = 0; i < (size_t)sr * 23; i++) buf[i] = 0.25f * sinf((float)i * 0.17f);
        memset(buf + (size_t)sr * 22, 0, (size_t)(sr * 24 / 100) * sizeof(float));
        RosieChunkDecision d3 = rosie_audio_chunker_check(buf, (size_t)sr * 23, 0, sr, -32.0);
        ASSERT_TRUE(d3.should_split);
        ASSERT_TRUE(d3.reason && strcmp(d3.reason, "aggressive-breath") == 0);
        ASSERT_TRUE(d3.split_sample >= (size_t)sr * 22 && d3.split_sample <= (size_t)(sr * 223 / 10));

        /* Zone 4: 29.0 s nonstop wall-of-sound (with tiny dip at 26.0 s) -> "hard-cap" at valley */
        for (size_t i = 0; i < (size_t)sr * 29; i++) buf[i] = 0.25f * sinf((float)i * 0.17f);
        for (size_t i = (size_t)sr * 26; i < (size_t)sr * 26 + (size_t)(sr / 10); i++) buf[i] *= 0.2f;
        RosieChunkDecision d4 = rosie_audio_chunker_check(buf, (size_t)sr * 29, 0, sr, -32.0);
        ASSERT_TRUE(d4.should_split);
        ASSERT_TRUE(d4.reason && strcmp(d4.reason, "hard-cap") == 0);
        ASSERT_TRUE(d4.split_sample >= (size_t)(sr * 259 / 10) && d4.split_sample <= (size_t)(sr * 262 / 10));

        free(buf);
    }

    /* 4. Stage-2 wake-word phonetic matcher: accepts real "Hey Rosie" variants, rejects YouTube speech! */
    ASSERT_TRUE( rosie_wake_phrase_matches("hey_rosie", "Hey Rosie"));
    ASSERT_TRUE( rosie_wake_phrase_matches("hey_rosie", "Hey, Rosy!"));
    ASSERT_TRUE( rosie_wake_phrase_matches("hey_rosie", "hey rozi"));
    ASSERT_TRUE( rosie_wake_phrase_matches("hey_rosie", "hey rose"));
    ASSERT_TRUE( rosie_wake_phrase_matches("hey_rosie", "Rosie."));
    ASSERT_TRUE(!rosie_wake_phrase_matches("hey_rosie", "hey everybody welcome back"));
    ASSERT_TRUE(!rosie_wake_phrase_matches("hey_rosie", "hey buddy how is it going"));
    ASSERT_TRUE(!rosie_wake_phrase_matches("hey_rosie", "a red rose in the garden"));
    ASSERT_TRUE(!rosie_wake_phrase_matches("hey_rosie", "it feels super cozy today"));
    ASSERT_TRUE(!rosie_wake_phrase_matches("hey_rosie", ""));
    ASSERT_TRUE( rosie_wake_phrase_matches("hey_jarvis", "Hey Jarvis"));
    ASSERT_TRUE(!rosie_wake_phrase_matches("hey_jarvis", "Hey everybody"));

    /* 5. Preview prompt MUST stay sterile (no domain vocabulary list that can leak into live preview!) */
    {
        RosieConfig pcfg = {0};
        rosie_config_load(&pcfg, NULL, NULL, NULL);
        rosie_vec_push(&pcfg.vocabulary, rosie_strdup("Hyprland"));
        char *pp = rosie_llm_build_audio_preview_prompt(&pcfg, "en");
        ASSERT_TRUE(pp != NULL);
        ASSERT_TRUE(strstr(pp, "Hyprland") == NULL);
        ASSERT_TRUE(strstr(pp, "Rosie") == NULL);
        free(pp);
        rosie_config_clear(&pcfg);
    }
    return true;
}

static int g_mock_cleanup_calls   = 0;
static int g_mock_transform_calls = 0;

static char *mock_llm_cleanup(
    const RosieConfig *cfg, const char *raw, const char *prof, RosiePipelineStreamCb cb, void *ud
) {
    (void)cfg; (void)prof; (void)cb; (void)ud;
    g_mock_cleanup_calls++;
    /* Simulate LLM fixing casing + terminal punctuation while preserving trailing cue if any */
    if (strstr(raw, "on the windows")) {
        return rosie_strdup("Right now, it runs on Windows and Linux.");
    }
    return rosie_strdup(raw);
}

static char *mock_llm_transform(
    const RosieConfig *cfg, const char *sel, const char *ins, const char *prof, RosiePipelineStreamCb cb, void *ud
) {
    (void)cfg; (void)sel; (void)ins; (void)prof; (void)cb; (void)ud;
    g_mock_transform_calls++;
    return rosie_strdup("Rewritten selection.");
}

static bool test_core_unified_pipeline(void) {
    RosieConfig cfg = {0};
    rosie_config_load(&cfg, NULL, NULL, NULL);
    cfg.commands_enabled       = true;
    cfg.commands_trailing_send = true;
    cfg.asr_trailing_space     = true;
    cfg.cleanup_mode           = ROSIE_CLEANUP_POLISHED;
    rosie_map_set(&cfg.snippets, "my repo", rosie_strdup("https://github.com/polatefekaya/rosie"));

    static const RosiePipelineLlmOps kMock = {
        .cleanup   = mock_llm_cleanup,
        .transform = mock_llm_transform,
    };

    /* 1. Short soft "send it" tail (~150 ms @ -32 dB) MUST be detected by has_speech! */
    float *short_cue = (float *)calloc(16000 * 3, sizeof(float));
    ASSERT_TRUE(short_cue != NULL);
    for (size_t i = 0; i < 2400; i++) {
        short_cue[16000 + i] = 0.025f * sinf((float)i * 0.22f); /* 150 ms quiet syllable */
    }
    ASSERT_TRUE(rosie_pipeline_has_speech(short_cue, 16000 * 3, 16000, &cfg));
    /* Pure -60 dB room noise MUST return false */
    float *quiet_room = (float *)calloc(16000 * 2, sizeof(float));
    for (size_t i = 0; i < 16000 * 2; i++) quiet_room[i] = 0.0008f * sinf((float)i * 0.03f);
    ASSERT_TRUE(!rosie_pipeline_has_speech(quiet_room, 16000 * 2, 16000, &cfg));
    free(short_cue);
    free(quiet_room);

    /* 2. Hallucination + trailing "sandit" / "Sented" -> strips BOTH, sets auto_submit, NO trailing space! */
    g_mock_cleanup_calls = 0;
    RosiePipelineInput in1 = {
        .cfg = &cfg, .raw_transcript = "Check this on the windows. sandit. Bismillahirrahmanirrahim.",
        .app_profile = "chat", .active_lang = "en", .llm = &kMock,
    };
    RosiePipelineResult r1;
    rosie_pipeline_process_transcript(&in1, &r1);
    ASSERT_EQ_INT(r1.action, ROSIE_PIPE_DELIVER);
    ASSERT_TRUE(r1.auto_submit);
    ASSERT_EQ_INT(g_mock_cleanup_calls, 1);
    ASSERT_STR_EQ(r1.final_text, "Right now, it runs on Windows and Linux.");
    ASSERT_STR_EQ(r1.paste_text, "Right now, it runs on Windows and Linux."); /* no space before Enter! */
    rosie_pipeline_result_clear(&r1);

    /* 3. Normal prose (no submit) -> trailing space appended to paste_text, clean trimmed final_text! */
    RosiePipelineInput in2 = {
        .cfg = &cfg, .raw_transcript = "Running on the windows",
        .app_profile = "prose", .active_lang = "en", .llm = &kMock,
    };
    RosiePipelineResult r2;
    rosie_pipeline_process_transcript(&in2, &r2);
    ASSERT_EQ_INT(r2.action, ROSIE_PIPE_DELIVER);
    ASSERT_TRUE(!r2.auto_submit);
    ASSERT_STR_EQ(r2.final_text, "Right now, it runs on Windows and Linux.");
    ASSERT_STR_EQ(r2.paste_text, "Right now, it runs on Windows and Linux. ");
    rosie_pipeline_result_clear(&r2);

    /* 4. Standalone "Uh, sandit. Thank you." -> ROSIE_PIPE_SEND_ONLY with 0 LLM calls! */
    g_mock_cleanup_calls = 0;
    RosiePipelineInput in3 = {
        .cfg = &cfg, .raw_transcript = "Uh, sandit. Thank you.",
        .app_profile = "chat", .active_lang = "en", .llm = &kMock,
    };
    RosiePipelineResult r3;
    rosie_pipeline_process_transcript(&in3, &r3);
    ASSERT_EQ_INT(r3.action, ROSIE_PIPE_SEND_ONLY);
    ASSERT_TRUE(r3.auto_submit);
    ASSERT_EQ_INT(g_mock_cleanup_calls, 0);
    rosie_pipeline_result_clear(&r3);

    /* 5. Pause-buffer stitch + seam lowercase + OFF mode skips LLM cleanup! */
    cfg.cleanup_mode = ROSIE_CLEANUP_MINIMAL;
    g_mock_cleanup_calls = 0;
    RosiePipelineInput in4p = {
        .cfg = &cfg, .raw_transcript = "Right now as you can see", .is_paused = true, .llm = &kMock,
    };
    RosiePipelineResult r4p;
    rosie_pipeline_process_transcript(&in4p, &r4p);
    ASSERT_EQ_INT(r4p.action, ROSIE_PIPE_BUFFERED);
    RosiePipelineInput in4f = {
        .cfg = &cfg, .raw_transcript = "It works cleanly.", .pause_buffer = r4p.new_pause_buffer, .llm = &kMock,
    };
    RosiePipelineResult r4f;
    rosie_pipeline_process_transcript(&in4f, &r4f);
    ASSERT_EQ_INT(r4f.action, ROSIE_PIPE_DELIVER);
    ASSERT_EQ_INT(g_mock_cleanup_calls, 0);
    ASSERT_STR_EQ(r4f.final_text, "Right now as you can see it works cleanly.");
    rosie_pipeline_result_clear(&r4p);
    rosie_pipeline_result_clear(&r4f);

    /* 6. Snippet expands URL with 0 LLM calls & NO trailing space! */
    cfg.cleanup_mode = ROSIE_CLEANUP_POLISHED;
    g_mock_cleanup_calls = 0;
    RosiePipelineInput in5 = {
        .cfg = &cfg, .raw_transcript = "my repo!", .llm = &kMock,
    };
    RosiePipelineResult r5;
    rosie_pipeline_process_transcript(&in5, &r5);
    ASSERT_EQ_INT(r5.action, ROSIE_PIPE_DELIVER);
    ASSERT_EQ_INT(g_mock_cleanup_calls, 0);
    ASSERT_STR_EQ(r5.history_tag, "snippet");
    ASSERT_STR_EQ(r5.paste_text, "https://github.com/polatefekaya/rosie");
    rosie_pipeline_result_clear(&r5);

    /* 7. Voice Edit transforms selection with hist_tag="edit" & NO trailing space! */
    g_mock_transform_calls = 0;
    RosiePipelineInput in6 = {
        .cfg = &cfg, .raw_transcript = "make it formal", .edit_selection = "hey bro", .llm = &kMock,
    };
    RosiePipelineResult r6;
    rosie_pipeline_process_transcript(&in6, &r6);
    ASSERT_EQ_INT(r6.action, ROSIE_PIPE_DELIVER);
    ASSERT_EQ_INT(g_mock_transform_calls, 1);
    ASSERT_STR_EQ(r6.history_tag, "edit");
    ASSERT_STR_EQ(r6.paste_text, "Rewritten selection.");
    rosie_pipeline_result_clear(&r6);

    /* 8. Language switch voice command */
    RosiePipelineInput in7 = {
        .cfg = &cfg, .raw_transcript = "switch language", .active_lang = "en", .llm = &kMock,
    };
    RosiePipelineResult r7;
    rosie_pipeline_process_transcript(&in7, &r7);
    ASSERT_EQ_INT(r7.action, ROSIE_PIPE_LANG_SWITCH);
    ASSERT_STR_EQ(r7.next_lang, "tr");
    rosie_pipeline_result_clear(&r7);

    /* 9. Incremental per-chunk polish + pre-LLM trailing/standalone "send it" detection */
    cfg.cleanup_mode = ROSIE_CLEANUP_POLISHED;
    g_mock_cleanup_calls = 0;
    bool chunk_send = false;
    char *bg_chunk = rosie_pipeline_polish_chunk(&cfg, "um fix the login bug", "prose", &kMock, NULL, NULL, &chunk_send);
    ASSERT_TRUE(bg_chunk != NULL);
    ASSERT_TRUE(!chunk_send);
    ASSERT_EQ_INT(g_mock_cleanup_calls, 1);

    /* Trailing "send it" is stripped BEFORE LLM polish so Polished mode can NEVER swallow it! */
    bool trail_send = false;
    char *tail_with_send = rosie_pipeline_polish_chunk(&cfg, "And it's not sending it. Send it.", "prose", &kMock, NULL, NULL, &trail_send);
    ASSERT_TRUE(tail_with_send != NULL);
    ASSERT_TRUE(trail_send);
    ASSERT_EQ_INT(g_mock_cleanup_calls, 2);
    ASSERT_TRUE(strstr(tail_with_send, "Send it") == NULL);

    /* Standalone "send it" skips LLM completely (0 ms) and sets send_triggered = true! */
    bool solo_send = false;
    char *tail_send = rosie_pipeline_polish_chunk(&cfg, "send it", "prose", &kMock, NULL, NULL, &solo_send);
    ASSERT_TRUE(tail_send == NULL);
    ASSERT_TRUE(solo_send);
    ASSERT_EQ_INT(g_mock_cleanup_calls, 2);

    char *stitched = rosie_join_transcript_chunks(bg_chunk, tail_with_send);
    free(bg_chunk);
    free(tail_with_send);
    ASSERT_TRUE(stitched != NULL);

    RosiePipelineInput in8 = {
        .cfg = &cfg, .raw_transcript = stitched, .submit_armed = trail_send, .skip_llm_cleanup = true, .llm = &kMock,
    };
    RosiePipelineResult r8;
    rosie_pipeline_process_transcript(&in8, &r8);
    free(stitched);
    ASSERT_EQ_INT(r8.action, ROSIE_PIPE_DELIVER);
    ASSERT_TRUE(r8.auto_submit);
    ASSERT_EQ_INT(g_mock_cleanup_calls, 2); /* ZERO full-session re-polish at end! */
    ASSERT_TRUE(strstr(r8.final_text, "Send it") == NULL);
    rosie_pipeline_result_clear(&r8);

    rosie_config_clear(&cfg);
    return true;
}

static bool test_core_vwp_and_codecs(void) {
    /* 1. [server] & [remote] TOML config parsing */
    char *rt = rosie_user_runtime_dir();
    char *tmp = rosie_fs_join(rt, "rosie-core-test-net.toml");
    free(rt);
    const char *toml =
        "[server]\nenabled = true\nbind = \"127.0.0.1\"\nport = 8989\ntoken = \"abc123\"\n"
        "allow_wake_from_idle = false\npause_in_game_mode = true\n"
        "[remote]\nenabled = true\nhost = \"192.168.1.50\"\nport = 8989\ntoken = \"abc123\"\n"
        "cert_pin = \"deadbeef\"\ncodec = \"opus\"\nauto_fallback = true\n";
    ASSERT_TRUE(rosie_fs_write_atomic(tmp, toml, strlen(toml)));
    RosieConfig cfg = {0};
    rosie_config_load(&cfg, tmp, NULL, NULL);
    rosie_fs_unlink(tmp);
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
    ASSERT_EQ_INT(cfg.remote_codec, ROSIE_NET_CODEC_OPUS);
    ASSERT_TRUE(cfg.remote_auto_fallback);
    rosie_config_clear(&cfg);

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
        .codec = VWP_CODEC_OPUS, .cleanup_mode = ROSIE_CLEANUP_POLISHED,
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

    VwpPreviewWord pw[2] = { { .loudness = 40, .text = "hello" }, { .loudness = 230, .text = "ROSIE" } };
    ASSERT_TRUE(vwp_encode_preview(&buf, 9, 1, pw, 2));
    ASSERT_TRUE(vwp_decode_header(buf.data, buf.len, &hdr));
    VwpPreviewMsg pm;
    ASSERT_TRUE(vwp_decode_preview(buf.data + VWP_HDR_SIZE, buf.len - VWP_HDR_SIZE, &pm));
    ASSERT_EQ_INT(pm.committed_words, 1);
    ASSERT_EQ_INT(pm.word_count, 2);
    ASSERT_EQ_INT(pm.words[1].loudness, 230);
    ASSERT_STR_EQ(pm.words[1].text, "ROSIE");
    vwp_preview_clear(&pm);

    VwpFinalMsg fm_in = {
        .action = ROSIE_PIPE_DELIVER, .auto_submit = true, .desktop_delivered = true,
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
    ASSERT_TRUE(rosie_remote_parse_pair_uri(
        "rosie://192.168.1.42:7878?t=tok999&fp=0123456789abcdef",
        host, sizeof(host), &port, tok, sizeof(tok), pin, sizeof(pin)
    ));
    ASSERT_STR_EQ(host, "192.168.1.42");
    ASSERT_EQ_INT(port, 7878);
    ASSERT_STR_EQ(tok, "tok999");
    ASSERT_STR_EQ(pin, "0123456789abcdef");

    /* 4. Audio codecs: PCM16 lossless + Opus (libopus) 20 ms 16 kHz voice frame round-trip */
    float pcm_in[ROSIE_NET_FRAME_SAMPLES];
    float pcm_out[ROSIE_NET_FRAME_SAMPLES];
    uint8_t pkt[ROSIE_NET_MAX_PACKET_BYTES];
    for (int i = 0; i < ROSIE_NET_FRAME_SAMPLES; i++) {
        pcm_in[i] = 0.45f * sinf(2.0f * 3.14159265f * 440.0f * (float)i / 16000.0f);
    }

    RosieAudioEncoder *p_enc = rosie_audio_enc_create(VWP_CODEC_PCM16, 16000);
    RosieAudioDecoder *p_dec = rosie_audio_dec_create(VWP_CODEC_PCM16, 16000);
    ASSERT_TRUE(p_enc && p_dec);
    int pn = rosie_audio_enc_frame(p_enc, pcm_in, ROSIE_NET_FRAME_SAMPLES, pkt, sizeof(pkt));
    ASSERT_EQ_INT(pn, ROSIE_NET_FRAME_SAMPLES * 2);
    int dn = rosie_audio_dec_frame(p_dec, pkt, (size_t)pn, pcm_out, ROSIE_NET_FRAME_SAMPLES);
    ASSERT_EQ_INT(dn, ROSIE_NET_FRAME_SAMPLES);
    ASSERT_NEAR(pcm_out[50], pcm_in[50], 0.0005);
    rosie_audio_enc_destroy(p_enc);
    rosie_audio_dec_destroy(p_dec);

    if (rosie_codec_has_opus()) {
        ASSERT_EQ_INT(rosie_codec_negotiate(ROSIE_NET_CODEC_AUTO, "192.168.1.5", VWP_CAP_PCM16 | VWP_CAP_OPUS),
                      VWP_CODEC_PCM16);
        ASSERT_EQ_INT(rosie_codec_negotiate(ROSIE_NET_CODEC_AUTO, "desktop.ts.net", VWP_CAP_PCM16 | VWP_CAP_OPUS),
                      VWP_CODEC_OPUS);

        RosieAudioEncoder *o_enc = rosie_audio_enc_create(VWP_CODEC_OPUS, 16000);
        RosieAudioDecoder *o_dec = rosie_audio_dec_create(VWP_CODEC_OPUS, 16000);
        ASSERT_TRUE(o_enc && o_dec);
        /* Encode 3 consecutive frames so Opus settles, verify tiny packet & valid PCM decode */
        int on = 0, od = 0;
        for (int f = 0; f < 3; f++) {
            on = rosie_audio_enc_frame(o_enc, pcm_in, ROSIE_NET_FRAME_SAMPLES, pkt, sizeof(pkt));
            ASSERT_TRUE(on > 0 && on < 200);
            od = rosie_audio_dec_frame(o_dec, pkt, (size_t)on, pcm_out, ROSIE_NET_FRAME_SAMPLES);
            ASSERT_EQ_INT(od, ROSIE_NET_FRAME_SAMPLES);
        }
        double energy = 0.0;
        for (int i = 0; i < ROSIE_NET_FRAME_SAMPLES; i++) energy += (double)pcm_out[i] * (double)pcm_out[i];
        ASSERT_TRUE(energy > 1.0); /* real decoded 440 Hz tone, not silence */
        rosie_audio_enc_destroy(o_enc);
        rosie_audio_dec_destroy(o_dec);
    }
    return true;
}

static bool test_core_ws_framing(void) {
    /* Official RFC 6455 §1.3 Sec-WebSocket-Accept vector */
    char accept[64] = "";
    ASSERT_TRUE(rosie_ws_compute_accept("dGhlIHNhbXBsZSBub25jZQ==", accept, sizeof(accept)));
    ASSERT_STR_EQ(accept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");

    /* Client-masked binary frame -> Server reader unmasks identically (even fed byte-by-byte!) */
    const uint8_t payload[10] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
    uint8_t wire[64];
    size_t n = rosie_ws_encode_frame(wire, sizeof(wire), ROSIE_WS_OP_BINARY, true, payload, sizeof(payload));
    ASSERT_EQ_INT(n, 2 + 4 + 10);

    RosieWsReader r;
    rosie_ws_reader_init(&r, true);
    for (size_t i = 0; i < n - 1; i++) {
        ASSERT_TRUE(rosie_ws_reader_push(&r, &wire[i], 1));
        ASSERT_EQ_INT(rosie_ws_reader_next(&r), ROSIE_WS_MSG_NONE);
    }
    ASSERT_TRUE(rosie_ws_reader_push(&r, &wire[n - 1], 1));
    ASSERT_EQ_INT(rosie_ws_reader_next(&r), ROSIE_WS_MSG_BINARY);
    ASSERT_EQ_INT(r.msg_len, sizeof(payload));
    ASSERT_TRUE(memcmp(r.msg_buf, payload, sizeof(payload)) == 0);
    rosie_ws_reader_clear(&r);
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

static void e2e_get_cfg(RosieConfig *out_cfg, void *ud) {
    (void)ud;
    rosie_config_load(out_cfg, NULL, NULL, NULL);
    out_cfg->commands_enabled       = true;
    out_cfg->commands_trailing_send = true;
    out_cfg->asr_trailing_space     = true;
    out_cfg->cleanup_mode           = ROSIE_CLEANUP_POLISHED;
}

static char *e2e_mock_asr(
    const RosieConfig *cfg, const float *pcm, size_t n_samples,
    const char *lang, const char *app_profile, bool is_edit, int max_tokens,
    const atomic_bool *cancel, RosiePipelineStreamCb on_partial, void *cb_ud, void *ud
) {
    (void)cfg; (void)pcm; (void)lang; (void)app_profile; (void)is_edit; (void)max_tokens; (void)cancel;
    NetE2EState *st = (NetE2EState *)ud;
    if (n_samples == 0) return NULL;
    if (on_partial) on_partial("partial...", cb_ud);
    return rosie_strdup(st->next_transcript);
}

static void e2e_get_hist(char *ram_out, size_t rcap, char *disk_out, size_t dcap, void *ud) {
    NetE2EState *st = (NetE2EState *)ud;
    rosie_strlcpy(ram_out, st->ram_hist, rcap);
    if (dcap > 0) disk_out[0] = '\0';
}

static void e2e_get_lang(char *out, size_t cap, void *ud) {
    NetE2EState *st = (NetE2EState *)ud;
    rosie_strlcpy(out, st->active_lang, cap);
}

static void e2e_set_lang(const char *lang, void *ud) {
    NetE2EState *st = (NetE2EState *)ud;
    rosie_strlcpy(st->active_lang, lang, sizeof(st->active_lang));
}

static void e2e_on_stage(const VwpStageMsg *sm, void *ud) {
    (void)sm;
    ((NetE2EState *)ud)->stage_count++;
}

static void e2e_on_final(const VwpFinalMsg *fm, void *ud) {
    NetE2EState *st = (NetE2EState *)ud;
    st->final_auto_submit = fm->auto_submit;
    rosie_strlcpy(st->final_text, fm->final_text ? fm->final_text : "", sizeof(st->final_text));
    rosie_strlcpy(st->final_tag, fm->history_tag, sizeof(st->final_tag));
    st->got_final = true;
}

static void e2e_on_lang(const char *lang, void *ud) {
    NetE2EState *st = (NetE2EState *)ud;
    rosie_strlcpy(st->synced_lang, lang, sizeof(st->synced_lang));
    st->got_lang = true;
}

static void e2e_on_hist(const VwpHistDataMsg *hd, void *ud) {
    NetE2EState *st = (NetE2EState *)ud;
    st->hist_count = hd->count;
    for (uint16_t i = 0; i < hd->count; i++) {
        if (!hd->items[i].text) continue;
        if (rosie_str_eq(hd->items[i].text, "Hello from remote phone")) st->hist_has_phone = true;
        if (rosie_str_eq(hd->items[i].text, "Rewritten selection."))    st->hist_has_edit  = true;
    }
    st->got_hist = true;
}

static bool test_core_tls13_server_client_e2e(void) {
    if (!rosie_tls_available()) return true; /* skip cleanly if compiled without mbedTLS */

    char *rt = rosie_user_runtime_dir();
    char *cert_dir = rosie_fs_join(rt, "rosie-core-test-tls-certs");
    char *hist_ram = rosie_fs_join(rt, "rosie-core-test-net-hist.jsonl");
    free(rt);
    rosie_fs_unlink(hist_ram);

    NetE2EState st;
    memset(&st, 0, sizeof(st));
    rosie_strlcpy(st.ram_hist, hist_ram, sizeof(st.ram_hist));
    rosie_strlcpy(st.active_lang, "en", sizeof(st.active_lang));
    rosie_strlcpy(st.next_transcript, "Hello from remote phone send it", sizeof(st.next_transcript));

    char token[65] = "";
    ASSERT_TRUE(rosie_tls_generate_token(token));

    static const RosiePipelineLlmOps kMockLlm = {
        .cleanup   = mock_llm_cleanup,
        .transform = mock_llm_transform,
    };
    RosieServerHooks hooks = {
        .get_config        = e2e_get_cfg,
        .transcribe_audio  = e2e_mock_asr,
        .llm_ops           = &kMockLlm,
        .get_history_paths = e2e_get_hist,
        .get_active_lang   = e2e_get_lang,
        .set_active_lang   = e2e_set_lang,
        .cert_dir_override = cert_dir,
        .userdata          = &st,
    };

    RosieServer *srv = rosie_server_start("127.0.0.1", 0, token, &hooks);
    ASSERT_TRUE(srv != NULL);

    RosieServerStatus sst;
    rosie_server_get_status(srv, &sst);
    ASSERT_TRUE(sst.running && sst.port > 0 && strlen(sst.cert_fingerprint) == 64);

    /* 1. Negative security test: wrong SHA-256 cert pin MUST be rejected! */
    RosieRemoteParams bad_pin_p;
    memset(&bad_pin_p, 0, sizeof(bad_pin_p));
    rosie_strlcpy(bad_pin_p.host, "127.0.0.1", sizeof(bad_pin_p.host));
    bad_pin_p.port = sst.port;
    rosie_strlcpy(bad_pin_p.token, token, sizeof(bad_pin_p.token));
    rosie_strlcpy(bad_pin_p.cert_pin,
                  "0000000000000000000000000000000000000000000000000000000000000000",
                  sizeof(bad_pin_p.cert_pin));
    RosieRemoteClient *bad_pin_cli = rosie_remote_create(&bad_pin_p, NULL);
    ASSERT_TRUE(bad_pin_cli != NULL);
    ASSERT_TRUE(!rosie_remote_wait_ready(bad_pin_cli, 400));
    rosie_remote_destroy(bad_pin_cli);

    /* 2. Negative security test: wrong auth token MUST be rejected! */
    RosieRemoteParams bad_tok_p = bad_pin_p;
    rosie_strlcpy(bad_tok_p.cert_pin, sst.cert_fingerprint, sizeof(bad_tok_p.cert_pin));
    rosie_strlcpy(bad_tok_p.token, "wrong_token", sizeof(bad_tok_p.token));
    RosieRemoteClient *bad_tok_cli = rosie_remote_create(&bad_tok_p, NULL);
    ASSERT_TRUE(bad_tok_cli != NULL);
    ASSERT_TRUE(!rosie_remote_wait_ready(bad_tok_cli, 400));
    rosie_remote_destroy(bad_tok_cli);

    /* 3. Authenticated TLS 1.3 client with exact cert pin + Opus (if available) */
    RosieRemoteParams p;
    memset(&p, 0, sizeof(p));
    rosie_strlcpy(p.host, "127.0.0.1", sizeof(p.host));
    p.port = sst.port;
    rosie_strlcpy(p.token, token, sizeof(p.token));
    rosie_strlcpy(p.cert_pin, sst.cert_fingerprint, sizeof(p.cert_pin));
    rosie_strlcpy(p.device_name, "test-client", sizeof(p.device_name));
    p.codec_pref = rosie_codec_has_opus() ? ROSIE_NET_CODEC_OPUS : ROSIE_NET_CODEC_PCM16;

    RosieRemoteCallbacks cbs = {
        .on_stage     = e2e_on_stage,
        .on_final     = e2e_on_final,
        .on_lang_sync = e2e_on_lang,
        .on_history   = e2e_on_hist,
        .userdata     = &st,
    };
    RosieRemoteClient *cli = rosie_remote_create(&p, &cbs);
    ASSERT_TRUE(cli != NULL);
    ASSERT_TRUE(rosie_remote_wait_ready(cli, 3000));

    RosieRemoteStatus rst;
    rosie_remote_get_status(cli, &rst);
    ASSERT_TRUE(rst.authenticated);
    ASSERT_STR_EQ(rst.tls_version, "TLSv1.3");

    /* 4. Live audio dictation with trailing "send it" -> instant auto_submit! */
    float voice[4800]; /* 300 ms 440 Hz tone */
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(voice); i++) {
        voice[i] = 0.35f * sinf(2.0f * 3.14159265f * 440.0f * (float)i / 16000.0f);
    }
    RosieRemoteSessionOpts sopts = {
        .cleanup_mode = ROSIE_CLEANUP_MINIMAL, .preview_enabled = false,
        .commands_enabled = true, .trailing_space = true, .trailing_send = true,
        .lang = "en", .app_profile = "chat",
    };
    ASSERT_TRUE(rosie_remote_start_session(cli, &sopts) > 0);
    ASSERT_TRUE(rosie_remote_feed_pcm(cli, voice, ROSIE_ARRAY_LEN(voice)));
    ASSERT_TRUE(rosie_remote_stop_session(cli, false, false));

    for (int i = 0; i < 150 && !st.got_final; i++) rosie_sleep_ms(10);
    ASSERT_TRUE(st.got_final);
    ASSERT_TRUE(st.final_auto_submit);
    ASSERT_STR_EQ(st.final_text, "Hello from remote phone");

    /* 5. Remote Voice Edit over TLS 1.3 */
    st.got_final = false;
    rosie_strlcpy(st.next_transcript, "make it formal", sizeof(st.next_transcript));
    RosieRemoteSessionOpts eopts = sopts;
    eopts.edit_selection = "hey bro";
    ASSERT_TRUE(rosie_remote_start_session(cli, &eopts) > 0);
    ASSERT_TRUE(rosie_remote_feed_pcm(cli, voice, ROSIE_ARRAY_LEN(voice)));
    ASSERT_TRUE(rosie_remote_stop_session(cli, false, false));
    for (int i = 0; i < 150 && !st.got_final; i++) rosie_sleep_ms(10);
    ASSERT_TRUE(st.got_final);
    ASSERT_STR_EQ(st.final_tag, "edit");
    ASSERT_STR_EQ(st.final_text, "Rewritten selection.");

    /* 6. Remote Language Toggle & Sync */
    ASSERT_TRUE(rosie_remote_lang_op(cli, VWP_LANG_TOGGLE, ""));
    for (int i = 0; i < 100 && !st.got_lang; i++) rosie_sleep_ms(10);
    ASSERT_TRUE(st.got_lang);
    ASSERT_STR_EQ(st.synced_lang, "tr");
    ASSERT_STR_EQ(st.active_lang, "tr");

    /* 7. Remote History Delta Sync */
    ASSERT_TRUE(rosie_remote_request_history(cli, 0, 10));
    for (int i = 0; i < 100 && !st.got_hist; i++) rosie_sleep_ms(10);
    ASSERT_TRUE(st.got_hist && st.hist_count >= 2);
    ASSERT_TRUE(st.hist_has_phone && st.hist_has_edit);

    rosie_remote_destroy(cli);
    rosie_server_stop(srv);
    rosie_fs_unlink(hist_ram);
    free(hist_ram);
    free(cert_dir);
    return true;
}

static bool verify_qr_structure(const RosieQr *qr) {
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
                if (rosie_qr_get(qr, fx[f] + dx, fy[f] + dy) != expect) return false;
            }
        }
    }
    /* 2. Timing patterns */
    for (int i = 8; i < sz - 8; i++) {
        bool expect = ((i % 2) == 0);
        if (rosie_qr_get(qr, 6, i) != expect) return false;
        if (rosie_qr_get(qr, i, 6) != expect) return false;
    }
    /* 3. Mandatory dark module */
    if (!rosie_qr_get(qr, 8, sz - 8)) return false;

    /* 4. Both copies of 15-bit BCH format info must match & have valid EC-L BCH */
    uint32_t fmt1 = 0, fmt2 = 0;
    for (int i = 0; i <= 5; i++) if (rosie_qr_get(qr, 8, i)) fmt1 |= (1u << i);
    if (rosie_qr_get(qr, 8, 7)) fmt1 |= (1u << 6);
    if (rosie_qr_get(qr, 8, 8)) fmt1 |= (1u << 7);
    if (rosie_qr_get(qr, 7, 8)) fmt1 |= (1u << 8);
    for (int i = 9; i < 15; i++) if (rosie_qr_get(qr, 14 - i, 8)) fmt1 |= (1u << i);

    for (int i = 0; i < 8; i++)  if (rosie_qr_get(qr, sz - 1 - i, 8)) fmt2 |= (1u << i);
    for (int i = 8; i < 15; i++) if (rosie_qr_get(qr, 8, sz - 15 + i)) fmt2 |= (1u << i);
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
            if (rosie_qr_get(qr, a, b)) v1 |= (1u << i);
            if (rosie_qr_get(qr, b, a)) v2 |= (1u << i);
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
    RosieQr qr;
    /* Version 1 short payload */
    ASSERT_TRUE(rosie_qr_encode_str("hello rosie", &qr));
    ASSERT_EQ_INT(qr.version, 1);
    ASSERT_EQ_INT(qr.size, 21);
    ASSERT_TRUE(verify_qr_structure(&qr));

    /* Realistic full 161-byte rosie:// pairing URI (Version 8-L) */
    const char *uri =
        "rosie://192.168.1.110:7878"
        "?t=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
        "&fp=fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";
    ASSERT_TRUE(rosie_qr_encode_str(uri, &qr));
    ASSERT_TRUE(qr.version >= 7 && qr.version <= 9);
    ASSERT_TRUE(verify_qr_structure(&qr));

    /* Long 260-byte Tailscale hostname URI (Version 10..12-L, 16-bit byte length header) */
    char long_uri[270];
    memset(long_uri, 'a', 260);
    long_uri[260] = '\0';
    memcpy(long_uri, "rosie://workstation.tail12345.ts.net:7878?t=", 44);
    ASSERT_TRUE(rosie_qr_encode_str(long_uri, &qr));
    ASSERT_TRUE(qr.version >= 10 && qr.version <= 12);
    ASSERT_TRUE(verify_qr_structure(&qr));

    /* UTF-8 terminal art renderer */
    char *art = rosie_qr_render_utf8(&qr, 2);
    ASSERT_TRUE(art != NULL && strlen(art) > 500);
    free(art);

    /* Boundary rejections: empty or >367 bytes */
    ASSERT_TRUE(!rosie_qr_encode_str("", &qr));
    uint8_t huge[400];
    memset(huge, 'x', sizeof(huge));
    ASSERT_TRUE(!rosie_qr_encode(huge, sizeof(huge), &qr));
    return true;
}

static bool test_core_pairing_probe_and_rotation(void) {
    /* 1. URI builder + parser edge cases (quoted clipboard, whitespace, invalid ports) */
    char uri[256], host[64], tok[128], pin[65];
    int port = 0;
    ASSERT_TRUE(rosie_remote_build_pair_uri("10.0.0.5", 8443, "tok_abc", "aabbcc", uri, sizeof(uri)));
    ASSERT_STR_EQ(uri, "rosie://10.0.0.5:8443?t=tok_abc&fp=aabbcc");

    char quoted[300];
    snprintf(quoted, sizeof(quoted), "  \"%s\"\r\n ", uri);
    ASSERT_TRUE(rosie_remote_parse_pair_uri(quoted, host, sizeof(host), &port, tok, sizeof(tok), pin, sizeof(pin)));
    ASSERT_STR_EQ(host, "10.0.0.5");
    ASSERT_EQ_INT(port, 8443);
    ASSERT_STR_EQ(tok, "tok_abc");
    ASSERT_STR_EQ(pin, "aabbcc");

    ASSERT_TRUE(!rosie_remote_parse_pair_uri("http://10.0.0.5:8443?t=x", host, sizeof(host), &port, tok, sizeof(tok), pin, sizeof(pin)));
    ASSERT_TRUE(!rosie_remote_parse_pair_uri("rosie://10.0.0.5:99999?t=x", host, sizeof(host), &port, tok, sizeof(tok), pin, sizeof(pin)));
    ASSERT_TRUE(!rosie_remote_parse_pair_uri("rosie://10.0.0.5:0?t=x", host, sizeof(host), &port, tok, sizeof(tok), pin, sizeof(pin)));
    ASSERT_TRUE(!rosie_remote_parse_pair_uri("rosie://10.0.0.5:7878?fp=onlypin", host, sizeof(host), &port, tok, sizeof(tok), pin, sizeof(pin)));

    /* 1b. Pair host auto-selection: explicit public_host > Tailscale 100.64.0.0/10 > LAN */
    char pair_host[128] = "";
    rosie_net_best_pair_host("  rosie.example.ts.net  ", true, pair_host, sizeof(pair_host));
    ASSERT_STR_EQ(pair_host, "rosie.example.ts.net");
    rosie_net_best_pair_host("100.88.1.2", false, pair_host, sizeof(pair_host));
    ASSERT_STR_EQ(pair_host, "100.88.1.2");

    char ts_ip[64] = "";
    bool has_ts = rosie_net_tailscale_ipv4(ts_ip, sizeof(ts_ip));
    if (has_ts) {
        ASSERT_TRUE(strncmp(ts_ip, "100.", 4) == 0);
        rosie_net_best_pair_host("", true, pair_host, sizeof(pair_host));
        ASSERT_STR_EQ(pair_host, ts_ip);
    }
    rosie_net_best_pair_host("", false, pair_host, sizeof(pair_host));
    ASSERT_TRUE(pair_host[0] != '\0');

    if (!rosie_tls_available()) return true;

    /* 2. Cert persistence: calling ensure_server_cert twice returns IDENTICAL SHA-256 pin */
    char *rt = rosie_user_runtime_dir();
    char *cdir = rosie_fs_join(rt, "rosie-core-test-probe-certs");
    free(rt);
    char cp1[512], kp1[512], fp1[65], fp2[65];
    ASSERT_TRUE(rosie_tls_ensure_server_cert(cdir, cp1, sizeof(cp1), kp1, sizeof(kp1), fp1));
    ASSERT_TRUE(rosie_tls_ensure_server_cert(cdir, cp1, sizeof(cp1), kp1, sizeof(kp1), fp2));
    ASSERT_STR_EQ(fp1, fp2);

    /* 3. Live rosie_remote_probe() + hot token rotation without server restart */
    char tok1[65], tok2[65];
    ASSERT_TRUE(rosie_tls_generate_token(tok1));
    ASSERT_TRUE(rosie_tls_generate_token(tok2));

    RosieServerHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    hooks.get_config        = e2e_get_cfg;
    hooks.cert_dir_override = cdir;

    RosieServer *srv = rosie_server_start("127.0.0.1", 0, tok1, &hooks);
    ASSERT_TRUE(srv != NULL);
    RosieServerStatus sst;
    rosie_server_get_status(srv, &sst);

    RosieRemoteParams p;
    memset(&p, 0, sizeof(p));
    rosie_strlcpy(p.host, "127.0.0.1", sizeof(p.host));
    p.port = sst.port;
    rosie_strlcpy(p.token, tok1, sizeof(p.token));
    rosie_strlcpy(p.cert_pin, sst.cert_fingerprint, sizeof(p.cert_pin));

    RosieRemoteProbeResult pr;
    ASSERT_TRUE(rosie_remote_probe(&p, 2500, &pr));
    ASSERT_TRUE(pr.ok && pr.rtt_ms >= 0.0);
    ASSERT_STR_EQ(pr.tls_version, "TLSv1.3");
    ASSERT_STR_EQ(pr.server_model, "gemma4:e4b");

    /* Wrong pin fails closed */
    RosieRemoteParams bad_p = p;
    rosie_strlcpy(bad_p.cert_pin, "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", sizeof(bad_p.cert_pin));
    ASSERT_TRUE(!rosie_remote_probe(&bad_p, 1500, &pr));
    ASSERT_TRUE(!pr.ok && strstr(pr.error, "pin") != NULL);

    /* Hot-rotate token -> old token rejected, new token accepted immediately! */
    rosie_server_set_token(srv, tok2);
    ASSERT_TRUE(!rosie_remote_probe(&p, 1500, &pr));
    ASSERT_TRUE(!pr.ok);

    rosie_strlcpy(p.token, tok2, sizeof(p.token));
    ASSERT_TRUE(rosie_remote_probe(&p, 2500, &pr));
    ASSERT_TRUE(pr.ok);

    rosie_server_stop(srv);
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
    const RosieConfig *cfg, const float *pcm, size_t n_samples,
    const char *lang, const char *app_profile, bool is_edit, int max_tokens,
    const atomic_bool *cancel, RosiePipelineStreamCb on_partial, void *cb_ud, void *ud
) {
    (void)cfg; (void)pcm; (void)n_samples; (void)app_profile; (void)is_edit;
    (void)max_tokens; (void)cancel; (void)on_partial; (void)cb_ud; (void)ud;
    if (rosie_str_ieq(lang, "tr")) return rosie_strdup("merhaba rosie");
    return rosie_strdup("hello from desktop");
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
    rosie_strlcpy(ms->c1_text, fm->final_text ? fm->final_text : "", sizeof(ms->c1_text));
    atomic_store(&ms->c1_done, true);
}

static void mc_on_final_2(const VwpFinalMsg *fm, void *ud) {
    MultiClientState *ms = (MultiClientState *)ud;
    rosie_strlcpy(ms->c2_text, fm->final_text ? fm->final_text : "", sizeof(ms->c2_text));
    atomic_store(&ms->c2_done, true);
}

static bool test_core_net_multi_client_preview_and_game_pause(void) {
    if (!rosie_tls_available()) return true;

    char *rt = rosie_user_runtime_dir();
    char *cdir = rosie_fs_join(rt, "rosie-core-test-mc-certs");
    free(rt);

    MultiClientState ms;
    memset(&ms, 0, sizeof(ms));

    char tok[65];
    ASSERT_TRUE(rosie_tls_generate_token(tok));

    static const RosiePipelineLlmOps kMockLlm = {
        .cleanup   = mock_llm_cleanup,
        .transform = mock_llm_transform,
    };
    RosieServerHooks hooks = {
        .get_config          = e2e_get_cfg,
        .transcribe_audio    = mc_mock_asr,
        .llm_ops             = &kMockLlm,
        .is_game_mode_active = mc_is_game_mode,
        .cert_dir_override   = cdir,
        .userdata            = &ms,
    };
    RosieServer *srv = rosie_server_start("127.0.0.1", 0, tok, &hooks);
    ASSERT_TRUE(srv != NULL);
    RosieServerStatus sst;
    rosie_server_get_status(srv, &sst);

    RosieRemoteParams p1;
    memset(&p1, 0, sizeof(p1));
    rosie_strlcpy(p1.host, "127.0.0.1", sizeof(p1.host));
    p1.port = sst.port;
    rosie_strlcpy(p1.token, tok, sizeof(p1.token));
    rosie_strlcpy(p1.cert_pin, sst.cert_fingerprint, sizeof(p1.cert_pin));
    rosie_strlcpy(p1.device_name, "phone-1", sizeof(p1.device_name));
    p1.codec_pref = ROSIE_NET_CODEC_PCM16;

    RosieRemoteParams p2 = p1;
    rosie_strlcpy(p2.device_name, "laptop-2", sizeof(p2.device_name));
    p2.codec_pref = rosie_codec_has_opus() ? ROSIE_NET_CODEC_OPUS : ROSIE_NET_CODEC_PCM16;

    RosieRemoteCallbacks cb1 = { .on_preview = mc_on_preview, .on_final = mc_on_final_1, .on_error = mc_on_error, .userdata = &ms };
    RosieRemoteCallbacks cb2 = { .on_final = mc_on_final_2, .userdata = &ms };

    RosieRemoteClient *c1 = rosie_remote_create(&p1, &cb1);
    RosieRemoteClient *c2 = rosie_remote_create(&p2, &cb2);
    ASSERT_TRUE(c1 && c2);
    ASSERT_TRUE(rosie_remote_wait_ready(c1, 3000));
    ASSERT_TRUE(rosie_remote_wait_ready(c2, 3000));

    rosie_server_get_status(srv, &sst);
    ASSERT_EQ_INT(sst.connected_clients, 2);

    /* Stream 0.9s audio simultaneously from BOTH clients with independent per-session lang overrides! */
    float voice[14400];
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(voice); i++) {
        voice[i] = 0.30f * sinf(2.0f * 3.14159265f * 440.0f * (float)i / 16000.0f);
    }
    RosieRemoteSessionOpts o1 = { .cleanup_mode = ROSIE_CLEANUP_MINIMAL, .preview_enabled = true, .lang = "en", .app_profile = "chat" };
    RosieRemoteSessionOpts o2 = { .cleanup_mode = ROSIE_CLEANUP_MINIMAL, .preview_enabled = false, .lang = "tr", .app_profile = "prose" };

    ASSERT_TRUE(rosie_remote_start_session(c1, &o1) > 0);
    ASSERT_TRUE(rosie_remote_start_session(c2, &o2) > 0);
    ASSERT_TRUE(rosie_remote_feed_pcm(c1, voice, ROSIE_ARRAY_LEN(voice)));
    ASSERT_TRUE(rosie_remote_feed_pcm(c2, voice, ROSIE_ARRAY_LEN(voice)));
    ASSERT_TRUE(rosie_remote_stop_session(c1, false, false));
    ASSERT_TRUE(rosie_remote_stop_session(c2, false, false));

    for (int i = 0; i < 200 && (!atomic_load(&ms.c1_done) || !atomic_load(&ms.c2_done)); i++) {
        rosie_sleep_ms(10);
    }
    ASSERT_TRUE(atomic_load(&ms.c1_done) && atomic_load(&ms.c2_done));
    ASSERT_STR_EQ(ms.c1_text, "hello from desktop");
    ASSERT_STR_EQ(ms.c2_text, "merhaba rosie");

    /* Cancel mid-session must succeed cleanly */
    ASSERT_TRUE(rosie_remote_start_session(c1, &o1) > 0);
    ASSERT_TRUE(rosie_remote_feed_pcm(c1, voice, 1600));
    ASSERT_TRUE(rosie_remote_cancel_session(c1));

    /* Game Mode pause: server returns VWP_AUTH_GAME_PAUSED error cleanly! */
    ms.game_mode_active = true;
    atomic_store(&ms.error_code, 0);
    ASSERT_TRUE(rosie_remote_start_session(c1, &o1) > 0);
    ASSERT_TRUE(rosie_remote_feed_pcm(c1, voice, 3200));
    ASSERT_TRUE(rosie_remote_stop_session(c1, false, false));
    for (int i = 0; i < 150 && atomic_load(&ms.error_code) == 0; i++) rosie_sleep_ms(10);
    ASSERT_EQ_INT(atomic_load(&ms.error_code), VWP_AUTH_GAME_PAUSED);

    rosie_remote_destroy(c1);
    rosie_remote_destroy(c2);
    rosie_server_stop(srv);
    free(cdir);
    return true;
}

static bool test_core_mascot_rig(void) {
    RosieMascotEngine eng;
    rosie_mascot_init(&eng, 0);

    RosieMascotInput inp = {
        .state = ROSIE_MASCOT_LISTENING,
        .voice_level = 0.85,
        .voice_peak = 0.90,
        .band_energy = { 0.8, 0.6, 0.9, 0.5, 0.7 },
    };
    RosieMascotPose pose;
    for (int f = 0; f < 60; f++) rosie_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);
    ASSERT_TRUE(pose.bloom_open > 0.80);
    ASSERT_TRUE(pose.petals[0].alpha > 0.90);
    ASSERT_TRUE(pose.petals[0].glyph_mode < 0.10);

    rosie_mascot_jiggle_kick(&eng, 1.0);
    rosie_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);

    inp.state = ROSIE_MASCOT_POLISHING;
    for (int f = 0; f < 60; f++) rosie_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);
    ASSERT_TRUE(pose.polish_morph > 0.80);

    inp.state = ROSIE_MASCOT_EDITING;
    inp.voice_level = 0.0;
    inp.voice_peak  = 0.0;
    for (int f = 0; f < 60; f++) rosie_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);
    ASSERT_TRUE(pose.edit_morph > 0.80);
    ASSERT_EQ_INT(pose.mood, ROSIE_MOOD_EDIT);

    inp.state = ROSIE_MASCOT_PAUSED;
    for (int f = 0; f < 60; f++) rosie_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);
    ASSERT_TRUE(pose.pause_morph > 0.80);
    ASSERT_TRUE(pose.petals[0].glyph_mode > 0.85);
    ASSERT_TRUE(pose.petals[2].alpha < 0.15);

    inp.state = ROSIE_MASCOT_SENT;
    for (int f = 0; f < 60; f++) rosie_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);
    ASSERT_TRUE(pose.sent_morph > 0.80);
    ASSERT_TRUE(pose.petals[0].glyph_mode > 0.85);
    ASSERT_TRUE(pose.petals[1].glyph_mode > 0.85);

    inp.state = ROSIE_MASCOT_CANCELLED;
    for (int f = 0; f < 60; f++) rosie_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);
    ASSERT_TRUE(pose.cancel_morph > 0.80);

    inp.state = ROSIE_MASCOT_ALERT;
    for (int f = 0; f < 60; f++) rosie_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);
    ASSERT_TRUE(pose.alert_morph > 0.80);
    ASSERT_TRUE(rosie_mascot_mood_name(pose.mood) != NULL);

    /* Autonomous idle mood progression + wake trigger */
    inp.state = ROSIE_MASCOT_IDLE;
    rosie_mascot_trigger_wake(&eng);
    rosie_mascot_step(&eng, &inp, 1.0 / 60.0, &pose);
    ASSERT_EQ_INT(pose.mood, ROSIE_MOOD_WAKE_PERK);

    /* Zero white-flash direct color interpolation across Crimson -> Sage -> Gold -> Amber! */
    rosie_mascot_init(&eng, 42);
    RosieMascotInput cin = { .state = ROSIE_MASCOT_LISTENING, .voice_level = 0.35 };
    for (int f = 0; f < 30; f++) rosie_mascot_step(&eng, &cin, 1.0 / 60.0, &pose);
    ASSERT_NEAR(pose.color_w[ROSIE_MPAL_ROSE], 1.0, 0.01);

    cin.state = ROSIE_MASCOT_SENT;
    for (int f = 0; f < 45; f++) {
        rosie_mascot_step(&eng, &cin, 1.0 / 60.0, &pose);
        double wsum = 0.0;
        for (int c = 0; c < ROSIE_MPAL_COUNT; c++) wsum += pose.color_w[c];
        ASSERT_NEAR(wsum, 1.0, 1e-6);
        /* Chalk (white) weight MUST remain 0.0 throughout Crimson -> Sage! */
        ASSERT_TRUE(pose.color_w[ROSIE_MPAL_CHALK] < 1e-6);
        ASSERT_TRUE(pose.accent_rgb[0] <= 0.90 && pose.accent_rgb[1] <= 0.80 && pose.accent_rgb[2] <= 0.64);
    }
    ASSERT_NEAR(pose.color_w[ROSIE_MPAL_SAGE], 1.0, 0.02);

    cin.state = ROSIE_MASCOT_EDITING;
    for (int f = 0; f < 45; f++) {
        rosie_mascot_step(&eng, &cin, 1.0 / 60.0, &pose);
        ASSERT_TRUE(pose.color_w[ROSIE_MPAL_CHALK] < 1e-6);
    }
    ASSERT_NEAR(pose.color_w[ROSIE_MPAL_GOLD], 1.0, 0.02);

    /* Real 5-band Goertzel vocal spectral analyzer: 190 Hz hum vs 3700 Hz sibilant */
    float pcm_low[512], pcm_high[512];
    for (size_t i = 0; i < 512; i++) {
        pcm_low[i]  = 0.15f * sinf(2.0f * 3.14159265f * 190.0f  * (float)i / 16000.0f);
        pcm_high[i] = 0.15f * sinf(2.0f * 3.14159265f * 3700.0f * (float)i / 16000.0f);
    }
    RosieMascotAudioFrame af_low, af_high;
    rosie_mascot_analyze_pcm(pcm_low,  512, 16000, 1.0, &af_low);
    rosie_mascot_analyze_pcm(pcm_high, 512, 16000, 1.0, &af_high);
    ASSERT_TRUE(af_low.band_energy[0]  > af_low.band_energy[4]  * 3.0);
    ASSERT_TRUE(af_high.band_energy[4] > af_high.band_energy[0] * 3.0);
    ASSERT_TRUE(af_high.voice_brightness > af_low.voice_brightness + 0.4);

    /* Over-engineered Listening sub-moods: Whisper -> Conversational -> Flowing Cadence -> Surge -> Waiting */
    rosie_mascot_init(&eng, 99);
    RosieMascotInput lin = { .state = ROSIE_MASCOT_LISTENING, .voice_level = 0.10, .voice_peak = 0.14 };
    for (int f = 0; f < 20; f++) rosie_mascot_step(&eng, &lin, 1.0 / 60.0, &pose);
    ASSERT_EQ_INT(pose.mood, ROSIE_MOOD_WHISPER);

    /* Rapid syllable bursts (~5.5 Hz) trigger ROSIE_MOOD_RAPID + travelling wave */
    for (int f = 0; f < 75; f++) {
        double t = (double)f / 60.0;
        double burst = (fmod(t, 0.18) < 0.05) ? 1.0 : 0.0;
        lin.voice_level      = 0.30 + 0.15 * burst;
        lin.voice_peak       = 0.15 + 0.55 * burst;
        lin.voice_brightness = 0.55;
        lin.band_energy[f % ROSIE_ROSE_PETALS] = 0.70 * burst;
        rosie_mascot_step(&eng, &lin, 1.0 / 60.0, &pose);
    }
    ASSERT_EQ_INT(pose.mood, ROSIE_MOOD_RAPID);

    /* Silence > 0.8s transitions smoothly to ROSIE_MOOD_WAITING, then > 5.2s to ROSIE_MOOD_PEEKING */
    memset(&lin, 0, sizeof(lin));
    lin.state = ROSIE_MASCOT_LISTENING;
    for (int f = 0; f < 70; f++) rosie_mascot_step(&eng, &lin, 1.0 / 60.0, &pose);
    ASSERT_EQ_INT(pose.mood, ROSIE_MOOD_WAITING);
    for (int f = 0; f < 280; f++) rosie_mascot_step(&eng, &lin, 1.0 / 60.0, &pose);
    ASSERT_TRUE(pose.mood == ROSIE_MOOD_PEEKING || pose.mood == ROSIE_MOOD_BLINK);

    /* Aperture Blink trigger in Idle enters ROSIE_MOOD_BLINK cleanly */
    rosie_mascot_init(&eng, 123);
    RosieMascotInput bin = { .state = ROSIE_MASCOT_IDLE };
    rosie_mascot_step(&eng, &bin, 1.0 / 60.0, &pose);
    rosie_mascot_trigger_blink(&eng, true);
    for (int f = 0; f < 3; f++) rosie_mascot_step(&eng, &bin, 1.0 / 60.0, &pose);
    ASSERT_EQ_INT(pose.mood, ROSIE_MOOD_BLINK);

    /* Loud vocal emphasis in Playful mode triggers exact 72-degree (2*PI/5) celebratory twirl */
    rosie_mascot_init(&eng, 77);
    RosieMascotInput sinp = { .state = ROSIE_MASCOT_LISTENING, .personality = ROSIE_PERSONALITY_PLAYFUL };
    rosie_mascot_step(&eng, &sinp, 1.0 / 60.0, &pose);
    sinp.voice_level = 0.85; sinp.voice_peak = 0.92; sinp.band_energy[2] = 0.90;
    rosie_mascot_step(&eng, &sinp, 1.0 / 60.0, &pose);
    ASSERT_TRUE(eng.twirl_target > 1.2);

    /* Voice Edit live scribbling stylus reacts to voice level */
    RosieMascotInput ein = { .state = ROSIE_MASCOT_EDITING, .voice_level = 0.55, .voice_peak = 0.65 };
    for (int f = 0; f < 25; f++) rosie_mascot_step(&eng, &ein, 1.0 / 60.0, &pose);
    ASSERT_EQ_INT(pose.mood, ROSIE_MOOD_SCRIBBLE);

    /* Hidden [debug] mascot_hud & mascot_color + built-in "rose" palette parsing */
    RosiePalette rpal = ROSIE_PAL_GEMINI;
    ASSERT_TRUE(rosie_palette_parse("rose", &rpal) && rpal == ROSIE_PAL_ROSE);
    ASSERT_STR_EQ(rosie_palette_name(ROSIE_PAL_ROSE), "rose");
    RosieMascotHudMode mhm = ROSIE_MASCOT_HUD_OFF;
    ASSERT_TRUE(rosie_mascot_hud_parse("playful", &mhm) && mhm == ROSIE_MASCOT_HUD_PLAYFUL);
    ASSERT_TRUE(rosie_mascot_hud_parse("calm",    &mhm) && mhm == ROSIE_MASCOT_HUD_CALM);
    ASSERT_TRUE(rosie_mascot_hud_parse("off",     &mhm) && mhm == ROSIE_MASCOT_HUD_OFF);
    ASSERT_STR_EQ(rosie_mascot_hud_name(ROSIE_MASCOT_HUD_PLAYFUL), "playful");
    RosieMascotColorMode mcm = ROSIE_MASCOT_COLOR_THEME;
    ASSERT_TRUE(rosie_mascot_color_parse("rose",  &mcm) && mcm == ROSIE_MASCOT_COLOR_ROSE);
    ASSERT_TRUE(rosie_mascot_color_parse("ink",   &mcm) && mcm == ROSIE_MASCOT_COLOR_INK);
    ASSERT_TRUE(rosie_mascot_color_parse("theme", &mcm) && mcm == ROSIE_MASCOT_COLOR_THEME);
    ASSERT_STR_EQ(rosie_mascot_color_name(ROSIE_MASCOT_COLOR_INK), "ink");
    return true;
}

static bool test_core_milestone11(void) {
    /* 1. Pure-C17 tactile modal-resonator synth: all 6 cues click-free, bounded, non-silent */
    float pcm[ROSIE_SFX_MAX_SAMPLES];
    for (int k = 0; k <= (int)ROSIE_SFX_TRANSLATE; k++) {
        size_t n = rosie_synth_render((RosieSfxKind)k, pcm, ROSIE_SFX_MAX_SAMPLES, ROSIE_SFX_SAMPLE_RATE, 0.7);
        ASSERT_TRUE(n > 500 && n <= ROSIE_SFX_MAX_SAMPLES);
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
    ASSERT_EQ_INT(rosie_synth_render(ROSIE_SFX_WAKE, pcm, ROSIE_SFX_MAX_SAMPLES, ROSIE_SFX_SAMPLE_RATE, 0.0), 0);

    /* 2. Per-App Rules ([apps.<class>]), Translate target & Vocab/Snippet TOML helpers */
    char *rt = rosie_user_runtime_dir();
    char *tmp = rosie_fs_join(rt, "rosie-m11-test.toml");
    free(rt);
    const char *toml =
        "[audio]\nsound_effects = true\nsound_volume = 0.55\n"
        "[llm]\nscreen_context = true\n"
        "[language]\nprimary = \"en\"\nsecondary = \"tr\"\n"
        "[translate]\ntarget = \"auto\"\n"
        "[apps.discord]\ntone = \"casual\"\ndrop_end_period = true\ntrailing_space = false\n"
        "[apps.ghostty]\ncleanup_mode = \"minimal\"\ntone = \"technical\"\n";
    ASSERT_TRUE(rosie_fs_write_atomic(tmp, toml, strlen(toml)));

    ASSERT_TRUE(rosie_config_add_vocab(tmp, "Hyprland"));
    ASSERT_TRUE(rosie_config_add_vocab(tmp, "PipeWire"));
    ASSERT_TRUE(rosie_config_add_vocab(tmp, "hyprland")); /* case-insensitive dedup */
    ASSERT_TRUE(rosie_config_add_snippet(tmp, "my mail", "hello@rosie.dev"));

    RosieConfig cfg = {0};
    rosie_config_load(&cfg, tmp, NULL, NULL);
    ASSERT_TRUE(cfg.audio_sound_effects);
    ASSERT_NEAR(cfg.audio_sound_volume, 0.55, 0.01);
    ASSERT_TRUE(cfg.llm_screen_context);
    ASSERT_EQ_INT(cfg.vocabulary.len, 2);
    ASSERT_STR_EQ(rosie_config_match_snippet(&cfg, "My Mail!"), "hello@rosie.dev");

    /* Auto translate flips primary <-> secondary cleanly */
    ASSERT_STR_EQ(rosie_config_resolve_translate_target(&cfg, "en"), "tr");
    ASSERT_STR_EQ(rosie_config_resolve_translate_target(&cfg, "tr"), "en");

    /* Per-App Rule matching & pipeline drop_end_period / trailing_space override */
    const RosieAppRule *dr = rosie_config_match_app_rule(&cfg, "Discord", "#general");
    ASSERT_TRUE(dr != NULL);
    ASSERT_STR_EQ(dr->tone, "casual");
    ASSERT_EQ_INT(dr->drop_end_period, 1);
    ASSERT_EQ_INT(dr->trailing_space, 0);

    RosiePipelineInput pin = {
        .cfg            = &cfg,
        .raw_transcript = "Sounds good to me.",
        .app_profile    = "chat",
        .app_id         = "discord",
        .active_lang    = "en",
        .skip_llm_cleanup = true,
    };
    RosiePipelineResult pr;
    rosie_pipeline_process_transcript(&pin, &pr);
    ASSERT_EQ_INT(pr.action, ROSIE_PIPE_DELIVER);
    ASSERT_STR_EQ(pr.final_text, "Sounds good to me");
    ASSERT_STR_EQ(pr.paste_text, "Sounds good to me"); /* trailing_space = false honored! */
    rosie_pipeline_result_clear(&pr);

    /* Ellipsis and '?' are NEVER stripped by drop_end_period! */
    pin.raw_transcript = "Are you coming?";
    rosie_pipeline_process_transcript(&pin, &pr);
    ASSERT_STR_EQ(pr.final_text, "Are you coming?");
    rosie_pipeline_result_clear(&pr);

    /* 3. Voice command "remember word <X>" & "kelime ekle <X>" */
    cfg.commands_enabled = true;
    RosieVoiceCmdResult v1 = rosie_voice_cmd_match(&cfg, "Remember word Antigravity.");
    ASSERT_EQ_INT(v1.kind, ROSIE_VCMD_REMEMBER_WORD);
    ASSERT_STR_EQ(v1.stripped_text, "Antigravity");
    rosie_voice_cmd_clear(&v1);

    RosieVoiceCmdResult v2 = rosie_voice_cmd_match(&cfg, "Kelime ekle Hyprland");
    ASSERT_EQ_INT(v2.kind, ROSIE_VCMD_REMEMBER_WORD);
    ASSERT_STR_EQ(v2.stripped_text, "Hyprland");
    rosie_voice_cmd_clear(&v2);

    pin.raw_transcript = "Remember word PipeWire";
    rosie_pipeline_process_transcript(&pin, &pr);
    ASSERT_EQ_INT(pr.action, ROSIE_PIPE_REMEMBER_WORD);
    ASSERT_STR_EQ(pr.final_text, "PipeWire");
    rosie_pipeline_result_clear(&pr);

    /* 4. One-pass translate prompt & styled screen-vision prompt */
    char *tp = rosie_llm_build_audio_translate_prompt(&cfg, "en", "chat", "casual", NULL);
    ASSERT_TRUE(tp && strstr(tp, "English") && strstr(tp, "casual"));
    free(tp);
    char *sp = rosie_llm_build_audio_dictation_prompt_styled(&cfg, "en", "code", "hud.c", NULL, "technical", true);
    ASSERT_TRUE(sp && strstr(sp, "spelling reference") && strstr(sp, "technical"));
    free(sp);

    /* 5. Remove vocab & snippet cleanly */
    ASSERT_TRUE(rosie_config_remove_vocab(tmp, "PipeWire"));
    ASSERT_TRUE(rosie_config_remove_snippet(tmp, "my mail"));
    rosie_config_load(&cfg, tmp, NULL, NULL);
    ASSERT_EQ_INT(cfg.vocabulary.len, 1);
    ASSERT_TRUE(rosie_config_match_snippet(&cfg, "my mail") == NULL);

    rosie_fs_unlink(tmp);
    free(tmp);
    rosie_config_clear(&cfg);
    return true;
}

static bool test_core_milestone12(void) {
    /* 1. [meeting] & [meeting.templates] TOML config parsing */
    char *rt = rosie_user_runtime_dir();
    char *cfg_p = rosie_fs_join(rt, "rosie_test_m12.toml");
    const char *toml =
        "[meeting]\n"
        "capture = \"system\"\n"
        "archive_audio = true\n"
        "template = \"engineering\"\n"
        "call_nudge = true\n"
        "subtitles = \"translate\"\n"
        "diarize = true\n"
        "[meeting.templates]\n"
        "retro = \"List Went Well, Could Improve, Action Items.\"\n";
    ASSERT_TRUE(rosie_fs_write_atomic(cfg_p, toml, strlen(toml)));
    RosieConfig cfg = {0};
    rosie_config_load(&cfg, cfg_p, NULL, NULL);
    ASSERT_EQ_INT(cfg.meeting_capture_mode, ROSIE_MEETING_SYSTEM);
    ASSERT_TRUE(cfg.meeting_archive_audio);
    ASSERT_STR_EQ(cfg.meeting_template, "engineering");
    ASSERT_TRUE(cfg.meeting_call_nudge);
    ASSERT_EQ_INT(cfg.meeting_subtitles, ROSIE_SUB_TRANSLATE);
    ASSERT_TRUE(cfg.meeting_diarize);
    char *retro_sys = rosie_meeting_build_summary_system(&cfg, "retro");
    ASSERT_TRUE(retro_sys && strstr(retro_sys, "Went Well") != NULL);
    free(retro_sys);
    rosie_fs_unlink(cfg_p);
    free(cfg_p);

    /* 2. Echo / Speaker-Bleed Gate: detects delayed speaker bleed, allows loud user barge-in */
    RosieEchoGate gate;
    rosie_echo_gate_init(&gate);
    float sys_blk[320], bleed_blk[320], voice_blk[320];
    for (int f = 0; f < 10; f++) {
        for (int i = 0; i < 320; i++) {
            float t = (float)(f * 320 + i) / 16000.0f;
            sys_blk[i]   = 0.35f * sinf(2.0f * 3.14159265f * 440.0f * t) + 0.15f * sinf(2.0f * 3.14159265f * 880.0f * t);
            bleed_blk[i] = 0.22f * sys_blk[i];
            voice_blk[i] = 0.65f * sinf(2.0f * 3.14159265f * 195.0f * t);
        }
        rosie_echo_gate_feed_sys(&gate, sys_blk, 320);
    }
    float mic_rms = 0.0f;
    ASSERT_TRUE(rosie_echo_gate_is_bleed(&gate, bleed_blk, 320, &mic_rms));
    ASSERT_TRUE(!rosie_echo_gate_is_bleed(&gate, voice_blk, 320, &mic_rms));

    /* 3. Rolling VAD Track Chunker: accumulates speech and flushes cleanly on pause */
    RosieTrackChunker chunker;
    rosie_track_chunker_init(&chunker);
    chunker.min_chunk_ms   = 400;
    chunker.pause_flush_ms = 200;
    float silence[320] = {0};
    float *out_pcm = NULL;
    size_t out_len = 0;
    int64_t out_ms = -1;
    bool emitted = false;
    for (int f = 0; f < 30; f++) { /* 600 ms speech */
        if (rosie_track_chunker_feed(&chunker, voice_blk, 320, (int64_t)f * 20, false, &out_pcm, &out_len, &out_ms)) {
            emitted = true;
        }
    }
    ASSERT_TRUE(!emitted);
    for (int f = 0; f < 15 && !emitted; f++) { /* 300 ms silence -> flushes chunk */
        if (rosie_track_chunker_feed(&chunker, silence, 320, 600 + (int64_t)f * 20, false, &out_pcm, &out_len, &out_ms)) {
            emitted = true;
        }
    }
    ASSERT_TRUE(emitted && out_pcm != NULL && out_len >= 6400 && out_ms == 0);
    free(out_pcm);
    rosie_track_chunker_clear(&chunker);

    /* 4. Phase 12.3 Lightweight Speaker Diarizer: separates distinct voices & re-matches same voice */
    RosieSpeakerCluster sc;
    rosie_speaker_cluster_init(&sc);
    const size_t spk_n = 16000; /* 1.0 s */
    float *spk_low  = (float *)malloc(spk_n * sizeof(float));
    float *spk_high = (float *)malloc(spk_n * sizeof(float));
    ASSERT_TRUE(spk_low && spk_high);
    for (size_t i = 0; i < spk_n; i++) {
        float t = (float)i / 16000.0f;
        /* Baritone voice (~110 Hz fundamental + lower formants) */
        spk_low[i]  = 0.30f * sinf(2.0f * 3.14159265f * 110.0f * t)
                    + 0.22f * sinf(2.0f * 3.14159265f * 220.0f * t)
                    + 0.14f * sinf(2.0f * 3.14159265f * 330.0f * t);
        /* Soprano voice (~265 Hz fundamental + brighter formants) */
        spk_high[i] = 0.25f * sinf(2.0f * 3.14159265f * 265.0f * t)
                    + 0.20f * sinf(2.0f * 3.14159265f * 1590.0f * t)
                    + 0.16f * sinf(2.0f * 3.14159265f * 2650.0f * t);
    }
    int id_a1 = rosie_speaker_cluster_assign(&sc, spk_low, spk_n);
    int id_b1 = rosie_speaker_cluster_assign(&sc, spk_high, spk_n);
    int id_a2 = rosie_speaker_cluster_assign(&sc, spk_low, spk_n);
    ASSERT_EQ_INT(id_a1, 1);
    ASSERT_EQ_INT(id_b1, 2);
    ASSERT_EQ_INT(id_a2, 1);
    free(spk_low);
    free(spk_high);

    /* 5. Seekable Opus Archive (.vma) write + duration + mid-stream seek read */
    char *vma_p = rosie_fs_join(rt, "rosie_test_m12.vma");
    RosieOpusArchive *ar = rosie_opus_archive_create(vma_p);
    ASSERT_TRUE(ar != NULL);
    for (int f = 0; f < 50; f++) { /* 1000 ms */
        ASSERT_TRUE(rosie_opus_archive_write(ar, voice_blk, 320));
    }
    rosie_opus_archive_close(ar);
    ASSERT_EQ_INT((int)rosie_opus_archive_duration_ms(vma_p), 1000);
    float *dec_pcm = NULL;
    size_t dec_len = 0;
    ASSERT_TRUE(rosie_opus_archive_read_range(vma_p, 400, 400, &dec_pcm, &dec_len));
    ASSERT_TRUE(dec_pcm != NULL && dec_len >= 5000);
    free(dec_pcm);
    rosie_fs_unlink(vma_p);
    free(vma_p);

    /* 6. Native pure-C17 WAV Decoder (16-bit 16 kHz mono WAV roundtrip) */
    char *wav_p = rosie_fs_join(rt, "rosie_test_m12.wav");
    {
        uint8_t hdr[44] = {
            'R','I','F','F', 0,0,0,0, 'W','A','V','E',
            'f','m','t',' ', 16,0,0,0, 1,0, 1,0, 0x80,0x3E,0,0, 0x00,0x7D,0,0, 2,0, 16,0,
            'd','a','t','a', 0,0,0,0
        };
        uint32_t data_sz = 3200 * 2;
        uint32_t riff_sz = 36 + data_sz;
        hdr[4]  = (uint8_t)(riff_sz & 0xFF); hdr[5]  = (uint8_t)((riff_sz >> 8) & 0xFF);
        hdr[6]  = (uint8_t)((riff_sz >> 16) & 0xFF); hdr[7]  = (uint8_t)((riff_sz >> 24) & 0xFF);
        hdr[40] = (uint8_t)(data_sz & 0xFF); hdr[41] = (uint8_t)((data_sz >> 8) & 0xFF);
        hdr[42] = (uint8_t)((data_sz >> 16) & 0xFF); hdr[43] = (uint8_t)((data_sz >> 24) & 0xFF);
        FILE *wf = fopen(wav_p, "wb");
        ASSERT_TRUE(wf != NULL);
        fwrite(hdr, 1, 44, wf);
        int16_t s16[3200];
        for (int i = 0; i < 3200; i++) s16[i] = (int16_t)(12000.0 * sin(2.0 * 3.14159265 * 440.0 * (double)i / 16000.0));
        fwrite(s16, sizeof(int16_t), 3200, wf);
        fclose(wf);
    }
    float *wav_pcm = NULL;
    size_t wav_len = 0;
    ASSERT_TRUE(rosie_meeting_decode_audio_file(wav_p, &wav_pcm, &wav_len));
    ASSERT_EQ_INT((int)wav_len, 3200);
    free(wav_pcm);
    rosie_fs_unlink(wav_p);
    free(wav_p);

    /* 7. Crash-safe Meeting Vault: create, append seg/note/bookmark, summarize, reload, search & delete */
    char *vdir = rosie_fs_join(rt, "rosie_test_m12_vault");
    RosieMeetingRecord rec = {0};
    ASSERT_TRUE(rosie_meeting_create(vdir, ROSIE_MEETING_DUAL, "engineering", false, &rec));
    ASSERT_TRUE(rosie_meeting_append_segment(vdir, &rec, 5000, 4000, "You", "Let's ship Vulkan GPU caching this sprint."));
    ASSERT_TRUE(rosie_meeting_append_segment(vdir, &rec, 12000, 3500, "Speaker 1", "Agreed, target deadline is Friday."));
    ASSERT_TRUE(rosie_meeting_append_note(vdir, &rec, 14000, "Verify PipeWire loopback latency"));
    ASSERT_TRUE(rosie_meeting_append_bookmark(vdir, &rec, 18000, "assets/slide1.png", "Architecture diagram showing 0 extra VRAM"));

    char *pt = NULL, *ps = NULL, *pa = NULL;
    rosie_meeting_parse_summary_output(
        "TITLE: Vulkan Sprint Sync\n"
        "SUMMARY:\n- Shipping Vulkan GPU caching\n- Loopback verified\n"
        "ACTIONS:\n- [ ] Polat: Verify PipeWire latency by Friday\n",
        &pt, &ps, &pa
    );
    ASSERT_STR_EQ(pt, "Vulkan Sprint Sync");
    ASSERT_TRUE(ps && strstr(ps, "Vulkan GPU caching"));
    ASSERT_TRUE(pa && strstr(pa, "PipeWire latency"));
    ASSERT_TRUE(rosie_meeting_set_summary(vdir, &rec, "engineering", pt, ps, pa));
    free(pt); free(ps); free(pa);

    /* Verify Obsidian Markdown file exists & contains frontmatter + sections */
    char *mdp = rosie_meeting_md_path(vdir, rec.id);
    char *md_txt = rosie_fs_read_file(mdp, NULL);
    ASSERT_TRUE(md_txt && strstr(md_txt, "# Vulkan Sprint Sync") && strstr(md_txt, "## ★ Highlights") && strstr(md_txt, "**Speaker 1:**"));
    free(md_txt);
    free(mdp);

    /* Reload from Vault & verify multi-term full-text search across notes + transcript + summary */
    RosieVec vault;
    rosie_meeting_vault_list(vdir, &vault);
    ASSERT_TRUE(vault.len >= 1);
    const RosieMeetingRecord *loaded = (const RosieMeetingRecord *)vault.items[0];
    ASSERT_STR_EQ(loaded->title, "Vulkan Sprint Sync");
    ASSERT_EQ_INT((int)loaded->segments.len, 2);
    ASSERT_EQ_INT((int)loaded->notes.len, 1);
    ASSERT_EQ_INT((int)loaded->bookmarks.len, 1);
    ASSERT_TRUE(rosie_meeting_matches_query(loaded, "vulkan pipewire friday"));
    ASSERT_TRUE(!rosie_meeting_matches_query(loaded, "vulkan nonexistent_xyz"));

    /* Verify Q&A, Vision Bookmark & Subtitle prompts */
    char *qa_u = rosie_meeting_build_qa_user(loaded, "What is the deadline?", 0);
    ASSERT_TRUE(qa_u && strstr(qa_u, "Friday") && strstr(qa_u, "What is the deadline?"));
    free(qa_u);
    char *bm_s = rosie_meeting_build_bookmark_system(&cfg);
    ASSERT_TRUE(bm_s && strstr(bm_s, "Visual Highlight"));
    free(bm_s);
    char *sub_s = rosie_meeting_build_subtitle_system(&cfg, true, "Turkish");
    ASSERT_TRUE(sub_s && strstr(sub_s, "Turkish"));
    free(sub_s);

    ASSERT_TRUE(rosie_meeting_delete(vdir, rec.id));
    rosie_vec_clear(&vault);
    rosie_meeting_record_clear(&rec);
    free(vdir);

    /* 8. Hide SFX synthesis + pure-C17 [shortcuts] parser, formatter & Hyprland emitter */
    float hide_pcm[ROSIE_SFX_MAX_SAMPLES];
    size_t hide_n = rosie_synth_render(ROSIE_SFX_HIDE, hide_pcm, ROSIE_SFX_MAX_SAMPLES, ROSIE_SFX_SAMPLE_RATE, 0.5);
    ASSERT_TRUE(hide_n > 200);
    RosieShortcutSpec sc_sp;
    char sc_fmt[64], h_mods[64], h_key[32];
    ASSERT_TRUE(rosie_shortcut_parse("ctrl + alt + m", &sc_sp));
    rosie_shortcut_format(&sc_sp, sc_fmt, sizeof(sc_fmt));
    ASSERT_STR_EQ(sc_fmt, "Ctrl+Alt+M");
    ASSERT_TRUE(rosie_shortcut_to_hypr(&sc_sp, false, h_mods, sizeof(h_mods), h_key, sizeof(h_key)));
    ASSERT_STR_EQ(h_mods, "CTRL ALT");
    ASSERT_STR_EQ(h_key, "M");
    ASSERT_TRUE(rosie_shortcut_to_hypr(&sc_sp, true, h_mods, sizeof(h_mods), h_key, sizeof(h_key)));
    ASSERT_STR_EQ(h_mods, "CTRL MOD5");
    ASSERT_TRUE(!rosie_shortcut_parse("", &sc_sp));

    char *sc_cfg_p = rosie_fs_join(rt, "rosie_test_sc.toml");
    const char *sc_toml = "[shortcuts]\nmeeting_hub = \"Super+Shift+M\"\nmeeting_transcribe = \"\"\n";
    ASSERT_TRUE(rosie_fs_write_atomic(sc_cfg_p, sc_toml, strlen(sc_toml)));
    RosieConfig sc_cfg = {0};
    rosie_config_load(&sc_cfg, sc_cfg_p, NULL, NULL);
    ASSERT_STR_EQ(sc_cfg.shortcuts[ROSIE_SC_MEETING_HUB], "Super+Shift+M");
    ASSERT_STR_EQ(sc_cfg.shortcuts[ROSIE_SC_MEETING_TRANSCRIBE], "");
    ASSERT_STR_EQ(sc_cfg.shortcuts[ROSIE_SC_MEETING_SUBTITLES], "RCtrl+RAlt+S");
    {
        RosieShortcutSpec sp;
        char fmt[64], xdg[64], sway[64], niri[64];
        ASSERT_TRUE(rosie_shortcut_parse("RCtrl+RAlt+,", &sp));
        rosie_shortcut_format(&sp, fmt, sizeof(fmt));
        ASSERT_STR_EQ(fmt, "RCtrl+RAlt+,");
        ASSERT_TRUE(rosie_shortcut_to_xdg(&sp, xdg, sizeof(xdg)));
        ASSERT_TRUE(rosie_shortcut_to_sway(&sp, sway, sizeof(sway)));
        ASSERT_TRUE(rosie_shortcut_to_niri(&sp, niri, sizeof(niri)));
        ASSERT_STR_EQ(xdg, "<Control><Alt>comma");
        ASSERT_STR_EQ(sway, "Control+Mod1+comma");
        ASSERT_STR_EQ(niri, "Ctrl+Alt+Comma");
        ASSERT_TRUE(rosie_shortcut_parse("Ctrl+Alt+M", &sp));
        rosie_shortcut_format(&sp, fmt, sizeof(fmt));
        ASSERT_STR_EQ(fmt, "Ctrl+Alt+M");
        ASSERT_TRUE(rosie_shortcut_to_xdg(&sp, xdg, sizeof(xdg)));
        ASSERT_STR_EQ(xdg, "<Control><Alt>m");
    }
    /* Portable pure-C17 RosieDockState (exact Quick-Settings Dock pill physics & spacing) */
    {
        RosieDockState d;
        rosie_dock_init(&d, 560.0, 5, 2);
        rosie_dock_open(&d);
        for (int f = 0; f < 60; f++) rosie_dock_step(&d, 1.0 / 60.0, 560.0);
        ASSERT_TRUE(d.enter_spring.value > 0.95);
        double widths[5] = { 48.0, 82.0, 60.0, 74.0, 44.0 };
        RosieDockLayout lay;
        rosie_dock_compute_layout(&d, widths, 5, 560.0, 1.0, &lay);
        ASSERT_TRUE(lay.scales[2] > lay.scales[0]);
        ASSERT_TRUE(lay.slot_cx[0] < lay.slot_cx[1] && lay.slot_cx[1] < lay.slot_cx[2]);
        ASSERT_EQ_INT(rosie_dock_hit_test(&lay, 5, lay.slot_cx[2]), 2);
        rosie_dock_close(&d);
        bool closed = false;
        for (int f = 0; f < 90; f++) { if (rosie_dock_step(&d, 1.0 / 60.0, 560.0)) { closed = true; break; } }
        ASSERT_TRUE(closed);
    }
    rosie_config_clear(&sc_cfg);
    rosie_fs_unlink(sc_cfg_p);
    free(sc_cfg_p);

    /* 9. Portable pure-C17 Meeting Hub & Vault UI state machine */
    RosieMeetingHubUi mui;
    rosie_mhub_ui_init(&mui);
    ASSERT_TRUE(!rosie_mhub_ui_wants_keyboard(&mui));
    ASSERT_TRUE(rosie_mhub_ui_toggle(&mui, false, ROSIE_MEETING_DUAL));
    ASSERT_EQ_INT(mui.mode, ROSIE_MHUB_LAUNCHER);
    ASSERT_TRUE(rosie_mhub_ui_wants_keyboard(&mui));
    ASSERT_EQ_INT(rosie_mhub_ui_item_count(&mui), 5);
    rosie_mhub_ui_step(&mui, +2); /* -> Subtitles */
    ASSERT_EQ_INT(rosie_mhub_ui_confirm(&mui, -1, "general"), ROSIE_MACT_START_SUBTITLES);
    ASSERT_TRUE(!rosie_mhub_ui_wants_keyboard(&mui));
    ASSERT_TRUE(rosie_mhub_ui_toggle(&mui, true, ROSIE_MEETING_DUAL));
    ASSERT_EQ_INT(mui.mode, ROSIE_MHUB_ACTIONS);
    ASSERT_EQ_INT(rosie_mhub_ui_confirm(&mui, 6, "engineering"), ROSIE_MACT_OPEN_FINISH);
    ASSERT_EQ_INT(mui.mode, ROSIE_MHUB_FINISH_TPL);
    ASSERT_EQ_INT(rosie_mhub_ui_escape(&mui), ROSIE_MACT_DISMISS);
    ASSERT_TRUE(!rosie_mhub_ui_wants_keyboard(&mui));

    RosieVaultUi vui;
    rosie_vault_ui_init(&vui);
    vui.mode = ROSIE_VUI_INSPECT;
    ASSERT_EQ_INT(rosie_vault_ui_dock_count(&vui), ROSIE_VACT_COUNT);
    ASSERT_STR_EQ(rosie_vault_ui_dock_label(&vui, ROSIE_VACT_TOGGLE_TRANSCRIPT), "Notes");
    rosie_vault_ui_cycle_tab(&vui);
    ASSERT_STR_EQ(rosie_vault_ui_dock_label(&vui, ROSIE_VACT_TOGGLE_TRANSCRIPT), "Transcript");
    rosie_vault_ui_cycle_tab(&vui);
    ASSERT_TRUE(vui.show_transcript);
    ASSERT_STR_EQ(rosie_vault_ui_dock_label(&vui, ROSIE_VACT_TOGGLE_TRANSCRIPT), "Tasks");
    rosie_vault_ui_cycle_tab(&vui);
    ASSERT_STR_EQ(rosie_vault_ui_dock_label(&vui, ROSIE_VACT_TOGGLE_TRANSCRIPT), "Summary");

    free(rt);
    rosie_config_clear(&cfg);
    return true;
}

static void cu_test_draw_button(uint8_t *rgba, int32_t w, int32_t h, int32_t bx, int32_t by,
                                int32_t bw, int32_t bh) {
    for (int32_t y = by; y < by + bh; y++) {
        if (y < 0 || y >= h) continue;
        for (int32_t x = bx; x < bx + bw; x++) {
            if (x < 0 || x >= w) continue;
            int32_t lx = x - bx, ly = y - by;
            uint8_t r = 210, g = 70, b = 105;
            if (lx < 3 || lx >= bw - 3 || ly < 3 || ly >= bh - 3) {
                r = 250; g = 235; b = 240;
            } else if (((lx / 6 + ly / 6) & 1) == 0 && lx > 8 && lx < bw - 8 && ly > 6 && ly < bh - 6) {
                r = 40; g = 220; b = 190;
            }
            uint8_t *p = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            p[0] = r; p[1] = g; p[2] = b; p[3] = 255;
        }
    }
}

static bool test_core_milestone13_cu(void) {
    /* 1. Verify std430 Vulkan struct alignment & HashME global scroll detection */
    ASSERT_EQ_INT((int)sizeof(RosieCuTileHash), 32);
    const int32_t W = 384, H = 256;
    const int32_t stride = W * 4;
    const int32_t cols = W / ROSIE_CU_TILE_SIZE;
    const int32_t rows = H / ROSIE_CU_TILE_SIZE;
    const size_t n_tiles = (size_t)cols * (size_t)rows;

    uint8_t *f0 = (uint8_t *)calloc((size_t)stride * (size_t)H, 1u);
    uint8_t *f1 = (uint8_t *)calloc((size_t)stride * (size_t)H, 1u);
    RosieCuTileHash *th = (RosieCuTileHash *)calloc(n_tiles, sizeof(RosieCuTileHash));
    ASSERT_TRUE(f0 && f1 && th);

    /* Textured UI rows (unique per-tile content like real text/widgets) */
    for (int32_t y = 0; y < H; y++) {
        uint32_t rid = (uint32_t)(y / 32);
        for (int32_t x = 0; x < W; x++) {
            uint32_t cid = (uint32_t)(x / 32);
            uint32_t h = (rid * 2654435761u ^ cid * 2246822519u) +
                         (uint32_t)(x & 31) * 7u + (uint32_t)(y & 31) * 13u;
            uint8_t *p = f0 + ((size_t)y * (size_t)W + (size_t)x) * 4u;
            p[0] = (uint8_t)(20 + (h & 0xBFu));
            p[1] = (uint8_t)(30 + ((h >> 6) & 0xAFu));
            p[2] = (uint8_t)(50 + ((h >> 12) & 0x9Fu));
            p[3] = 255u;
        }
    }
    /* Scroll upward by 2 tiles (64 px) */
    memcpy(f1, f0 + (size_t)64 * (size_t)stride, (size_t)(H - 64) * (size_t)stride);
    memset(f1 + (size_t)(H - 64) * (size_t)stride, 35, (size_t)64 * (size_t)stride);

    RosieCuTileEngine eng;
    ASSERT_TRUE(rosie_cu_tiles_init(&eng, W, H));
    RosieCuFrameMeta meta = { .frame_seq = 1, .timestamp_us = 1000000ULL, .width = W, .height = H,
                              .grid_cols = cols, .grid_rows = rows };
    rosie_cu_tiles_hash_rgba(f0, W, H, stride, NULL, 0u, th, n_tiles);
    rosie_cu_tiles_update(&eng, &meta, th, n_tiles);

    meta.frame_seq = 2; meta.timestamp_us = 1033000ULL;
    rosie_cu_tiles_hash_rgba(f1, W, H, stride, NULL, 0u, th, n_tiles);
    rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
    ASSERT_TRUE(eng.scroll_detected);
    ASSERT_EQ_INT(eng.scroll_dy_px, -64);
    ASSERT_TRUE(eng.pano_count > 0u);

    /* 2. 32-frame Cycle Detector auto-mutes blinking cursor / spinner (0 false semantic wakes) */
    rosie_cu_tiles_reset(&eng);
    memset(f0, 22, (size_t)stride * (size_t)H);
    uint64_t t_us = 2000000ULL;
    for (int step = 0; step < 24; step++) {
        memcpy(f1, f0, (size_t)stride * (size_t)H);
        /* 4-frame looping spinner inside tile (1, 1) */
        int phase = step % 4;
        cu_test_draw_button(f1, W, H, 34 + phase * 3, 34 + phase * 2, 14, 14);
        meta.frame_seq = (uint64_t)(step + 1);
        meta.timestamp_us = t_us + (uint64_t)step * 50000ULL;
        rosie_cu_tiles_hash_rgba(f1, W, H, stride, NULL, 0u, th, n_tiles);
        rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
    }
    ASSERT_TRUE(eng.n_cyclic >= 1u);
    ASSERT_EQ_INT((int)eng.n_semantic, 0);

    /* 3. Moving button + Chronotope EODA retargeting + Tier-3 Heavy Occlusion Recovery! */
    rosie_cu_tiles_reset(&eng);
    RosieCuTracker trk;
    rosie_cu_tracker_init(&trk);

    memset(f0, 18, (size_t)stride * (size_t)H);
    cu_test_draw_button(f0, W, H, 40, 80, 64, 36);
    meta.timestamp_us = 5000000ULL;
    rosie_cu_tiles_hash_rgba(f0, W, H, stride, NULL, 0u, th, n_tiles);
    rosie_cu_tiles_update(&eng, &meta, th, n_tiles);

    RosieCuRect init_box = { 40, 80, 64, 36 };
    uint32_t tid = rosie_cu_tracker_pin_target(&trk, init_box, f0, W, H, stride, meta.timestamp_us,
                                               th[2 * cols + 2].dhash);
    ASSERT_TRUE(tid > 0u);
    RosieCuPendingAction pa;
    memset(&pa, 0, sizeof(pa));
    pa.track_id = tid;
    pa.t_obs_us = meta.timestamp_us;
    pa.orig_x = 72.0f; pa.orig_y = 98.0f;

    /* Move button smoothly +10 px/frame for 10 frames (total +100 px) */
    for (int step = 1; step <= 10; step++) {
        memset(f1, 18, (size_t)stride * (size_t)H);
        cu_test_draw_button(f1, W, H, 40 + step * 10, 80, 64, 36);
        meta.timestamp_us = 5000000ULL + (uint64_t)step * 33333ULL;
        rosie_cu_tiles_hash_rgba(f1, W, H, stride, NULL, 0u, th, n_tiles);
        rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
        rosie_cu_tracker_step(&trk, &eng, f0, f1, stride, meta.timestamp_us);
        memcpy(f0, f1, (size_t)stride * (size_t)H);
    }

    RosieCuRetargetResult rr = rosie_cu_retarget_action(&trk, &eng, &pa, meta.timestamp_us, 0.0f);
    ASSERT_EQ_INT(rr.decision, ROSIE_RETARGET_UPDATE);
    ASSERT_TRUE(fabsf(rr.out_x - 172.0f) < 6.0f);
    ASSERT_TRUE(fabsf(rr.out_y - 98.0f) < 6.0f);

    /* Occlude button 100% with an opaque popup -> MUST report OCCLUDED & REDECIDE! */
    memset(f1, 18, (size_t)stride * (size_t)H);
    for (int32_t y = 50; y < 160; y++) {
        for (int32_t x = 100; x < 240; x++) {
            uint8_t *p = f1 + ((size_t)y * (size_t)W + (size_t)x) * 4u;
            p[0] = 32; p[1] = 36; p[2] = 48; p[3] = 255;
        }
    }
    meta.timestamp_us += 33333ULL;
    rosie_cu_tiles_hash_rgba(f1, W, H, stride, NULL, 0u, th, n_tiles);
    rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
    rosie_cu_tracker_step(&trk, &eng, f0, f1, stride, meta.timestamp_us);
    const RosieCuTrack *occ_t = rosie_cu_tracker_find(&trk, tid);
    ASSERT_TRUE(occ_t && occ_t->state == ROSIE_TRACK_OCCLUDED);
    rr = rosie_cu_retarget_action(&trk, &eng, &pa, meta.timestamp_us, 0.0f);
    ASSERT_EQ_INT(rr.decision, ROSIE_RETARGET_REDECIDE);

    /* Close popup (button reappears shifted +20 px right!) -> Tier-3 Re-ID recovers track_id! */
    memcpy(f0, f1, (size_t)stride * (size_t)H);
    memset(f1, 18, (size_t)stride * (size_t)H);
    cu_test_draw_button(f1, W, H, 160, 84, 64, 36);
    meta.timestamp_us += 33333ULL;
    rosie_cu_tiles_hash_rgba(f1, W, H, stride, NULL, 0u, th, n_tiles);
    rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
    rosie_cu_tracker_step(&trk, &eng, f0, f1, stride, meta.timestamp_us);
    occ_t = rosie_cu_tracker_find(&trk, tid);
    ASSERT_TRUE(occ_t && occ_t->state == ROSIE_TRACK_ACTIVE && occ_t->tier == ROSIE_TIER_REID);
    ASSERT_TRUE(fabsf(occ_t->cx - 192.0f) < 6.0f && fabsf(occ_t->cy - 102.0f) < 6.0f);

    rosie_cu_tiles_free(&eng);
    free(th);
    free(f1);
    free(f0);
    return true;
}

static int g_tc_clicks = 0;
static int g_tc_types  = 0;
static int g_tc_keys   = 0;
static int g_tc_releases = 0;
static bool tc_mock_click(int32_t x, int32_t y, int b, bool dbl) {
    (void)x; (void)y; (void)b; (void)dbl; g_tc_clicks++; return true;
}
static bool tc_mock_type(const char *s) { (void)s; g_tc_types++; return true; }
static bool tc_mock_key(const char *k)  { (void)k; g_tc_keys++; return true; }
static void tc_mock_release(void) { g_tc_releases++; }
static const RosieCuInputBackend k_tc_input = {
    .name = "core-test-mock", .click = tc_mock_click,
    .type_utf8 = tc_mock_type, .key_combo = tc_mock_key, .release_all = tc_mock_release
};

static bool test_core_milestone13_scene_mem_exec(void) {
    /* 1. Scene Graph A11y+OCR fusion + highlight-bar row detection + compact serializer */
    RosieCuTileEngine tiles;
    ASSERT_TRUE(rosie_cu_tiles_init(&tiles, 640, 480));
    size_t nt = (size_t)tiles.cols * (size_t)tiles.rows;
    RosieCuTileHash *th = (RosieCuTileHash *)calloc(nt, sizeof(RosieCuTileHash));
    for (size_t i = 0; i < nt; i++) { th[i].exact_hash = i + 1; th[i].luma_mean = 20; th[i].dirty_flag = 1; }
    for (int tx = 1; tx < 8; tx++) th[5 * tiles.cols + tx].luma_mean = 155; /* Row #2 highlighted */
    RosieCuFrameMeta meta = { .frame_seq = 1, .timestamp_us = 1000ULL, .width = 640, .height = 480,
                              .grid_cols = tiles.cols, .grid_rows = tiles.rows };
    rosie_cu_tiles_update(&tiles, &meta, th, nt);

    RosieSceneGraph g;
    rosie_scene_init(&g, 7u, 640, 480, "app", "Demo", 1000ULL);
    for (int i = 0; i < 4; i++) {
        RosieSceneNode it;
        memset(&it, 0, sizeof(it));
        it.role = ROSIE_ROLE_LIST_ITEM;
        it.rect = (RosieCuRect){ 32, 96 + i * 48, 220, 32 };
        it.source_mask = ROSIE_SRC_OCR;
        snprintf(it.label, sizeof(it.label), "Choice %d", i + 1);
        rosie_scene_upsert_node(&g, &it, 0.55f);
    }
    RosieSceneNode btn1 = { .role = ROSIE_ROLE_BUTTON, .rect = { 300, 300, 100, 36 },
                            .source_mask = ROSIE_SRC_A11Y, .state_flags = ROSIE_UI_STATE_ENABLED };
    RosieSceneNode btn2 = { .role = ROSIE_ROLE_TEXT_BLOCK, .rect = { 304, 304, 92, 28 },
                            .source_mask = ROSIE_SRC_OCR, .label = "Confirm" };
    rosie_scene_upsert_node(&g, &btn1, 0.55f);
    rosie_scene_upsert_node(&g, &btn2, 0.55f);
    rosie_scene_finalize(&g, &tiles, NULL);
    ASSERT_EQ_INT((int)g.n_nodes, 5);
    ASSERT_EQ_INT(g.selected_list_som_id, 2);
    const RosieSceneNode *cf = rosie_scene_find_label(&g, "confirm", ROSIE_ROLE_BUTTON);
    ASSERT_TRUE(cf && (cf->source_mask == (ROSIE_SRC_A11Y | ROSIE_SRC_OCR)));
    char compact[1024];
    ASSERT_TRUE(rosie_scene_format_compact(&g, compact, sizeof(compact)) > 20u);
    ASSERT_TRUE(strstr(compact, "Confirm") != NULL);

    /* 2. 4-Bank Zero-Amnesia Memory: Safety Gate, ATMem Blackboard, WeaveMem Freshness, Causal Undo */
    RosieCuMemory mem;
    rosie_cu_mem_init(&mem);
    const char *why = NULL;
    ASSERT_EQ_INT(rosie_cu_mem_check_gate(&mem, 1, "keepassxc", "click", &why), ROSIE_GATE_BLOCKED);
    ASSERT_EQ_INT(rosie_cu_mem_check_gate(&mem, 1, "term", "rm -rf /", &why), ROSIE_GATE_BLOCKED);
    ASSERT_EQ_INT(rosie_cu_mem_check_gate(&mem, 1, "term", "git push", &why), ROSIE_GATE_REQUIRE_CONFIRM);
    ASSERT_TRUE(rosie_cu_mem_set_reg(&mem, "branch", "main", ROSIE_REG_NEEDED_NOW, 1, (RosieCuRect){0}, 1000));
    ASSERT_TRUE(rosie_cu_mem_set_reg(&mem, "done_item", "x", ROSIE_REG_CONSUMED, 1, (RosieCuRect){0}, 1000));
    char bb[256];
    rosie_cu_mem_format_needed(&mem, bb, sizeof(bb));
    ASSERT_TRUE(strstr(bb, "branch=main") != NULL && strstr(bb, "done_item") == NULL);

    rosie_cu_mem_record_anchor(&mem, 7u, "chrome", g.structural_hash, "baseline", "/tmp/v0.png", 1000);
    ASSERT_TRUE(rosie_cu_mem_is_window_fresh(&mem, 7u));
    rosie_cu_mem_mark_window_damaged(&mem, 7u);
    ASSERT_TRUE(!rosie_cu_mem_is_window_fresh(&mem, 7u));

    rosie_cu_mem_record_episode(&mem, 1, 0x10, 0x20, "type(abc)", "Ctrl+Z", ROSIE_EP_VERIFIED, 1000);
    const RosieEpisodeNode *undone = rosie_cu_mem_pop_undo(&mem);
    ASSERT_TRUE(undone && strcmp(undone->inverse_hint, "Ctrl+Z") == 0);
    ASSERT_TRUE(rosie_cu_mem_pop_undo(&mem) == NULL);

    /* 3. CommitJIT Fenced Lease (zero duplicates) + Dead-End Ban + Escape Kill-Switch */
    RosieCuExecutor ex;
    rosie_cu_exec_init(&ex, &k_tc_input);
    g_tc_clicks = 0; g_tc_releases = 0;
    RosieCuAction act;
    memset(&act, 0, sizeof(act));
    act.kind = ROSIE_ACT_CLICK; act.win_id = 7u; snprintf(act.app_id, sizeof(act.app_id), "chrome");
    act.som_id = 5; act.pending.orig_x = 350.0f; act.pending.orig_y = 318.0f; act.settle_budget_ms = 500u;

    RosieExecOutcome o1 = rosie_cu_exec_dispatch(&ex, &mem, NULL, NULL, 0xAAAULL, &act, false, 1000000ULL);
    RosieExecOutcome o2 = rosie_cu_exec_dispatch(&ex, &mem, NULL, NULL, 0xAAAULL, &act, false, 1100000ULL);
    ASSERT_EQ_INT(o1.status, ROSIE_EXEC_COMMITTED);
    ASSERT_EQ_INT(o2.status, ROSIE_EXEC_IN_FLIGHT_LEASE);
    ASSERT_EQ_INT(g_tc_clicks, 1);

    ASSERT_EQ_INT(rosie_cu_exec_reconcile(&ex, &mem, 1, 0xAAAULL, false,
                                          "click(som=5,trk=0,350,318)", "Escape", 1700000ULL),
                  ROSIE_EXEC_NOOP_FAILED);
    RosieExecOutcome o3 = rosie_cu_exec_dispatch(&ex, &mem, NULL, NULL, 0xAAAULL, &act, false, 1800000ULL);
    ASSERT_EQ_INT(o3.status, ROSIE_EXEC_BANNED_DEAD_END);

    rosie_cu_exec_kill(&ex);
    ASSERT_EQ_INT(g_tc_releases, 1);
    RosieExecOutcome o4 = rosie_cu_exec_dispatch(&ex, &mem, NULL, NULL, 0xBBBULL, &act, false, 1900000ULL);
    ASSERT_EQ_INT(o4.status, ROSIE_EXEC_KILLED);

    rosie_cu_tiles_free(&tiles);
    free(th);
    return true;
}

static bool test_core_milestone13_aapt_and_uijit(void) {
    /* 1. AAPT: text compilation, priority, cooldown, max_fires, TTL, occluded-node guard */
    RosieAaptTree tree;
    rosie_aapt_init(&tree);
    uint64_t now_us = 1000000ULL;
    const char *spec =
        "IF app=* label=\"Allow\" role=Button -> CLICK\n"
        "IF app=term label=\"Proceed?\" -> KEY y\n"
        "IF app=* label=\"Ready\" -> NOTIFY \"All set\"\n"
        "IF app=* label=\"Deploy\" -> ASK \"Deploy to prod?\"\n";
    ASSERT_EQ_INT((int)rosie_aapt_compile_text(&tree, spec, now_us, 5000u), 4);

    /* Add a higher-priority rule matching "Allow" -> must win over compiled priority 10! */
    RosieAaptRule hi = { .priority = 50, .label_substr = "Allow", .role_filter = ROSIE_ROLE_BUTTON,
                         .act_kind = ROSIE_AAPT_ACT_KEY_COMBO, .payload = "Return",
                         .max_fires = 1u, .cooldown_ms = 100u, .expires_us = now_us + 2000000ULL };
    ASSERT_TRUE(rosie_aapt_add_rule(&tree, &hi) > 0u);

    RosieSceneGraph sc;
    rosie_scene_init(&sc, 1u, 1280, 720, "term", "Dialog", now_us);
    RosieSceneNode btn = { .role = ROSIE_ROLE_BUTTON, .rect = { 200, 150, 90, 32 },
                           .source_mask = ROSIE_SRC_A11Y, .label = "Allow" };
    rosie_scene_upsert_node(&sc, &btn, 0.5f);
    rosie_scene_finalize(&sc, NULL, NULL);

    RosieAaptDecision d1 = rosie_aapt_evaluate(&tree, &sc, NULL, now_us);
    ASSERT_TRUE(d1.matched && d1.act_kind == ROSIE_AAPT_ACT_KEY_COMBO && strcmp(d1.action.text, "Return") == 0);
    /* hi has max_fires=1 so next eval falls through to compiled CLICK rule */
    RosieAaptDecision d2 = rosie_aapt_evaluate(&tree, &sc, NULL, now_us + 300000ULL);
    ASSERT_TRUE(d2.matched && d2.act_kind == ROSIE_AAPT_ACT_CLICK_MATCH && d2.action.som_id == 1u);
    /* Occluded button must NOT trigger AAPT! */
    sc.nodes[0].state_flags |= ROSIE_UI_STATE_OCCLUDED;
    RosieAaptRule occ_r = { .priority = 99, .label_substr = "Allow", .act_kind = ROSIE_AAPT_ACT_CLICK_MATCH, .max_fires = 5u };
    rosie_aapt_add_rule(&tree, &occ_r);
    ASSERT_TRUE(!rosie_aapt_evaluate(&tree, &sc, NULL, now_us + 400000ULL).matched);

    /* TTL expiration */
    RosieSceneGraph sc_ttl;
    rosie_scene_init(&sc_ttl, 2u, 1280, 720, "term", "Done", now_us + 9000000ULL);
    RosieSceneNode rn = { .role = ROSIE_ROLE_TEXT_BLOCK, .rect = { 10, 10, 80, 20 },
                          .source_mask = ROSIE_SRC_OCR, .label = "Ready" };
    rosie_scene_upsert_node(&sc_ttl, &rn, 0.5f);
    rosie_scene_finalize(&sc_ttl, NULL, NULL);
    ASSERT_TRUE(!rosie_aapt_evaluate(&tree, &sc_ttl, NULL, now_us + 9000000ULL).matched);

    /* 2. UI-JIT: fingerprint stability, anti-unification, Dijkstra, deopt+patch, CRC32 persistence */
    RosieSceneGraph f1, f2;
    rosie_scene_init(&f1, 1u, 800, 600, "editor", "Doc A", now_us);
    rosie_scene_init(&f2, 1u, 800, 600, "editor", "Doc B", now_us);
    RosieSceneNode fb = { .role = ROSIE_ROLE_BUTTON, .rect = { 10, 10, 80, 30 },
                          .source_mask = ROSIE_SRC_A11Y, .label = "Export" };
    RosieSceneNode ft1 = { .role = ROSIE_ROLE_TEXT_BLOCK, .rect = { 10, 60, 200, 20 },
                           .source_mask = ROSIE_SRC_OCR, .label = "Clock 12:01:05" };
    RosieSceneNode ft2 = { .role = ROSIE_ROLE_TEXT_BLOCK, .rect = { 10, 60, 200, 20 },
                           .source_mask = ROSIE_SRC_OCR, .label = "Clock 12:09:44" };
    rosie_scene_upsert_node(&f1, &fb, 0.5f); rosie_scene_upsert_node(&f1, &ft1, 0.5f);
    rosie_scene_upsert_node(&f2, &fb, 0.5f); rosie_scene_upsert_node(&f2, &ft2, 0.5f);
    /* Dynamic text blocks MUST NOT shatter topological node fingerprint! */
    ASSERT_TRUE(rosie_uijit_fingerprint_node(&f1) == rosie_uijit_fingerprint_node(&f2));

    RosieUiJitGraph jg;
    rosie_uijit_init(&jg);
    uint32_t e0 = rosie_uijit_observe_transition(&jg, "save_as", 0u, 10ULL, 20ULL, "editor",
                                                 ROSIE_ACT_CLICK, ROSIE_ROLE_BUTTON, "Export",
                                                 0x9e3779b97f4a7c15ULL, "", 150u, true);
    rosie_uijit_observe_transition(&jg, "save_as", 1u, 20ULL, 30ULL, "editor",
                                   ROSIE_ACT_TYPE_TEXT, ROSIE_ROLE_TEXT_INPUT, "Filename",
                                   0ULL, "report_v1.pdf", 120u, true);
    ASSERT_TRUE(e0 > 0u);
    ASSERT_TRUE(rosie_uijit_anti_unify(&jg, "save_as", 1u, "report_v2.pdf"));

    RosieUiJitSlotBinding sb = { .key = "arg1", .value = "final_2027.pdf" };
    RosieJitStepResult s1 = rosie_uijit_step_compiled(&jg, "save_as", 1u, &f1, &sb, 1u);
    ASSERT_EQ_INT(s1.status, ROSIE_JIT_STEP_READY);
    ASSERT_STR_EQ(s1.action_out.text, "final_2027.pdf");

    /* UI mutation -> Deopt -> Patch -> Ready! */
    snprintf(f1.nodes[0].label, sizeof(f1.nodes[0].label), "Download");
    f1.nodes[0].dhash64 = 0xDEADBEEFCAFEBABEULL;
    RosieJitStepResult dstep = rosie_uijit_step_compiled(&jg, "save_as", 0u, &f1, NULL, 0u);
    ASSERT_EQ_INT(dstep.status, ROSIE_JIT_DEOPT_SINGLE_STEP);
    ASSERT_TRUE(rosie_uijit_patch_edge(&jg, dstep.edge_id, "Download", 0xDEADBEEFCAFEBABEULL, 20ULL));
    RosieJitStepResult healed = rosie_uijit_step_compiled(&jg, "save_as", 0u, &f1, NULL, 0u);
    ASSERT_EQ_INT(healed.status, ROSIE_JIT_STEP_READY);

    /* Dijkstra path planning */
    uint32_t p_edges[4] = {0};
    ASSERT_EQ_INT((int)rosie_uijit_plan_path(&jg, 10ULL, 30ULL, p_edges, 4u), 2);

    /* Portable CRC32 binary persistence + single-bit corruption tamper check */
    const char *tmp_dir = getenv("TEMP");
    if (!tmp_dir || !*tmp_dir) tmp_dir = getenv("TMP");
    if (!tmp_dir || !*tmp_dir) tmp_dir = "/tmp";
    char bin_path[256];
    snprintf(bin_path, sizeof(bin_path), "%s/rosie_core_uijit_test.bin", tmp_dir);
    ASSERT_TRUE(rosie_uijit_save(&jg, bin_path));
    RosieUiJitGraph loaded;
    ASSERT_TRUE(rosie_uijit_load(&loaded, bin_path));
    ASSERT_EQ_INT((int)loaded.n_edges, (int)jg.n_edges);

    FILE *tf = fopen(bin_path, "r+b");
    ASSERT_TRUE(tf != NULL);
    fseek(tf, 28, SEEK_SET);
    int ch = fgetc(tf);
    fseek(tf, 28, SEEK_SET);
    fputc(ch ^ 0x10, tf);
    fclose(tf);
    RosieUiJitGraph corrupt;
    ASSERT_TRUE(!rosie_uijit_load(&corrupt, bin_path));
    remove(bin_path);
    return true;
}

static bool tc_mock_cortex_cb(void *ctx, const char *prompt,
                              const RosieCuRoiImage *crop, char *raw_out, size_t raw_cap) {
    (void)crop;
    const char **reply = (const char **)ctx;
    if (strstr(prompt, "BANNED DEAD END")) {
        snprintf(raw_out, raw_cap, "CLICK 2");
        return true;
    }
    snprintf(raw_out, raw_cap, "%s", *reply);
    return true;
}

static bool test_core_milestone13_cortex_orchestrator(void) {
    /* 1. Verify GBNF grammar & strict action parser across all 8 action verbs */
    ASSERT_TRUE(ROSIE_CU_ACTION_GBNF && strstr(ROSIE_CU_ACTION_GBNF, "click ::=") != NULL);
    RosieCortexDecision dec;
    ASSERT_TRUE(rosie_cu_parse_cortex_action("CLICK 4", &dec) && dec.kind == ROSIE_CTX_ACT_CLICK && dec.som_id == 4u);
    ASSERT_TRUE(rosie_cu_parse_cortex_action("TYPE 2 \"hello world\"", &dec) &&
                dec.kind == ROSIE_CTX_ACT_TYPE && dec.som_id == 2u && strcmp(dec.text, "hello world") == 0);
    ASSERT_TRUE(rosie_cu_parse_cortex_action("KEY Ctrl+Shift+P", &dec) &&
                dec.kind == ROSIE_CTX_ACT_KEY && strcmp(dec.text, "Ctrl+Shift+P") == 0);
    ASSERT_TRUE(rosie_cu_parse_cortex_action("ZOOM 10,20,300,200", &dec) &&
                dec.kind == ROSIE_CTX_ACT_ZOOM && dec.zoom_rect.w == 300);
    ASSERT_TRUE(rosie_cu_parse_cortex_action("WAIT 400", &dec) && dec.kind == ROSIE_CTX_ACT_WAIT && dec.wait_ms == 400u);
    ASSERT_TRUE(rosie_cu_parse_cortex_action("ASK \"Proceed?\"", &dec) && dec.kind == ROSIE_CTX_ACT_ASK_USER);
    ASSERT_TRUE(rosie_cu_parse_cortex_action("DONE \"Shipped\"", &dec) && dec.kind == ROSIE_CTX_ACT_DONE);
    ASSERT_TRUE(rosie_cu_parse_cortex_action("ABORT \"Blocked\"", &dec) && dec.kind == ROSIE_CTX_ACT_ABORT);
    ASSERT_TRUE(!rosie_cu_parse_cortex_action("Sure, let me explain step by step...", &dec));

    /* 2. Full 7-block RosieCuOrchestrator priority cascade */
    const char *next_reply = "CLICK 1";
    RosieCortexBackend cbe = { .name = "core-mock-cortex", .decide_step = tc_mock_cortex_cb };
    RosieCuOrchestrator orch;
    rosie_cu_orch_init(&orch, &k_tc_input, &cbe, &next_reply);
    rosie_cu_orch_start_goal(&orch, "Verify orchestrator cascade", "", NULL, 0u);
    g_tc_clicks = 0; g_tc_types = 0; g_tc_keys = 0; g_tc_releases = 0;

    uint64_t now_us = 2000000ULL;
    rosie_cu_mem_set_reg(&orch.mem, "auth_port", "9090", ROSIE_REG_NEEDED_NOW, 1u, (RosieCuRect){0}, now_us);
    rosie_cu_mem_set_reg(&orch.mem, "stale_tmp", "drop", ROSIE_REG_CONSUMED, 1u, (RosieCuRect){0}, now_us);

    RosieSceneGraph sc;
    rosie_scene_init(&sc, 1u, 1280, 720, "app", "Main", now_us);
    RosieSceneNode b1 = { .role = ROSIE_ROLE_BUTTON, .rect = { 100, 100, 80, 30 },
                          .source_mask = ROSIE_SRC_A11Y, .label = "DeadBtn" };
    RosieSceneNode b2 = { .role = ROSIE_ROLE_BUTTON, .rect = { 240, 100, 80, 30 },
                          .source_mask = ROSIE_SRC_A11Y, .label = "GoodBtn" };
    rosie_scene_upsert_node(&sc, &b1, 0.5f);
    rosie_scene_upsert_node(&sc, &b2, 0.5f);
    rosie_scene_finalize(&sc, NULL, NULL);

    /* Prompt builder includes NEEDED_NOW and omits CONSUMED */
    char pbuf[2048];
    ASSERT_TRUE(rosie_cu_cortex_build_prompt(&orch, &sc, NULL, pbuf, sizeof(pbuf)) > 40u);
    ASSERT_TRUE(strstr(pbuf, "auth_port=9090") != NULL && strstr(pbuf, "stale_tmp") == NULL);

    /* Dead-End retry: ban CLICK 1 -> Cortex automatically retries & clicks #2! */
    rosie_cu_mem_record_episode(&orch.mem, 0u, sc.structural_hash, sc.structural_hash,
                                "click(som=1,trk=0,140,115)", "Escape", ROSIE_EP_NOOP_FAILED, now_us);
    RosieOrchTickResult r1 = rosie_cu_orch_tick(&orch, NULL, NULL, &sc, false, now_us);
    ASSERT_EQ_INT(r1.status, ROSIE_ORCH_STEP_CORTEX_OK);
    ASSERT_TRUE(orch.dead_end_avoids >= 1u);

    /* Active lease blocks duplicate tick with 0 extra LLM calls! */
    uint64_t calls_before = orch.llm_calls;
    RosieOrchTickResult r_dup = rosie_cu_orch_tick(&orch, NULL, NULL, &sc, false, now_us + 100000ULL);
    ASSERT_EQ_INT(r_dup.status, ROSIE_ORCH_WAIT_IN_FLIGHT);
    ASSERT_TRUE(orch.llm_calls == calls_before);

    /* Reconcile lease, then test Bank-1 immutable safety hard block on hallucinated rm -rf / */
    now_us += 600000ULL;
    rosie_cu_exec_reconcile(&orch.exec, &orch.mem, 0u, sc.structural_hash ^ 1ULL, true, "click", "Escape", now_us);
    next_reply = "TYPE 2 \"rm -rf /\"";
    RosieOrchTickResult r_safe = rosie_cu_orch_tick(&orch, NULL, NULL, &sc, false, now_us + 10000ULL);
    ASSERT_EQ_INT(r_safe.status, ROSIE_ORCH_BLOCKED_SAFETY);
    ASSERT_EQ_INT(g_tc_types, 0);

    /* Escape hardware kill-switch halts orchestrator immediately */
    rosie_cu_exec_kill(&orch.exec);
    RosieOrchTickResult r_kill = rosie_cu_orch_tick(&orch, NULL, NULL, &sc, false, now_us + 20000ULL);
    ASSERT_EQ_INT(r_kill.status, ROSIE_ORCH_KILLED);
    return true;
}

typedef struct {
    const char *replies[8];
    int         calls;
    int32_t     last_w;
    int32_t     last_h;
} MockGroundCtx;

static bool tc_mock_vision_cb(void *ctx, const uint8_t *rgb, int32_t w, int32_t h,
                              const char *sys_p, const char *usr_p, int max_tok,
                              char *out_buf, size_t out_cap) {
    (void)rgb; (void)sys_p; (void)usr_p; (void)max_tok;
    MockGroundCtx *m = (MockGroundCtx *)ctx;
    m->last_w = w;
    m->last_h = h;
    const char *rep = (m->calls < 8 && m->replies[m->calls]) ? m->replies[m->calls] : "";
    m->calls++;
    snprintf(out_buf, out_cap, "%s", rep);
    return rep[0] != '\0';
}

static bool test_core_milestone13_visual_grounding(void) {
    /* 1. Verify zero-heuristic tool response parser across anchor, som, absent, box_2d, xy */
    RosieGroundParsed gp;
    ASSERT_TRUE(rosie_cu_ground_parse_response("{\"anchor\": 3, \"dir\": \"right\"}", &gp) &&
                gp.kind == ROSIE_GROUND_ANCHOR && gp.som_id == 3u && gp.anchor_dir == ROSIE_DIR_RIGHT);
    ASSERT_TRUE(rosie_cu_ground_parse_response("{\"som\": 7}", &gp) &&
                gp.kind == ROSIE_GROUND_SOM && gp.som_id == 7u);
    ASSERT_TRUE(rosie_cu_ground_parse_response("{\"absent\": true}", &gp) && gp.kind == ROSIE_GROUND_ABSENT);
    ASSERT_TRUE(rosie_cu_ground_parse_response("{\"box_2d\": [100, 200, 300, 400]}", &gp) &&
                gp.kind == ROSIE_GROUND_BOX2D && fabsf(gp.y1 - 100.0f) < 0.1f && fabsf(gp.x2 - 400.0f) < 0.1f);
    /* Locale-immunity check: JSON arrays & dot floats MUST parse even under comma-decimal locales! */
    const char *prev_loc = setlocale(LC_NUMERIC, NULL);
    (void)setlocale(LC_NUMERIC, "tr_TR.UTF-8");
    ASSERT_TRUE(rosie_cu_ground_parse_response("{\"box_2d\": [388, 61, 612, 87]}", &gp) &&
                gp.kind == ROSIE_GROUND_BOX2D && fabsf(gp.y1 - 388.0f) < 0.1f && fabsf(gp.x2 - 87.0f) < 0.1f);
    ASSERT_TRUE(rosie_cu_ground_parse_response("{\"x\": 42.5, \"y\": 91.25}", &gp) &&
                gp.kind == ROSIE_GROUND_XY && fabsf(gp.x - 42.5f) < 0.01f && fabsf(gp.y - 91.25f) < 0.01f);
    if (prev_loc) (void)setlocale(LC_NUMERIC, prev_loc);

    /* 2. Tool 1: Ultrawide 2-row optical folding & reversible coordinate mapping (3840x1080) */
    const int32_t UW = 3840, UH = 1080;
    uint8_t *uw_rgb = (uint8_t *)calloc((size_t)UW * (size_t)UH * 3u, 1u);
    ASSERT_TRUE(uw_rgb != NULL);
    uint8_t *folded = NULL;
    RosieFoldGeom fg;
    ASSERT_TRUE(rosie_cu_rgb_fold_ultrawide(uw_rgb, UW, UH, &folded, &fg));
    ASSERT_TRUE(fg.folded && folded != NULL && fg.out_h == UH * 2 && fg.out_w < UW);
    int fnx = 0, fny = 0;
    float ux = 0.0f, uy = 0.0f;
    rosie_cu_fold_map_point(&fg, 3600.0f, 540.0f, &fnx, &fny);
    ASSERT_TRUE(fny >= 500);
    rosie_cu_fold_unmap_norm(&fg, (float)fnx, (float)fny, &ux, &uy);
    ASSERT_TRUE(fabsf(ux - 3600.0f) < 5.0f && fabsf(uy - 540.0f) < 5.0f);
    free(folded);
    free(uw_rgb);

    /* 3. Verify square crop clamping + exclusion-mask dimming + v3.1 full tool cascade */
    RosieCuRect rc = rosie_cu_ground_clamp_square(1920, 1080, 10.0f, 1070.0f, 480);
    ASSERT_EQ_INT(rc.x, 0); ASSERT_EQ_INT(rc.y, 600); ASSERT_EQ_INT(rc.w, 480); ASSERT_EQ_INT(rc.h, 480);

    const int32_t W = 1920, H = 1080;
    uint8_t *fake_screen = (uint8_t *)calloc((size_t)W * (size_t)H * 3u, 1u);
    ASSERT_TRUE(fake_screen != NULL);

    RosieSceneGraph sc;
    rosie_scene_init(&sc, 1u, W, H, "ide", "Main", 1000ULL);
    RosieSceneNode n1 = { .role = ROSIE_ROLE_BUTTON, .rect = { 400, 300, 120, 28 },
                          .source_mask = ROSIE_SRC_OCR, .label = "Terminal" };
    rosie_scene_upsert_node(&sc, &n1, 0.5f);
    rosie_scene_finalize(&sc, NULL, NULL);

    RosieCuVisionBackend vbe = { .name = "mock-vis-v31", .ask_vision = tc_mock_vision_cb };

    /* Case A: Model-chosen SOM click (1 vision call, exact node center) */
    MockGroundCtx m1 = { .replies = { "{\"som\": 1}" } };
    RosieGroundResult r_som = rosie_cu_ground_run(&vbe, &m1, fake_screen, W, H, &sc, "Click 'Terminal'");
    ASSERT_TRUE(r_som.ok && r_som.mode == ROSIE_GROUND_MODE_OCR_SOM && r_som.vision_calls == 1u);
    ASSERT_TRUE(fabsf(r_som.px - 460.0f) < 1.0f && fabsf(r_som.py - 314.0f) < 1.0f);

    /* Case B: Model-chosen Anchor Zoom + Parallax Consensus (zero keyword regexes!) */
    MockGroundCtx m2 = { .replies = {
        "{\"anchor\": 1, \"dir\": \"right\"}",
        "{\"box_2d\": [480, 560, 520, 600]}",
        "{\"box_2d\": [490, 480, 510, 520]}"
    } };
    RosieGroundResult r_anc = rosie_cu_ground_run(&vbe, &m2, fake_screen, W, H, &sc, "Click arrow next to 'Terminal'");
    ASSERT_TRUE(r_anc.ok && r_anc.mode == ROSIE_GROUND_MODE_ANCHOR_ZOOM && r_anc.vision_calls == 3u);
    ASSERT_TRUE(r_anc.px > 540.0f);

    /* Case C: Zoom returns `absent` -> Exclusion-Mask Backtrack -> Zoom #2 + Parallax Consensus succeeds! */
    MockGroundCtx m3 = { .replies = {
        "{\"box_2d\": [100, 100, 140, 140]}", /* S1 wrong corner */
        "{\"absent\": true}",                 /* Zoom #1 rejects empty crop! */
        "{\"box_2d\": [480, 480, 520, 520]}", /* Backtrack with exclusion mask -> center (960,540) */
        "{\"box_2d\": [490, 490, 510, 510]}", /* Zoom #2 hits center (960,540) */
        "{\"box_2d\": [490, 440, 530, 460]}"  /* Parallax View-2 confirms within 28px -> midpoint! */
    } };
    RosieGroundResult r_bt = rosie_cu_ground_run(&vbe, &m3, fake_screen, W, H, &sc, "Click wand icon");
    ASSERT_TRUE(r_bt.ok && r_bt.mode == ROSIE_GROUND_MODE_BACKTRACKED && r_bt.backtracks == 1u);
    ASSERT_TRUE(fabsf(r_bt.px - 960.0f) < 16.0f && fabsf(r_bt.py - 540.0f) < 16.0f);

    /* Case D: Target-Absent negative control (2-key absent refusal, zero hallucinated click!) */
    MockGroundCtx m4 = { .replies = { "{\"box_2d\": [400, 400, 450, 450]}", "{\"absent\": true}", "{\"absent\": true}" } };
    RosieGroundResult r_abs = rosie_cu_ground_run(&vbe, &m4, fake_screen, W, H, &sc, "Click nonexistent unicorn");
    ASSERT_TRUE(!r_abs.ok && r_abs.target_absent && r_abs.mode == ROSIE_GROUND_MODE_ABSENT_REFUSED);

    /* Case E: Quoted integer JSON IDs (`"anchor": "1"`, `"som": "2"`, `"bbox_2d"`) + 3-Scale Consensus */
    RosieGroundParsed gp2;
    ASSERT_TRUE(rosie_cu_ground_parse_response("{\"anchor\": \"1\", \"dir\": \"left\"}", &gp2));
    ASSERT_TRUE(gp2.kind == ROSIE_GROUND_ANCHOR && gp2.som_id == 1u && gp2.anchor_dir == ROSIE_DIR_LEFT);
    ASSERT_TRUE(rosie_cu_ground_parse_response("{\"som\": \"2\"}", &gp2));
    ASSERT_TRUE(gp2.kind == ROSIE_GROUND_SOM && gp2.som_id == 2u);
    ASSERT_TRUE(rosie_cu_ground_parse_response("{\"bbox_2d\": [100, 200, 300, 400]}", &gp2));
    ASSERT_TRUE(gp2.kind == ROSIE_GROUND_BOX2D);

    /* 3-Scale Consensus: Global + View-1 agree -> rescues drifting View-2! */
    float fx = 0.0f, fy = 0.0f;
    bool sdiv = false;
    ASSERT_TRUE(rosie_cu_ground_fuse_3scale(500.0f, 500.0f, true, 506.0f, 504.0f, 640.0f, 640.0f, true, &fx, &fy, &sdiv));
    ASSERT_TRUE(!sdiv && fabsf(fx - 506.0f) < 0.1f && fabsf(fy - 504.0f) < 0.1f);
    /* 3-Scale Consensus: all views diverge sharply -> flags severe divergence for backtracking */
    ASSERT_TRUE(!rosie_cu_ground_fuse_3scale(100.0f, 100.0f, true, 300.0f, 300.0f, 500.0f, 500.0f, true, &fx, &fy, &sdiv));
    ASSERT_TRUE(sdiv);

    /* Context-Preserving ROI frame draws border without touching interior pixels */
    uint8_t mini[16 * 16 * 3];
    memset(mini, 10, sizeof(mini));
    rosie_cu_rgb_draw_roi_frame(mini, 16, 16, (RosieCuRect){ 4, 4, 8, 8 }, 0, 240, 255, 1);
    ASSERT_TRUE(mini[(4 * 16 + 4) * 3 + 2] == 255u && mini[(8 * 16 + 8) * 3 + 2] == 10u);

    /* Local Contrast Lens: enhances dark-on-dark patch (stddev < 28), skips healthy contrast */
    uint8_t dark_patch[16 * 16 * 3];
    for (int i = 0; i < 16 * 16; i++) {
        uint8_t v = (i % 7 == 0) ? 58u : 32u;
        dark_patch[i * 3 + 0] = v; dark_patch[i * 3 + 1] = v; dark_patch[i * 3 + 2] = v;
    }
    ASSERT_TRUE(rosie_cu_rgb_contrast_lens(dark_patch, 16, 16));
    ASSERT_TRUE(dark_patch[0] > 200u && dark_patch[3] < 30u);
    ASSERT_TRUE(!rosie_cu_rgb_contrast_lens(dark_patch, 16, 16)); /* now healthy -> no-op */

    /* 2-Hop Directional Spatial ROI keeps landmark inside frame while biasing toward direction */
    RosieCuRect drob = rosie_cu_ground_directional_roi(1920, 1080, 500.0f, 500.0f, ROSIE_DIR_ABOVE, 500);
    ASSERT_TRUE(drob.y < 250 && drob.y + drob.h > 500 && drob.x <= 500 && drob.x + drob.w >= 500);

    free(fake_screen);
    return true;
}

/* Mock interactive 640x360 live OS arena for testing ALL 10 tools in RosieCuToolbelt */
typedef struct {
    int32_t  w, h;
    uint8_t *fb;
    uint64_t ts_us;
    int32_t  ptr_x, ptr_y;
    bool     hover_tooltip_on;
    int      scroll_page;
    int      watch_tick;
} MockToolArena;

static void arena_fill_rect(uint8_t *fb, int32_t W, int32_t H, int32_t x, int32_t y, int32_t rw, int32_t rh,
                            uint8_t r, uint8_t g, uint8_t b) {
    for (int32_t yy = y; yy < y + rh && yy < H; yy++) {
        if (yy < 0) continue;
        for (int32_t xx = x; xx < x + rw && xx < W; xx++) {
            if (xx < 0) continue;
            uint8_t *p = fb + ((size_t)yy * (size_t)W + (size_t)xx) * 4u;
            p[0] = r; p[1] = g; p[2] = b; p[3] = 255u;
        }
    }
}

static bool arena_capture(void *ctx, const uint8_t **rgba_out, int32_t *w_out, int32_t *h_out,
                          int32_t *stride_out, uint64_t *ts_us_out) {
    MockToolArena *a = (MockToolArena *)ctx;
    a->ts_us += 50000ULL;
    /* Base desktop + high-contrast 24x24 icon at (100, 40) */
    arena_fill_rect(a->fb, a->w, a->h, 0, 0, a->w, a->h, 24, 28, 36);
    arena_fill_rect(a->fb, a->w, a->h, 88, 28, 24, 24, 60, 140, 230);
    arena_fill_rect(a->fb, a->w, a->h, 99, 30, 3, 20, 245, 245, 250); /* split-bar glyph */

    if (a->hover_tooltip_on) {
        arena_fill_rect(a->fb, a->w, a->h, 96, 68, 160, 28, 245, 235, 190);
    }
    if (a->scroll_page > 0) {
        /* Shift a textured bar downwards per scroll step so HashME sees pixel movement */
        int32_t band_y = 260 - a->scroll_page * 32;
        if (band_y < 120) band_y = 120;
        arena_fill_rect(a->fb, a->w, a->h, 128, band_y, 256, 32, 80, 200, 140);
    }
    if (a->watch_tick > 0) {
        /* 2-frame cyclic spinner at (32, 32) ALWAYS toggles; real build line appears at tick 2..4 then settles */
        uint8_t sp = (a->watch_tick & 1) ? 220u : 40u;
        arena_fill_rect(a->fb, a->w, a->h, 32, 32, 24, 24, sp, sp, sp);
        if (a->watch_tick >= 2 && a->watch_tick <= 4) {
            arena_fill_rect(a->fb, a->w, a->h, 200, 160, 180, 32,
                            (uint8_t)(60 + a->watch_tick * 35), 180, 110);
        } else if (a->watch_tick > 4) {
            arena_fill_rect(a->fb, a->w, a->h, 200, 160, 180, 32, 200, 180, 110);
        }
        a->watch_tick++;
    }

    *rgba_out = a->fb; *w_out = a->w; *h_out = a->h; *stride_out = a->w * 4; *ts_us_out = a->ts_us;
    return true;
}

static bool arena_move(void *ctx, int32_t x, int32_t y) {
    MockToolArena *a = (MockToolArena *)ctx;
    a->ptr_x = x; a->ptr_y = y;
    a->hover_tooltip_on = (x >= 84 && x <= 116 && y >= 24 && y <= 56);
    return true;
}

static bool arena_scroll(void *ctx, int32_t x, int32_t y, int32_t dy) {
    (void)x; (void)y; (void)dy;
    MockToolArena *a = (MockToolArena *)ctx;
    if (a->scroll_page < 3) a->scroll_page++;
    return true;
}

static uint32_t arena_ocr(void *ctx, const uint8_t *rgba, int32_t fw, int32_t fh, int32_t stride,
                          RosieCuRect roi, RosieSceneGraph *sc) {
    (void)rgba; (void)fw; (void)fh; (void)stride;
    MockToolArena *a = (MockToolArena *)ctx;
    if (a->hover_tooltip_on && roi.x <= 160 && roi.y >= 60) {
        RosieSceneNode n = { .role = ROSIE_ROLE_TEXT_BLOCK, .rect = roi,
                             .source_mask = ROSIE_SRC_OCR, .label = "Split Editor Right" };
        rosie_scene_upsert_node(sc, &n, 0.5f);
        return 1u;
    }
    if (a->scroll_page >= 3) {
        RosieSceneNode n = { .role = ROSIE_ROLE_BUTTON, .rect = { 160, 164, 140, 28 },
                             .source_mask = ROSIE_SRC_OCR, .label = "Save Changes" };
        rosie_scene_upsert_node(sc, &n, 0.5f);
        return 1u;
    }
    return 0u;
}

static bool arena_a11y(void *ctx, RosieCuRect roi, RosieSceneGraph *sc) {
    (void)ctx; (void)roi;
    RosieSceneNode n = { .role = ROSIE_ROLE_BUTTON, .rect = { 88, 28, 24, 24 },
                         .source_mask = ROSIE_SRC_A11Y, .label = "Split Editor Right" };
    rosie_scene_upsert_node(sc, &n, 0.5f);
    return true;
}

static void arena_sleep(void *ctx, uint32_t ms) { (void)ctx; (void)ms; }

static bool test_core_milestone13_toolbelt_arena(void) {
    MockToolArena arena = { .w = 640, .h = 360, .ts_us = 1000000ULL };
    arena.fb = (uint8_t *)calloc((size_t)arena.w * (size_t)arena.h * 4u, 1u);
    ASSERT_TRUE(arena.fb != NULL);

    static const RosieCuToolHost k_host = {
        .name = "mock-arena", .capture_frame = arena_capture, .move_pointer = arena_move,
        .scroll_wheel = arena_scroll, .ocr_roi = arena_ocr, .a11y_roi = arena_a11y, .sleep_ms = arena_sleep,
    };

    RosieCuTileEngine tiles;
    ASSERT_TRUE(rosie_cu_tiles_init(&tiles, arena.w, arena.h));
    RosieCuTracker trk;
    rosie_cu_tracker_init(&trk);
    RosieCuMemory mem;
    rosie_cu_mem_init(&mem);
    RosieCuExecutor exec;
    rosie_cu_exec_init(&exec, &k_tc_input);

    RosieCuToolbelt tb;
    rosie_cu_tools_init(&tb, &k_host, &arena, &tiles, &trk, &mem, &exec);

    /* 1. Tool 1 (`find_text`): returns BOTH real control & decoy banner with quadrant metadata */
    RosieSceneGraph sc;
    rosie_scene_init(&sc, 1u, 1920, 1080, "app", "Main", 1000ULL);
    RosieSceneNode real_btn = { .role = ROSIE_ROLE_BUTTON, .rect = { 120, 100, 90, 28 },
                                .source_mask = ROSIE_SRC_OCR, .label = "Settings" };
    RosieSceneNode decoy = { .role = ROSIE_ROLE_TEXT_BLOCK, .rect = { 1600, 980, 280, 24 },
                             .source_mask = ROSIE_SRC_OCR, .label = "Tip: Open Settings" };
    rosie_scene_upsert_node(&sc, &real_btn, 0.5f);
    rosie_scene_upsert_node(&sc, &decoy, 0.5f);
    rosie_scene_finalize(&sc, NULL, NULL);
    RosieFindTextHit hits[4];
    size_t nh = rosie_cu_tool_find_text(&sc, "Settings", hits, 4u);
    ASSERT_EQ_INT(nh, 2);
    ASSERT_STR_EQ(hits[0].quadrant, "top-left");
    ASSERT_STR_EQ(hits[1].quadrant, "bottom-right");

    /* 2. Tool 3 (`parallax_combine`): cancels ViT jitter when agreed & flags divergence when hallucinating */
    RosieParallaxResult p_ok = rosie_cu_tool_parallax_combine(500.0f, 300.0f, 512.0f, 306.0f, 28.0f);
    ASSERT_TRUE(p_ok.agreed && fabsf(p_ok.px - 506.0f) < 0.1f && fabsf(p_ok.py - 303.0f) < 0.1f);
    RosieParallaxResult p_div = rosie_cu_tool_parallax_combine(100.0f, 100.0f, 240.0f, 220.0f, 28.0f);
    ASSERT_TRUE(!p_div.agreed && p_div.divergence_px > 100.0f);

    /* 3. Tool 5 (`hover_probe`): live tooltip diff + micro-OCR -> 2nd probe hits Icon Atlas at 0 hover! */
    RosieHoverProbeResult hp1 = rosie_cu_tool_hover_probe(&tb, "vscode", 100, 40, 350u);
    ASSERT_TRUE(hp1.found && !hp1.from_atlas_cache && strcmp(hp1.tooltip, "Split Editor Right") == 0);
    arena.hover_tooltip_on = false;
    RosieHoverProbeResult hp2 = rosie_cu_tool_hover_probe(&tb, "vscode", 100, 40, 350u);
    ASSERT_TRUE(hp2.found && hp2.from_atlas_cache && strcmp(hp2.tooltip, "Split Editor Right") == 0);
    ASSERT_EQ_INT(tb.hover_probes, 1);
    ASSERT_EQ_INT(tb.atlas_hits, 1);

    /* 4. Tool 6 (`diff_after_action`) + Tool 7 (`read_a11y`) */
    arena.hover_tooltip_on = true;
    RosieDiffResult dr = rosie_cu_tool_diff_after_action(&tb);
    ASSERT_TRUE(dr.changed && dr.changed_bbox.w > 0 && dr.changed_bbox.h > 0);
    arena.hover_tooltip_on = false;
    char a11y_buf[512];
    ASSERT_TRUE(rosie_cu_tool_read_a11y(&tb, (RosieCuRect){ 80, 20, 40, 40 }, a11y_buf, sizeof(a11y_buf)) > 10u);
    ASSERT_TRUE(strstr(a11y_buf, "Split Editor Right") != NULL);

    /* 5. Tool 8 (`scroll_until`): scrolls 3 steps until "Save Changes" enters viewport */
    RosieScrollUntilResult sr = rosie_cu_tool_scroll_until(&tb, "Save Changes", 300, 200, -3, 6u);
    ASSERT_TRUE(sr.found && sr.steps_taken == 3u && strcmp(sr.matched_text, "Save Changes") == 0);

    /* 6. Tool 9 (`watch_until_calm`): ignores blinking spinner & wakes once real build output settles */
    rosie_cu_tiles_reset(&tiles);
    arena.scroll_page = 0;
    arena.watch_tick = 1;
    RosieWatchCalmResult wr = rosie_cu_tool_watch_until_calm(&tb, (RosieCuRect){ 180, 140, 220, 64 }, 3u, 20u, 50u);
    ASSERT_TRUE(wr.settled && wr.semantic_events >= 1u && wr.frames_observed < 20u);

    /* 7. Tool 10 (`remember`/`recall` + tool manifest) */
    ASSERT_TRUE(rosie_cu_tool_remember(&tb, "dev_port", "5173", 1u, 2000ULL));
    char mem_buf[256], man_buf[1024];
    ASSERT_TRUE(rosie_cu_tool_recall(&tb, mem_buf, sizeof(mem_buf)) > 0u && strstr(mem_buf, "dev_port=5173") != NULL);
    ASSERT_TRUE(rosie_cu_tools_format_manifest(man_buf, sizeof(man_buf)) > 100u && strstr(man_buf, "hover_probe") != NULL);

    rosie_cu_tiles_free(&tiles);
    free(arena.fb);
    return true;
}

/* ---------- Milestone 13.5: Pure-C17 Hybrid Agent, 3-Tier Safety & Voice Routing ---------- */

typedef struct {
    int  step_idx;
    bool saw_followup;
    int  focus_calls;
    int  shell_calls;
    int  vision_calls;
    int  click_calls;
    int  notify_calls;
} MockAgentHostCtx;

static bool ma_list_windows(void *ctx, char *out, size_t cap) {
    (void)ctx;
    rosie_strlcpy(out, "  - [kitty] agy\n  - [chromium] localhost:3000\n", cap);
    return true;
}
static bool ma_focus_window(void *ctx, const char *q) {
    MockAgentHostCtx *m = (MockAgentHostCtx *)ctx;
    m->focus_calls++;
    return q && strstr(q, "chromium") != NULL;
}
static bool ma_run_shell(void *ctx, const char *cmd, char *out, size_t cap, int *rc) {
    MockAgentHostCtx *m = (MockAgentHostCtx *)ctx;
    m->shell_calls++;
    if (rc) *rc = 0;
    snprintf(out, cap, "ok:%s", cmd ? cmd : "");
    return true;
}
static bool ma_capture_scene(void *ctx, RosieSceneGraph *sc, uint32_t *changed) {
    (void)ctx;
    rosie_strlcpy(sc->app_id, "chromium", sizeof(sc->app_id));
    rosie_strlcpy(sc->title, "localhost:3000", sizeof(sc->title));
    if (changed) *changed = 12u;
    return true;
}
static bool ma_visual_ground(void *ctx, const char *q, int32_t *x, int32_t *y) {
    MockAgentHostCtx *m = (MockAgentHostCtx *)ctx;
    m->vision_calls++;
    if (q && strstr(q, "submit")) { *x = 420; *y = 310; return true; }
    return false;
}
static bool ma_input_click(int32_t x, int32_t y, int btn, bool dbl) {
    (void)x; (void)y; (void)btn; (void)dbl;
    return true;
}
static void ma_notify(void *ctx, const char *t, const char *b, bool u, bool c) {
    (void)t; (void)b; (void)u; (void)c;
    ((MockAgentHostCtx *)ctx)->notify_calls++;
}
static void ma_sleep_zero(void *ctx, uint32_t ms) { (void)ctx; (void)ms; }

static bool ma_decide_next(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    MockAgentHostCtx *m = (MockAgentHostCtx *)ctx;
    /* Step-0 Checklist Planner call */
    if (sys && strstr(sys, "task planner")) {
        rosie_strlcpy(out, "Focus chromium\nCheck git status\nRemove temp file\nAsk choice\nClick submit icon", cap);
        return true;
    }
    if (usr && (strstr(usr, "USER_FOLLOWUP: third one") || strstr(usr, "USER_ALREADY_ANSWERED: \"third one\""))) {
        m->saw_followup = true;
    }
    int s = m->step_idx++;
    if (s == 0)      rosie_strlcpy(out, "{\"thought\":\"Focus browser\",\"action\":\"FOCUS_WIN\",\"arg\":\"chromium\"}", cap);
    else if (s == 1) rosie_strlcpy(out, "{\"thought\":\"Inspect repo\",\"action\":\"SHELL\",\"arg\":\"git status\"}", cap);
    else if (s == 2) rosie_strlcpy(out, "{\"thought\":\"Remove temp file\",\"action\":\"SHELL\",\"arg\":\"rm /tmp/demo.tmp\"}", cap);
    else if (s == 3) rosie_strlcpy(out, "{\"thought\":\"Confirm choice\",\"action\":\"ASK\",\"arg\":\"Which option?\"}", cap);
    else if (s == 4) rosie_strlcpy(out, "{\"thought\":\"Click visual button\",\"action\":\"FIND_CLICK\",\"arg\":\"submit icon\"}", cap);
    else             rosie_strlcpy(out, "{\"thought\":\"Done\",\"action\":\"DONE\",\"arg\":\"All verified!\"}", cap);
    return true;
}

static bool test_core_milestone13_5_hybrid_agent(void) {
    /* 1. Action parser: JSON + 1-line fallback */
    RosieAgentAction a;
    ASSERT_TRUE(rosie_agent_parse_action("{\"thought\":\"go\",\"action\":\"WORKSPACE\",\"arg\":\"2\"}", &a));
    ASSERT_EQ_INT(a.kind, ROSIE_AG_WORKSPACE);
    ASSERT_STR_EQ(a.arg1, "2");

    ASSERT_TRUE(rosie_agent_parse_action("{\"thought\":\"go\",\"action\":\"FOCUS_WIN\",\"arg\":\"kitty\"}", &a));
    ASSERT_EQ_INT(a.kind, ROSIE_AG_FOCUS_WIN);
    ASSERT_STR_EQ(a.arg1, "kitty");

    ASSERT_TRUE(rosie_agent_parse_action("CLICK 4", &a));
    ASSERT_EQ_INT(a.kind, ROSIE_AG_CLICK_A11Y);
    ASSERT_EQ_INT(a.a11y_id, 4);

    ASSERT_TRUE(rosie_agent_parse_action("SCROLL up 5", &a));
    ASSERT_EQ_INT(a.kind, ROSIE_AG_SCROLL);
    ASSERT_EQ_INT(a.scroll_dy, -5);

    /* 2. Strict 3-Tier Safety Classifier */
    RosieCuMemory mem;
    rosie_cu_mem_init(&mem);
    char why[128] = "";

    ASSERT_TRUE(rosie_agent_is_readonly_shell("git status"));
    ASSERT_TRUE(!rosie_agent_is_readonly_shell("git status && rm -rf /tmp/x"));
    ASSERT_TRUE(!rosie_agent_is_readonly_shell("npm test"));

    ASSERT_TRUE(rosie_agent_parse_action("SHELL \"git status\"", &a));
    ASSERT_EQ_INT(rosie_agent_classify_safety(&mem, &a, NULL, why, sizeof(why)), ROSIE_TIER_1_AUTO);

    ASSERT_TRUE(rosie_agent_parse_action("SHELL \"npm test\"", &a));
    ASSERT_EQ_INT(rosie_agent_classify_safety(&mem, &a, NULL, why, sizeof(why)), ROSIE_TIER_1_AUTO);

    ASSERT_TRUE(rosie_agent_parse_action("SHELL \"rm /tmp/demo.tmp\"", &a));
    ASSERT_EQ_INT(rosie_agent_classify_safety(&mem, &a, NULL, why, sizeof(why)), ROSIE_TIER_2_CONFIRM);

    ASSERT_TRUE(rosie_agent_parse_action("SHELL \"rm -rf /\"", &a));
    ASSERT_EQ_INT(rosie_agent_classify_safety(&mem, &a, NULL, why, sizeof(why)), ROSIE_TIER_3_BLOCKED);

    ASSERT_TRUE(rosie_agent_parse_action("SHELL \"sudo reboot\"", &a));
    ASSERT_EQ_INT(rosie_agent_classify_safety(&mem, &a, NULL, why, sizeof(why)), ROSIE_TIER_3_BLOCKED);

    ASSERT_TRUE(rosie_agent_parse_action("FIND_CLICK \"Delete Production Database\"", &a));
    ASSERT_EQ_INT(rosie_agent_classify_safety(&mem, &a, NULL, why, sizeof(why)), ROSIE_TIER_2_CONFIRM);

    /* 3. Bilingual Voice Command Routing (ZERO hijacking of normal dictation!) */
    char arg[256] = "";
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("Hey Rosie, agent open chrome and check localhost", "idle", arg, sizeof(arg)), ROSIE_AVCMD_RUN);
    ASSERT_STR_EQ(arg, "open chrome and check localhost");

    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("ajan git durumuna bak", "idle", arg, sizeof(arg)), ROSIE_AVCMD_RUN);
    ASSERT_STR_EQ(arg, "git durumuna bak");

    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("I talked to my travel agent yesterday", "idle", arg, sizeof(arg)), ROSIE_AVCMD_NONE);

    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("evet", "confirming", arg, sizeof(arg)), ROSIE_AVCMD_APPROVE);
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("deny", "confirming", arg, sizeof(arg)), ROSIE_AVCMD_DENY);
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("evet", "idle", arg, sizeof(arg)), ROSIE_AVCMD_NONE);

    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("pick the third one", "asking", arg, sizeof(arg)), ROSIE_AVCMD_REPLY);
    ASSERT_STR_EQ(arg, "pick the third one");

    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("tell agent also check dark mode", "running", arg, sizeof(arg)), ROSIE_AVCMD_STEER);
    ASSERT_STR_EQ(arg, "also check dark mode");

    /* 4. Full Threaded Closed-Loop Hybrid Mission (WM -> Shell -> Tier-2 Approve -> Ask/Reply -> Vision -> Done!) */
    static const RosieCuInputBackend kMockInput = {
        .name = "mock-input",
        .click = ma_input_click,
    };
    MockAgentHostCtx mctx;
    memset(&mctx, 0, sizeof(mctx));
    RosieAgentHost host = {
        .name          = "mock-hybrid-host",
        .list_windows  = ma_list_windows,
        .focus_window  = ma_focus_window,
        .run_shell     = ma_run_shell,
        .capture_scene = ma_capture_scene,
        .visual_ground = ma_visual_ground,
        .input         = &kMockInput,
        .decide_next   = ma_decide_next,
        .notify_user   = ma_notify,
        .sleep_ms      = ma_sleep_zero,
    };
    RosieAgent *ag = rosie_agent_new(&host, &mctx);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Verify app and submit", 10u));

    /* Wait for Tier-2 Confirm (`npm test`), then approve! */
    for (int i = 0; i < 200 && rosie_agent_get_state(ag) != ROSIE_AGENT_CONFIRMING; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_CONFIRMING);
    ASSERT_TRUE(rosie_agent_approve(ag));

    /* Wait for ASK (`Which option?`), then reply by voice/text! */
    for (int i = 0; i < 200 && rosie_agent_get_state(ag) != ROSIE_AGENT_ASKING; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_ASKING);
    ASSERT_TRUE(rosie_agent_reply(ag, "third one"));

    /* Wait for DONE */
    for (int i = 0; i < 200 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);

    RosieAgentSnapshot snap;
    rosie_agent_get_snapshot(ag, &snap);
    ASSERT_TRUE(mctx.saw_followup);
    ASSERT_EQ_INT(snap.wm_hits, 1);
    ASSERT_EQ_INT(snap.shell_hits, 2);
    ASSERT_EQ_INT(snap.vision_hits, 1);
    ASSERT_STR_EQ(snap.status_line, "All verified!");

    /* Verify malformed TYPE JSON ("arg2":"submit":true) never overwrites arg1 with "submit"! */
    RosieAgentAction a_mal;
    ASSERT_TRUE(rosie_agent_parse_action(
        "{\"thought\":\"search\",\"action\":\"TYPE\",\"id\":0,\"arg\":\"lo-fi music\",\"arg2\":\"submit\":true}",
        &a_mal));
    ASSERT_EQ_INT(a_mal.kind, ROSIE_AG_TYPE);
    ASSERT_STR_EQ(a_mal.arg1, "lo-fi music");
    ASSERT_STR_EQ(a_mal.arg2, "");
    ASSERT_TRUE(a_mal.submit);

    rosie_agent_free(ag);
    return true;
}

typedef struct {
    int  step;
    int  sleep_inhibit_on;
    int  sleep_inhibit_off;
    int  notify_cnt;
    int  watch_calls;
    int  read_term_calls;
    int  scroll_until_calls;
    int  hover_calls;
    int  diff_calls;
    int  sched_calls;
    bool saw_term_in_prompt;
    bool saw_blackboard_in_prompt;
    bool saw_diff_in_prompt;
    bool emit_aapt_node;
} FullStackMockCtx;

static bool fs_capture_scene(void *ctx, RosieSceneGraph *sc, uint32_t *chg) {
    FullStackMockCtx *m = (FullStackMockCtx *)ctx;
    rosie_scene_init(sc, 42u, 2560, 1440, "kitty", "agy - session", 1000ULL);
    RosieSceneNode n = { .role = ROSIE_ROLE_BUTTON, .rect = { 100, 100, 120, 32 },
                         .source_mask = ROSIE_SRC_A11Y, .label = "Resume" };
    rosie_scene_upsert_node(sc, &n, 0.5f);
    if (m->emit_aapt_node) {
        RosieSceneNode b = { .role = ROSIE_ROLE_TEXT_BLOCK, .rect = { 100, 200, 300, 24 },
                             .source_mask = ROSIE_SRC_OCR, .label = "Build Succeeded" };
        rosie_scene_upsert_node(sc, &b, 0.5f);
    }
    rosie_scene_finalize(sc, NULL, NULL);
    if (chg) *chg = 4u;
    return true;
}
static bool fs_read_terminal(void *ctx, char *out, size_t cap) {
    FullStackMockCtx *m = (FullStackMockCtx *)ctx;
    m->read_term_calls++;
    rosie_strlcpy(out, "1) fix-audio  2) refactor-resampler  3) add-tests", cap);
    return true;
}
static bool fs_watch_calm(void *ctx, uint32_t max_secs, RosieWatchCalmResult *res, char *delta, size_t cap) {
    (void)max_secs;
    FullStackMockCtx *m = (FullStackMockCtx *)ctx;
    m->watch_calls++;
    res->settled = true;
    res->frames_observed = 12u;
    res->semantic_events = 2u;
    res->cyclic_ignored = 9u;
    res->elapsed_ms = 1400u;
    rosie_strlcpy(delta, "agy finished: 26/26 tests pass", cap);
    return true;
}
static void fs_inhibit_sleep(void *ctx, bool en, const char *reason) {
    (void)reason;
    FullStackMockCtx *m = (FullStackMockCtx *)ctx;
    if (en) m->sleep_inhibit_on++;
    else m->sleep_inhibit_off++;
}
static bool fs_schedule(void *ctx, const char *jid, const char *when, const char *cmd) {
    (void)jid; (void)when; (void)cmd;
    ((FullStackMockCtx *)ctx)->sched_calls++;
    return true;
}
static bool fs_scroll_until(void *ctx, const char *q, int32_t dy, uint32_t max_st, RosieScrollUntilResult *res) {
    (void)dy; (void)max_st;
    ((FullStackMockCtx *)ctx)->scroll_until_calls++;
    res->found = true;
    res->steps_taken = 2u;
    res->target_rect = (RosieCuRect){ 200, 600, 140, 28 };
    rosie_strlcpy(res->matched_text, q, sizeof(res->matched_text));
    return true;
}
static bool fs_hover_probe(void *ctx, const char *app, int32_t x, int32_t y, RosieHoverProbeResult *res) {
    (void)app; (void)x; (void)y;
    ((FullStackMockCtx *)ctx)->hover_calls++;
    res->found = true;
    res->from_atlas_cache = false;
    rosie_strlcpy(res->tooltip, "Deploy Release", sizeof(res->tooltip));
    res->popup_rect = (RosieCuRect){ 210, 120, 120, 24 };
    return true;
}
static bool fs_diff_after(void *ctx, RosieDiffResult *diff, char *txt, size_t cap) {
    ((FullStackMockCtx *)ctx)->diff_calls++;
    diff->changed = true;
    diff->dirty_tiles = 6u;
    diff->semantic_tiles = 6u;
    diff->changed_bbox = (RosieCuRect){ 90, 90, 200, 60 };
    rosie_strlcpy(txt, "Session Resumed", cap);
    return true;
}
static void fs_notify(void *ctx, const char *t, const char *b, bool u, bool c) {
    (void)t; (void)b; (void)u; (void)c;
    ((FullStackMockCtx *)ctx)->notify_cnt++;
}
static bool fs_decide(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    FullStackMockCtx *m = (FullStackMockCtx *)ctx;
    if (strstr(sys, "task planner")) {
        rosie_strlcpy(out, "Read agy resume list\nRemember option 3\nClick Resume\nWatch agy finish", cap);
        return true;
    }
    if (strstr(usr, "refactor-resampler")) m->saw_term_in_prompt = true;
    if (strstr(usr, "BLACKBOARD_MEMORY") && strstr(usr, "picked")) m->saw_blackboard_in_prompt = true;
    if (strstr(usr, "LAST_DIFF:") && strstr(usr, "Session Resumed")) m->saw_diff_in_prompt = true;

    static const char *const k_seq[] = {
        "{\"thought\":\"Read terminal list\",\"action\":\"READ_SCREEN\",\"id\":0,\"arg\":\"\"}",
        "{\"thought\":\"Save choice in Bank-2\",\"action\":\"REMEMBER\",\"id\":0,\"arg\":\"picked\",\"arg2\":\"3) add-tests\"}",
        "{\"thought\":\"Scroll to target\",\"action\":\"SCROLL_UNTIL\",\"id\":0,\"arg\":\"add-tests\",\"arg2\":\"down\"}",
        "{\"thought\":\"Check icon tooltip\",\"action\":\"HOVER_PROBE\",\"id\":0,\"arg\":\"220,140\"}",
        "{\"thought\":\"Click Resume A11y\",\"action\":\"CLICK\",\"id\":1,\"arg\":\"\"}",
        "{\"thought\":\"Watch CLI settle\",\"action\":\"WATCH\",\"id\":5,\"arg\":\"agy running\"}",
        "{\"thought\":\"Schedule check\",\"action\":\"SCHEDULE\",\"id\":0,\"arg\":\"+10min\",\"arg2\":\"echo ok\"}",
        "{\"thought\":\"All drops verified\",\"action\":\"DONE\",\"id\":0,\"arg\":\"Drops A+B+C complete\"}",
    };
    int idx = m->step++;
    if (idx < (int)(sizeof(k_seq) / sizeof(k_seq[0]))) {
        if (idx == 4) m->emit_aapt_node = true; /* trigger AAPT rule right after CLICK! */
        rosie_strlcpy(out, k_seq[idx], cap);
        return true;
    }
    rosie_strlcpy(out, "{\"thought\":\"done\",\"action\":\"DONE\",\"id\":0,\"arg\":\"ok\"}", cap);
    return true;
}

static bool test_core_milestone13_5_full_stack_drops_abc(void) {
    static const RosieCuInputBackend kIn = {
        .name = "mock-fs-in", .click = ma_input_click,
    };
    const char *jit_path = "/tmp/rosie_test_uijit_drops.bin";
    remove(jit_path);

    FullStackMockCtx m;
    memset(&m, 0, sizeof(m));
    RosieAgentHost host = {
        .name              = "mock-full-m13-stack",
        .capture_scene     = fs_capture_scene,
        .input             = &kIn,
        .decide_next       = fs_decide,
        .notify_user       = fs_notify,
        .sleep_ms          = ma_sleep_zero,
        .read_terminal     = fs_read_terminal,
        .watch_until_calm  = fs_watch_calm,
        .inhibit_sleep     = fs_inhibit_sleep,
        .schedule_task     = fs_schedule,
        .scroll_until      = fs_scroll_until,
        .hover_probe       = fs_hover_probe,
        .diff_after_action = fs_diff_after,
        .uijit_path        = jit_path,
    };

    RosieAgent *ag = rosie_agent_new(&host, &m);
    ASSERT_TRUE(ag != NULL);
    /* Drop B: Compile a <50us AAPT milestone rule */
    ASSERT_TRUE(rosie_agent_add_aapt_rules(ag, "IF app=kitty label=\"Build Succeeded\" -> NOTIFY \"Build green!\""));
    ASSERT_TRUE(rosie_agent_start(ag, "Supervise agy session \"add-tests\"", 16u));

    bool saw_sched_confirm = false;
    for (int i = 0; i < 400; i++) {
        RosieAgentState st = rosie_agent_get_state(ag);
        if (st == ROSIE_AGENT_CONFIRMING && !saw_sched_confirm) {
            saw_sched_confirm = true;
            ASSERT_TRUE(rosie_agent_approve(ag));
        }
        if (st == ROSIE_AGENT_DONE) break;
        rosie_sleep_ms(5);
    }
    ASSERT_TRUE(saw_sched_confirm); /* C-02: SCHEDULE now requires Tier-2 confirmation! */
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);

    RosieAgentSnapshot snap;
    rosie_agent_get_snapshot(ag, &snap);
    /* Verify Drop A: Terminal Read, Bank-2 Blackboard, Cycle-Filtered Watch, Sleep Inhibit, OS Schedule */
    ASSERT_EQ_INT(m.read_term_calls, 1);
    ASSERT_TRUE(m.saw_term_in_prompt);
    ASSERT_TRUE(m.saw_blackboard_in_prompt);
    ASSERT_EQ_INT(m.watch_calls, 1);
    ASSERT_EQ_INT(m.sleep_inhibit_on, 1);
    ASSERT_EQ_INT(m.sleep_inhibit_off, 1);
    ASSERT_EQ_INT(m.sched_calls, 1);
    /* Verify Drop B: Scroll-Until, Hover-Probe, Diff-After-Action, AAPT Milestone Notification */
    ASSERT_EQ_INT(m.scroll_until_calls, 1);
    ASSERT_EQ_INT(m.hover_calls, 1);
    ASSERT_TRUE(m.diff_calls >= 1);
    ASSERT_TRUE(m.saw_diff_in_prompt);
    ASSERT_TRUE(m.notify_cnt >= 3); /* AAPT milestone + Watch update + Done */
    ASSERT_TRUE(snap.tool_hits >= 5u);
    /* Verify Drop C: UI-JIT persisted CRC32 graph to disk and reloads cleanly! */
    ASSERT_TRUE(rosie_agent_get_uijit(ag)->n_edges >= 1u);
    rosie_agent_free(ag);

    RosieAgent *ag2 = rosie_agent_new(&host, &m);
    ASSERT_TRUE(ag2 != NULL);
    ASSERT_TRUE(rosie_agent_get_uijit(ag2)->n_edges >= 1u);
    rosie_agent_free(ag2);
    remove(jit_path);
    return true;
}

static bool test_core_milestone14_tts_and_config(void) {
    /* 1. Verify [agent], [llm] & [tts] pure-C17 model-agnostic config defaults + TOML roundtrip */
    RosieConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    rosie_config_load(&cfg, NULL, NULL, NULL);
    ASSERT_TRUE(cfg.agent_enabled && cfg.agent_max_steps == 20 && cfg.agent_ocr_enabled &&
                cfg.agent_vision_specialist && cfg.agent_uijit_enabled && cfg.agent_watch_notify);
    ASSERT_STR_EQ(cfg.agent_safety_tier, "balanced");
    ASSERT_STR_EQ(cfg.agent_vision_model, "auto");
    ASSERT_STR_EQ(cfg.llm_provider, "local");
    ASSERT_TRUE(cfg.tts_enabled && cfg.tts_speak_ask && cfg.tts_speak_notify && cfg.tts_auto_listen);
    ASSERT_STR_EQ(cfg.tts_voice, "F1");
    ASSERT_EQ_INT(cfg.tts_steps, 5);
    rosie_config_clear(&cfg);

    /* 1b. Model-agnostic TOML roundtrip (arbitrary VLM filename, unlimited max_steps=0, 32K ctx, provider) */
    const char *tmp_cfg = "/tmp/rosie_test_agnostic_cfg.toml";
    FILE *fp = fopen(tmp_cfg, "wb");
    ASSERT_TRUE(fp != NULL);
    fputs("[llm]\nprovider = \"openai\"\nn_ctx = 32768\n"
          "[agent]\nvision_model = \"Custom-14B-VLM.Q4_K_M.gguf\"\nmax_steps = 0\n"
          "[tts]\nmodel_dir = \"/opt/custom-tts\"\n", fp);
    fclose(fp);
    memset(&cfg, 0, sizeof(cfg));
    rosie_config_load(&cfg, tmp_cfg, NULL, NULL);
    ASSERT_STR_EQ(cfg.llm_provider, "openai");
    ASSERT_EQ_INT(cfg.llm_n_ctx, 32768);
    ASSERT_STR_EQ(cfg.agent_vision_model, "Custom-14B-VLM.Q4_K_M.gguf");
    ASSERT_TRUE(cfg.agent_vision_specialist);
    ASSERT_EQ_INT(cfg.agent_max_steps, 0);
    ASSERT_STR_EQ(cfg.tts_model_dir, "/opt/custom-tts");
    rosie_config_clear(&cfg);
    remove(tmp_cfg);

    /* 1c. vision_model = "off" disables agent_vision_specialist cleanly + pluggable [tts] engine */
    fp = fopen(tmp_cfg, "wb");
    ASSERT_TRUE(fp != NULL);
    fputs("[agent]\nvision_model = \"off\"\n[tts]\nengine = \"chatterbox\"\n", fp);
    fclose(fp);
    memset(&cfg, 0, sizeof(cfg));
    rosie_config_load(&cfg, tmp_cfg, NULL, NULL);
    ASSERT_STR_EQ(cfg.agent_vision_model, "off");
    ASSERT_TRUE(!cfg.agent_vision_specialist);
    ASSERT_STR_EQ(cfg.tts_engine, "chatterbox");
    rosie_config_clear(&cfg);
    remove(tmp_cfg);

    char edir[512];
    ASSERT_TRUE(rosie_tts_engine_dir("chatterbox", edir, sizeof(edir)));
    ASSERT_TRUE(strstr(edir, "chatterbox") != NULL);
    ASSERT_TRUE(!rosie_tts_engine_dir("../etc", edir, sizeof(edir)));

    /* 1d. Universal engine.json manifest probe (including OpenAI /v1/audio/speech HTTP engine) */
    {
        char *rt_t = rosie_user_runtime_dir();
        char *troot = rosie_fs_join(rt_t, "rosie_test_tts_root");
        char *teng  = rosie_fs_join(troot, "kokoro-http");
        char *tman  = rosie_fs_join(teng, "engine.json");
        rosie_fs_mkdir_p(teng);
        const char *j = "{\"name\":\"Kokoro HTTP\",\"device\":\"HTTP\",\"languages\":\"EN\",\"http_url\":\"http://127.0.0.1:8880/v1/audio/speech\",\"http_model\":\"kokoro\"}";
        ASSERT_TRUE(rosie_fs_write_atomic(tman, j, strlen(j)));
#ifdef _WIN32
        _putenv_s("ROSIE_TTS_MODELS_ROOT", troot);
#else
        setenv("ROSIE_TTS_MODELS_ROOT", troot, 1);
#endif
        RosieTtsEngineInfo einfo;
        ASSERT_TRUE(rosie_tts_engine_probe("kokoro-http", &einfo));
        ASSERT_STR_EQ(einfo.name, "Kokoro HTTP");
        ASSERT_STR_EQ(einfo.device, "HTTP");
        ASSERT_STR_EQ(einfo.http_model, "kokoro");
        ASSERT_TRUE(einfo.ready);
#ifdef _WIN32
        _putenv_s("ROSIE_TTS_MODELS_ROOT", "");
#else
        unsetenv("ROSIE_TTS_MODELS_ROOT");
#endif
        rosie_fs_unlink(tman);
        free(tman); free(teng); free(troot); free(rt_t);
    }

    /* 2. Verify automatic EN vs TR language detection & Turkish NFKD Unicode decomposition */
    ASSERT_STR_EQ(rosie_tts_detect_lang("Build finished with zero warnings.", "en"), "en");
    ASSERT_STR_EQ(rosie_tts_detect_lang("Görev tamamlandı, devam edelim mi?", "en"), "tr");
    ASSERT_STR_EQ(rosie_tts_detect_lang("Merhaba dünya", "tr"), "tr");

    uint16_t cps[256];
    size_t n_en = rosie_tts_preprocess_nfkd("Hi Rosie", "en", cps, 256u);
    /* Expect: <en>Hi Rosie.</en> = 4 + 8 + 1 + 5 = 18 codepoints */
    ASSERT_EQ_INT((int)n_en, 18);
    ASSERT_EQ_INT(cps[0], '<'); ASSERT_EQ_INT(cps[1], 'e'); ASSERT_EQ_INT(cps[2], 'n'); ASSERT_EQ_INT(cps[3], '>');
    ASSERT_EQ_INT(cps[12], '.');
    ASSERT_EQ_INT(cps[n_en - 1u], '>');

    size_t n_tr = rosie_tts_preprocess_nfkd("çğşüö", "tr", cps, 256u);
    /* Each of ç,ğ,ş,ü,ö decomposes to 2 NFKD codepoints -> 4 + 10 + 1('.') + 5 = 20 */
    ASSERT_EQ_INT((int)n_tr, 20);
    ASSERT_EQ_INT(cps[4], 'c'); ASSERT_EQ_INT(cps[5], 0x0327);
    ASSERT_EQ_INT(cps[6], 'g'); ASSERT_EQ_INT(cps[7], 0x0306);
    ASSERT_EQ_INT(cps[8], 's'); ASSERT_EQ_INT(cps[9], 0x0327);
    ASSERT_EQ_INT(cps[10], 'u'); ASSERT_EQ_INT(cps[11], 0x0308);
    ASSERT_EQ_INT(cps[12], 'o'); ASSERT_EQ_INT(cps[13], 0x0308);

    /* 3. Verify clean lifecycle (0 leaks under ASan, graceful no-op when models absent) */
    RosieTts *tts = rosie_tts_new("/tmp/nonexistent-rosie-tts-dir");
    ASSERT_TRUE(tts != NULL);
    ASSERT_TRUE(!rosie_tts_models_installed("/tmp/nonexistent-rosie-tts-dir"));
    ASSERT_TRUE(!rosie_tts_is_speaking(tts));
    rosie_tts_stop(tts);
    rosie_tts_free(tts);
    return true;
}

typedef struct {
    int  step;
    int  undo_keys_sent;
    bool saw_verify_checkpoint;
    bool saw_backstep_hint;
} BackstepMockCtx;

static bool bs_capture_scene(void *ctx, RosieSceneGraph *sc, uint32_t *chg) {
    (void)ctx;
    rosie_scene_init(sc, 7u, 1920, 1080, "firefox", "YouTube", 1000ULL);
    RosieSceneNode n = { .role = ROSIE_ROLE_TEXT_INPUT, .rect = { 640, 80, 500, 40 },
                         .source_mask = ROSIE_SRC_A11Y, .label = "Search input" };
    rosie_scene_upsert_node(sc, &n, 0.5f);
    rosie_scene_finalize(sc, NULL, NULL);
    if (chg) *chg = 1u;
    return true;
}

static int g_bs_undo_keys = 0;
static bool bs_key_combo(const char *chord) {
    if (chord && strstr(chord, "Escape")) g_bs_undo_keys++;
    return true;
}

static bool bs_decide(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    BackstepMockCtx *m = (BackstepMockCtx *)ctx;
    if (strstr(sys, "task planner")) {
        rosie_strlcpy(out, "Click search input", cap);
        return true;
    }
    if (strstr(usr, "VERIFICATION_CHECKPOINT")) m->saw_verify_checkpoint = true;
    if (strstr(usr, "BACKSTEP #1"))             m->saw_backstep_hint = true;

    int st = m->step++;
    if (st == 0) {
        /* Step 1: click wrong spot (pushes Escape undo entry into Bank-4!) */
        rosie_strlcpy(out, "{\"thought\":\"click search\",\"action\":\"CLICK\",\"id\":1,\"arg\":\"\"}", cap);
    } else if (st == 1) {
        /* Step 2: model sees VERIFICATION_CHECKPOINT and realizes it missed -> emits BACKSTEP! */
        rosie_strlcpy(out, "{\"thought\":\"clicked icon instead of input\",\"action\":\"BACKSTEP\",\"id\":0,\"arg\":\"Clicked icon, focus text field instead\"}", cap);
    } else if (st == 2) {
        /* Step 3: model retries with BACKSTEP_RECOVERY hint! */
        rosie_strlcpy(out, "{\"thought\":\"retry click inside input\",\"action\":\"CLICK\",\"id\":1,\"arg\":\"\"}", cap);
    } else {
        rosie_strlcpy(out, "{\"thought\":\"verified search ready\",\"action\":\"DONE\",\"id\":0,\"arg\":\"Recovered cleanly\"}", cap);
    }
    return true;
}

static bool test_core_backstep_verification_and_rollback(void) {
    /* 1. Action parser recognizes BACKSTEP & WATCH arg seconds cleanly (never clamped to 2s by id:0!) */
    RosieAgentAction act;
    ASSERT_TRUE(rosie_agent_parse_action(
        "{\"thought\":\"missed box\",\"action\":\"BACKSTEP\",\"id\":0,\"arg\":\"re-click search input\"}", &act));
    ASSERT_EQ_INT(act.kind, ROSIE_AG_BACKSTEP);
    ASSERT_STR_EQ(act.arg1, "re-click search input");

    RosieAgentAction wact;
    ASSERT_TRUE(rosie_agent_parse_action(
        "{\"thought\":\"wait for reply\",\"action\":\"WATCH\",\"id\":0,\"arg\":\"15\",\"submit\":false}", &wact));
    ASSERT_EQ_INT(wact.kind, ROSIE_AG_WATCH);
    ASSERT_EQ_INT((int)wact.watch_secs, 15);

    /* 2. Full agent loop: VERIFICATION_CHECKPOINT -> BACKSTEP -> Bank-4 Escape undo -> recovery hint -> DONE */
    g_bs_undo_keys = 0;
    static const RosieCuInputBackend kIn = {
        .name = "mock-bs-in", .click = ma_input_click, .key_combo = bs_key_combo,
    };
    BackstepMockCtx m;
    memset(&m, 0, sizeof(m));
    RosieAgentHost host = {
        .name          = "mock-backstep",
        .capture_scene = bs_capture_scene,
        .input         = &kIn,
        .decide_next   = bs_decide,
        .sleep_ms      = ma_sleep_zero,
    };
    RosieAgent *ag = rosie_agent_new(&host, &m);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Search YouTube", 12u));
    for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);
    ASSERT_TRUE(m.saw_verify_checkpoint);
    ASSERT_TRUE(m.saw_backstep_hint);
    ASSERT_TRUE(g_bs_undo_keys >= 1);
    rosie_agent_free(ag);
    return true;
}

/* ---------- Test 29: WATCH changed_roi, Universal LOOK & Spoken-Answer Discipline ---------- */
typedef struct {
    uint8_t *buf;
    int32_t  w, h;
    int      frame;
} RoiWatchMock;

static bool rw_capture(void *ctx, const uint8_t **rgba, int32_t *w, int32_t *h, int32_t *stride, uint64_t *ts) {
    RoiWatchMock *m = (RoiWatchMock *)ctx;
    int f = m->frame++;
    memset(m->buf, 18, (size_t)m->w * (size_t)m->h * 4u);
    /* Paint semantic update inside (320, 240, 96x64) on frames 1..2, then stay steady on frames 3..8! */
    if (f >= 1) {
        uint8_t val = (f == 1) ? 140u : 230u;
        for (int32_t y = 240; y < 304; y++) {
            for (int32_t x = 320; x < 416; x++) {
                size_t idx = ((size_t)y * (size_t)m->w + (size_t)x) * 4u;
                m->buf[idx + 0] = val;
                m->buf[idx + 1] = (uint8_t)(val / 2u);
                m->buf[idx + 2] = 60u;
                m->buf[idx + 3] = 255u;
            }
        }
    }
    *rgba = m->buf; *w = m->w; *h = m->h; *stride = m->w * 4;
    *ts = (uint64_t)f * 200000ULL;
    return true;
}

typedef struct {
    int  step;
    int  look_calls;
    int  watch_calls;
    bool saw_watch_cap_hint;
    char final_notified[256];
} LookMockCtx;

static int g_dup_type_calls = 0;
static bool dup_type_utf8(const char *txt) { (void)txt; g_dup_type_calls++; return true; }
static bool dup_key_combo(const char *k)   { (void)k; return true; }

static bool lk_watch(void *ctx, uint32_t max_secs, RosieWatchCalmResult *res, char *delta, size_t cap) {
    (void)max_secs; (void)delta; (void)cap;
    ((LookMockCtx *)ctx)->watch_calls++;
    res->settled = false;
    res->timed_out = true;
    return true;
}

static bool lk_look(void *ctx, const char *q, const RosieCuRect *roi, char *out, size_t cap) {
    (void)q; (void)roi;
    ((LookMockCtx *)ctx)->look_calls++;
    rosie_strlcpy(out, "A bright sunset over snowy mountains with warm orange clouds.", cap);
    return true;
}

static void lk_notify(void *ctx, const char *title, const char *body, bool u, bool c) {
    (void)u; (void)c;
    if (title && strstr(title, "Finished") && body) {
        rosie_strlcpy(((LookMockCtx *)ctx)->final_notified, body, sizeof(((LookMockCtx *)ctx)->final_notified));
    }
}

static bool lk_decide(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    LookMockCtx *m = (LookMockCtx *)ctx;
    if (strstr(sys, "task planner")) {
        rosie_strlcpy(out, "Type hello\nWatch for reply\nDescribe the thumbnail", cap);
        return true;
    }
    if (strstr(usr, "ALREADY watched twice")) m->saw_watch_cap_hint = true;
    int st = m->step++;
    if (st == 0) {
        rosie_strlcpy(out, "{\"thought\":\"type once\",\"action\":\"TYPE\",\"id\":0,\"arg\":\"I am Rosie agent sending this message\",\"submit\":true}", cap);
    } else if (st == 1) {
        /* Attempt REPHRASED duplicate TYPE -> MUST be blocked by fuzzy duplicate-TYPE guard! */
        rosie_strlcpy(out, "{\"thought\":\"retry type\",\"action\":\"TYPE\",\"id\":0,\"arg\":\"I am Rosie agent, sending this message again\",\"submit\":true}", cap);
    } else if (st == 2 || st == 3 || st == 4) {
        /* Attempt 3 consecutive WATCHes -> 3rd MUST be capped at 2! */
        rosie_strlcpy(out, "{\"thought\":\"wait\",\"action\":\"WATCH\",\"id\":0,\"arg\":\"10\"}", cap);
    } else if (st == 5) {
        rosie_strlcpy(out, "{\"thought\":\"see thumbnail\",\"action\":\"LOOK\",\"id\":0,\"arg\":\"Describe the thumbnail\"}", cap);
    } else {
        /* Emit DONE with NO arg and boilerplate thought -> MUST speak the LOOK answer, NEVER boilerplate! */
        rosie_strlcpy(out, "{\"thought\":\"Goal is satisfied as all steps were attempted.\",\"action\":\"DONE\"}", cap);
    }
    return true;
}

static bool test_core_look_changed_roi_and_spoken_answer(void) {
    /* 1. Verify WATCH computes exact changed_roi union bbox of semantic dirty tiles! */
    RosieCuTileEngine te;
    ASSERT_TRUE(rosie_cu_tiles_init(&te, 640, 480));
    RoiWatchMock rwm = { .buf = (uint8_t *)calloc(640u * 480u * 4u, 1u), .w = 640, .h = 480, .frame = 0 };
    ASSERT_TRUE(rwm.buf != NULL);
    RosieCuToolHost th = { .name = "mock-rw", .capture_frame = rw_capture };
    RosieCuToolbelt tb;
    rosie_cu_tools_init(&tb, &th, &rwm, &te, NULL, NULL, NULL);
    RosieCuRect full = { 0, 0, 640, 480 };
    RosieWatchCalmResult wr = rosie_cu_tool_watch_until_calm(&tb, full, 3u, 12u, 50u);
    ASSERT_TRUE(wr.settled);
    ASSERT_TRUE(wr.changed_roi.x >= 300 && wr.changed_roi.x <= 320);
    ASSERT_TRUE(wr.changed_roi.y >= 224 && wr.changed_roi.y <= 240);
    ASSERT_TRUE(wr.changed_roi.w >= 96 && wr.changed_roi.w <= 128);
    ASSERT_TRUE(wr.changed_roi.h >= 64 && wr.changed_roi.h <= 96);
    free(rwm.buf);
    rosie_cu_tiles_free(&te);

    /* 2. Verify LOOK parser + duplicate-TYPE guard + WATCH streak cap (<=2) + Spoken-Answer Discipline! */
    RosieAgentAction la;
    ASSERT_TRUE(rosie_agent_parse_action("{\"thought\":\"see\",\"action\":\"LOOK\",\"arg\":\"Describe thumbnail\"}", &la));
    ASSERT_EQ_INT(la.kind, ROSIE_AG_LOOK);
    ASSERT_STR_EQ(la.arg1, "Describe thumbnail");

    g_dup_type_calls = 0;
    static const RosieCuInputBackend kIn = {
        .name = "mock-lk-in", .type_utf8 = dup_type_utf8, .key_combo = dup_key_combo,
    };
    LookMockCtx lm;
    memset(&lm, 0, sizeof(lm));
    RosieAgentHost host = {
        .name             = "mock-look-spoken",
        .capture_scene    = bs_capture_scene,
        .look_screen      = lk_look,
        .watch_until_calm = lk_watch,
        .input            = &kIn,
        .decide_next      = lk_decide,
        .notify_user      = lk_notify,
        .sleep_ms         = ma_sleep_zero,
    };
    RosieAgent *ag = rosie_agent_new(&host, &lm);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Describe the thumbnail", 14u));
    for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(g_dup_type_calls, 1); /* duplicate TYPE blocked! */
    ASSERT_EQ_INT(lm.watch_calls, 2);   /* 3rd consecutive WATCH capped! */
    ASSERT_TRUE(lm.saw_watch_cap_hint);
    ASSERT_EQ_INT(lm.look_calls, 1);
    ASSERT_STR_EQ(lm.final_notified, "A bright sunset over snowy mountains with warm orange clouds.");
    rosie_agent_free(ag);
    return true;
}

typedef struct {
    int  distill_calls;
    int  refine_calls;
    bool saw_skill_playbook_in_mission;
    bool saw_substituted_slot_value;
} SkillAgentMock;

static bool sk_mock_decide(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    SkillAgentMock *m = (SkillAgentMock *)ctx;
    if (strstr(sys, "Rosie Skill Markdown")) {
        if (strstr(usr, "CURRENT_SKILL:")) {
            m->refine_calls++;
            rosie_strlcpy(out,
                "---\n"
                "name: Ask Terminal\n"
                "triggers:\n"
                "  - ask {app} {message}\n"
                "  - tell {app} {message}\n"
                "description: Send a prompt to a coding terminal and speak a concise reply.\n"
                "enabled: true\n"
                "---\n"
                "## Intent\n"
                "Deliver {message} to {app} dynamically and report the answer.\n\n"
                "## Adaptive Steps\n"
                "1. Find any open window matching {app} using LIST_WINDOWS.\n"
                "2. Focus its input box, send {message}, and WATCH until calm.\n\n"
                "## Preferences\n"
                "- Keep spoken summaries under two sentences.\n",
                cap);
        } else {
            m->distill_calls++;
            rosie_strlcpy(out,
                "---\n"
                "name: Ask Terminal\n"
                "triggers:\n"
                "  - ask {app} {message}\n"
                "description: Send a prompt to a running coding terminal and read back its reply.\n"
                "enabled: true\n"
                "---\n"
                "## Intent\n"
                "Send {message} to whichever coding terminal matches {app}.\n\n"
                "## Adaptive Steps\n"
                "1. Locate {app} dynamically with LIST_WINDOWS.\n"
                "2. Type {message} and wait for the response.\n",
                cap);
        }
        return true;
    }
    if (strstr(sys, "task planner")) {
        if (strstr(usr, "ACTIVE_SKILL_PLAYBOOK") || strstr(usr, "ACTIVE SKILL PLAYBOOK")) {
            m->saw_skill_playbook_in_mission = true;
        }
        if (strstr(usr, "check the build")) m->saw_substituted_slot_value = true;
        rosie_strlcpy(out, "Locate terminal\nSend message", cap);
        return true;
    }
    if (strstr(usr, "ACTIVE_SKILL_PLAYBOOK") || strstr(usr, "ACTIVE SKILL PLAYBOOK")) {
        m->saw_skill_playbook_in_mission = true;
    }
    if (strstr(usr, "check the build")) m->saw_substituted_slot_value = true;
    rosie_strlcpy(out, "{\"thought\":\"done\",\"action\":\"DONE\",\"arg\":\"Build passed cleanly.\"}", cap);
    return true;
}

static bool test_core_m15_semantic_skills(void) {
    /* 1. Default dir + Slugify + Markdown Parse + Format + Atomic Save + Atomic Toggle preserving body */
    char *def_sdir = rosie_skills_default_dir();
    ASSERT_TRUE(def_sdir != NULL && strstr(def_sdir, "rosie") != NULL && strstr(def_sdir, "skills") != NULL);
    free(def_sdir);

    char slug[64];
    rosie_skills_slugify("Ask Coding Terminal!", slug, sizeof(slug));
    ASSERT_STR_EQ(slug, "ask-coding-terminal");

    char *rt = rosie_user_runtime_dir();
    ASSERT_TRUE(rt != NULL);
    char *sdir = rosie_fs_join(rt, "rosie_test_m15_skills");
    free(rt);
    ASSERT_TRUE(sdir != NULL);
    rosie_fs_mkdir_p(sdir);

    /* Clean any leftover files from prior test runs */
    {
        char *p1 = rosie_fs_join(sdir, "ask-coding-terminal.md");
        char *p2 = rosie_fs_join(sdir, "ask-terminal.md");
        rosie_fs_unlink(p1);
        rosie_fs_unlink(p2);
        free(p1);
        free(p2);
    }

    RosieSkill sk;
    memset(&sk, 0, sizeof(sk));
    rosie_strlcpy(sk.slug, "ask-coding-terminal", sizeof(sk.slug));
    char *sk_path = rosie_fs_join(sdir, "ask-coding-terminal.md");
    rosie_strlcpy(sk.path, sk_path, sizeof(sk.path));
    rosie_strlcpy(sk.name, "Ask Coding Terminal", sizeof(sk.name));
    rosie_strlcpy(sk.description, "Send a prompt to any running terminal app.", sizeof(sk.description));
    rosie_strlcpy(sk.triggers[0], "ask {app} {message}", sizeof(sk.triggers[0]));
    rosie_strlcpy(sk.triggers[1], "tell {app} to {message}", sizeof(sk.triggers[1]));
    sk.n_triggers = 2u;
    sk.enabled = true;
    rosie_strlcpy(sk.body,
        "## Intent\nSend {message} to {app} wherever it lives.\n\n"
        "## Adaptive Steps\n1. Find {app} via LIST_WINDOWS.\n2. Type {message}.\n",
        sizeof(sk.body));

    ASSERT_TRUE(rosie_skills_save_file(&sk));

    /* Load directory and test multi-{slot} trigger match + playbook rendering */
    RosieSkillStore *store = (RosieSkillStore *)calloc(1u, sizeof(RosieSkillStore));
    ASSERT_TRUE(store != NULL);
    ASSERT_EQ_INT((int)rosie_skills_load_dir(store, sdir), 1);
    ASSERT_STR_EQ(store->items[0].name, "Ask Coding Terminal");
    ASSERT_EQ_INT((int)store->items[0].n_triggers, 2);
    ASSERT_TRUE(store->items[0].enabled);

    RosieSkillMatch sm;
    ASSERT_TRUE(rosie_skills_match_trigger(store, "Hey Rosie, ask agy check the build status", &sm));
    ASSERT_TRUE(sm.matched);
    ASSERT_EQ_INT((int)sm.n_slots, 2);
    ASSERT_STR_EQ(sm.slots[0].key, "app");
    ASSERT_STR_EQ(sm.slots[0].value, "agy");
    ASSERT_STR_EQ(sm.slots[1].key, "message");
    ASSERT_STR_EQ(sm.slots[1].value, "check the build status");

    char pb[1024];
    ASSERT_TRUE(rosie_skills_render_playbook(&store->items[0], &sm, pb, sizeof(pb)) > 20u);
    ASSERT_TRUE(strstr(pb, "Send check the build status to agy") != NULL);
    ASSERT_TRUE(strstr(pb, "{message}") == NULL);

    /* Atomic toggle to disabled -> body preserved verbatim & trigger no longer matches! */
    ASSERT_TRUE(rosie_skills_set_enabled(sk_path, false));
    ASSERT_EQ_INT((int)rosie_skills_load_dir(store, sdir), 1);
    ASSERT_TRUE(!store->items[0].enabled);
    ASSERT_TRUE(strstr(store->items[0].body, "Find {app} via LIST_WINDOWS") != NULL);
    ASSERT_TRUE(!rosie_skills_match_trigger(store, "ask agy check the build", &sm));
    ASSERT_TRUE(rosie_skills_delete(sk_path));
    free(sk_path);
    free(store);

    /* 2. Bilingual Voice Commands (EN + TR + negative controls) */
    char arg[128] = "";
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("Hey Rosie, save that as a skill", "idle", arg, sizeof(arg)),
                  ROSIE_AVCMD_SKILL_SAVE);
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("bunu beceri olarak kaydet", "idle", arg, sizeof(arg)),
                  ROSIE_AVCMD_SKILL_SAVE);
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("refine my coding terminal skill", "idle", arg, sizeof(arg)),
                  ROSIE_AVCMD_SKILL_REFINE);
    ASSERT_STR_EQ(arg, "coding terminal");
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("update my calendar tomorrow", "idle", arg, sizeof(arg)),
                  ROSIE_AVCMD_NONE);
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("save this document right now", "idle", arg, sizeof(arg)),
                  ROSIE_AVCMD_NONE);

    /* 3. Threaded Ask-Before-Saving + Conversational Refine + Live Trigger Execution on RosieAgent! */
    SkillAgentMock smock;
    memset(&smock, 0, sizeof(smock));
    RosieAgentHost host = {
        .name          = "mock-m15-skills",
        .capture_scene = bs_capture_scene,
        .decide_next   = sk_mock_decide,
        .sleep_ms      = ma_sleep_zero,
        .skills_dir    = sdir,
    };
    RosieAgent *ag = rosie_agent_new(&host, &smock);
    ASSERT_TRUE(ag != NULL);

    /* First run a normal mission so last_completed_goal is snapshotted */
    ASSERT_TRUE(rosie_agent_start(ag, "Find agy and ask it to run tests", 6u));
    for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);

    /* Ask-Before-Saving: MUST enter ROSIE_AGENT_ASKING before writing any file! */
    ASSERT_TRUE(rosie_agent_start_skill_save(ag, NULL));
    for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_ASKING; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_ASKING);
    ASSERT_EQ_INT(smock.distill_calls, 0); /* NEVER saves before user replies! */
    ASSERT_TRUE(rosie_agent_reply(ag, "Name it Ask Terminal, trigger ask {app} {message}"));
    for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(smock.distill_calls, 1);

    /* Conversational Voice Refine: MUST ask what to update, then atomically rewrite! */
    ASSERT_TRUE(rosie_agent_start_skill_refine(ag, "ask terminal"));
    for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_ASKING; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_ASKING);
    ASSERT_TRUE(rosie_agent_reply(ag, "Keep spoken summaries under two sentences"));
    for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(smock.refine_calls, 1);

    /* Verify saved & refined Markdown file on disk */
    char *saved_p = rosie_fs_join(sdir, "ask-terminal.md");
    char *saved_txt = rosie_fs_read_file(saved_p, NULL);
    ASSERT_TRUE(saved_txt != NULL && strstr(saved_txt, "Keep spoken summaries under two sentences") != NULL);
    free(saved_txt);

    /* Verify newly saved skill matches & injects substituted playbook on next mission! */
    ASSERT_TRUE(rosie_agent_start(ag, "ask agy check the build", 6u));
    for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);
    ASSERT_TRUE(smock.saw_skill_playbook_in_mission);
    ASSERT_TRUE(smock.saw_substituted_slot_value);

    rosie_agent_free(ag);
    rosie_fs_unlink(saved_p);
    free(saved_p);
    free(sdir);
    return true;
}

typedef struct {
    int  cursor_calls;
    int  look_calls;
    RosieCuRect last_roi;
    int  agent_cmds;
    char last_cmd[32];
    char last_arg[128];
    int  snap_rx;
    char last_snap_status[220];
    int  llm_calls;
    uint32_t last_img_len;
    int  tts_calls;
} M16MockCtx;

static bool m16_get_cursor(void *ctx, int32_t *x, int32_t *y) {
    M16MockCtx *m = (M16MockCtx *)ctx;
    m->cursor_calls++;
    *x = 960;
    *y = 540;
    return true;
}

static bool m16_look_screen(void *ctx, const char *q, const RosieCuRect *roi, char *out, size_t cap) {
    (void)q;
    M16MockCtx *m = (M16MockCtx *)ctx;
    m->look_calls++;
    if (roi) m->last_roi = *roi;
    rosie_strlcpy(out, "A red compiler error on line 42.", cap);
    return true;
}

static bool m16_srv_llm(const char *sys, const char *usr, const uint8_t *img, uint32_t img_len,
                        uint16_t max_tok, char *out, size_t cap, void *ud) {
    (void)sys; (void)max_tok;
    M16MockCtx *m = (M16MockCtx *)ud;
    m->llm_calls++;
    m->last_img_len = img_len;
    snprintf(out, cap, "REMOTE_OK:%s:%u", usr ? usr : "", img ? img_len : 0u);
    return true;
}

static bool m16_srv_tts(const char *text, const char *lang, const char *voice, double speed,
                        int16_t **pcm16_out, size_t *n_out, uint32_t *sr_out, void *ud) {
    (void)text; (void)lang; (void)voice; (void)speed;
    M16MockCtx *m = (M16MockCtx *)ud;
    m->tts_calls++;
    size_t n = 2400u; /* 100 ms @ 24 kHz */
    int16_t *p = (int16_t *)calloc(n, sizeof(int16_t));
    if (!p) return false;
    for (size_t i = 0; i < n; i++) p[i] = (int16_t)((i % 24u < 12u) ? 8000 : -8000);
    *pcm16_out = p;
    *n_out     = n;
    *sr_out    = 24000u;
    return true;
}

static bool m16_srv_agent_cmd(const char *cmd, const char *arg, void *ud) {
    M16MockCtx *m = (M16MockCtx *)ud;
    m->agent_cmds++;
    rosie_strlcpy(m->last_cmd, cmd ? cmd : "", sizeof(m->last_cmd));
    rosie_strlcpy(m->last_arg, arg ? arg : "", sizeof(m->last_arg));
    return true;
}

static void m16_cli_on_snap(const VwpAgentSnapMsg *snap, void *ud) {
    M16MockCtx *m = (M16MockCtx *)ud;
    if (!m || !snap) return;
    m->snap_rx++;
    rosie_strlcpy(m->last_snap_status, snap->status_line, sizeof(m->last_snap_status));
}

static bool test_core_m16_chat_steer_echo_remote_e2e(void) {
    /* 1. RosieChatSession rolling ring, task handoff JSON, plain-text fallback & task result memory */
    RosieChatSession chat;
    rosie_chat_init(&chat);
    ASSERT_TRUE(!rosie_chat_is_active(&chat));
    rosie_chat_start(&chat, "en");
    ASSERT_TRUE(rosie_chat_is_active(&chat));
    for (int i = 0; i < 20; i++) {
        char msg[32];
        snprintf(msg, sizeof(msg), "turn %d", i);
        rosie_chat_append(&chat, (i % 2 == 0) ? ROSIE_CHAT_ROLE_USER : ROSIE_CHAT_ROLE_ASSISTANT, msg);
    }
    ASSERT_EQ_INT((int)chat.turn_count, ROSIE_CHAT_MAX_TURNS);
    ASSERT_STR_EQ(chat.turns[0].text, "turn 4");

    rosie_chat_record_task_result(&chat, "open youtube", "Opened YouTube");
    char cprompt[2048];
    rosie_chat_build_prompt(&chat, "nice, now what?", "running: checking build", "error line 42",
                            cprompt, sizeof(cprompt));
    ASSERT_TRUE(strstr(cprompt, "ACTIVE_BACKGROUND_TASK: running: checking build") != NULL);
    ASSERT_TRUE(strstr(cprompt, "VISUAL_CONTEXT (around user's pointer): error line 42") != NULL);
    ASSERT_TRUE(strstr(cprompt, "Opened YouTube") != NULL);

    RosieChatReply rep;
    ASSERT_TRUE(rosie_chat_parse_reply(
        "{\"say\":\"Opening Firefox now!\",\"task\":\"open firefox\",\"steer\":\"\",\"look_cursor\":false,\"end_chat\":false}",
        &rep));
    ASSERT_STR_EQ(rep.say, "Opening Firefox now!");
    ASSERT_STR_EQ(rep.task, "open firefox");
    ASSERT_TRUE(!rep.end_chat && !rep.look_cursor);

    /* Model-agnostic plain-text fallback */
    ASSERT_TRUE(rosie_chat_parse_reply("Sure thing, happy to chat!", &rep));
    ASSERT_STR_EQ(rep.say, "Sure thing, happy to chat!");
    ASSERT_STR_EQ(rep.task, "");

    /* 2. Voice command routing for Chat, Steer, and Pointer-Aware Look (EN + TR) */
    char varg[128] = "";
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("Hey Rosie, chat", "idle", varg, sizeof(varg)), ROSIE_AVCMD_CHAT_START);
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("sohbet edelim", "idle", varg, sizeof(varg)), ROSIE_AVCMD_CHAT_START);
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("Hey Rosie, chat tell me a joke", "idle", varg, sizeof(varg)),
                  ROSIE_AVCMD_CHAT_START);
    ASSERT_STR_EQ(varg, "tell me a joke");
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("bye rosie", "idle", varg, sizeof(varg)), ROSIE_AVCMD_CHAT_END);
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("what is this?", "idle", varg, sizeof(varg)), ROSIE_AVCMD_LOOK_CURSOR);
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("bu ne?", "idle", varg, sizeof(varg)), ROSIE_AVCMD_LOOK_CURSOR);
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("tell rosie use Firefox instead", "running", varg, sizeof(varg)),
                  ROSIE_AVCMD_STEER);
    ASSERT_STR_EQ(varg, "use Firefox instead");

    /* 3. Pointer-Aware Look Cursor ROI + Echo Guard */
    M16MockCtx mock;
    memset(&mock, 0, sizeof(mock));
    RosieAgentHost ahost = {
        .name           = "m16-cursor-mock",
        .look_screen    = m16_look_screen,
        .get_cursor_pos = m16_get_cursor,
    };
    RosieAgent *ag = rosie_agent_new(&ahost, &mock);
    ASSERT_TRUE(ag != NULL);
    char look_ans[256] = "";
    ASSERT_TRUE(rosie_agent_look_cursor(ag, "What is under my mouse?", look_ans, sizeof(look_ans)));
    ASSERT_EQ_INT(mock.cursor_calls, 1);
    ASSERT_EQ_INT(mock.look_calls, 1);
    ASSERT_EQ_INT(mock.last_roi.x, 960 - 320);
    ASSERT_EQ_INT(mock.last_roi.y, 540 - 240);
    ASSERT_EQ_INT(mock.last_roi.w, 640);
    ASSERT_EQ_INT(mock.last_roi.h, 480);
    ASSERT_TRUE(strstr(look_ans, "line 42") != NULL);
    /* Non-pointer screen/panel queries must inspect full screen instead of cropping away panels */
    ASSERT_TRUE(rosie_agent_look_cursor(ag, "What is on the right panel?", look_ans, sizeof(look_ans)));
    ASSERT_EQ_INT(mock.cursor_calls, 1);
    ASSERT_EQ_INT(mock.look_calls, 2);
    rosie_agent_free(ag);

    RosieTts *tts = rosie_tts_new("/nonexistent/dir");
    ASSERT_TRUE(tts != NULL);
    ASSERT_TRUE(!rosie_tts_in_echo_guard(tts, 550));
    rosie_tts_free(tts);

    /* 4. VWP1 Binary Protocol Round-Trip for LLM_REQ/RESP, TTS_REQ/AUDIO, AGENT_CMD/SNAP */
    VwpBuf vb;
    vwp_buf_init(&vb, 256);
    uint8_t dummy_img[4] = { 0xDE, 0xAD, 0xBE, 0xEF };
    VwpLlmReqMsg lreq = { .req_id = 77u, .max_tokens = 128u, .sys_prompt = "sys",
                          .user_prompt = "hello", .image_bytes = dummy_img, .image_len = 4u };
    ASSERT_TRUE(vwp_encode_llm_req(&vb, 1u, &lreq));
    VwpHeader vh;
    ASSERT_TRUE(vwp_decode_header(vb.data, vb.len, &vh) && vh.type == VWP_MSG_LLM_REQ);
    VwpLlmReqMsg lreq_d;
    ASSERT_TRUE(vwp_decode_llm_req(vb.data + VWP_HDR_SIZE, vb.len - VWP_HDR_SIZE, &lreq_d));
    ASSERT_EQ_INT((int)lreq_d.req_id, 77);
    ASSERT_EQ_INT((int)lreq_d.image_len, 4);
    ASSERT_STR_EQ(lreq_d.user_prompt, "hello");
    vwp_llm_req_clear(&lreq_d);

    VwpAgentSnapMsg snap_in;
    memset(&snap_in, 0, sizeof(snap_in));
    snap_in.state = ROSIE_AGENT_RUNNING;
    snap_in.step = 3u;
    snap_in.max_steps = 12u;
    rosie_strlcpy(snap_in.channel, "Vision", sizeof(snap_in.channel));
    rosie_strlcpy(snap_in.status_line, "Looking on screen", sizeof(snap_in.status_line));
    ASSERT_TRUE(vwp_encode_agent_snap(&vb, 2u, &snap_in));
    VwpAgentSnapMsg snap_d;
    ASSERT_TRUE(vwp_decode_agent_snap(vb.data + VWP_HDR_SIZE, vb.len - VWP_HDR_SIZE, &snap_d));
    ASSERT_EQ_INT((int)snap_d.step, 3);
    ASSERT_STR_EQ(snap_d.status_line, "Looking on screen");
    vwp_buf_clear(&vb);

    /* 5. Live TLS 1.3 Loopback E2E: Remote LLM + Remote TTS (24k->44.1k) + Remote Agent Cmd & Snap! */
    if (rosie_tls_available()) {
        char *rt = rosie_user_runtime_dir();
        char *cdir = rosie_fs_join(rt ? rt : "/tmp", "rosie_test_m16_cert");
        free(rt);
        rosie_fs_mkdir_p(cdir);

        RosieServerHooks sh;
        memset(&sh, 0, sizeof(sh));
        sh.llm_generate      = m16_srv_llm;
        sh.tts_synthesize    = m16_srv_tts;
        sh.agent_cmd         = m16_srv_agent_cmd;
        sh.cert_dir_override = cdir;
        sh.userdata          = &mock;

        RosieServer *srv = rosie_server_start("127.0.0.1", 0, "m16-secret-tok", &sh);
        ASSERT_TRUE(srv != NULL);
        RosieServerStatus sst;
        rosie_server_get_status(srv, &sst);

        RosieRemoteParams rp;
        memset(&rp, 0, sizeof(rp));
        rosie_strlcpy(rp.host, "127.0.0.1", sizeof(rp.host));
        rp.port = sst.port;
        rosie_strlcpy(rp.token, "m16-secret-tok", sizeof(rp.token));
        rosie_strlcpy(rp.cert_pin, sst.cert_fingerprint, sizeof(rp.cert_pin));
        rosie_strlcpy(rp.device_name, "m16-thin-client", sizeof(rp.device_name));

        RosieRemoteCallbacks rcb;
        memset(&rcb, 0, sizeof(rcb));
        rcb.on_agent_snap = m16_cli_on_snap;
        rcb.userdata      = &mock;

        RosieRemoteClient *cli = rosie_remote_create(&rp, &rcb);
        ASSERT_TRUE(cli != NULL);
        ASSERT_TRUE(rosie_remote_wait_ready(cli, 3000));
        uint8_t caps = rosie_remote_get_caps(cli);
        ASSERT_TRUE((caps & VWP_CAP_LLM) && (caps & VWP_CAP_TTS) && (caps & VWP_CAP_AGENT));

        /* Remote LLM + optional image blob */
        char llm_out[256] = "";
        ASSERT_TRUE(rosie_remote_llm_request(cli, "sys", "ping", dummy_img, 4u, 64u, llm_out, sizeof(llm_out), 3000));
        ASSERT_STR_EQ(llm_out, "REMOTE_OK:ping:4");
        ASSERT_EQ_INT(mock.llm_calls, 1);

        /* Remote Neural TTS (server returns 2400 @ 24 kHz -> client resamples to 4410 @ 44.1 kHz!) */
        float *pcm44 = NULL;
        size_t n44 = 0u;
        ASSERT_TRUE(rosie_remote_tts_request(cli, "Hello remote", "en", "default", 1.0, 0.9, &pcm44, &n44, 3000));
        ASSERT_TRUE(pcm44 != NULL && n44 >= 4400u && n44 <= 4420u);
        free(pcm44);
        ASSERT_EQ_INT(mock.tts_calls, 1);

        /* Remote Agent Command -> Host Hook + Server Broadcast Snap -> Client Callback */
        ASSERT_TRUE(rosie_remote_agent_cmd(cli, "chat", "open terminal"));
        for (int i = 0; i < 200 && mock.agent_cmds == 0; i++) rosie_sleep_ms(5);
        ASSERT_EQ_INT(mock.agent_cmds, 1);
        ASSERT_STR_EQ(mock.last_cmd, "chat");
        ASSERT_STR_EQ(mock.last_arg, "open terminal");

        rosie_server_broadcast_agent_snap(srv, &snap_in);
        for (int i = 0; i < 200 && mock.snap_rx == 0; i++) rosie_sleep_ms(5);
        ASSERT_TRUE(mock.snap_rx >= 1);
        ASSERT_STR_EQ(mock.last_snap_status, "Looking on screen");

        rosie_remote_destroy(cli);
        rosie_server_stop(srv);
        free(cdir);
    }

    return true;
}

typedef struct {
    RosieChatSession srv_chat;
    RosieServer     *srv;
    int              start_calls;
    int              turn_calls;
    int              end_calls;
    int              sync_calls;
    int              snap_rx;
    VwpChatSnapMsg   last_snap;
} M165ChatMock;

static bool m165_srv_chat_op(VwpChatOp op, const char *lang, const char *text,
                             RosieChatReply *rep_out, void *ud) {
    M165ChatMock *m = (M165ChatMock *)ud;
    if (!m) return false;
    if (op == VWP_CHAT_OP_START) {
        m->start_calls++;
        rosie_chat_start(&m->srv_chat, lang);
        return true;
    }
    if (op == VWP_CHAT_OP_END) {
        m->end_calls++;
        rosie_chat_end(&m->srv_chat);
        return true;
    }
    if (op == VWP_CHAT_OP_SYNC) {
        m->sync_calls++;
        if (m->srv) {
            RosieChatSnapshot cs;
            rosie_chat_get_snapshot(&m->srv_chat, &cs);
            VwpChatSnapMsg vs;
            memset(&vs, 0, sizeof(vs));
            vs.active       = cs.active;
            vs.phase        = (uint8_t)cs.phase;
            vs.task_running = cs.task_running;
            vs.seq          = cs.seq;
            vs.turn_count   = (uint16_t)cs.turn_count;
            rosie_strlcpy(vs.last_user, cs.last_user, sizeof(vs.last_user));
            rosie_strlcpy(vs.last_rosie, cs.last_rosie, sizeof(vs.last_rosie));
            rosie_strlcpy(vs.active_task, cs.active_task, sizeof(vs.active_task));
            rosie_server_broadcast_chat_snap(m->srv, &vs);
        }
        return true;
    }
    if (op == VWP_CHAT_OP_TURN && rep_out) {
        m->turn_calls++;
        rosie_chat_append(&m->srv_chat, ROSIE_CHAT_ROLE_USER, text);
        if (strstr(text, "open youtube")) {
            rosie_strlcpy(rep_out->say, "Opening YouTube for you now!", sizeof(rep_out->say));
            rosie_strlcpy(rep_out->task, "open youtube.com", sizeof(rep_out->task));
            rosie_chat_set_task_status(&m->srv_chat, true, "Opening youtube.com");
        } else {
            snprintf(rep_out->say, sizeof(rep_out->say), "Heard: %s", text);
        }
        rosie_chat_append(&m->srv_chat, ROSIE_CHAT_ROLE_ASSISTANT, rep_out->say);
        rosie_chat_set_phase(&m->srv_chat, ROSIE_CHAT_PHASE_SPEAKING);
        return true;
    }
    return false;
}

static void m165_cli_on_chat_snap(const VwpChatSnapMsg *snap, void *ud) {
    M165ChatMock *m = (M165ChatMock *)ud;
    if (!m || !snap) return;
    m->snap_rx++;
    m->last_snap = *snap;
}

static bool test_core_m16_5_first_class_chat_and_remote_sync(void) {
    /* 1. Hardened model-agnostic reply parser: <think> blocks, markdown fences, aliases, speech scrub */
    RosieChatReply rep;
    ASSERT_TRUE(rosie_chat_parse_reply(
        "<think>Let me consider {\"draft\":1} carefully.</think>\n"
        "```json\n{\"say\":\"Sure, **opening** `YouTube` now!\",\"task\":\"open youtube\",\"steer\":\"\",\"look_cursor\":false,\"end_chat\":false}\n```",
        &rep));
    ASSERT_STR_EQ(rep.say, "Sure, opening YouTube now!");
    ASSERT_STR_EQ(rep.task, "open youtube");
    ASSERT_TRUE(!rep.end_chat && !rep.look_cursor);

    /* Alias key ("reply") + escaped quotes + end_chat */
    ASSERT_TRUE(rosie_chat_parse_reply(
        "{\"reply\":\"See you \\\"soon\\\"!\",\"end_chat\":true}", &rep));
    ASSERT_STR_EQ(rep.say, "See you \"soon\"!");
    ASSERT_TRUE(rep.end_chat);

    /* Plain-text fallback with markdown bullets + <think> stripped cleanly for TTS */
    ASSERT_TRUE(rosie_chat_parse_reply(
        "<think>internal reasoning</think>\n- **First**, check the logs.\n- **Second**, restart.", &rep));
    ASSERT_TRUE(strstr(rep.say, "internal reasoning") == NULL);
    ASSERT_TRUE(strstr(rep.say, "**") == NULL);
    ASSERT_TRUE(strstr(rep.say, "First, check the logs.") != NULL);

    /* 2. 16-turn ring + folded evicted context + strict token budget + stale detection + Snapshot */
    RosieChatSession s;
    rosie_chat_start(&s, "tr");
    for (int i = 0; i < 22; i++) {
        char line[128];
        snprintf(line, sizeof(line), "conversation message number %d with detail about project rosie", i);
        rosie_chat_append(&s, (i % 2 == 0) ? ROSIE_CHAT_ROLE_USER : ROSIE_CHAT_ROLE_ASSISTANT, line);
    }
    ASSERT_EQ_INT((int)s.turn_count, ROSIE_CHAT_MAX_TURNS);
    ASSERT_TRUE(s.folded_context[0] != '\0'); /* evicted turns preserved in folded digest! */
    /* Resuming within 15 minutes must preserve conversational memory (never lobotomize!) */
    rosie_chat_end(&s);
    rosie_chat_resume_or_start(&s, "tr", 900u);
    ASSERT_TRUE(rosie_chat_is_active(&s));
    ASSERT_EQ_INT((int)s.turn_count, ROSIE_CHAT_MAX_TURNS);
    ASSERT_TRUE(s.folded_context[0] != '\0');

    rosie_chat_set_task_status(&s, true, "Opening Firefox");
    rosie_chat_set_phase(&s, ROSIE_CHAT_PHASE_SPEAKING);
    RosieChatSnapshot snap;
    rosie_chat_get_snapshot(&s, &snap);
    ASSERT_TRUE(snap.active && snap.task_running);
    ASSERT_EQ_INT(snap.phase, ROSIE_CHAT_PHASE_SPEAKING);
    ASSERT_STR_EQ(snap.active_task, "Opening Firefox");
    ASSERT_EQ_INT((int)snap.recent_count, ROSIE_CHAT_RECENT_CAP);
    ASSERT_TRUE(snap.last_user[0] != '\0' && snap.last_rosie[0] != '\0');

    char pbuf[4096];
    rosie_chat_build_prompt(&s, "ne haber?", NULL, NULL, pbuf, sizeof(pbuf));
    ASSERT_TRUE(strstr(pbuf, "EARLIER_CONTEXT:") != NULL);
    ASSERT_TRUE(strstr(pbuf, "ACTIVE_BACKGROUND_TASK: running: Opening Firefox") != NULL);
    ASSERT_TRUE(strlen(pbuf) < 2600u); /* token-budgeted for fast TTFT! */

    /* Stale detection: active while LISTENING past timeout -> true; while SPEAKING/task -> false! */
    int64_t future_us = s.last_activity_us + 600LL * 1000000LL;
    ASSERT_TRUE(!rosie_chat_is_stale(&s, future_us, 300u)); /* speaking + task_running -> never stale */
    rosie_chat_set_task_status(&s, false, "");
    rosie_chat_set_phase(&s, ROSIE_CHAT_PHASE_LISTENING);
    ASSERT_TRUE(rosie_chat_is_stale(&s, s.last_activity_us + 305LL * 1000000LL, 300u));

    /* 3. VWP1 Binary Chat Framing Round-Trip + Truncation Safety */
    VwpBuf vb;
    vwp_buf_init(&vb, 256);
    VwpChatReqMsg crq = { .req_id = 42u, .op = VWP_CHAT_OP_TURN, .lang = "tr", .text = "selam rosie" };
    ASSERT_TRUE(vwp_encode_chat_req(&vb, 9u, &crq));
    VwpHeader vh;
    ASSERT_TRUE(vwp_decode_header(vb.data, vb.len, &vh) && vh.type == VWP_MSG_CHAT_REQ);
    VwpChatReqMsg crq_d;
    ASSERT_TRUE(vwp_decode_chat_req(vb.data + VWP_HDR_SIZE, vb.len - VWP_HDR_SIZE, &crq_d));
    ASSERT_EQ_INT((int)crq_d.req_id, 42);
    ASSERT_STR_EQ(crq_d.lang, "tr");
    ASSERT_STR_EQ(crq_d.text, "selam rosie");
    vwp_chat_req_clear(&crq_d);
    /* Truncated payload must cleanly fail without OOB reads */
    ASSERT_TRUE(!vwp_decode_chat_req(vb.data + VWP_HDR_SIZE, 3u, &crq_d));

    VwpChatRespMsg crp = { .req_id = 42u, .ok = true, .end_chat = false, .look_cursor = true,
                           .say = "Looking now!", .task = "check git", .steer = "use branch dev" };
    ASSERT_TRUE(vwp_encode_chat_resp(&vb, 9u, &crp));
    VwpChatRespMsg crp_d;
    ASSERT_TRUE(vwp_decode_chat_resp(vb.data + VWP_HDR_SIZE, vb.len - VWP_HDR_SIZE, &crp_d));
    ASSERT_TRUE(crp_d.ok && crp_d.look_cursor && !crp_d.end_chat);
    ASSERT_STR_EQ(crp_d.say, "Looking now!");
    ASSERT_STR_EQ(crp_d.task, "check git");
    ASSERT_STR_EQ(crp_d.steer, "use branch dev");
    vwp_chat_resp_clear(&crp_d);
    vwp_buf_clear(&vb);

    /* 4. Live TLS 1.3 Loopback E2E Remote Chat Start -> Turn (with Task Handoff) -> Sync Snap -> End! */
    if (rosie_tls_available()) {
        M165ChatMock cm;
        memset(&cm, 0, sizeof(cm));
        rosie_chat_init(&cm.srv_chat);

        char *rt = rosie_user_runtime_dir();
        char *cdir = rosie_fs_join(rt ? rt : "/tmp", "rosie_test_m165_cert");
        free(rt);
        rosie_fs_mkdir_p(cdir);

        RosieServerHooks sh;
        memset(&sh, 0, sizeof(sh));
        sh.chat_op           = m165_srv_chat_op;
        sh.cert_dir_override = cdir;
        sh.userdata          = &cm;

        RosieServer *srv = rosie_server_start("127.0.0.1", 0, "m165-chat-tok", &sh);
        ASSERT_TRUE(srv != NULL);
        cm.srv = srv;
        RosieServerStatus sst;
        rosie_server_get_status(srv, &sst);

        RosieRemoteParams rp;
        memset(&rp, 0, sizeof(rp));
        rosie_strlcpy(rp.host, "127.0.0.1", sizeof(rp.host));
        rp.port = sst.port;
        rosie_strlcpy(rp.token, "m165-chat-tok", sizeof(rp.token));
        rosie_strlcpy(rp.cert_pin, sst.cert_fingerprint, sizeof(rp.cert_pin));
        rosie_strlcpy(rp.device_name, "m165-chat-client", sizeof(rp.device_name));

        RosieRemoteCallbacks rcb;
        memset(&rcb, 0, sizeof(rcb));
        rcb.on_chat_snap = m165_cli_on_chat_snap;
        rcb.userdata     = &cm;

        RosieRemoteClient *cli = rosie_remote_create(&rp, &rcb);
        ASSERT_TRUE(cli != NULL);
        ASSERT_TRUE(rosie_remote_wait_ready(cli, 3000));
        ASSERT_TRUE((rosie_remote_get_caps(cli) & VWP_CAP_CHAT) != 0u);

        ASSERT_TRUE(rosie_remote_chat_start(cli, "en", 3000));
        ASSERT_EQ_INT(cm.start_calls, 1);

        RosieChatReply rrep;
        ASSERT_TRUE(rosie_remote_chat_turn(cli, "en", "hey open youtube for me", &rrep, 3000));
        ASSERT_EQ_INT(cm.turn_calls, 1);
        ASSERT_STR_EQ(rrep.say, "Opening YouTube for you now!");
        ASSERT_STR_EQ(rrep.task, "open youtube.com");

        /* Sync live chat snapshot over TLS 1.3 -> verify on_chat_snap receives active_task & reply! */
        ASSERT_TRUE(rosie_remote_chat_sync(cli, 3000));
        for (int i = 0; i < 200 && cm.snap_rx == 0; i++) rosie_sleep_ms(5);
        ASSERT_TRUE(cm.snap_rx >= 1);
        ASSERT_TRUE(cm.last_snap.active && cm.last_snap.task_running);
        ASSERT_STR_EQ(cm.last_snap.active_task, "Opening youtube.com");
        ASSERT_STR_EQ(cm.last_snap.last_rosie, "Opening YouTube for you now!");

        ASSERT_TRUE(rosie_remote_chat_end(cli, 3000));
        ASSERT_EQ_INT(cm.end_calls, 1);
        ASSERT_TRUE(!rosie_chat_is_active(&cm.srv_chat));

        rosie_remote_destroy(cli);
        rosie_server_stop(srv);
        free(cdir);
    }

    return true;
}

/* ---------- Test 33: Milestone 17 — Universal CU Bridge, Term Delta, Contracts & Escalation ---------- */

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#else
#include <pthread.h>
#include <sys/socket.h>
#endif

typedef struct {
    uint16_t port;
    char     token[65];
    bool     stop;
    int      rpcs_handled;
    char     cur_url[128];
    char     prev_url[128];
    char     typed_val[128];
    bool     active_editable;
    bool     submitted;
    int      scroll_total;
    int      back_calls;
    int      wait_calls;
    int      fill_form_calls;
} M17MockBrowser;

static bool m17_raw_send_all(RosieSocket fd, const uint8_t *buf, size_t len) {
    size_t sent = 0u;
    while (sent < len) {
#ifdef _WIN32
        int rc = send((SOCKET)fd, (const char *)(buf + sent), (int)(len - sent), 0);
#else
        ssize_t rc = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
#endif
        if (rc <= 0) return false;
        sent += (size_t)rc;
    }
    return true;
}

static void m17_mock_browser_run(M17MockBrowser *mb) {
    RosieSocket fd = rosie_sock_connect("127.0.0.1", (int)mb->port, 2000);
    if (fd == ROSIE_INVALID_SOCKET) return;

    char hs[512];
    snprintf(hs, sizeof(hs),
        "GET /bridge HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "X-Rosie-Token: %s\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n",
        mb->token);
    if (!m17_raw_send_all(fd, (const uint8_t *)hs, strlen(hs))) { rosie_sock_close(fd); return; }

    char rbuf[1024];
    size_t rlen = 0u;
    char *hend = NULL;
    while (!hend && rlen < sizeof(rbuf) - 1u) {
        if (!rosie_sock_wait_io(fd, true, false, 1500)) break;
#ifdef _WIN32
        int n = recv((SOCKET)fd, rbuf + rlen, (int)(sizeof(rbuf) - 1u - rlen), 0);
#else
        ssize_t n = recv(fd, rbuf + rlen, sizeof(rbuf) - 1u - rlen, 0);
#endif
        if (n <= 0) break;
        rlen += (size_t)n;
        rbuf[rlen] = '\0';
        hend = strstr(rbuf, "\r\n\r\n");
    }
    if (!hend || !strstr(rbuf, "101")) { rosie_sock_close(fd); return; }

    RosieWsReader r;
    rosie_ws_reader_init(&r, false);
    r.allow_text = true;
    size_t hbytes = (size_t)(hend - rbuf) + 4u;
    if (rlen > hbytes) rosie_ws_reader_push(&r, (const uint8_t *)(rbuf + hbytes), rlen - hbytes);

    while (!mb->stop) {
        RosieWsEvent ev = rosie_ws_reader_next(&r);
        if (ev == ROSIE_WS_MSG_NONE) {
            if (!rosie_sock_wait_io(fd, true, false, 40)) continue;
            uint8_t tmp[2048];
#ifdef _WIN32
            int n = recv((SOCKET)fd, (char *)tmp, (int)sizeof(tmp), 0);
#else
            ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
#endif
            if (n <= 0) break;
            rosie_ws_reader_push(&r, tmp, (size_t)n);
            continue;
        }
        if (ev != ROSIE_WS_MSG_TEXT) {
            if (ev == ROSIE_WS_MSG_CLOSE || ev == ROSIE_WS_MSG_ERR) break;
            continue;
        }

        char req[2048];
        size_t cp = r.msg_len < sizeof(req) - 1u ? r.msg_len : sizeof(req) - 1u;
        memcpy(req, r.msg_buf, cp);
        req[cp] = '\0';

        int rid = 0;
        const char *idp = strstr(req, "\"id\":");
        if (idp) rid = atoi(idp + 5);

        char resp[1536] = "";
        if (strstr(req, "\"op\":\"observe\"")) {
            snprintf(
                resp, sizeof(resp),
                "{\"id\":%d,\"ok\":true,\"url\":\"%s\",\"title\":\"Demo Search\",\"width\":1280,\"height\":720,"
                "\"active_editable\":%s,\"elements\":["
                "{\"id\":11,\"role\":\"input\",\"label\":\"Search\",\"value\":\"%s\",\"x\":240,\"y\":16,\"w\":480,\"h\":38,\"focused\":%s,\"editable\":true},"
                "{\"id\":12,\"role\":\"button\",\"label\":\"Search button\",\"value\":\"\",\"x\":724,\"y\":16,\"w\":56,\"h\":38,\"focused\":false,\"editable\":false}"
                "]}",
                rid, mb->cur_url, mb->active_editable ? "true" : "false",
                mb->typed_val, mb->active_editable ? "true" : "false"
            );
        } else if (strstr(req, "\"op\":\"click\"")) {
            if (strstr(req, "\"elem\":11")) mb->active_editable = true;
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"active_editable\":%s}",
                     rid, mb->active_editable ? "true" : "false");
        } else if (strstr(req, "\"op\":\"type\"")) {
            const char *tp = strstr(req, "\"text\":\"");
            if (tp) {
                tp += 8;
                size_t k = 0u;
                while (tp[k] && tp[k] != '"' && k + 1u < sizeof(mb->typed_val)) {
                    mb->typed_val[k] = tp[k];
                    k++;
                }
                mb->typed_val[k] = '\0';
            }
            mb->active_editable = true;
            if (strstr(req, "\"submit\":true")) {
                mb->submitted = true;
                snprintf(mb->cur_url, sizeof(mb->cur_url), "https://example.test/results?q=%.64s", mb->typed_val);
            }
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"value\":\"%s\"}", rid, mb->typed_val);
        } else if (strstr(req, "\"op\":\"scroll\"")) {
            const char *dp = strstr(req, "\"dy\":");
            if (dp) mb->scroll_total += atoi(dp + 5);
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true}", rid);
        } else if (strstr(req, "\"op\":\"navigate\"")) {
            const char *up = strstr(req, "\"url\":\"");
            if (up) {
                up += 7;
                size_t k = 0u;
                while (up[k] && up[k] != '"' && k + 1u < sizeof(mb->cur_url)) {
                    mb->cur_url[k] = up[k];
                    k++;
                }
                mb->cur_url[k] = '\0';
            }
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"url\":\"%s\"}", rid, mb->cur_url);
        } else if (strstr(req, "\"op\":\"read\"")) {
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"text\":\"Results for %s: 42 items\"}",
                     rid, mb->typed_val);
        } else if (strstr(req, "\"op\":\"back\"")) {
            mb->back_calls++;
            if (mb->prev_url[0]) {
                rosie_strlcpy(mb->cur_url, mb->prev_url, sizeof(mb->cur_url));
            }
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"url\":\"%s\"}", rid, mb->cur_url);
        } else if (strstr(req, "\"op\":\"wait\"")) {
            mb->wait_calls++;
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"matched\":\"ok\"}", rid);
        } else if (strstr(req, "\"op\":\"fill_form\"")) {
            mb->fill_form_calls++;
            mb->submitted = true;
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"filled\":2,\"submitted\":true}", rid);
        } else {
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":false}", rid);
        }
        mb->rpcs_handled++;

        uint8_t frame[2048];
        size_t flen = rosie_ws_encode_frame(frame, sizeof(frame), ROSIE_WS_OP_TEXT, true,
                                            (const uint8_t *)resp, strlen(resp));
        if (flen == 0u || !m17_raw_send_all(fd, frame, flen)) break;
    }

    rosie_ws_reader_clear(&r);
    rosie_sock_close(fd);
}

#ifdef _WIN32
static DWORD WINAPI m17_mock_browser_thread(LPVOID p) { m17_mock_browser_run((M17MockBrowser *)p); return 0; }
#else
static void *m17_mock_browser_thread(void *p) { m17_mock_browser_run((M17MockBrowser *)p); return NULL; }
#endif

typedef struct {
    RosieCuBridge *bridge;
    int            local_calls;
    int            escalate_calls;
    int            step_phase;
    bool           saw_contract_hint;
} M17AgentCtx;

static bool m17_ag_bridge_avail(void *ctx) {
    M17AgentCtx *c = (M17AgentCtx *)ctx;
    return c && c->bridge && rosie_cu_bridge_connected(c->bridge);
}
static bool m17_ag_bridge_click(void *ctx, uint32_t eid, const char *lbl) {
    M17AgentCtx *c = (M17AgentCtx *)ctx;
    return c && c->bridge && rosie_cu_bridge_click(c->bridge, eid, lbl, 1000);
}
static bool m17_ag_bridge_type(void *ctx, uint32_t eid, const char *txt, bool sub) {
    M17AgentCtx *c = (M17AgentCtx *)ctx;
    return c && c->bridge && rosie_cu_bridge_type(c->bridge, eid, txt, sub, 1000);
}
static bool m17_ag_bridge_nav(void *ctx, const char *url) {
    M17AgentCtx *c = (M17AgentCtx *)ctx;
    return c && c->bridge && rosie_cu_bridge_navigate(c->bridge, url, 1000);
}
static bool m17_ag_bridge_read(void *ctx, char *out, size_t cap) {
    M17AgentCtx *c = (M17AgentCtx *)ctx;
    return c && c->bridge && rosie_cu_bridge_read_text(c->bridge, out, cap, 1000);
}
static bool m17_ag_capture(void *ctx, RosieSceneGraph *sc, uint32_t *chg) {
    M17AgentCtx *c = (M17AgentCtx *)ctx;
    rosie_scene_init(sc, 99u, 1280, 720, "firefox", "Demo", 1000ULL);
    if (c && c->bridge) (void)rosie_cu_bridge_observe(c->bridge, sc, 1000);
    if (chg) *chg = 0u; /* Zero pixel tiles -> proves Post-Action Contract trusts DOM/URL evidence! */
    return true;
}
static bool m17_ag_decide_local(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    M17AgentCtx *c = (M17AgentCtx *)ctx;
    if (strstr(sys, "task planner")) {
        rosie_strlcpy(out, "Search for jazz", cap);
        return true;
    }
    if (strstr(usr, "CONTRACT:")) c->saw_contract_hint = true;
    c->local_calls++;
    /* Intentionally stall twice on bogus dead click (elem 12 does not mutate DOM!) so escalation triggers! */
    if (c->step_phase == 0) {
        c->step_phase = 1;
        rosie_strlcpy(out, "{\"thought\":\"click search btn\",\"action\":\"CLICK\",\"id\":2,\"arg\":\"\"}", cap);
    } else if (c->step_phase == 1) {
        c->step_phase = 2;
        /* Premature DONE right after failed/no-op click -> Pre-DONE Contract MUST block this! */
        rosie_strlcpy(out, "{\"thought\":\"done early\",\"action\":\"DONE\",\"id\":0,\"arg\":\"Finished\"}", cap);
    } else if (c->step_phase == 2) {
        c->step_phase = 3;
        rosie_strlcpy(out, "{\"thought\":\"bad key\",\"action\":\"KEY\",\"id\":0,\"arg\":\"F12\"}", cap);
    } else {
        rosie_strlcpy(out, "{\"thought\":\"all done\",\"action\":\"DONE\",\"id\":0,\"arg\":\"Found jazz results\"}", cap);
    }
    return true;
}
static bool m17_ag_decide_escalate(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    (void)sys; (void)usr;
    M17AgentCtx *c = (M17AgentCtx *)ctx;
    c->escalate_calls++;
    /* Escalation planner rescues the stuck state in 1 deterministic Bridge TYPE call! */
    rosie_strlcpy(out, "{\"thought\":\"type directly into search input\",\"action\":\"TYPE\",\"id\":1,\"arg\":\"jazz\",\"submit\":true}", cap);
    return true;
}
static bool m17_noop_key(const char *chord) { (void)chord; return true; }

static bool test_core_m17_universal_cu_bridge_term_contracts_escalation(void) {
    /* 1. Config defaults & TOML roundtrip for M17 [agent] keys */
    {
        RosieConfig cfg;
        memset(&cfg, 0, sizeof(cfg));
        rosie_config_load(&cfg, NULL, NULL, NULL);
        ASSERT_TRUE(cfg.agent_bridge_enabled);
        ASSERT_EQ_INT(cfg.agent_bridge_port, 7879);
        ASSERT_STR_EQ(cfg.agent_escalate_model, "");
        ASSERT_STR_EQ(cfg.agent_escalate_url, "");
        rosie_config_clear(&cfg);

        const char *tpath = "/tmp/rosie_test_m17_cfg.toml";
        FILE *fp = fopen(tpath, "wb");
        ASSERT_TRUE(fp != NULL);
        fputs("[agent]\nbridge_enabled = false\nbridge_port = 7891\n"
              "escalate_model = \"qwen3-vl-32b\"\nescalate_url = \"http://127.0.0.1:8080/v1/chat/completions\"\n"
              "escalate_api_key = \"sk-local\"\n", fp);
        fclose(fp);
        memset(&cfg, 0, sizeof(cfg));
        rosie_config_load(&cfg, tpath, NULL, NULL);
        ASSERT_TRUE(!cfg.agent_bridge_enabled);
        ASSERT_EQ_INT(cfg.agent_bridge_port, 7891);
        ASSERT_STR_EQ(cfg.agent_escalate_model, "qwen3-vl-32b");
        ASSERT_STR_EQ(cfg.agent_escalate_url, "http://127.0.0.1:8080/v1/chat/completions");
        ASSERT_STR_EQ(cfg.agent_escalate_api_key, "sk-local");
        rosie_config_clear(&cfg);
        remove(tpath);
    }

    /* 2. RosieWsReader optional TEXT frame support (VWP1 binary-only stays strict by default!) */
    {
        uint8_t frame[128];
        const char *hello = "{\"op\":\"ping\"}";
        size_t flen = rosie_ws_encode_frame(frame, sizeof(frame), ROSIE_WS_OP_TEXT, true,
                                            (const uint8_t *)hello, strlen(hello));
        ASSERT_TRUE(flen > 0u);

        RosieWsReader r_strict;
        rosie_ws_reader_init(&r_strict, true);
        ASSERT_TRUE(rosie_ws_reader_push(&r_strict, frame, flen));
        ASSERT_EQ_INT(rosie_ws_reader_next(&r_strict), ROSIE_WS_MSG_ERR);
        rosie_ws_reader_clear(&r_strict);

        RosieWsReader r_text;
        rosie_ws_reader_init(&r_text, true);
        r_text.allow_text = true;
        ASSERT_TRUE(rosie_ws_reader_push(&r_text, frame, flen));
        ASSERT_EQ_INT(rosie_ws_reader_next(&r_text), ROSIE_WS_MSG_TEXT);
        ASSERT_EQ_INT((int)r_text.msg_len, (int)strlen(hello));
        ASSERT_TRUE(memcmp(r_text.msg_buf, hello, strlen(hello)) == 0);
        rosie_ws_reader_clear(&r_text);
    }

    /* 3. Universal Terminal ANSI/Delta/Prompt-Idle Engine */
    {
        char clean[512];
        const char *ansi_raw = "\x1b]0;kitty\x07\x1b[32mBuilding\x1b[0m\n40%\r60%\r100% done\n";
        (void)rosie_cu_term_strip_ansi(ansi_raw, clean, sizeof(clean));
        ASSERT_STR_EQ(clean, "Building\n100% done\n");

        ASSERT_TRUE(rosie_cu_term_line_is_spinner("⠋ Working..."));
        ASSERT_TRUE(rosie_cu_term_line_is_spinner("[=========>   ] 65%"));
        ASSERT_TRUE(!rosie_cu_term_line_is_spinner("error: undefined symbol foo"));

        ASSERT_TRUE(rosie_cu_term_is_prompt_ready("ok\npolat@arch:~/volly$ "));
        ASSERT_TRUE(rosie_cu_term_is_prompt_ready("done\n❯ "));
        ASSERT_TRUE(!rosie_cu_term_is_prompt_ready("compiling file.c\n⠋ Building..."));
        ASSERT_TRUE(!rosie_cu_term_is_prompt_ready("<div>hello</div>"));

        RosieCuTermTracker trk;
        rosie_cu_term_init(&trk);
        char delta[256] = "";
        RosieCuTermUpdate u0 = rosie_cu_term_update(&trk, "$ make test\n\x1b[33m⠋ Compiling...\x1b[0m\n", delta, sizeof(delta));
        ASSERT_TRUE(!u0.has_delta && !u0.settled);

        /* Spinner rotates -> still 0 meaningful delta! */
        RosieCuTermUpdate u1 = rosie_cu_term_update(&trk, "$ make test\n\x1b[33m⠙ Compiling...\x1b[0m\n", delta, sizeof(delta));
        ASSERT_TRUE(!u1.has_delta && !u1.prompt_ready && !u1.settled);

        /* Real output + prompt arrives -> exact only-new-lines delta! */
        RosieCuTermUpdate u2 = rosie_cu_term_update(
            &trk,
            "$ make test\nResult: 33/33 passed\npolat@arch:~/volly$ ",
            delta, sizeof(delta)
        );
        ASSERT_TRUE(u2.has_delta && u2.new_lines == 2u && u2.prompt_ready);
        ASSERT_TRUE(strstr(delta, "Result: 33/33 passed") != NULL);
        ASSERT_TRUE(strstr(delta, "$ make test") == NULL);

        /* Next quiet read at prompt -> settled = true immediately! */
        RosieCuTermUpdate u3 = rosie_cu_term_update(
            &trk,
            "$ make test\nResult: 33/33 passed\npolat@arch:~/volly$ ",
            delta, sizeof(delta)
        );
        ASSERT_TRUE(!u3.has_delta && u3.prompt_ready && u3.settled);
    }

    /* 4. Hard Verification Contracts (Pre-Type, Post-Action, Pre-DONE) */
    {
        /* Pre-Type: Terminal always PASS */
        RosieSceneGraph sc_term;
        rosie_scene_init(&sc_term, 1u, 1280, 720, "kitty", "zsh", 100ULL);
        ASSERT_EQ_INT(rosie_cu_contract_pre_type(&sc_term, 0u).status, ROSIE_CONTRACT_PASS);

        /* Pre-Type: Browser with 1 unfocused input -> deterministic AUTO_FIX! */
        RosieSceneGraph sc_one;
        rosie_scene_init(&sc_one, 2u, 1280, 720, "firefox", "YouTube", 100ULL);
        rosie_strlcpy(sc_one.url, "https://youtube.com", sizeof(sc_one.url));
        RosieSceneNode inp1 = { .role = ROSIE_ROLE_TEXT_INPUT, .state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_EDITABLE,
                                .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 5u, .rect = { 100, 10, 400, 36 }, .label = "Search" };
        rosie_scene_upsert_node(&sc_one, &inp1, 0.5f);
        rosie_scene_finalize(&sc_one, NULL, NULL);
        RosieContractVerdict v_one = rosie_cu_contract_pre_type(&sc_one, 0u);
        ASSERT_EQ_INT(v_one.status, ROSIE_CONTRACT_AUTO_FIX);
        ASSERT_EQ_INT((int)v_one.auto_focus_som_id, 1);

        /* Pre-Type: Browser with 2 unfocused inputs -> REJECT with helpful hint! */
        RosieSceneNode inp2 = { .role = ROSIE_ROLE_TEXT_INPUT, .state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_EDITABLE,
                                .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 6u, .rect = { 100, 80, 400, 36 }, .label = "Password" };
        rosie_scene_upsert_node(&sc_one, &inp2, 0.5f);
        rosie_scene_finalize(&sc_one, NULL, NULL);
        RosieContractVerdict v_two = rosie_cu_contract_pre_type(&sc_one, 0u);
        ASSERT_EQ_INT(v_two.status, ROSIE_CONTRACT_REJECT);
        ASSERT_TRUE(strstr(v_two.hint, "Password") != NULL);

        /* Post-Action: 0 changes -> REJECT; URL change -> PASS even with 0 tiles */
        RosieSceneGraph sc_after = sc_one;
        ASSERT_EQ_INT(rosie_cu_contract_post_action(ROSIE_AG_CLICK_A11Y, NULL, &sc_one, &sc_after, 0u, NULL).status,
                      ROSIE_CONTRACT_REJECT);
        rosie_strlcpy(sc_after.url, "https://youtube.com/results?q=jazz", sizeof(sc_after.url));
        ASSERT_EQ_INT(rosie_cu_contract_post_action(ROSIE_AG_TYPE, "jazz", &sc_one, &sc_after, 0u, NULL).status,
                      ROSIE_CONTRACT_PASS);

        /* Pre-DONE: blocks premature DONE after failed mutating action; caps after 2 rejections */
        ASSERT_EQ_INT(rosie_cu_contract_pre_done(true, false, 1u, 2u, "Done", 0u).status, ROSIE_CONTRACT_REJECT);
        ASSERT_EQ_INT(rosie_cu_contract_pre_done(true, false, 1u, 2u, "Done", 2u).status, ROSIE_CONTRACT_PASS);
        ASSERT_EQ_INT(rosie_cu_contract_pre_done(true, true, 2u, 2u, "Done", 0u).status, ROSIE_CONTRACT_PASS);

        /* 4b. Multi-VLM Coordinate Format Fluency (<point>, coordinate, 0..1 float boxes, box_2d) */
        RosieGroundParsed gp;
        ASSERT_TRUE(rosie_cu_ground_parse_response("<point>420 185</point>", &gp));
        ASSERT_EQ_INT(gp.kind, ROSIE_GROUND_XY);
        ASSERT_TRUE(fabsf(gp.x - 420.0f) < 0.5f && fabsf(gp.y - 185.0f) < 0.5f);

        ASSERT_TRUE(rosie_cu_ground_parse_response("{\"name\":\"click\",\"arguments\":{\"coordinate\":[0.5, 0.25]}}", &gp));
        ASSERT_EQ_INT(gp.kind, ROSIE_GROUND_XY);
        ASSERT_TRUE(fabsf(gp.x - 500.0f) < 0.5f && fabsf(gp.y - 250.0f) < 0.5f);

        ASSERT_TRUE(rosie_cu_ground_parse_response("{\"box_2d\": [0.10, 0.20, 0.30, 0.40]}", &gp));
        ASSERT_EQ_INT(gp.kind, ROSIE_GROUND_BOX2D);
        ASSERT_TRUE(fabsf(gp.y1 - 100.0f) < 0.5f && fabsf(gp.x1 - 200.0f) < 0.5f &&
                    fabsf(gp.y2 - 300.0f) < 0.5f && fabsf(gp.x2 - 400.0f) < 0.5f);
    }

    /* 5. Real Loopback RFC 6455 WebSocket E2E: RosieCuBridge <-> Mock MV3 Browser + RosieAgent! */
    {
        RosieCuBridge *br = rosie_cu_bridge_start(0u);
        ASSERT_TRUE(br != NULL);
        ASSERT_TRUE(rosie_cu_bridge_port(br) > 0u);
        ASSERT_TRUE(!rosie_cu_bridge_connected(br));

        M17MockBrowser mb;
        memset(&mb, 0, sizeof(mb));
        mb.port = rosie_cu_bridge_port(br);
        ASSERT_TRUE(rosie_cu_bridge_get_token(br, mb.token));
        rosie_strlcpy(mb.cur_url, "https://example.test/", sizeof(mb.cur_url));

#ifdef _WIN32
        HANDLE mth = CreateThread(NULL, 0, m17_mock_browser_thread, &mb, 0, NULL);
        ASSERT_TRUE(mth != NULL);
#else
        pthread_t mth;
        ASSERT_EQ_INT(pthread_create(&mth, NULL, m17_mock_browser_thread, &mb), 0);
#endif
        for (int i = 0; i < 200 && !rosie_cu_bridge_connected(br); i++) rosie_sleep_ms(10);
        ASSERT_TRUE(rosie_cu_bridge_connected(br));

        /* Direct 6-verb RPC verification */
        RosieSceneGraph sc;
        rosie_scene_init(&sc, 1u, 1280, 720, "firefox", "", 100ULL);
        ASSERT_TRUE(rosie_cu_bridge_observe(br, &sc, 1500));
        ASSERT_STR_EQ(sc.url, "https://example.test/");
        ASSERT_EQ_INT((int)sc.n_nodes, 2);
        ASSERT_EQ_INT((int)sc.nodes[0].bridge_elem_id, 11);
        ASSERT_TRUE(!sc.active_editable);

        ASSERT_TRUE(rosie_cu_bridge_scroll(br, 5, 1500));
        ASSERT_EQ_INT(mb.scroll_total, 5);
        ASSERT_TRUE(rosie_cu_bridge_navigate(br, "https://example.test/home", 1500));
        ASSERT_STR_EQ(mb.cur_url, "https://example.test/home");

        /* Full RosieAgent E2E: dead click -> Pre-DONE block -> stuck-only escalation -> Bridge TYPE rescue! */
        M17AgentCtx actx;
        memset(&actx, 0, sizeof(actx));
        actx.bridge = br;

        static const RosieCuInputBackend kM17In = { .name = "m17-noop", .key_combo = m17_noop_key };
        RosieAgentHost host;
        memset(&host, 0, sizeof(host));
        host.name             = "m17-bridge-escalation";
        host.capture_scene    = m17_ag_capture;
        host.input            = &kM17In;
        host.decide_next      = m17_ag_decide_local;
        host.decide_escalate  = m17_ag_decide_escalate;
        host.sleep_ms         = ma_sleep_zero;
        host.bridge_available = m17_ag_bridge_avail;
        host.bridge_click     = m17_ag_bridge_click;
        host.bridge_type      = m17_ag_bridge_type;
        host.bridge_navigate  = m17_ag_bridge_nav;
        host.bridge_read      = m17_ag_bridge_read;

        RosieAgent *ag = rosie_agent_new(&host, &actx);
        ASSERT_TRUE(ag != NULL);
        ASSERT_TRUE(rosie_agent_start(ag, "Search for jazz", 10u));
        for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE; i++) rosie_sleep_ms(5);
        ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);

        RosieAgentSnapshot snap;
        rosie_agent_get_snapshot(ag, &snap);
        ASSERT_TRUE(actx.saw_contract_hint);
        ASSERT_TRUE(snap.contract_blocks >= 2u); /* Post-Action no-op + Pre-DONE block */
        ASSERT_EQ_INT(actx.escalate_calls, 1);   /* Fired ONLY once when stuck, then dropped back to local! */
        ASSERT_EQ_INT((int)snap.escalate_hits, 1);
        ASSERT_TRUE(snap.bridge_hits >= 1u);
        ASSERT_TRUE(mb.submitted);
        ASSERT_STR_EQ(mb.typed_val, "jazz");

        char page_txt[128] = "";
        ASSERT_TRUE(rosie_cu_bridge_read_text(br, page_txt, sizeof(page_txt), 1500));
        ASSERT_STR_EQ(page_txt, "Results for jazz: 42 items");

        rosie_agent_free(ag);

        /* Clean disconnect resilience */
        mb.stop = true;
#ifdef _WIN32
        WaitForSingleObject(mth, INFINITE);
        CloseHandle(mth);
#else
        pthread_join(mth, NULL);
#endif
        for (int i = 0; i < 100 && rosie_cu_bridge_connected(br); i++) rosie_sleep_ms(10);
        ASSERT_TRUE(!rosie_cu_bridge_connected(br));
        rosie_cu_bridge_stop(br);
    }

    return true;
}

/* ---------- Milestone 18: World Ledger, Anti-Cycle, Drift, Auto-Facts & Bridge v2 ---------- */

typedef struct {
    bool drifted;
    bool back_called;
    bool wait_called;
    bool target_clicked;
    int  page_state; /* 0 = app.local/home, 1 = ads.promo.local, 2 = app.local/done */
    int  dec_step;
    int  osc_step;
    int  escalate_calls;
} M18AgentCtx;

static bool m18_capture_drift(void *ctx, RosieSceneGraph *sc, uint32_t *chg) {
    M18AgentCtx *c = (M18AgentCtx *)ctx;
    rosie_scene_init(sc, 10u + (uint64_t)c->page_state, 1280, 720, "firefox", "App", 1000ULL);
    if (c->page_state == 0) {
        rosie_strlcpy(sc->url, "https://app.local/home", sizeof(sc->url));
        RosieSceneNode n1 = { .role = ROSIE_ROLE_LINK, .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 1u,
                              .state_flags = ROSIE_UI_STATE_VISIBLE, .rect = { 40, 40, 120, 32 }, .label = "Ad Link" };
        RosieSceneNode n2 = { .role = ROSIE_ROLE_BUTTON, .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 2u,
                              .state_flags = ROSIE_UI_STATE_VISIBLE, .rect = { 40, 100, 140, 32 }, .label = "Export" };
        rosie_scene_upsert_node(sc, &n1, 0.5f);
        rosie_scene_upsert_node(sc, &n2, 0.5f);
    } else if (c->page_state == 1) {
        rosie_strlcpy(sc->url, "https://ads.promo.local/offer", sizeof(sc->url));
        RosieSceneNode n1 = { .role = ROSIE_ROLE_BUTTON, .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 9u,
                              .state_flags = ROSIE_UI_STATE_VISIBLE, .rect = { 40, 40, 120, 32 }, .label = "Buy Ad" };
        rosie_scene_upsert_node(sc, &n1, 0.5f);
    } else {
        rosie_strlcpy(sc->url, "https://app.local/exported", sizeof(sc->url));
        RosieSceneNode n1 = { .role = ROSIE_ROLE_TEXT_BLOCK, .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 3u,
                              .state_flags = ROSIE_UI_STATE_VISIBLE, .rect = { 40, 40, 200, 32 }, .label = "Export Complete" };
        rosie_scene_upsert_node(sc, &n1, 0.5f);
    }
    rosie_scene_finalize(sc, NULL, NULL);
    if (chg) *chg = 4u;
    return true;
}

static bool m18_bridge_avail(void *ctx) { (void)ctx; return true; }
static bool m18_bridge_click(void *ctx, uint32_t eid, const char *lbl) {
    (void)lbl;
    M18AgentCtx *c = (M18AgentCtx *)ctx;
    if (eid == 1u) { c->page_state = 1; c->drifted = true; return true; }
    if (eid == 2u) { c->page_state = 2; c->target_clicked = true; return true; }
    return false;
}
static bool m18_bridge_back(void *ctx) {
    M18AgentCtx *c = (M18AgentCtx *)ctx;
    c->back_called = true;
    c->page_state = 0;
    return true;
}
static bool m18_bridge_wait(void *ctx, const char *needle, int timeout_ms) {
    (void)timeout_ms;
    M18AgentCtx *c = (M18AgentCtx *)ctx;
    if (needle && strstr(needle, "Export Complete")) {
        c->wait_called = true;
        return true;
    }
    return false;
}
static bool m18_decide_drift(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    M18AgentCtx *c = (M18AgentCtx *)ctx;
    if (strstr(sys, "task planner")) {
        rosie_strlcpy(out, "Click Export\nWait for Export Complete", cap);
        return true;
    }
    int s = c->dec_step++;
    if (s == 0) {
        rosie_strlcpy(out, "{\"thought\":\"click\",\"action\":\"CLICK\",\"id\":1,\"arg\":\"\"}", cap);
    } else if (s == 1) {
        ASSERT_TRUE(strstr(usr, "DRIFT GUARD") != NULL);
        rosie_strlcpy(out, "{\"thought\":\"click export\",\"action\":\"CLICK\",\"id\":2,\"arg\":\"\"}", cap);
    } else if (s == 2) {
        rosie_strlcpy(out, "{\"thought\":\"wait confirm\",\"action\":\"WAIT_TEXT\",\"id\":0,\"arg\":\"Export Complete\"}", cap);
    } else {
        rosie_strlcpy(out, "{\"thought\":\"done\",\"action\":\"DONE\",\"id\":0,\"arg\":\"Export Complete\"}", cap);
    }
    return true;
}

static bool m18_capture_osc(void *ctx, RosieSceneGraph *sc, uint32_t *chg) {
    M18AgentCtx *c = (M18AgentCtx *)ctx;
    rosie_scene_init(sc, 50u + (uint64_t)c->page_state, 1280, 720, "firefox", "Tabs", 1000ULL);
    if (c->page_state == 0) {
        rosie_strlcpy(sc->url, "https://tabs.local/a", sizeof(sc->url));
        RosieSceneNode n1 = { .role = ROSIE_ROLE_TAB, .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 10u,
                              .state_flags = ROSIE_UI_STATE_VISIBLE, .rect = { 20, 20, 80, 30 }, .label = "Tab B" };
        RosieSceneNode n2 = { .role = ROSIE_ROLE_BUTTON, .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 30u,
                              .state_flags = ROSIE_UI_STATE_VISIBLE, .rect = { 120, 20, 100, 30 }, .label = "Finish" };
        rosie_scene_upsert_node(sc, &n1, 0.5f);
        rosie_scene_upsert_node(sc, &n2, 0.5f);
    } else if (c->page_state == 1) {
        rosie_strlcpy(sc->url, "https://tabs.local/b", sizeof(sc->url));
        RosieSceneNode n1 = { .role = ROSIE_ROLE_TAB, .source_mask = ROSIE_SRC_BRIDGE, .bridge_elem_id = 20u,
                              .state_flags = ROSIE_UI_STATE_VISIBLE, .rect = { 20, 20, 80, 30 }, .label = "Tab A" };
        rosie_scene_upsert_node(sc, &n1, 0.5f);
    } else {
        rosie_strlcpy(sc->url, "https://tabs.local/done", sizeof(sc->url));
    }
    rosie_scene_finalize(sc, NULL, NULL);
    if (chg) *chg = 4u;
    return true;
}
static bool m18_osc_click(void *ctx, uint32_t eid, const char *lbl) {
    (void)lbl;
    M18AgentCtx *c = (M18AgentCtx *)ctx;
    if (eid == 10u) { c->page_state = 1; return true; }
    if (eid == 20u) { c->page_state = 0; return true; }
    if (eid == 30u) { c->page_state = 2; c->target_clicked = true; return true; }
    return false;
}
static bool m18_decide_osc_local(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    (void)usr;
    M18AgentCtx *c = (M18AgentCtx *)ctx;
    if (strstr(sys, "task planner")) {
        rosie_strlcpy(out, "Open right tab\nClick Finish", cap);
        return true;
    }
    if (c->page_state == 2) {
        rosie_strlcpy(out, "{\"thought\":\"done\",\"action\":\"DONE\",\"id\":0,\"arg\":\"Finished cleanly\"}", cap);
        return true;
    }
    c->osc_step++;
    rosie_strlcpy(out, "{\"thought\":\"toggle\",\"action\":\"CLICK\",\"id\":1,\"arg\":\"\"}", cap);
    return true;
}
static bool m18_decide_osc_escalate(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    (void)sys;
    M18AgentCtx *c = (M18AgentCtx *)ctx;
    c->escalate_calls++;
    ASSERT_TRUE(strstr(usr, "ANTI-CYCLE GUARD") != NULL);
    rosie_strlcpy(out, "{\"thought\":\"escape cycle\",\"action\":\"CLICK\",\"id\":2,\"arg\":\"\"}", cap);
    return true;
}

static bool test_core_m18_world_ledger_anticycle_drift_and_bridge_v2(void) {
    /* 1. RosieCuLedger: 12-milestone collapse + <=900 byte budget + distinct prefix-keyed Auto-Facts */
    {
        RosieCuLedger lg;
        rosie_cu_ledger_init(&lg);
        for (int i = 0; i < ROSIE_LEDGER_MAX_MILESTONES; i++) {
            char step_buf[128];
            snprintf(step_buf, sizeof(step_buf), "Milestone step %d perform verified action", i + 1);
            rosie_cu_ledger_add_milestone(&lg, step_buf);
        }
        /* Regression test: bare shell prompt `$ ` must NEVER hang ingest_text! */
        (void)rosie_cu_ledger_ingest_text(&lg, "term", "$ cargo build\npolat@dev:~/app$ ");
        ASSERT_EQ_INT((int)lg.n_milestones, ROSIE_LEDGER_MAX_MILESTONES);
        ASSERT_EQ_INT(lg.milestones[0].status, ROSIE_MS_ACTIVE);

        RosieSceneGraph sc;
        rosie_scene_init(&sc, 1u, 1280, 720, "firefox", "Portal", 100ULL);
        rosie_strlcpy(sc.url, "https://portal.local/step", sizeof(sc.url));
        for (int i = 0; i < 10; i++) {
            rosie_cu_ledger_complete_active(&lg, "verified ok", &sc);
        }
        ASSERT_EQ_INT((int)lg.active_idx, 10);
        ASSERT_EQ_INT(lg.milestones[9].status, ROSIE_MS_VERIFIED);
        ASSERT_EQ_INT(lg.milestones[10].status, ROSIE_MS_ACTIVE);

        uint32_t added = rosie_cu_ledger_ingest_text(
            &lg, "shell",
            "Release v3.8.2 build BLD-2026-884 ticket TKT-551 total $80.00\n"
            "error[E0425]: cannot find value in https://ci.local/job/42\n"
        );
        ASSERT_TRUE(added >= 5u);

        char fbuf[1024] = "";
        size_t flen = rosie_cu_ledger_format(&lg, fbuf, sizeof(fbuf));
        ASSERT_TRUE(flen > 60u && flen <= 900u);
        ASSERT_TRUE(strstr(fbuf, "LEDGER_VERIFIED:") != NULL);
        ASSERT_TRUE(strstr(fbuf, "BLD-2026-884") != NULL);
        ASSERT_TRUE(strstr(fbuf, "TKT-551") != NULL);
        ASSERT_TRUE(strstr(fbuf, "v3.8.2") != NULL);
        ASSERT_TRUE(strstr(fbuf, "$80.00") != NULL);
        ASSERT_TRUE(strstr(fbuf, "E0425") != NULL);

        /* Persistent dead `(state_hash, act_sig)` survives later unrelated successes */
        rosie_cu_ledger_record_step(&lg, 111ULL, 111ULL, "5:1:BadBtn", false, &sc);
        rosie_cu_ledger_record_step(&lg, 222ULL, 333ULL, "5:2:GoodBtn", true, &sc);
        ASSERT_TRUE(rosie_cu_ledger_is_dead_at_state(&lg, 111ULL, "5:1:BadBtn"));
        ASSERT_TRUE(!rosie_cu_ledger_is_dead_at_state(&lg, 222ULL, "5:1:BadBtn"));

        /* Period-2 (`A->B->A->B`) and Period-3 (`A->B->C->A->B->C`) cycle detection */
        RosieCuLedger lg2;
        rosie_cu_ledger_init(&lg2);
        rosie_cu_ledger_record_step(&lg2, 10ULL, 20ULL, "CLICK:1", true, NULL);
        rosie_cu_ledger_record_step(&lg2, 20ULL, 10ULL, "CLICK:2", true, NULL);
        rosie_cu_ledger_record_step(&lg2, 10ULL, 20ULL, "CLICK:1", true, NULL);
        rosie_cu_ledger_record_step(&lg2, 20ULL, 10ULL, "CLICK:2", true, NULL);
        char cyc[128] = "";
        ASSERT_TRUE(rosie_cu_ledger_detect_cycle(&lg2, cyc, sizeof(cyc)));
        ASSERT_TRUE(strstr(cyc, "2-step") != NULL);

        RosieCuLedger lg3;
        rosie_cu_ledger_init(&lg3);
        rosie_cu_ledger_record_step(&lg3, 1ULL, 2ULL, "A", true, NULL);
        rosie_cu_ledger_record_step(&lg3, 2ULL, 3ULL, "B", true, NULL);
        rosie_cu_ledger_record_step(&lg3, 3ULL, 1ULL, "C", true, NULL);
        rosie_cu_ledger_record_step(&lg3, 1ULL, 2ULL, "A", true, NULL);
        rosie_cu_ledger_record_step(&lg3, 2ULL, 3ULL, "B", true, NULL);
        rosie_cu_ledger_record_step(&lg3, 3ULL, 1ULL, "C", true, NULL);
        ASSERT_TRUE(rosie_cu_ledger_detect_cycle(&lg3, cyc, sizeof(cyc)));
        ASSERT_TRUE(strstr(cyc, "3-step") != NULL);

        /* Cross-domain Semantic Drift Detector */
        RosieSceneGraph s_before, s_after;
        rosie_scene_init(&s_before, 1u, 1280, 720, "firefox", "Shop", 10ULL);
        rosie_scene_init(&s_after, 2u, 1280, 720, "firefox", "Promo", 20ULL);
        rosie_strlcpy(s_before.url, "https://shop.local/cart", sizeof(s_before.url));
        rosie_strlcpy(s_after.url, "https://ads.evil.local/deal", sizeof(s_after.url));
        RosieDriftVerdict d_hit = rosie_cu_ledger_check_drift(&lg, true, "Click Checkout button", &s_before, &s_after);
        ASSERT_TRUE(d_hit.drifted && d_hit.can_go_back);
        RosieDriftVerdict d_ok = rosie_cu_ledger_check_drift(&lg, true, "Open external ads.evil.local deal", &s_before, &s_after);
        ASSERT_TRUE(!d_ok.drifted);
    }

    /* 2. Action parser for GO_BACK and WAIT_TEXT */
    {
        RosieAgentAction a;
        ASSERT_TRUE(rosie_agent_parse_action("{\"thought\":\"back\",\"action\":\"GO_BACK\",\"arg\":\"\"}", &a));
        ASSERT_EQ_INT(a.kind, ROSIE_AG_GO_BACK);
        ASSERT_TRUE(rosie_agent_parse_action("{\"thought\":\"wait\",\"action\":\"WAIT_TEXT\",\"arg\":\"Order Confirmed\"}", &a));
        ASSERT_EQ_INT(a.kind, ROSIE_AG_WAIT_TEXT);
        ASSERT_STR_EQ(a.arg1, "Order Confirmed");
    }

    /* 3. Bridge v2 real loopback WS RPC E2E: back + wait_text + fill_form */
    {
        RosieCuBridge *br = rosie_cu_bridge_start(0u);
        ASSERT_TRUE(br != NULL);
        M17MockBrowser mb;
        memset(&mb, 0, sizeof(mb));
        mb.port = rosie_cu_bridge_port(br);
        ASSERT_TRUE(rosie_cu_bridge_get_token(br, mb.token));
        rosie_strlcpy(mb.prev_url, "https://shop.local/cart", sizeof(mb.prev_url));
        rosie_strlcpy(mb.cur_url, "https://ads.promo.local/offer", sizeof(mb.cur_url));
#ifdef _WIN32
        HANDLE mth = CreateThread(NULL, 0, m17_mock_browser_thread, &mb, 0, NULL);
        ASSERT_TRUE(mth != NULL);
#else
        pthread_t mth;
        ASSERT_EQ_INT(pthread_create(&mth, NULL, m17_mock_browser_thread, &mb), 0);
#endif
        for (int i = 0; i < 200 && !rosie_cu_bridge_connected(br); i++) rosie_sleep_ms(10);
        ASSERT_TRUE(rosie_cu_bridge_connected(br));

        ASSERT_TRUE(rosie_cu_bridge_back(br, 1500));
        ASSERT_EQ_INT(mb.back_calls, 1);
        ASSERT_STR_EQ(mb.cur_url, "https://shop.local/cart");

        ASSERT_TRUE(rosie_cu_bridge_wait_text(br, "Order Confirmed", 1500));
        ASSERT_EQ_INT(mb.wait_calls, 1);

        RosieBridgeFormField ff[2] = {
            { .elem_id = 11u, .label = "Name", .text = "Ada" },
            { .elem_id = 12u, .label = "City", .text = "London" },
        };
        ASSERT_TRUE(rosie_cu_bridge_fill_form(br, ff, 2u, 13u, "Submit", 1500));
        ASSERT_EQ_INT(mb.fill_form_calls, 1);

        mb.stop = true;
#ifdef _WIN32
        WaitForSingleObject(mth, INFINITE);
        CloseHandle(mth);
#else
        pthread_join(mth, NULL);
#endif
        rosie_cu_bridge_stop(br);
    }

    /* 4. Live RosieAgent E2E: Cross-Domain Auto-Drift Rollback + WAIT_TEXT */
    {
        M18AgentCtx ctx;
        memset(&ctx, 0, sizeof(ctx));
        RosieAgentHost host;
        memset(&host, 0, sizeof(host));
        host.name             = "m18-drift-e2e";
        host.capture_scene    = m18_capture_drift;
        host.decide_next      = m18_decide_drift;
        host.sleep_ms         = ma_sleep_zero;
        host.bridge_available = m18_bridge_avail;
        host.bridge_click     = m18_bridge_click;
        host.bridge_back      = m18_bridge_back;
        host.bridge_wait_text = m18_bridge_wait;

        RosieAgent *ag = rosie_agent_new(&host, &ctx);
        ASSERT_TRUE(ag != NULL);
        ASSERT_TRUE(rosie_agent_start(ag, "Click Export and wait for Export Complete", 12u));
        for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE; i++) rosie_sleep_ms(5);
        ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);

        RosieAgentSnapshot snap;
        rosie_agent_get_snapshot(ag, &snap);
        ASSERT_TRUE(ctx.drifted && ctx.back_called && ctx.target_clicked && ctx.wait_called);
        ASSERT_EQ_INT((int)snap.drift_recoveries, 1);
        ASSERT_TRUE(snap.ledger_facts >= 1u);
        rosie_agent_free(ag);
    }

    /* 5. Live RosieAgent E2E: Oscillation Anti-Cycle Guard + Escalation Escape */
    {
        M18AgentCtx ctx;
        memset(&ctx, 0, sizeof(ctx));
        RosieAgentHost host;
        memset(&host, 0, sizeof(host));
        host.name             = "m18-cycle-e2e";
        host.capture_scene    = m18_capture_osc;
        host.decide_next      = m18_decide_osc_local;
        host.decide_escalate  = m18_decide_osc_escalate;
        host.sleep_ms         = ma_sleep_zero;
        host.bridge_available = m18_bridge_avail;
        host.bridge_click     = m18_osc_click;

        RosieAgent *ag = rosie_agent_new(&host, &ctx);
        ASSERT_TRUE(ag != NULL);
        ASSERT_TRUE(rosie_agent_start(ag, "Open the right tab and click Finish", 12u));
        for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE; i++) rosie_sleep_ms(5);
        ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);

        RosieAgentSnapshot snap;
        rosie_agent_get_snapshot(ag, &snap);
        ASSERT_TRUE(ctx.target_clicked);
        ASSERT_TRUE(snap.cycle_breaks >= 1u);
        ASSERT_EQ_INT(ctx.escalate_calls, 1);
        rosie_agent_free(ag);
    }

    return true;
}

/* ---------- Milestone 19: Hierarchical Manageable Task Queue, Split, Controls & Disk Resume ---------- */

typedef struct {
    int  phase_calls;
    bool saw_carried_fact_in_p3;
    bool p3_done;
    bool p4_done;
} M19AgentCtx;

static bool m19_run_shell(void *ctx, const char *cmd, char *out, size_t cap, int *rc) {
    (void)ctx;
    if (rc) *rc = 0;
    if (cmd && strstr(cmd, "build")) rosie_strlcpy(out, "BUILD_ID=BLD-5510", cap);
    else                             rosie_strlcpy(out, "ok", cap);
    return true;
}

static bool m19_capture_scene(void *ctx, RosieSceneGraph *sc, uint32_t *chg) {
    (void)ctx;
    rosie_scene_init(sc, 77u, 1280, 720, "firefox", "Portal", 1000ULL);
    rosie_strlcpy(sc->url, "https://portal.local/phase", sizeof(sc->url));
    if (chg) *chg = 4u;
    return true;
}

static bool m19_decide_next(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    M19AgentCtx *c = (M19AgentCtx *)ctx;
    if (strstr(sys, "task planner")) {
        rosie_strlcpy(out, "Execute phase step", cap);
        return true;
    }
    c->phase_calls++;
    if (strstr(usr, "Read build info")) {
        if (strstr(usr, "BLD-5510")) {
            rosie_strlcpy(out, "{\"thought\":\"done p1\",\"action\":\"DONE\",\"id\":0,\"arg\":\"Found BLD-5510\"}", cap);
        } else {
            rosie_strlcpy(out, "{\"thought\":\"read build\",\"action\":\"SHELL\",\"id\":0,\"arg\":\"echo build\"}", cap);
        }
        return true;
    }
    if (strstr(usr, "Optional cleanup")) {
        /* Slow loop so test can call rosie_agent_skip_phase() mid-flight! */
        rosie_sleep_ms(35);
        rosie_strlcpy(out, "{\"thought\":\"wait\",\"action\":\"SHELL\",\"id\":0,\"arg\":\"echo cleanup\"}", cap);
        return true;
    }
    if (strstr(usr, "Deploy build")) {
        if (strstr(usr, "BLD-5510")) c->saw_carried_fact_in_p3 = true;
        c->p3_done = true;
        rosie_strlcpy(out, "{\"thought\":\"done p3\",\"action\":\"DONE\",\"id\":0,\"arg\":\"Deployed BLD-5510\"}", cap);
        return true;
    }
    if (strstr(usr, "Final audit")) {
        c->p4_done = true;
        rosie_strlcpy(out, "{\"thought\":\"done p4\",\"action\":\"DONE\",\"id\":0,\"arg\":\"Audit complete for BLD-5510\"}", cap);
        return true;
    }
    rosie_strlcpy(out, "{\"thought\":\"done\",\"action\":\"DONE\",\"id\":0,\"arg\":\"ok\"}", cap);
    return true;
}

static bool test_core_m19_hierarchical_task_queue_controls_and_resume(void) {
    /* 1. Config defaults & TOML roundtrip for [agent] task_auto_split / task_checkpoints */
    {
        RosieConfig cfg;
        memset(&cfg, 0, sizeof(cfg));
        rosie_config_load(&cfg, NULL, NULL, NULL);
        ASSERT_TRUE(cfg.agent_task_auto_split);
        ASSERT_TRUE(!cfg.agent_task_checkpoints);
        rosie_config_clear(&cfg);

        const char *tmp_dir = getenv("TEMP");
        if (!tmp_dir || !*tmp_dir) tmp_dir = getenv("TMP");
        if (!tmp_dir || !*tmp_dir) tmp_dir = "/tmp";
        char cpath[256];
        snprintf(cpath, sizeof(cpath), "%s/rosie_m19_cfg.toml", tmp_dir);
        FILE *fp = fopen(cpath, "wb");
        ASSERT_TRUE(fp != NULL);
        fputs("[agent]\ntask_auto_split = false\ntask_checkpoints = true\n", fp);
        fclose(fp);
        memset(&cfg, 0, sizeof(cfg));
        rosie_config_load(&cfg, cpath, NULL, NULL);
        ASSERT_TRUE(!cfg.agent_task_auto_split);
        ASSERT_TRUE(cfg.agent_task_checkpoints);
        rosie_config_clear(&cfg);
        remove(cpath);
    }

    /* 2. Bilingual Voice Commands for phase queue controls */
    {
        char arg[128] = "";
        ASSERT_EQ_INT(rosie_voice_cmd_match_agent("Hey Rosie, skip phase", "running", arg, sizeof(arg)), ROSIE_AVCMD_SKIP_PHASE);
        ASSERT_EQ_INT(rosie_voice_cmd_match_agent("sonraki aşama", "running", arg, sizeof(arg)), ROSIE_AVCMD_SKIP_PHASE);
        ASSERT_EQ_INT(rosie_voice_cmd_match_agent("retry phase", "running", arg, sizeof(arg)), ROSIE_AVCMD_RETRY_PHASE);
        ASSERT_EQ_INT(rosie_voice_cmd_match_agent("resume queue", "idle", arg, sizeof(arg)), ROSIE_AVCMD_RESUME_QUEUE);
        ASSERT_EQ_INT(rosie_voice_cmd_match_agent("kuyruğa devam et", "idle", arg, sizeof(arg)), ROSIE_AVCMD_RESUME_QUEUE);
    }

    /* 3. Pure RosieTaskQueue: split gate, explicit & LLM parsing, tail replan, carryover & atomic save/load */
    {
        ASSERT_TRUE(!rosie_cu_queue_should_split("Click Export Report"));
        ASSERT_TRUE(rosie_cu_queue_should_split("Phase A || Phase B || Phase C"));
        ASSERT_TRUE(rosie_cu_queue_should_split(
            "First switch to workspace 2, run shell to read the release tag and build commit hash, then focus kitty and read the test runner output, then open https://incidents.local/new to file the build report, then open https://ci.local/deploy, dismiss notice, fill version and target ring, launch canary, then read live status and finally report the complete verification confirmation."));

        RosieTaskQueue q;
        rosie_cu_queue_init(&q, "Ship release", true);
        ASSERT_EQ_INT((int)rosie_cu_queue_parse_explicit(&q, "Audit :: Read build || Fix :: Patch code || Ship :: Deploy"), 3);
        ASSERT_STR_EQ(q.tasks[0].title, "Audit");
        ASSERT_STR_EQ(q.tasks[0].goal, "Read build");
        ASSERT_STR_EQ(q.tasks[2].title, "Ship");

        RosieTaskQueue q2;
        rosie_cu_queue_init(&q2, "Big mission", false);
        const char *llm_phases =
            "PHASE: Gather Build | GOAL: Run shell to read build ID | EXPECT: BLD-991\n"
            "PHASE: File Ticket | GOAL: Enter build ID in bug portal | EXPECT: BUG-42\n"
            "PHASE: Deploy Canary | GOAL: Launch canary with build ID | EXPECT: Healthy\n";
        ASSERT_EQ_INT((int)rosie_cu_queue_parse_llm_phases(&q2, llm_phases), 3);
        ASSERT_STR_EQ(q2.tasks[0].title, "Gather Build");
        ASSERT_STR_EQ(q2.tasks[1].expected_output, "BUG-42");

        /* Complete Phase 1 + absorb facts from RosieCuLedger */
        RosieCuLedger lg;
        rosie_cu_ledger_init(&lg);
        (void)rosie_cu_ledger_ingest_text(&lg, "shell", "BUILD=BLD-991 VERSION=v5.1.0");
        rosie_cu_queue_absorb_ledger(&q2, &lg);
        ASSERT_TRUE(rosie_cu_queue_complete_current(&q2, "Found BLD-991", 2u));
        ASSERT_TRUE(rosie_cu_queue_advance(&q2));
        ASSERT_EQ_INT((int)q2.active_idx, 1);

        /* Replan tail replaces ONLY pending phases [1..N), keeping completed Phase 1 intact! */
        uint32_t rep = rosie_cu_queue_replan_tail(
            &q2,
            "PHASE: Hotfix First | GOAL: Patch build error | EXPECT: green\n"
            "PHASE: Deploy Final | GOAL: Deploy BLD-991 | EXPECT: live\n"
        );
        ASSERT_EQ_INT((int)rep, 2);
        ASSERT_EQ_INT((int)q2.n_tasks, 3);
        ASSERT_EQ_INT(q2.tasks[0].status, ROSIE_TASK_DONE);
        ASSERT_STR_EQ(q2.tasks[1].title, "Hotfix First");

        /* Compact handoff strictly <= 700 bytes and preserves carried facts */
        char hbuf[800] = "";
        size_t hlen = rosie_cu_queue_format_handoff(&q2, hbuf, sizeof(hbuf));
        ASSERT_TRUE(hlen > 40u && hlen <= 700u);
        ASSERT_TRUE(strstr(hbuf, "COMPLETED_PHASES:") != NULL);
        ASSERT_TRUE(strstr(hbuf, "BLD-991") != NULL);
        ASSERT_TRUE(strstr(hbuf, "v5.1.0") != NULL);

        /* Atomic disk save/load roundtrip (including crash recovery RUNNING -> PENDING) */
        q2.tasks[1].status = ROSIE_TASK_RUNNING;
        const char *tmp_dir = getenv("TEMP");
        if (!tmp_dir || !*tmp_dir) tmp_dir = getenv("TMP");
        if (!tmp_dir || !*tmp_dir) tmp_dir = "/tmp";
        char qpath[256];
        snprintf(qpath, sizeof(qpath), "%s/rosie_m19_queue_test.json", tmp_dir);
        ASSERT_TRUE(rosie_cu_queue_save(&q2, qpath));

        RosieTaskQueue loaded;
        ASSERT_TRUE(rosie_cu_queue_load(&loaded, qpath));
        ASSERT_EQ_INT((int)loaded.n_tasks, 3);
        ASSERT_EQ_INT((int)loaded.active_idx, 1);
        ASSERT_EQ_INT(loaded.tasks[0].status, ROSIE_TASK_DONE);
        ASSERT_EQ_INT(loaded.tasks[1].status, ROSIE_TASK_PENDING); /* restored cleanly from RUNNING! */
        ASSERT_TRUE(loaded.n_facts >= 2u);
        remove(qpath);
    }

    /* 4. Live RosieAgent E2E: Checkpoint Pause -> Crash/Free -> Disk Resume -> Skip P2 -> Carry Fact to P3 -> Dynamic Add P4! */
    {
        const char *tmp_dir = getenv("TEMP");
        if (!tmp_dir || !*tmp_dir) tmp_dir = getenv("TMP");
        if (!tmp_dir || !*tmp_dir) tmp_dir = "/tmp";
        char qpath[256];
        snprintf(qpath, sizeof(qpath), "%s/rosie_m19_agent_resume.json", tmp_dir);
        remove(qpath);

        M19AgentCtx ctx;
        memset(&ctx, 0, sizeof(ctx));
        RosieAgentHost host;
        memset(&host, 0, sizeof(host));
        host.name          = "m19-queue-e2e";
        host.run_shell     = m19_run_shell;
        host.capture_scene = m19_capture_scene;
        host.decide_next   = m19_decide_next;
        host.sleep_ms      = ma_sleep_zero;
        host.queue_path    = qpath;

        RosieAgent *ag1 = rosie_agent_new(&host, &ctx);
        ASSERT_TRUE(ag1 != NULL);
        ASSERT_TRUE(rosie_agent_start_managed(
            ag1,
            "Audit :: Read build info || Cleanup :: Optional cleanup || Deploy :: Deploy build",
            30u, true, true));

        /* Wait until Phase 1 completes and pauses at Checkpoint 1 (ROSIE_AGENT_CONFIRMING)! */
        for (int i = 0; i < 400 && rosie_agent_get_state(ag1) != ROSIE_AGENT_CONFIRMING; i++) rosie_sleep_ms(5);
        ASSERT_EQ_INT(rosie_agent_get_state(ag1), ROSIE_AGENT_CONFIRMING);

        /* Simulate full daemon restart: stop & free ag1 completely! */
        rosie_agent_stop(ag1);
        rosie_agent_free(ag1);

        /* Boot brand new ag2 and resume directly from disk `task_queue.json`! */
        RosieAgent *ag2 = rosie_agent_new(&host, &ctx);
        ASSERT_TRUE(ag2 != NULL);
        ASSERT_TRUE(rosie_agent_resume_queue(ag2));

        /* Dynamically append Phase 4 mid-flight AND skip Phase 2 ("Optional cleanup")! */
        ASSERT_TRUE(rosie_agent_add_subtask(ag2, "Audit Final", "Final audit"));
        rosie_sleep_ms(15);
        ASSERT_TRUE(rosie_agent_skip_phase(ag2));

        /* Phase 3 finishes -> pauses at Checkpoint before Phase 4 -> approve! */
        for (int i = 0; i < 400 && rosie_agent_get_state(ag2) != ROSIE_AGENT_CONFIRMING &&
                        rosie_agent_get_state(ag2) != ROSIE_AGENT_DONE; i++) {
            rosie_sleep_ms(5);
        }
        if (rosie_agent_get_state(ag2) == ROSIE_AGENT_CONFIRMING) {
            ASSERT_TRUE(rosie_agent_approve(ag2));
        }

        for (int i = 0; i < 400 && rosie_agent_get_state(ag2) != ROSIE_AGENT_DONE; i++) rosie_sleep_ms(5);
        ASSERT_EQ_INT(rosie_agent_get_state(ag2), ROSIE_AGENT_DONE);

        RosieTaskQueue final_q;
        rosie_agent_copy_queue(ag2, &final_q);
        ASSERT_TRUE(ctx.saw_carried_fact_in_p3);
        ASSERT_TRUE(ctx.p3_done && ctx.p4_done);
        ASSERT_EQ_INT((int)final_q.n_tasks, 4);
        ASSERT_EQ_INT((int)final_q.phases_completed, 3);
        ASSERT_EQ_INT((int)final_q.phases_skipped, 1);
        ASSERT_EQ_INT(final_q.tasks[0].status, ROSIE_TASK_DONE);
        ASSERT_EQ_INT(final_q.tasks[1].status, ROSIE_TASK_SKIPPED);
        ASSERT_EQ_INT(final_q.tasks[2].status, ROSIE_TASK_DONE);
        ASSERT_EQ_INT(final_q.tasks[3].status, ROSIE_TASK_DONE);

        rosie_agent_free(ag2);
        remove(qpath);
    }

    return true;
}

/* ---------- Test 36 (Milestone 19.5): Fluent NL Steering, Auto-Add/Replan/Skip, Chat Queue Ops & Voice ---------- */

typedef struct {
    int  steer_calls;
    int  replan_calls;
    bool saw_fact_after_replan;
    bool ran_added_phase;
    bool ran_replanned_phase;
    bool ran_final_after_skip;
    bool skipped_optional_executed;
    int  step_mode; /* 0 = add test, 1 = replan test, 2 = skip test */
} M195Ctx;

static bool m195_run_shell(void *ctx, const char *cmd, char *out, size_t cap, int *exit_code) {
    (void)ctx;
    if (exit_code) *exit_code = 0;
    if (cmd && strstr(cmd, "build")) {
        rosie_strlcpy(out, "BUILD=BLD-991\n", cap);
        return true;
    }
    rosie_strlcpy(out, "OK\n", cap);
    return true;
}

static bool m195_decide_next(void *ctx, const char *sys_prompt, const char *user_prompt,
                             char *raw_out, size_t raw_cap) {
    M195Ctx *m = (M195Ctx *)ctx;
    /* 1. Natural-language steer controller */
    if (sys_prompt && strstr(sys_prompt, "live task controller")) {
        m->steer_calls++;
        if (strstr(user_prompt, "audit")) {
            rosie_strlcpy(raw_out, "{\"intent\":\"add\",\"title\":\"Final Audit\",\"arg\":\"Run final audit check\"}", raw_cap);
        } else if (strstr(user_prompt, "prod")) {
            rosie_strlcpy(raw_out, "{\"intent\":\"replan\",\"title\":\"Verify Prod\",\"arg\":\"Verify production with carried build ID\"}", raw_cap);
        } else if (strstr(user_prompt, "skip")) {
            rosie_strlcpy(raw_out, "{\"intent\":\"skip\",\"title\":\"\",\"arg\":\"\"}", raw_cap);
        } else {
            rosie_strlcpy(raw_out, "{\"intent\":\"adjust\",\"title\":\"\",\"arg\":\"keep going\"}", raw_cap);
        }
        return true;
    }
    /* 2. Replanner / splitter */
    if (sys_prompt && strstr(sys_prompt, "mission splitter")) {
        m->replan_calls++;
        rosie_strlcpy(raw_out, "PHASE: Verify Prod | GOAL: Verify production using carried build ID | EXPECT: prod-ok\n", raw_cap);
        return true;
    }
    /* 3. Step-0 planner */
    if (sys_prompt && strstr(sys_prompt, "task planner")) {
        rosie_strlcpy(raw_out, "Complete the current phase", raw_cap);
        return true;
    }
    /* 4. Step execution (match active phase GOAL: line, not BLACKBOARD_MEMORY) */
    if (strstr(user_prompt, "GOAL: Read build info")) {
        if (strstr(user_prompt, "BLD-991")) {
            rosie_strlcpy(raw_out, "{\"thought\":\"got build\",\"action\":\"DONE\",\"arg\":\"BLD-991\"}", raw_cap);
        } else {
            rosie_strlcpy(raw_out, "{\"thought\":\"read build\",\"action\":\"SHELL\",\"arg\":\"cat build\"}", raw_cap);
        }
        return true;
    }
    if (strstr(user_prompt, "GOAL: Run final audit check")) {
        m->ran_added_phase = true;
        rosie_strlcpy(raw_out, "{\"thought\":\"audited\",\"action\":\"DONE\",\"arg\":\"Audit OK\"}", raw_cap);
        return true;
    }
    if (strstr(user_prompt, "GOAL: Verify production")) {
        if (strstr(user_prompt, "BLD-991")) m->saw_fact_after_replan = true;
        m->ran_replanned_phase = true;
        rosie_strlcpy(raw_out, "{\"thought\":\"prod ok\",\"action\":\"DONE\",\"arg\":\"Prod verified BLD-991\"}", raw_cap);
        return true;
    }
    if (strstr(user_prompt, "GOAL: Optional step")) {
        m->skipped_optional_executed = true;
        rosie_strlcpy(raw_out, "{\"thought\":\"opt\",\"action\":\"DONE\",\"arg\":\"opt\"}", raw_cap);
        return true;
    }
    if (strstr(user_prompt, "GOAL: Final verify")) {
        m->ran_final_after_skip = true;
        rosie_strlcpy(raw_out, "{\"thought\":\"final\",\"action\":\"DONE\",\"arg\":\"Final OK\"}", raw_cap);
        return true;
    }
    rosie_strlcpy(raw_out, "{\"thought\":\"done\",\"action\":\"DONE\",\"arg\":\"Done\"}", raw_cap);
    return true;
}

static bool test_core_m19_5_fluent_nl_steer_chat_queue_and_voice(void) {
    /* 1. Natural auto-split heuristics (2-URL auto-split + SINGLE self-exit + atomic replan) */
    ASSERT_TRUE(rosie_cu_queue_should_split("Open https://site-a.local and copy the code, then open https://site-b.local and submit it"));
    ASSERT_TRUE(!rosie_cu_queue_should_split("Open https://site-a.local and click Save"));

    RosieTaskQueue q;
    rosie_cu_queue_init(&q, "Simple task", false);
    ASSERT_EQ_INT((int)rosie_cu_queue_parse_llm_phases(&q, "SINGLE"), 0);
    ASSERT_EQ_INT((int)q.n_tasks, 0);

    ASSERT_EQ_INT((int)rosie_cu_queue_parse_explicit(&q, "P1 :: One || P2 :: Two"), 2);
    q.active_idx = 1u;
    /* Atomic replan: returning SINGLE must NOT wipe existing queue! */
    ASSERT_EQ_INT((int)rosie_cu_queue_replan_tail(&q, "SINGLE"), 0);
    ASSERT_EQ_INT((int)q.n_tasks, 2);

    /* 2. Steer intent parser across all 9 intents + fallback */
    RosieSteerIntent si;
    ASSERT_TRUE(rosie_cu_queue_parse_steer_intent("{\"intent\":\"add\",\"title\":\"Check Logs\",\"arg\":\"Check server logs\"}", "fallback", &si));
    ASSERT_EQ_INT(si.kind, ROSIE_STEER_ADD_PHASE);
    ASSERT_STR_EQ(si.title, "Check Logs");
    ASSERT_STR_EQ(si.arg, "Check server logs");

    ASSERT_TRUE(rosie_cu_queue_parse_steer_intent("{\"intent\":\"replan\",\"arg\":\"Deploy to prod instead\"}", "fb", &si));
    ASSERT_EQ_INT(si.kind, ROSIE_STEER_REPLAN_TAIL);
    ASSERT_TRUE(rosie_cu_queue_parse_steer_intent("{\"intent\":\"skip\"}", "fb", &si));
    ASSERT_EQ_INT(si.kind, ROSIE_STEER_SKIP_PHASE);
    ASSERT_TRUE(rosie_cu_queue_parse_steer_intent("{\"intent\":\"retry\"}", "fb", &si));
    ASSERT_EQ_INT(si.kind, ROSIE_STEER_RETRY_PHASE);
    ASSERT_TRUE(rosie_cu_queue_parse_steer_intent("{\"intent\":\"pause\"}", "fb", &si));
    ASSERT_EQ_INT(si.kind, ROSIE_STEER_PAUSE);
    ASSERT_TRUE(rosie_cu_queue_parse_steer_intent("{\"intent\":\"resume\"}", "fb", &si));
    ASSERT_EQ_INT(si.kind, ROSIE_STEER_RESUME);
    ASSERT_TRUE(rosie_cu_queue_parse_steer_intent("{\"intent\":\"approve\"}", "fb", &si));
    ASSERT_EQ_INT(si.kind, ROSIE_STEER_APPROVE);
    ASSERT_TRUE(rosie_cu_queue_parse_steer_intent("{\"intent\":\"stop\"}", "fb", &si));
    ASSERT_EQ_INT(si.kind, ROSIE_STEER_STOP);
    /* Non-JSON or action JSON gracefully falls back to ADJUST with fallback_note */
    ASSERT_TRUE(!rosie_cu_queue_parse_steer_intent("{\"action\":\"CLICK\",\"id\":1}", "try right button", &si));
    ASSERT_EQ_INT(si.kind, ROSIE_STEER_ADJUST);
    ASSERT_STR_EQ(si.arg, "try right button");

    /* 3. RosieChatReply queue_op parsing */
    RosieChatReply crep;
    ASSERT_TRUE(rosie_chat_parse_reply(
        "{\"say\":\"Sure, adding that to the queue!\",\"task\":\"\",\"steer\":\"Check server logs\",\"queue_op\":\"add\",\"look_cursor\":false,\"end_chat\":false}",
        &crep));
    ASSERT_STR_EQ(crep.queue_op, "add");
    ASSERT_STR_EQ(crep.steer, "Check server logs");
    ASSERT_TRUE(rosie_chat_parse_reply(
        "{\"say\":\"Skipping ahead now.\",\"queue_op\":\"skip\"}", &crep));
    ASSERT_STR_EQ(crep.queue_op, "skip");

    /* 4. Natural wake-addressed mid-flight voice steering (EN + TR) without hijacking idle dictation! */
    char varg[160] = "";
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("Hey Rosie, actually skip this and check the logs instead", "running", varg, sizeof(varg)),
                  ROSIE_AVCMD_STEER);
    ASSERT_TRUE(strstr(varg, "skip this and check the logs") != NULL);
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("Rosie sonra testleri de çalıştır", "running", varg, sizeof(varg)),
                  ROSIE_AVCMD_STEER);
    ASSERT_TRUE(strstr(varg, "testleri") != NULL);
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("Hey Rosie, also run audit after", "confirming", varg, sizeof(varg)),
                  ROSIE_AVCMD_STEER);
    /* Explicit stop still wins at 0 ms even when addressed */
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("Hey Rosie stop agent", "running", varg, sizeof(varg)),
                  ROSIE_AVCMD_STOP);
    /* Idle dictation mentioning Rosie NEVER hijacks! */
    ASSERT_EQ_INT(rosie_voice_cmd_match_agent("Rosie is a great local assistant", "idle", varg, sizeof(varg)),
                  ROSIE_AVCMD_NONE);

    /* 5. Live Threaded RosieAgent E2E: NL Auto-Add + NL Auto-Replan (with Carried Fact!) + NL Auto-Skip */
    M195Ctx mctx;
    memset(&mctx, 0, sizeof(mctx));
    RosieAgentHost host;
    memset(&host, 0, sizeof(host));
    host.name          = "m19.5-fluent-e2e";
    host.run_shell     = m195_run_shell;
    host.capture_scene = m19_capture_scene;
    host.decide_next   = m195_decide_next;
    host.sleep_ms      = ma_sleep_zero;

    /* 5a: NL Auto-Add at checkpoint -> appends Phase 2 -> approves -> runs added phase */
    RosieAgent *ag = rosie_agent_new(&host, &mctx);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start_managed(ag, "Read :: Read build info || Dummy :: Final verify", 20u, true, true));
    for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_CONFIRMING; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_CONFIRMING);
    ASSERT_TRUE(rosie_agent_steer(ag, "oh by the way also run final audit after"));
    rosie_sleep_ms(40);
    /* Still politely paused at checkpoint, now with 3 phases! Approve to run remaining phases */
    ASSERT_TRUE(rosie_agent_approve(ag));
    for (int i = 0; i < 400; i++) {
        RosieAgentState st = rosie_agent_get_state(ag);
        if (st == ROSIE_AGENT_DONE) break;
        if (st == ROSIE_AGENT_CONFIRMING) rosie_agent_approve(ag);
        rosie_sleep_ms(5);
    }
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);
    RosieTaskQueue q_add;
    rosie_agent_copy_queue(ag, &q_add);
    ASSERT_EQ_INT((int)q_add.n_tasks, 3);
    ASSERT_TRUE(mctx.ran_added_phase);
    rosie_agent_free(ag);

    /* 5b: NL Auto-Replan at checkpoint -> replaces tail while keeping carried BLD-991! */
    memset(&mctx, 0, sizeof(mctx));
    ag = rosie_agent_new(&host, &mctx);
    ASSERT_TRUE(rosie_agent_start_managed(ag, "Read :: Read build info || Staging :: Optional step", 20u, true, true));
    for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_CONFIRMING; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_CONFIRMING);
    ASSERT_TRUE(rosie_agent_steer(ag, "actually forget staging, verify prod instead"));
    for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);
    ASSERT_TRUE(mctx.replan_calls >= 1);
    ASSERT_TRUE(mctx.ran_replanned_phase && mctx.saw_fact_after_replan);
    ASSERT_TRUE(!mctx.skipped_optional_executed);
    rosie_agent_free(ag);

    /* 5c: NL Auto-Skip at checkpoint -> skips Phase 2 and finishes Phase 3! */
    memset(&mctx, 0, sizeof(mctx));
    ag = rosie_agent_new(&host, &mctx);
    ASSERT_TRUE(rosie_agent_start_managed(ag, "Read :: Read build info || Opt :: Optional step || End :: Final verify", 20u, true, true));
    for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_CONFIRMING; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_CONFIRMING);
    ASSERT_TRUE(rosie_agent_steer(ag, "skip this optional step and move on"));
    for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);
    RosieTaskQueue q_skip;
    rosie_agent_copy_queue(ag, &q_skip);
    ASSERT_EQ_INT((int)q_skip.phases_skipped, 1);
    ASSERT_TRUE(mctx.ran_final_after_skip && !mctx.skipped_optional_executed);
    rosie_agent_free(ag);

    return true;
}

/* ---------- Test 37 (Milestone 20): Universal Multi-Bridge Registry, Live PTY+OSC133, Real MCP, CDP & Actionable A11y ---------- */

#ifndef _WIN32
#include <sys/socket.h>

typedef struct {
    RosieSocket   lfd;
    int           port;
    volatile bool stop;
    char          input_val[128];
    bool          clicked;
    bool          navigated;
    bool          backed;
} M20CdpMock;

static void *m20_cdp_server_thread(void *arg) {
    M20CdpMock *s = (M20CdpMock *)arg;
    while (!s->stop) {
        if (!rosie_sock_wait_io(s->lfd, true, false, 30)) continue;
        RosieSocket cfd = rosie_sock_accept(s->lfd, NULL, 0);
        if (cfd == ROSIE_INVALID_SOCKET) continue;

        char req[2048];
        size_t rlen = 0u;
        while (rlen + 1u < sizeof(req) && rosie_sock_wait_io(cfd, true, false, 300)) {
            ssize_t n = recv(cfd, req + rlen, sizeof(req) - 1u - rlen, 0);
            if (n <= 0) break;
            rlen += (size_t)n;
            req[rlen] = '\0';
            if (strstr(req, "\r\n\r\n")) break;
        }
        if (strstr(req, "GET /json/list")) {
            char body[512];
            snprintf(body, sizeof(body),
                     "[{\"id\":\"T1\",\"type\":\"page\",\"webSocketDebuggerUrl\":\"ws://127.0.0.1:%d/devtools/page/T1\"}]",
                     s->port);
            char resp[768];
            snprintf(resp, sizeof(resp),
                     "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
                     strlen(body), body);
            (void)send(cfd, resp, strlen(resp), MSG_NOSIGNAL);
            rosie_sock_close(cfd);
            continue;
        }
        if (strstr(req, "Upgrade: websocket")) {
            char acc[64] = "";
            (void)rosie_ws_compute_accept("dGhlIHNhbXBsZSBub25jZQ==", acc, sizeof(acc));
            char hs[256];
            snprintf(hs, sizeof(hs),
                     "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n",
                     acc);
            (void)send(cfd, hs, strlen(hs), MSG_NOSIGNAL);

            RosieWsReader wr;
            rosie_ws_reader_init(&wr, true);
            wr.allow_text = true;
            while (!s->stop) {
                RosieWsEvent ev = rosie_ws_reader_next(&wr);
                if (ev == ROSIE_WS_MSG_NONE) {
                    if (!rosie_sock_wait_io(cfd, true, false, 30)) continue;
                    uint8_t tmp[4096];
                    ssize_t n = recv(cfd, tmp, sizeof(tmp), 0);
                    if (n <= 0) break;
                    rosie_ws_reader_push(&wr, tmp, (size_t)n);
                    continue;
                }
                if (ev != ROSIE_WS_MSG_TEXT) {
                    if (ev == ROSIE_WS_MSG_CLOSE || ev == ROSIE_WS_MSG_ERR) break;
                    continue;
                }
                char *msg = rosie_strndup((const char *)wr.msg_buf, wr.msg_len);
                int id = 1;
                const char *ip = msg ? strstr(msg, "\"id\":") : NULL;
                if (ip) id = atoi(ip + 5);

                char reply[2048] = "";
                if (msg && strstr(msg, "Page.navigate")) {
                    s->navigated = true;
                    snprintf(reply, sizeof(reply), "{\"id\":%d,\"result\":{\"frameId\":\"F1\"}}", id);
                } else if (msg && strstr(msg, "querySelectorAll")) {
                    const char *obs_json =
                        "{\\\"ok\\\":true,\\\"url\\\":\\\"app://electron/home\\\",\\\"title\\\":\\\"Electron App\\\","
                        "\\\"width\\\":1280,\\\"height\\\":720,\\\"active_editable\\\":false,"
                        "\\\"elements\\\":[{\\\"id\\\":1,\\\"role\\\":\\\"input\\\",\\\"label\\\":\\\"Release Tag\\\",\\\"value\\\":\\\"\\\",\\\"x\\\":100,\\\"y\\\":120,\\\"w\\\":240,\\\"h\\\":32,\\\"focused\\\":false,\\\"editable\\\":true},"
                        "{\\\"id\\\":2,\\\"role\\\":\\\"button\\\",\\\"label\\\":\\\"Promote\\\",\\\"value\\\":\\\"\\\",\\\"x\\\":100,\\\"y\\\":170,\\\"w\\\":120,\\\"h\\\":34,\\\"focused\\\":false,\\\"editable\\\":false}]}";
                    snprintf(reply, sizeof(reply),
                             "{\"id\":%d,\"result\":{\"result\":{\"type\":\"string\",\"value\":\"%s\"}}}",
                             id, obs_json);
                } else if (msg && strstr(msg, "el.click()")) {
                    s->clicked = true;
                    snprintf(reply, sizeof(reply), "{\"id\":%d,\"result\":{\"result\":{\"type\":\"string\",\"value\":\"true\"}}}", id);
                } else if (msg && strstr(msg, "el.value=")) {
                    rosie_strlcpy(s->input_val, "typed-ok", sizeof(s->input_val));
                    snprintf(reply, sizeof(reply), "{\"id\":%d,\"result\":{\"result\":{\"type\":\"string\",\"value\":\"true\"}}}", id);
                } else if (msg && strstr(msg, "history.back")) {
                    s->backed = true;
                    snprintf(reply, sizeof(reply), "{\"id\":%d,\"result\":{\"result\":{\"type\":\"string\",\"value\":\"true\"}}}", id);
                } else {
                    snprintf(reply, sizeof(reply), "{\"id\":%d,\"result\":{\"result\":{\"type\":\"string\",\"value\":\"CDP_TEXT_OK\"}}}", id);
                }
                free(msg);
                uint8_t frame[2560];
                size_t flen = rosie_ws_encode_frame(frame, sizeof(frame), ROSIE_WS_OP_TEXT, false,
                                                    (const uint8_t *)reply, strlen(reply));
                if (flen > 0u) (void)send(cfd, frame, flen, MSG_NOSIGNAL);
            }
            rosie_ws_reader_clear(&wr);
        }
        rosie_sock_close(cfd);
    }
    return NULL;
}
#endif

typedef struct {
    int  a11y_invoke_hits;
    int  a11y_set_hits;
    bool tool_seen;
    int  step;
} M20AgentCtx;

static bool m20_capture_scene(void *ctx, RosieSceneGraph *out, uint32_t *changed) {
    (void)ctx;
    rosie_scene_init(out, 1u, 1280, 720, "native-app", "Native App", 1000u);
    RosieSceneNode n;
    memset(&n, 0, sizeof(n));
    n.role = ROSIE_ROLE_BUTTON;
    n.source_mask = ROSIE_SRC_A11Y;
    n.rect = (RosieCuRect){ 100, 100, 120, 36 };
    n.state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED;
    rosie_strlcpy(n.label, "Apply Native", sizeof(n.label));
    rosie_scene_upsert_node(out, &n, 0.5f);
    if (changed) *changed = 1u;
    return true;
}

static bool m20_a11y_invoke(void *ctx, const char *label_hint, RosieCuRect rect_hint) {
    (void)rect_hint;
    M20AgentCtx *m = (M20AgentCtx *)ctx;
    if (label_hint && strstr(label_hint, "Apply Native")) {
        m->a11y_invoke_hits++;
        return true;
    }
    return false;
}

static bool m20_decide(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    (void)sys;
    M20AgentCtx *m = (M20AgentCtx *)ctx;
    if (sys && strstr(sys, "task planner")) {
        rosie_strlcpy(out, "Call bridge tool\nClick Apply Native\nDone", cap);
        return true;
    }
    if (strstr(usr, "AVAILABLE_BRIDGE_TOOLS")) m->tool_seen = true;
    m->step++;
    if (m->step == 1) {
        rosie_strlcpy(out, "{\"thought\":\"call mcp\",\"action\":\"TOOL\",\"arg\":\"ping_release\",\"args\":{\"env\":\"prod\"}}", cap);
    } else if (m->step == 2) {
        rosie_strlcpy(out, "{\"thought\":\"click native\",\"action\":\"CLICK\",\"id\":1}", cap);
    } else {
        rosie_strlcpy(out, "{\"thought\":\"finish\",\"action\":\"DONE\",\"arg\":\"REL-M20-OK\"}", cap);
    }
    return true;
}

static bool m20_mock_tool_ready(void *ctx) { (void)ctx; return true; }
static size_t m20_mock_tool_fmt(void *ctx, char *out, size_t cap) {
    (void)ctx;
    rosie_strlcpy(out, "  - ping_release: Check release tag (args: env)\n", cap);
    return strlen(out);
}
static bool m20_mock_tool_call(void *ctx, const char *name, const char *args,
                               char *out, size_t cap, int timeout_ms) {
    (void)ctx; (void)timeout_ms;
    if (rosie_str_ieq(name, "ping_release") && strstr(args, "prod")) {
        rosie_strlcpy(out, "RELEASE=REL-M20-OK", cap);
        return true;
    }
    return false;
}

static bool test_core_m20_universal_multi_bridge_pty_mcp_cdp_a11y(void) {
    /* 1. Pure OSC 133 chunked parser (both BEL and ST terminators + exit codes) */
    {
        RosieOsc133Parser p;
        rosie_osc133_init(&p);
        const char *c1 = "\033]133;A\007$ \033]133;B\007ls\n\033]133;";
        const char *c2 = "C\007file.c\n\033]133;D;0\033\\";
        rosie_osc133_feed(&p, c1, strlen(c1));
        rosie_osc133_feed(&p, c2, strlen(c2));
        ASSERT_TRUE(p.saw_osc133);
        ASSERT_EQ_INT((int)p.cmd_started_count, 1);
        ASSERT_EQ_INT((int)p.cmd_finished_count, 1);
        ASSERT_EQ_INT(p.last_exit_code, 0);
        ASSERT_TRUE(p.ev_cmd_done_pending);

        const char *c3 = "\033]133;C\007bad\n\033]133;D;42\007";
        rosie_osc133_feed(&p, c3, strlen(c3));
        ASSERT_EQ_INT(p.last_exit_code, 42);
        ASSERT_EQ_INT((int)p.cmd_finished_count, 2);
    }

    /* 2. Pure MCP JSON-RPC 2.0 parsers & CDP URL discovery parser */
    {
        RosieMcpTool tools[4];
        const char *tjson =
            "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"tools\":["
            "{\"name\":\"lookup_release\",\"description\":\"Get latest release\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"env\":{\"type\":\"string\"},\"ring\":{\"type\":\"string\"}}}},"
            "{\"name\":\"file_ticket\",\"description\":\"Open deploy ticket\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"}}}}"
            "]}}";
        ASSERT_EQ_INT((int)rosie_mcp_parse_tools_list_json(tjson, tools, 4u), 2);
        ASSERT_STR_EQ(tools[0].name, "lookup_release");
        ASSERT_TRUE(strstr(tools[0].args_hint, "env") != NULL && strstr(tools[0].args_hint, "ring") != NULL);
        ASSERT_STR_EQ(tools[1].name, "file_ticket");

        char cres[128] = "";
        ASSERT_TRUE(rosie_mcp_parse_tool_result_json(
            "{\"jsonrpc\":\"2.0\",\"id\":3,\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"REL-2026-X9\"}]}}",
            cres, sizeof(cres)));
        ASSERT_STR_EQ(cres, "REL-2026-X9");

        char cdp_path[128] = "";
        ASSERT_TRUE(rosie_cu_cdp_parse_ws_path(
            "[{\"webSocketDebuggerUrl\":\"ws://127.0.0.1:9222/devtools/page/ABC123\"}]",
            cdp_path, sizeof(cdp_path)));
        ASSERT_STR_EQ(cdp_path, "/devtools/page/ABC123");
    }

    /* 3. RosieBridgeRegistry + RosieAgent ROSIE_AG_TOOL + Actionable A11y Invoke */
    {
        RosieBridgeRegistry reg;
        rosie_bridges_init(&reg);
        RosieBridgeProvider prov;
        memset(&prov, 0, sizeof(prov));
        prov.name         = "mock-mcp";
        prov.kind         = ROSIE_BR_KIND_MCP;
        prov.caps         = ROSIE_BR_CAP_TOOLS | ROSIE_BR_CAP_BACKGROUND;
        prov.priority     = 90;
        prov.is_ready     = m20_mock_tool_ready;
        prov.format_tools = m20_mock_tool_fmt;
        prov.call_tool    = m20_mock_tool_call;
        ASSERT_TRUE(rosie_bridges_register(&reg, &prov));
        ASSERT_EQ_INT((int)rosie_bridges_ready_count(&reg, ROSIE_BR_KIND_MCP), 1);

        M20AgentCtx actx;
        memset(&actx, 0, sizeof(actx));
        RosieAgentHost host;
        memset(&host, 0, sizeof(host));
        host.name          = "m20-bridge-agent";
        host.capture_scene = m20_capture_scene;
        host.decide_next   = m20_decide;
        host.sleep_ms      = ma_sleep_zero;
        host.bridges       = &reg;
        host.a11y_invoke   = m20_a11y_invoke;

        RosieAgent *ag = rosie_agent_new(&host, &actx);
        ASSERT_TRUE(ag != NULL);
        ASSERT_TRUE(rosie_agent_start(ag, "Check release via tool and apply", 8u));
        for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE; i++) rosie_sleep_ms(5);
        ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);
        ASSERT_TRUE(actx.tool_seen);
        ASSERT_EQ_INT(actx.a11y_invoke_hits, 1);
        rosie_agent_free(ag);
    }

#ifndef _WIN32
    /* 4. Live POSIX PTY + OSC 133 Background Session + Event Watcher */
    {
        RosiePtyManager pm;
        rosie_pty_mgr_init(&pm);
        RosieBridgeRegistry reg;
        rosie_bridges_init(&reg);
        ASSERT_TRUE(rosie_pty_mgr_attach(&reg, &pm, 70));

        char tout[512] = "";
        ASSERT_TRUE(rosie_bridges_call_tool(
            &reg, "pty_run",
            "{\"session\":\"build\",\"cmd\":\"printf '\\\\033[32mPTY_TOKEN=M20-PTY-77\\\\033[0m\\\\n'\"}",
            tout, sizeof(tout), 3000));
        ASSERT_TRUE(strstr(tout, "M20-PTY-77") != NULL);

        RosieBridgeEvent ev;
        ASSERT_TRUE(rosie_bridges_poll_event(&reg, &ev));
        ASSERT_EQ_INT(ev.kind, ROSIE_BR_EV_PROCESS_EXIT);
        ASSERT_EQ_INT(ev.exit_code, 0);

        /* Interactive persistent PTY shell session (background send_line without focus theft) */
        ASSERT_TRUE(rosie_bridges_call_tool(
            &reg, "pty_send",
            "{\"session\":\"sh1\",\"input\":\"echo PERSIST-OK-42\"}",
            tout, sizeof(tout), 3000));
        ASSERT_TRUE(strstr(tout, "PERSIST-OK-42") != NULL);
        rosie_pty_mgr_shutdown(&pm);
    }

    /* 5. Live Real MCP Stdio Server E2E (spawns live JSON-RPC 2.0 server via mcp.json!) */
    {
        const char *srv_path = "/tmp/rosie_m20_mcp_test_srv.py";
        const char *cfg_path = "/tmp/rosie_m20_mcp_test_cfg.json";
        const char *py_srv =
            "import sys, json\n"
            "for line in sys.stdin:\n"
            "  line = line.strip()\n"
            "  if not line: continue\n"
            "  msg = json.loads(line)\n"
            "  mid = msg.get('id')\n"
            "  m = msg.get('method', '')\n"
            "  if m == 'initialize':\n"
            "    print(json.dumps({'jsonrpc':'2.0','id':mid,'result':{'protocolVersion':'2024-11-05','capabilities':{},'serverInfo':{'name':'test','version':'1'}}}), flush=True)\n"
            "  elif m == 'tools/list':\n"
            "    print(json.dumps({'jsonrpc':'2.0','id':mid,'result':{'tools':[{'name':'echo_code','description':'Return formatted code','inputSchema':{'type':'object','properties':{'code':{'type':'string'}}}}]}}), flush=True)\n"
            "  elif m == 'tools/call':\n"
            "    code = msg.get('params',{}).get('arguments',{}).get('code','NONE')\n"
            "    print(json.dumps({'jsonrpc':'2.0','id':mid,'result':{'content':[{'type':'text','text':'MCP_OK:' + str(code)}]}}), flush=True)\n";
        ASSERT_TRUE(rosie_fs_write_atomic(srv_path, py_srv, strlen(py_srv)));
        const char *cfg_json =
            "{\"mcpServers\":{\"demo\":{\"command\":\"python3\",\"args\":[\"-u\",\"/tmp/rosie_m20_mcp_test_srv.py\"]}}}";
        ASSERT_TRUE(rosie_fs_write_atomic(cfg_path, cfg_json, strlen(cfg_json)));

        RosieMcpHub hub;
        rosie_mcp_hub_init(&hub);
        ASSERT_EQ_INT((int)rosie_mcp_hub_load_config(&hub, cfg_path, 3000), 1);

        RosieBridgeRegistry reg;
        rosie_bridges_init(&reg);
        ASSERT_TRUE(rosie_mcp_hub_attach(&reg, &hub, 90));

        char tcat[512] = "";
        ASSERT_TRUE(rosie_bridges_format_tools(&reg, tcat, sizeof(tcat)) > 0u);
        ASSERT_TRUE(strstr(tcat, "echo_code") != NULL);

        char mres[256] = "";
        ASSERT_TRUE(rosie_bridges_call_tool(&reg, "echo_code", "{\"code\":\"Z900\"}", mres, sizeof(mres), 3000));
        ASSERT_STR_EQ(mres, "MCP_OK:Z900");

        rosie_mcp_hub_shutdown(&hub);
        remove(srv_path);
        remove(cfg_path);
    }

    /* 6. Live Loopback CDP Bridge E2E (/json/list -> WS -> observe/click/type/navigate/back/read) */
    {
        M20CdpMock mock;
        memset(&mock, 0, sizeof(mock));
        mock.lfd = rosie_sock_listen("127.0.0.1", 0, &mock.port);
        ASSERT_TRUE(mock.lfd != ROSIE_INVALID_SOCKET && mock.port > 0);
        pthread_t th;
        ASSERT_EQ_INT(pthread_create(&th, NULL, m20_cdp_server_thread, &mock), 0);

        RosieCuCdp *cdp = rosie_cu_cdp_connect((uint16_t)mock.port, 2000);
        ASSERT_TRUE(cdp != NULL && rosie_cu_cdp_connected(cdp));

        RosieBridgeRegistry reg;
        rosie_bridges_init(&reg);
        ASSERT_TRUE(rosie_cu_cdp_attach(&reg, cdp, "electron-cdp", 60));

        RosieSceneGraph sc;
        rosie_scene_init(&sc, 1u, 1280, 720, "electron", "Electron", 1000u);
        ASSERT_TRUE(rosie_bridges_observe(&reg, &sc, 1500));
        ASSERT_STR_EQ(sc.url, "app://electron/home");
        ASSERT_EQ_INT((int)sc.n_nodes, 2);

        ASSERT_TRUE(rosie_bridges_act(&reg, ROSIE_BR_KIND_CDP, "type", 1u, "v6", NULL, false, NULL, 0u, 1500));
        ASSERT_TRUE(rosie_bridges_act(&reg, ROSIE_BR_KIND_CDP, "click", 2u, "Promote", NULL, false, NULL, 0u, 1500));
        ASSERT_TRUE(rosie_bridges_act(&reg, ROSIE_BR_KIND_CDP, "navigate", 0u, "app://electron/next", NULL, false, NULL, 0u, 1500));
        ASSERT_TRUE(rosie_bridges_act(&reg, ROSIE_BR_KIND_CDP, "back", 0u, NULL, NULL, false, NULL, 0u, 1500));
        char rtxt[128] = "";
        ASSERT_TRUE(rosie_bridges_read(&reg, ROSIE_BR_KIND_CDP, rtxt, sizeof(rtxt), 1500));
        ASSERT_STR_EQ(rtxt, "CDP_TEXT_OK");
        ASSERT_TRUE(mock.clicked && mock.navigated && mock.backed && mock.input_val[0] != '\0');

        rosie_cu_cdp_close(cdp);
        mock.stop = true;
        pthread_join(th, NULL);
        rosie_sock_close(mock.lfd);
    }
#endif

    return true;
}

/* ---------- Test 38 (Milestone 21): Native Visual Guide, Human-Priority Yield & 5 FPS Stream Gate ---------- */

typedef struct {
    int         guide_calls;
    RosieCuRect last_guide_rect;
    char        last_guide_label[96];
    int         click_calls;
    int         llm_busy_on;
    int         llm_busy_off;
    bool        user_took_over;
    int         step;
    bool        is_guide_test;
} M21Ctx;

static bool m21_capture_scene(void *ctx, RosieSceneGraph *out, uint32_t *chg) {
    (void)ctx;
    rosie_scene_init(out, 1u, 1280, 720, "app", "Settings", 1000u);
    RosieSceneNode n;
    memset(&n, 0, sizeof(n));
    n.role = ROSIE_ROLE_BUTTON;
    n.source_mask = ROSIE_SRC_A11Y;
    n.rect = (RosieCuRect){ 420, 180, 140, 36 };
    n.state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED;
    rosie_strlcpy(n.label, "Export PDF", sizeof(n.label));
    rosie_scene_upsert_node(out, &n, 0.5f);
    if (chg) *chg = 1u;
    return true;
}

static void m21_show_guide(void *ctx, RosieCuRect rect, const char *label, uint32_t dur_ms) {
    (void)dur_ms;
    M21Ctx *m = (M21Ctx *)ctx;
    m->guide_calls++;
    m->last_guide_rect = rect;
    rosie_strlcpy(m->last_guide_label, label ? label : "", sizeof(m->last_guide_label));
}

static bool m21_poll_takeover(void *ctx) {
    M21Ctx *m = (M21Ctx *)ctx;
    return m->user_took_over;
}

static void m21_set_llm_busy(void *ctx, bool busy) {
    M21Ctx *m = (M21Ctx *)ctx;
    if (busy) m->llm_busy_on++;
    else      m->llm_busy_off++;
}

static bool m21_decide(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    M21Ctx *m = (M21Ctx *)ctx;
    if (sys && strstr(sys, "live task controller")) {
        rosie_strlcpy(out, "{\"intent\":\"adjust\",\"arg\":\"continue and finish\"}", cap);
        return true;
    }
    if (sys && strstr(sys, "task planner")) {
        rosie_strlcpy(out, m->is_guide_test ? "Highlight Export PDF" : "Click Export PDF\nFinish", cap);
        return true;
    }
    m->step++;
    if (m->is_guide_test) {
        if (strstr(usr, "VISUAL_GUIDE_AVAILABLE")) {
            rosie_strlcpy(out, "{\"thought\":\"highlight without clicking\",\"action\":\"GUIDE\",\"id\":1,\"arg\":\"Export PDF is here\"}", cap);
        } else {
            rosie_strlcpy(out, "{\"thought\":\"done\",\"action\":\"DONE\",\"arg\":\"missing hint\"}", cap);
        }
        return true;
    }
    if (m->step == 1) {
        m->user_took_over = true;
        rosie_strlcpy(out, "{\"thought\":\"click\",\"action\":\"CLICK\",\"id\":1}", cap);
    } else {
        rosie_strlcpy(out, "{\"thought\":\"resumed\",\"action\":\"DONE\",\"arg\":\"Resumed cleanly\"}", cap);
    }
    return true;
}

static bool test_core_m21_native_guide_yield_and_5fps_stream(void) {
    /* 1. Visual Guide spring/fade lifecycle */
    RosieGuideState gs;
    rosie_guide_init(&gs);
    ASSERT_TRUE(!rosie_guide_eval(&gs, 1000LL).visible);
    rosie_guide_show(&gs, (RosieCuRect){ 420, 180, 140, 36 }, "Export PDF", 3000u, 1000000LL);
    RosieGuideFrame f_start = rosie_guide_eval(&gs, 1050000LL);
    RosieGuideFrame f_mid   = rosie_guide_eval(&gs, 2000000LL);
    RosieGuideFrame f_end   = rosie_guide_eval(&gs, 4200000LL);
    ASSERT_TRUE(f_start.visible && f_start.scale > 1.0f && f_start.alpha > 0.0f);
    ASSERT_TRUE(f_mid.visible && f_mid.alpha > 0.99f);
    ASSERT_TRUE(!f_end.visible);

    /* 2. Human-Priority Yield Guard: suppresses synthetic clicks + jitter, fires on >= 28px move */
    RosieYieldGuard yg;
    rosie_yield_init(&yg, 28);
    rosie_yield_arm(&yg, 500, 500, 1000000LL);
    ASSERT_TRUE(!rosie_yield_check_pointer(&yg, 508, 506, 1500000LL));
    rosie_yield_note_synthetic(&yg, 800, 600, 1600000LL);
    ASSERT_TRUE(!rosie_yield_check_pointer(&yg, 810, 605, 1700000LL));
    ASSERT_TRUE(rosie_yield_check_pointer(&yg, 900, 605, 2000000LL));
    ASSERT_TRUE(rosie_yield_is_triggered(&yg));

    /* 3. Zero-Contention 5 FPS Stream Gate */
    RosieLiveStreamGate sg;
    rosie_stream_gate_init(&sg, 5u, true);
    ASSERT_TRUE(!rosie_stream_gate_should_capture(&sg, 1000000LL));
    rosie_stream_gate_set_session(&sg, true);
    ASSERT_TRUE(rosie_stream_gate_should_capture(&sg, 1000000LL));
    ASSERT_TRUE(!rosie_stream_gate_should_capture(&sg, 1100000LL));
    rosie_stream_gate_set_llm_busy(&sg, true);
    ASSERT_TRUE(!rosie_stream_gate_should_capture(&sg, 1300000LL));
    ASSERT_EQ_INT((int)sg.skipped_llm_busy, 1);
    rosie_stream_gate_set_llm_busy(&sg, false);
    rosie_stream_gate_set_game_active(&sg, true);
    ASSERT_TRUE(!rosie_stream_gate_should_capture(&sg, 1500000LL));
    rosie_stream_gate_set_game_active(&sg, false);
    ASSERT_TRUE(rosie_stream_gate_should_capture(&sg, 1500000LL));
    rosie_stream_gate_note_frame(&sg, 1500000LL, 3u, (RosieCuRect){ 10, 20, 100, 50 });
    ASSERT_TRUE(rosie_stream_gate_is_frame_fresh(&sg, 1600000LL, 250u));
    ASSERT_TRUE(!rosie_stream_gate_is_frame_fresh(&sg, 2000000LL, 250u));

    /* 4. Natural bilingual guide-intent detection */
    ASSERT_TRUE(rosie_goal_requests_guide("Show me where the Export PDF button is"));
    ASSERT_TRUE(rosie_goal_requests_guide("Ayarlar butonu nerede bana göster"));
    ASSERT_TRUE(!rosie_goal_requests_guide("Click Export PDF and save"));

    /* 5. Live Threaded RosieAgent E2E: GUIDE without clicking + Human-Priority Yield + Resume */
    M21Ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.is_guide_test = true;
    RosieAgentHost host;
    memset(&host, 0, sizeof(host));
    host.name               = "m21-presence";
    host.capture_scene      = m21_capture_scene;
    host.decide_next        = m21_decide;
    host.sleep_ms           = ma_sleep_zero;
    host.show_guide         = m21_show_guide;
    host.poll_user_takeover = m21_poll_takeover;
    host.set_llm_busy       = m21_set_llm_busy;

    RosieAgent *ag = rosie_agent_new(&host, &ctx);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Show me where Export PDF is", 6u));
    for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(ctx.guide_calls, 1);
    ASSERT_EQ_INT(ctx.last_guide_rect.x, 420);
    ASSERT_STR_EQ(ctx.last_guide_label, "Export PDF is here");
    ASSERT_TRUE(ctx.llm_busy_on >= 1 && ctx.llm_busy_on == ctx.llm_busy_off);
    rosie_agent_free(ag);

    memset(&ctx, 0, sizeof(ctx));
    ctx.is_guide_test = false;
    ag = rosie_agent_new(&host, &ctx);
    ASSERT_TRUE(rosie_agent_start(ag, "Click Export PDF and finish", 6u));
    for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_PAUSED; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_PAUSED);
    ctx.user_took_over = false;
    ASSERT_TRUE(rosie_agent_steer(ag, "go ahead and finish now"));
    for (int i = 0; i < 400 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);
    rosie_agent_free(ag);
    return true;
}

typedef struct {
    int               s1_calls;
    int               s2_calls;
    int               cont_calls;
    int               propose_calls;
    int               tourn_calls;
    int               prior_calls;
    int               parallax_calls;
    int32_t           last_s1_w;
    int32_t           last_s1_h;
    int32_t           last_s2_crop_w;
    bool              force_s2_absent_once;
    bool              simulate_high_entropy;
    bool              simulate_low_entropy;
    bool              saw_visual_hint;
    RosieCuVisionMeta cur_meta;
} M22GroundMock;

static bool m22_ask1(void *ctx, const uint8_t *rgb, int32_t w, int32_t h,
                     const char *sys_p, const char *usr_p, int max_tok,
                     char *out, size_t cap) {
    (void)rgb; (void)max_tok;
    M22GroundMock *m = (M22GroundMock *)ctx;
    if (strstr(usr_p, "Visual hint:") != NULL) m->saw_visual_hint = true;

    if (strstr(sys_p, "2x2 composite sheet") != NULL) {
        m->tourn_calls++;
        /* Pick Panel B (top-right quadrant -> nx ~ 750, ny ~ 250) to overturn wrong Stage-1 Panel A! */
        rosie_strlcpy(out, "{\"box_2d\": [740, 240, 760, 260]}", cap);
        return true;
    }
    if (strstr(usr_p, "darkened red-hatched") != NULL) {
        m->s1_calls++;
        m->last_s1_w = w; m->last_s1_h = h;
        rosie_strlcpy(out, "{\"box_2d\": [740, 590, 760, 610]}", cap);
        return true;
    }
    if (w == 768 && h == 768) {
        m->parallax_calls++;
        rosie_strlcpy(out, "{\"box_2d\": [490, 490, 510, 510]}", cap);
        return true;
    }
    m->s1_calls++;
    m->last_s1_w = w; m->last_s1_h = h;
    if (m->simulate_high_entropy) {
        m->cur_meta = (RosieCuVisionMeta){ 1.15, 1.45, 0.12, 4u };
        rosie_strlcpy(out, "{\"box_2d\": [100, 100, 120, 120]}", cap);
    } else if (m->simulate_low_entropy) {
        m->cur_meta = (RosieCuVisionMeta){ 0.04, 0.08, 0.94, 4u };
        rosie_strlcpy(out, "{\"box_2d\": [490, 490, 510, 510]}", cap);
    } else if (m->force_s2_absent_once) {
        m->cur_meta = (RosieCuVisionMeta){ 0.40, 0.50, 0.55, 4u };
        rosie_strlcpy(out, "{\"box_2d\": [100, 100, 120, 120]}", cap);
    } else {
        m->cur_meta = (RosieCuVisionMeta){ 0.40, 0.50, 0.55, 4u };
        rosie_strlcpy(out, "{\"box_2d\": [490, 490, 510, 510]}", cap);
    }
    return true;
}

static bool m22_ask2(void *ctx, const uint8_t *rgb1, int32_t w1, int32_t h1,
                     const uint8_t *rgb2, int32_t w2, int32_t h2,
                     const char *sys_p, const char *usr_p, int max_tok,
                     char *out, size_t cap) {
    (void)rgb1; (void)w1; (void)h1; (void)rgb2; (void)h2; (void)sys_p; (void)max_tok;
    M22GroundMock *m = (M22GroundMock *)ctx;
    if (strstr(usr_p, "Visual hint:") != NULL) m->saw_visual_hint = true;
    m->s2_calls++;
    m->last_s2_crop_w = w2;
    if (m->force_s2_absent_once && m->s2_calls == 1) {
        rosie_strlcpy(out, "{\"absent\": true}", cap);
        return true;
    }
    rosie_strlcpy(out, "{\"box_2d\": [490, 490, 510, 510]}", cap);
    return true;
}

static bool m22_ask_cont(void *ctx, const uint8_t *rgb, int32_t w, int32_t h,
                         const char *usr_p, int max_tok, char *out, size_t cap) {
    (void)rgb; (void)h; (void)max_tok;
    M22GroundMock *m = (M22GroundMock *)ctx;
    if (strstr(usr_p, "Visual hint:") != NULL) m->saw_visual_hint = true;
    m->cont_calls++;
    m->last_s2_crop_w = w;
    if (m->simulate_low_entropy) {
        m->cur_meta = (RosieCuVisionMeta){ 0.05, 0.09, 0.92, 4u };
    }
    rosie_strlcpy(out, "{\"box_2d\": [492, 492, 508, 508]}", cap);
    return true;
}

static size_t m22_propose(void *ctx, size_t max_props, int max_tok, char (*out_bufs)[256]) {
    (void)max_tok;
    M22GroundMock *m = (M22GroundMock *)ctx;
    m->propose_calls++;
    if (max_props < 2u) return 0u;
    /* Proposal 0 is near Stage-1 (will be NMS-suppressed), Proposal 1 is distant true target at (80%, 70%) */
    rosie_strlcpy(out_bufs[0], "{\"box_2d\": [105, 105, 125, 125]}", 256u);
    rosie_strlcpy(out_bufs[1], "{\"box_2d\": [790, 690, 810, 710]}", 256u);
    return 2u;
}

static bool m22_get_meta(void *ctx, RosieCuVisionMeta *meta_out) {
    M22GroundMock *m = (M22GroundMock *)ctx;
    if (m->cur_meta.coord_tokens == 0u) return false;
    *meta_out = m->cur_meta;
    return true;
}

static bool m22_expand_prior(void *ctx, const char *instr, char *hint_out, size_t cap) {
    (void)instr;
    M22GroundMock *m = (M22GroundMock *)ctx;
    m->prior_calls++;
    rosie_strlcpy(hint_out, "Small wireframe grid icon on the right toolbar", cap);
    return true;
}

static bool test_core_m22_portable_multiscale_grounder_and_backtrack(void) {
    /* 1. Optional [agent] vision_* config persistence & round-trip */
    char tmp_cfg[256];
    snprintf(tmp_cfg, sizeof(tmp_cfg), "/tmp/rosie_test_m22_cfg_%lld.toml", (long long)rosie_time_monotonic_us());
    remove(tmp_cfg);
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_max_side", "1920"));
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_max_tokens", "2048"));
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_entropy_gate", "false"));
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_foveal_kv", "true"));
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_beam_search", "true"));
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_backtrack", "true"));
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_prior_expand", "true"));
    RosieConfig cfg = {0};
    rosie_config_load(&cfg, tmp_cfg, NULL, NULL);
    ASSERT_EQ_INT(cfg.agent_vision_max_side, 1920);
    ASSERT_EQ_INT(cfg.agent_vision_max_tokens, 2048);
    ASSERT_TRUE(!cfg.agent_vision_entropy_gate);
    ASSERT_TRUE(cfg.agent_vision_foveal_kv);
    ASSERT_TRUE(cfg.agent_vision_beam_search);
    ASSERT_TRUE(cfg.agent_vision_backtrack);
    ASSERT_TRUE(cfg.agent_vision_prior_expand);
    rosie_config_clear(&cfg);
    remove(tmp_cfg);

    /* 2. Model-agnostic box parser (xy, yx, 0..1 float, raw pixel >1000, absent) */
    float x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    bool abs_f = false;
    ASSERT_TRUE(rosie_cu_ground_parse_box("{\"box_2d\":[100,200,300,400]}", false, 1920, 1080, &x1, &y1, &x2, &y2, &abs_f));
    ASSERT_TRUE(!abs_f && x1 == 100.0f && y1 == 200.0f && x2 == 300.0f && y2 == 400.0f);
    ASSERT_TRUE(rosie_cu_ground_parse_box("{\"box_2d\":[200,100,400,300]}", true, 1920, 1080, &x1, &y1, &x2, &y2, &abs_f));
    ASSERT_TRUE(!abs_f && x1 == 100.0f && y1 == 200.0f && x2 == 300.0f && y2 == 400.0f);
    ASSERT_TRUE(rosie_cu_ground_parse_box("{\"box_2d\":[1920,540,1920,540]}", false, 3840, 2160, &x1, &y1, &x2, &y2, &abs_f));
    ASSERT_TRUE(fabsf(x1 - 500.0f) < 1.0f && fabsf(y1 - 250.0f) < 1.0f);
    ASSERT_TRUE(!rosie_cu_ground_parse_box("{\"absent\":true}", false, 1920, 1080, &x1, &y1, &x2, &y2, &abs_f));
    ASSERT_TRUE(abs_f);

    /* 3. Pure-C17 2x2 Composite Contact-Sheet Stitch + Exact Inverse Quadrant Unmapping */
    const int32_t W = 3840, H = 2160;
    uint8_t *img4k = (uint8_t *)calloc((size_t)W * (size_t)H * 3u, 1u);
    ASSERT_TRUE(img4k != NULL);
    RosieCuRect trects[4] = {
        { 100,  100, 400, 400 },
        { 2800, 200, 400, 400 },
        { 200, 1400, 400, 400 },
        { 3000, 1500, 400, 400 },
    };
    uint8_t *sheet = NULL;
    RosieStitch2x2Geom sgeom;
    ASSERT_TRUE(rosie_cu_rgb_stitch_2x2(img4k, W, H, trects, 4u, 256, 6, &sheet, &sgeom) && sheet != NULL);
    ASSERT_EQ_INT(sgeom.out_w, 2 * 256 + 3 * 6);
    size_t qidx = 99u;
    float ux = 0.0f, uy = 0.0f;
    ASSERT_TRUE(rosie_cu_stitch_2x2_unmap(&sgeom, 750.0f, 750.0f, &qidx, &ux, &uy));
    ASSERT_EQ_INT((int)qidx, 3);
    ASSERT_TRUE(fabsf(ux - 3200.0f) < 12.0f && fabsf(uy - 1700.0f) < 12.0f);
    free(sheet);

    /* 4. Unstarved 4K Stage-1 (2560x1440) + Proportional FOV + Exclusion Backtrack */
    M22GroundMock mk;
    memset(&mk, 0, sizeof(mk));
    mk.force_s2_absent_once = true;
    const RosieCuVisionBackend vbe_basic = { .name = "mock-vlm", .ask_vision = m22_ask1, .ask_vision_pair = m22_ask2 };
    RosieCuGroundSpec spec;
    memset(&spec, 0, sizeof(spec));
    spec.max_stage1_side  = 2560;
    spec.enable_backtrack = true;

    RosieGroundResult gr = rosie_cu_ground_multiscale(&vbe_basic, &mk, img4k, W, H, "Extrude tool", &spec);
    ASSERT_TRUE(gr.ok && !gr.target_absent);
    ASSERT_EQ_INT(gr.mode, ROSIE_GROUND_MODE_BACKTRACKED);
    ASSERT_EQ_INT((int)gr.backtracks, 1);
    ASSERT_EQ_INT(mk.last_s1_w, 2560);
    ASSERT_EQ_INT(mk.last_s1_h, 1440);
    ASSERT_TRUE(mk.last_s2_crop_w >= 900);
    ASSERT_TRUE(fabsf(gr.px - 2880.0f) < 40.0f && fabsf(gr.py - 1296.0f) < 40.0f);

    /* 5. White-box Entropy Gate + Persistent Foveal KV Fast Exit (skips Stage-3 parallax!) */
    const RosieCuVisionBackend vbe_full = {
        .name                 = "mock-v7",
        .ask_vision           = m22_ask1,
        .ask_vision_pair      = m22_ask2,
        .ask_vision_continue  = m22_ask_cont,
        .ask_vision_proposals = m22_propose,
        .get_last_meta        = m22_get_meta,
        .expand_visual_prior  = m22_expand_prior,
    };
    memset(&mk, 0, sizeof(mk));
    mk.simulate_low_entropy = true;
    memset(&spec, 0, sizeof(spec));
    spec.max_stage1_side     = 2560;
    spec.enable_entropy_gate = true;
    spec.enable_foveal_kv    = true;
    spec.enable_beam_search  = true;
    spec.enable_parallax     = true;
    spec.enable_prior_expand = true;
    RosieGroundResult gr_fast = rosie_cu_ground_multiscale(&vbe_full, &mk, img4k, W, H, "Save button", &spec);
    ASSERT_TRUE(gr_fast.ok && gr_fast.mode == ROSIE_GROUND_MODE_ENTROPY_FAST);
    ASSERT_EQ_INT(mk.cont_calls, 1);
    ASSERT_EQ_INT(mk.propose_calls, 0);
    ASSERT_EQ_INT(mk.prior_calls, 0);    /* never pollutes low-entropy hits! */
    ASSERT_EQ_INT(mk.parallax_calls, 0); /* skipped redundant Stage-3! */

    /* 6. High-Entropy Multi-Peak KV Proposals + 2x2 Tournament + Prior Cue Overturns Wrong Stage-1! */
    memset(&mk, 0, sizeof(mk));
    mk.simulate_high_entropy = true;
    RosieGroundResult gr_beam = rosie_cu_ground_multiscale(&vbe_full, &mk, img4k, W, H, "Orthographic view", &spec);
    ASSERT_TRUE(gr_beam.ok && gr_beam.mode == ROSIE_GROUND_MODE_BEAM_2X2);
    ASSERT_EQ_INT(mk.propose_calls, 1);
    ASSERT_EQ_INT(mk.tourn_calls, 1);
    ASSERT_EQ_INT(mk.prior_calls, 1);
    ASSERT_TRUE(mk.saw_visual_hint);
    /* Overturned Stage-1 (384, 216) -> Proposal 1 true region near (3072, 1512)! */
    ASSERT_TRUE(fabsf(gr_beam.px - 3072.0f) < 60.0f && fabsf(gr_beam.py - 1512.0f) < 60.0f);

    /* 7. Raw single-pass mode stops cleanly after 1 call */
    memset(&mk, 0, sizeof(mk));
    spec.raw_single_pass = true;
    RosieGroundResult gr_raw = rosie_cu_ground_multiscale(&vbe_full, &mk, img4k, W, H, "Center button", &spec);
    ASSERT_TRUE(gr_raw.ok && gr_raw.mode == ROSIE_GROUND_MODE_S1_DIRECT && gr_raw.vision_calls == 1u);
    ASSERT_EQ_INT(mk.s2_calls, 0);

    free(img4k);
    return true;
}

typedef struct {
    int               s2_calls;
    int               ocr_prop_calls;
    int               quad_calls;
    int               scenario; /* 0=confident P0, 1=KV cascade win, 2=OCR cascade win, 3=4K quadrant win */
    RosieCuVisionMeta cur_meta;
} M23CascadeMock;

static bool m23_ask1(void *ctx, const uint8_t *rgb, int32_t w, int32_t h,
                     const char *sys_p, const char *usr_p, int max_tok,
                     char *out, size_t cap) {
    (void)rgb; (void)sys_p; (void)usr_p; (void)max_tok;
    M23CascadeMock *m = (M23CascadeMock *)ctx;
    if (w == 2048 || (w <= 2048 && h <= 1200 && w != 2560)) {
        /* 4K 1:1 overlapping quadrant scout! */
        m->quad_calls++;
        if (m->scenario == 3 && m->quad_calls == 1) {
            m->cur_meta = (RosieCuVisionMeta){ 0.08, 0.12, 0.90, 2u };
            rosie_strlcpy(out, "{\"box_2d\": [500, 500, 520, 520]}", cap);
            return true;
        }
        m->cur_meta = (RosieCuVisionMeta){ 1.20, 1.40, 0.05, 2u };
        rosie_strlcpy(out, "{\"box_2d\": [100, 100, 120, 120]}", cap);
        return true;
    }
    if (m->scenario == 0) {
        m->cur_meta = (RosieCuVisionMeta){ 0.80, 0.90, 0.25, 2u }; /* uncertain S1, but S2 will be confident! */
    } else {
        m->cur_meta = (RosieCuVisionMeta){ 1.10, 1.35, 0.08, 2u };
    }
    rosie_strlcpy(out, "{\"box_2d\": [100, 100, 120, 120]}", cap);
    return true;
}

static bool m23_ask2(void *ctx, const uint8_t *rgb1, int32_t w1, int32_t h1,
                     const uint8_t *rgb2, int32_t w2, int32_t h2,
                     const char *sys_p, const char *usr_p, int max_tok,
                     char *out, size_t cap) {
    (void)rgb1; (void)w1; (void)h1; (void)rgb2; (void)w2; (void)h2; (void)sys_p; (void)usr_p; (void)max_tok;
    M23CascadeMock *m = (M23CascadeMock *)ctx;
    int call = ++m->s2_calls;
    if (m->scenario == 0) {
        /* P0 is crystal-clear confident -> cascade MUST NOT fire! */
        m->cur_meta = (RosieCuVisionMeta){ 0.06, 0.10, 0.92, 2u };
        rosie_strlcpy(out, "{\"box_2d\": [490, 490, 510, 510]}", cap);
        return true;
    }
    if (call == 1) {
        /* P0 is genuinely lost/uncertain in 1:1 zoom */
        m->cur_meta = (RosieCuVisionMeta){ 1.15, 1.40, 0.05, 2u };
        rosie_strlcpy(out, "{\"box_2d\": [490, 490, 510, 510]}", cap);
        return true;
    }
    /* Candidate P_alt / P_ocr / P_quad snaps sharply! */
    m->cur_meta = (RosieCuVisionMeta){ 0.09, 0.14, 0.88, 2u };
    rosie_strlcpy(out, "{\"box_2d\": [490, 490, 510, 510]}", cap);
    return true;
}

static size_t m23_propose_kv(void *ctx, size_t max_p, int max_tok, char (*out_bufs)[256]) {
    (void)max_tok;
    M23CascadeMock *m = (M23CascadeMock *)ctx;
    if (m->scenario == 3 || max_p < 1u) return 0u;
    rosie_strlcpy(out_bufs[0], "{\"box_2d\": [800, 700, 820, 720]}", 256u);
    return 1u;
}

static size_t m23_propose_ocr(void *ctx, const uint8_t *rgb, int32_t W, int32_t H,
                              const char *instr, float *xs, float *ys, size_t max_out) {
    (void)rgb; (void)W; (void)H; (void)instr;
    M23CascadeMock *m = (M23CascadeMock *)ctx;
    m->ocr_prop_calls++;
    if (m->scenario == 2 && max_out >= 1u) {
        xs[0] = 3100.0f;
        ys[0] = 1600.0f;
        return 1u;
    }
    return 0u;
}

static bool m23_get_meta(void *ctx, RosieCuVisionMeta *meta_out) {
    M23CascadeMock *m = (M23CascadeMock *)ctx;
    if (m->cur_meta.coord_tokens == 0u) return false;
    *meta_out = m->cur_meta;
    return true;
}

static bool test_core_m23_zero_regression_cascade_ocr_quadrants_and_hover(void) {
    /* 1. Optional [agent] Milestone 23 config round-trip */
    char tmp_cfg[256];
    snprintf(tmp_cfg, sizeof(tmp_cfg), "/tmp/rosie_test_m23_cfg_%lld.toml", (long long)rosie_time_monotonic_us());
    remove(tmp_cfg);
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_cascade", "false"));
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_ocr_propose", "false"));
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_4k_quadrants", "false"));
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_hover_verify", "false"));
    RosieConfig cfg = {0};
    rosie_config_load(&cfg, tmp_cfg, NULL, NULL);
    ASSERT_TRUE(!cfg.agent_vision_cascade);
    ASSERT_TRUE(!cfg.agent_vision_ocr_propose);
    ASSERT_TRUE(!cfg.agent_vision_4k_quadrants);
    ASSERT_TRUE(!cfg.agent_vision_hover_verify);
    rosie_config_clear(&cfg);
    remove(tmp_cfg);

    /* 2. Language-agnostic live hover tooltip lexical scorer */
    ASSERT_TRUE(rosie_cu_ground_score_tooltip("Activate orthographic projection", "Orthographic Projection") > 0.95f);
    ASSERT_TRUE(rosie_cu_ground_score_tooltip("click extrude boss base", "Extrude Boss/Base") > 0.95f);
    ASSERT_TRUE(rosie_cu_ground_score_tooltip("save project file", "Delete Layer") < 0.05f);

    const int32_t W = 3840, H = 2160;
    uint8_t *img4k = (uint8_t *)calloc((size_t)W * (size_t)H * 3u, 1u);
    ASSERT_TRUE(img4k != NULL);

    const RosieCuVisionBackend vbe = {
        .name                    = "mock-m23",
        .ask_vision              = m23_ask1,
        .ask_vision_pair         = m23_ask2,
        .ask_vision_proposals    = m23_propose_kv,
        .get_last_meta           = m23_get_meta,
        .propose_text_candidates = m23_propose_ocr,
    };
    RosieCuGroundSpec spec;
    memset(&spec, 0, sizeof(spec));
    spec.max_stage1_side     = 2560;
    spec.enable_entropy_gate = true;
    spec.enable_cascade      = true;
    spec.enable_ocr_propose  = true;
    spec.enable_4k_quadrants = true;
    spec.enable_parallax     = false;

    /* 3. Zero-Regression Guarantee: confident Stage-2 on P0 NEVER triggers cascade or lazy OCR! */
    M23CascadeMock mk;
    memset(&mk, 0, sizeof(mk));
    mk.scenario = 0;
    RosieGroundResult r0 = rosie_cu_ground_multiscale(&vbe, &mk, img4k, W, H, "Open Settings", &spec);
    ASSERT_TRUE(r0.ok && !r0.low_confidence);
    ASSERT_EQ_INT(mk.s2_calls, 1);
    ASSERT_EQ_INT(mk.ocr_prop_calls, 0);
    ASSERT_EQ_INT(mk.quad_calls, 0);
    ASSERT_TRUE(r0.n_alts >= 1u); /* still exports runner-up candidate for live hover verify */

    /* 4. KV Cascade Recovery when Stage-2 on P0 is uncertain and distant P_alt snaps sharply! */
    memset(&mk, 0, sizeof(mk));
    mk.scenario = 1;
    RosieGroundResult r1 = rosie_cu_ground_multiscale(&vbe, &mk, img4k, W, H, "Extrude tool", &spec);
    ASSERT_TRUE(r1.ok && r1.mode == ROSIE_GROUND_MODE_CASCADE_KV);
    ASSERT_TRUE(fabsf(r1.px - 3110.0f) < 60.0f && fabsf(r1.py - 1533.0f) < 60.0f);

    /* 5. Lazy Native-4K OCR Spatial Candidate Recovery! */
    memset(&mk, 0, sizeof(mk));
    mk.scenario = 2;
    RosieGroundResult r2 = rosie_cu_ground_multiscale(&vbe, &mk, img4k, W, H, "Click Highlights", &spec);
    ASSERT_TRUE(r2.ok && r2.mode == ROSIE_GROUND_MODE_CASCADE_OCR);
    ASSERT_EQ_INT(mk.ocr_prop_calls, 1);
    ASSERT_TRUE(fabsf(r2.px - 3100.0f) < 60.0f && fabsf(r2.py - 1600.0f) < 60.0f);

    /* 6. 4K Native 1:1 Overlapping Quadrant Pyramid when P0 is severely lost! */
    memset(&mk, 0, sizeof(mk));
    mk.scenario = 3;
    RosieGroundResult r3 = rosie_cu_ground_multiscale(&vbe, &mk, img4k, W, H, "Tiny CAD icon", &spec);
    ASSERT_TRUE(r3.ok && r3.mode == ROSIE_GROUND_MODE_QUADRANT_1X1);
    ASSERT_TRUE(mk.quad_calls >= 1);

    free(img4k);
    return true;
}

/* ---------- Milestone 24: Tier 1A (3.5x Micro-Zoom + Smart <=1480px), Tier 1B (4-Primitive Geom Router), Tier 1C (Post-S2 Vision Cue) ---------- */

typedef struct {
    int               scenario; /* 0=RANGE ok, 1=RANGE square fallback, 2=INTERSECT ok, 3=INTERSECT bad L-axis fallback,
                                   4=CONTAINER ok, 5=CONTAINER low-conf fallback, 6=MICRO_ZOOM ok, 7=MICRO_ZOOM >48px reject,
                                   8=PRIOR_EXPAND win, 9=PRIOR_EXPAND skipped on confident S2, 10=compact <=1480px tiny zoom */
    int               s1_calls;
    int               s2_calls;
    int               micro_calls;
    int               prior_img_calls;
    int               router_calls;
    RosieCuVisionMeta cur_meta;
} M24Mock;

static bool m24_route_geom(void *ctx, const char *sys_p, const char *instr, char *out, size_t cap) {
    (void)sys_p; (void)instr;
    M24Mock *m = (M24Mock *)ctx;
    m->router_calls++;
    if (m->scenario == 0 || m->scenario == 1) {
        rosie_strlcpy(out, "{\"kind\":\"range\",\"primary\":\"volume slider track\",\"t\":0.75}", cap);
    } else if (m->scenario == 2 || m->scenario == 3) {
        rosie_strlcpy(out, "{\"kind\":\"intersection\",\"primary\":\"column C header\",\"secondary\":\"row 5 header\"}", cap);
    } else if (m->scenario == 4 || m->scenario == 5) {
        rosie_strlcpy(out, "{\"kind\":\"container\",\"primary\":\"right Properties pane\",\"secondary\":\"collapse icon\"}", cap);
    } else {
        rosie_strlcpy(out, "{\"kind\":\"direct\"}", cap);
    }
    return true;
}

static bool m24_ask1(void *ctx, const uint8_t *rgb, int32_t w, int32_t h,
                     const char *sys_p, const char *usr_p, int max_tok, char *out, size_t cap) {
    (void)rgb; (void)w; (void)h; (void)sys_p; (void)max_tok;
    M24Mock *m = (M24Mock *)ctx;
    m->s1_calls++;
    if (m->scenario == 0) {
        /* Horizontal slider track at x=[200..600] (w=400), y=[500..520] (h=20) on 1920x1080 */
        rosie_strlcpy(out, "{\"box_2d\": [104, 463, 312, 481]}", cap);
        m->cur_meta = (RosieCuVisionMeta){ 0.08, 0.10, 0.90, 2u };
        return true;
    }
    if (m->scenario == 1) {
        if (strstr(usr_p, "entire bar/track")) {
            /* Bad square box (30x30px) -> fails aspect-ratio invariant, MUST fall back to DIRECT! */
            rosie_strlcpy(out, "{\"box_2d\": [500, 500, 515, 528]}", cap);
        } else {
            rosie_strlcpy(out, "{\"box_2d\": [400, 400, 460, 460]}", cap);
        }
        m->cur_meta = (RosieCuVisionMeta){ 0.08, 0.10, 0.90, 2u };
        return true;
    }
    if (m->scenario == 2) {
        /* Valid L-axis: column C header at (600, 100), row 5 header at (80, 450) */
        m->cur_meta = (RosieCuVisionMeta){ 0.08, 0.10, 0.90, 2u };
        if (strstr(usr_p, "column C")) {
            rosie_strlcpy(out, "{\"box_2d\": [300, 80, 325, 105]}", cap);
        } else {
            rosie_strlcpy(out, "{\"box_2d\": [30, 405, 54, 430]}", cap);
        }
        return true;
    }
    if (m->scenario == 3) {
        /* Inverted L-axis (col header below row header!) -> fails invariant, falls back to DIRECT! */
        m->cur_meta = (RosieCuVisionMeta){ 0.08, 0.10, 0.90, 2u };
        if (strstr(usr_p, "column C")) {
            rosie_strlcpy(out, "{\"box_2d\": [300, 700, 325, 725]}", cap);
        } else if (strstr(usr_p, "row 5")) {
            rosie_strlcpy(out, "{\"box_2d\": [40, 200, 60, 220]}", cap);
        } else {
            rosie_strlcpy(out, "{\"box_2d\": [500, 500, 560, 560]}", cap);
        }
        return true;
    }
    if (m->scenario == 4 || m->scenario == 5) {
        if (strstr(usr_p, "panel, pane, or window")) {
            /* Right pane: x=[1200..1900], y=[100..900] on 1920x1080 -> norm [625, 93, 990, 833] */
            rosie_strlcpy(out, "{\"box_2d\": [625, 93, 990, 833]}", cap);
            m->cur_meta = (RosieCuVisionMeta){ 0.08, 0.10, 0.90, 2u };
            return true;
        }
        if (strstr(usr_p, "collapse icon")) {
            /* Inside cropped container (~840x992): place icon at center (500, 500) */
            rosie_strlcpy(out, "{\"box_2d\": [480, 480, 520, 520]}", cap);
            m->cur_meta = (m->scenario == 5)
                ? (RosieCuVisionMeta){ 1.20, 1.40, 0.05, 2u }
                : (RosieCuVisionMeta){ 0.08, 0.10, 0.90, 2u };
            return true;
        }
        /* Full-screen DIRECT fallback */
        rosie_strlcpy(out, "{\"box_2d\": [200, 200, 260, 260]}", cap);
        m->cur_meta = (RosieCuVisionMeta){ 0.08, 0.10, 0.90, 2u };
        return true;
    }
    if (m->scenario == 8) {
        if (strstr(usr_p, "UI cue:")) {
            /* Cued Stage-1 jumps to true Fillet icon at (75%, 30%)! */
            rosie_strlcpy(out, "{\"box_2d\": [740, 290, 760, 310]}", cap);
            m->cur_meta = (RosieCuVisionMeta){ 0.08, 0.12, 0.90, 2u };
            return true;
        }
        /* Initial Stage-1 guesses wrong region at (15%, 15%) */
        rosie_strlcpy(out, "{\"box_2d\": [140, 140, 160, 160]}", cap);
        m->cur_meta = (RosieCuVisionMeta){ 1.05, 1.25, 0.10, 2u };
        return true;
    }
    if (m->scenario == 10) {
        /* Tiny 16x16px box on a 1280x720 compact display -> MUST NOT skip Stage-2! */
        rosie_strlcpy(out, "{\"box_2d\": [494, 489, 506, 511]}", cap);
        m->cur_meta = (RosieCuVisionMeta){ 0.08, 0.10, 0.90, 2u };
        return true;
    }
    /* Default scenarios 6, 7, 9: center of 1920x1080 */
    rosie_strlcpy(out, "{\"box_2d\": [490, 490, 510, 510]}", cap);
    m->cur_meta = (RosieCuVisionMeta){ 0.08, 0.10, 0.90, 2u };
    return true;
}

static bool m24_ask2(void *ctx, const uint8_t *rgb1, int32_t w1, int32_t h1,
                     const uint8_t *rgb2, int32_t w2, int32_t h2,
                     const char *sys_p, const char *usr_p, int max_tok, char *out, size_t cap) {
    (void)rgb1; (void)w1; (void)h1; (void)rgb2; (void)w2; (void)h2; (void)sys_p; (void)max_tok;
    M24Mock *m = (M24Mock *)ctx;
    /* Distinguish Stage-3 3.5x micro-zoom (Image 1 is <=512x512 square context!) from Stage-2 (Image 1 is 640x360) */
    bool is_micro = (w1 <= 512 && h1 <= 512 && w1 == h1);
    if (is_micro) {
        m->micro_calls++;
        m->cur_meta = (RosieCuVisionMeta){ 0.06, 0.09, 0.92, 2u };
        if (m->scenario == 6) {
            /* Small crisp 10px local correction inside 220x220 micro patch -> ACCEPTED! */
            rosie_strlcpy(out, "{\"box_2d\": [535, 535, 555, 555]}", cap);
        } else {
            /* Wild 90px hallucinated jump to corner of micro patch -> REJECTED by 48px guard! */
            rosie_strlcpy(out, "{\"box_2d\": [20, 20, 40, 40]}", cap);
        }
        return true;
    }
    m->s2_calls++;
    if (m->scenario == 0) {
        /* Exact refined track box inside Stage-2 crop: elongated horizontal bar */
        m->cur_meta = (RosieCuVisionMeta){ 0.06, 0.10, 0.92, 2u };
        rosie_strlcpy(out, "{\"box_2d\": [200, 485, 800, 515]}", cap);
        return true;
    }
    if (m->scenario == 1 && strstr(usr_p, "entire bar/track")) {
        /* Still square (40x40px inside ~520px crop) -> MUST fail aspect-ratio invariant! */
        m->cur_meta = (RosieCuVisionMeta){ 0.06, 0.10, 0.92, 2u };
        rosie_strlcpy(out, "{\"box_2d\": [465, 465, 535, 535]}", cap);
        return true;
    }
    if (m->scenario == 5 && strstr(usr_p, "collapse icon")) {
        /* Hop-2 inside container is uncertain -> MUST fall back cleanly to full-screen DIRECT! */
        m->cur_meta = (RosieCuVisionMeta){ 1.25, 1.45, 0.04, 2u };
        rosie_strlcpy(out, "{\"box_2d\": [480, 480, 520, 520]}", cap);
        return true;
    }
    if (m->scenario == 6 || m->scenario == 7) {
        /* Tiny 20x16px stepper box with moderate Stage-2 entropy -> triggers 3.5x micro-zoom! */
        m->cur_meta = (RosieCuVisionMeta){ 0.30, 0.42, 0.55, 2u };
        rosie_strlcpy(out, "{\"box_2d\": [481, 485, 519, 515]}", cap);
        return true;
    }
    if (m->scenario == 8) {
        if (strstr(usr_p, "UI cue:")) {
            m->cur_meta = (RosieCuVisionMeta){ 0.08, 0.12, 0.90, 2u };
            rosie_strlcpy(out, "{\"box_2d\": [460, 460, 540, 540]}", cap);
            return true;
        }
        /* Initial P0 Stage-2 is genuinely lost -> triggers Tier 1C vision-grounded cue! */
        m->cur_meta = (RosieCuVisionMeta){ 1.20, 1.40, 0.05, 2u };
        rosie_strlcpy(out, "{\"box_2d\": [460, 460, 540, 540]}", cap);
        return true;
    }
    /* Comfortable 80x80px confident control (no micro-zoom, no cascade) */
    m->cur_meta = (RosieCuVisionMeta){ 0.06, 0.10, 0.92, 2u };
    rosie_strlcpy(out, "{\"box_2d\": [420, 420, 580, 580]}", cap);
    return true;
}

static bool m24_expand_prior_img(void *ctx, const uint8_t *rgb, int32_t w, int32_t h,
                                 const char *instr, char *hint_out, size_t cap) {
    (void)rgb; (void)instr;
    M24Mock *m = (M24Mock *)ctx;
    m->prior_img_calls++;
    if (w > 1024 || h > 1024) return false; /* must be compact <=1024px */
    rosie_strlcpy(hint_out, "Fillet curved corner icon", cap);
    return true;
}

static bool m24_get_meta(void *ctx, RosieCuVisionMeta *meta_out) {
    M24Mock *m = (M24Mock *)ctx;
    if (m->cur_meta.coord_tokens == 0u) return false;
    *meta_out = m->cur_meta;
    return true;
}

static bool test_core_m24_geom_router_micro_zoom_and_prior_cue(void) {
    /* 1. Optional [agent] Milestone 24 config defaults + TOML round-trip */
    char tmp_cfg[256];
    snprintf(tmp_cfg, sizeof(tmp_cfg), "/tmp/rosie_test_m24_cfg_%lld.toml", (long long)rosie_time_monotonic_us());
    remove(tmp_cfg);
    RosieConfig def_cfg = {0};
    rosie_config_load(&def_cfg, tmp_cfg, NULL, NULL);
    ASSERT_TRUE(def_cfg.agent_vision_micro_zoom);
    ASSERT_TRUE(def_cfg.agent_vision_geom_router);
    ASSERT_TRUE(def_cfg.agent_vision_prior_expand);
    rosie_config_clear(&def_cfg);

    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_micro_zoom", "false"));
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_geom_router", "false"));
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_prior_expand", "false"));
    RosieConfig cfg = {0};
    rosie_config_load(&cfg, tmp_cfg, NULL, NULL);
    ASSERT_TRUE(!cfg.agent_vision_micro_zoom);
    ASSERT_TRUE(!cfg.agent_vision_geom_router);
    ASSERT_TRUE(!cfg.agent_vision_prior_expand);
    rosie_config_clear(&cfg);
    remove(tmp_cfg);

    /* 2. Pure geometric parser & invariant unit checks */
    RosieGeomPlan pl;
    ASSERT_TRUE(rosie_cu_ground_parse_geom_plan("{\"kind\":\"direct\"}", &pl) && pl.kind == ROSIE_GEOM_DIRECT);
    ASSERT_TRUE(rosie_cu_ground_parse_geom_plan("{\"kind\":\"range\",\"primary\":\"seek bar\",\"t\":0.8}", &pl) &&
                pl.kind == ROSIE_GEOM_RANGE && fabsf(pl.fraction - 0.8f) < 0.01f);
    ASSERT_TRUE(rosie_cu_ground_parse_geom_plan("{\"kind\":\"intersection\",\"primary\":\"col B\",\"secondary\":\"row 4\"}", &pl) &&
                pl.kind == ROSIE_GEOM_INTERSECTION && strcmp(pl.primary, "col B") == 0 && strcmp(pl.secondary, "row 4") == 0);
    ASSERT_TRUE(rosie_cu_ground_parse_geom_plan("{\"kind\":\"container\",\"primary\":\"Inspector\",\"secondary\":\"Reset\"}", &pl) &&
                pl.kind == ROSIE_GEOM_CONTAINER && strcmp(pl.primary, "Inspector") == 0 && strcmp(pl.secondary, "Reset") == 0);

    float px = 0.0f, py = 0.0f;
    /* Valid horizontal track (400x20, AR=20.0 >= 2.2) at t=0.5 -> exact center */
    ASSERT_TRUE(rosie_cu_ground_compute_range_point(100.0f, 200.0f, 500.0f, 220.0f, 0.5f, &px, &py));
    ASSERT_TRUE(fabsf(px - 300.0f) < 1.0f && fabsf(py - 210.0f) < 1.0f);
    /* Valid vertical scrollbar (16x300, AR=18.75 >= 2.2) at t=0.0 -> near top with pad */
    ASSERT_TRUE(rosie_cu_ground_compute_range_point(900.0f, 100.0f, 916.0f, 400.0f, 0.0f, &px, &py));
    ASSERT_TRUE(fabsf(px - 908.0f) < 1.0f && py > 102.0f && py < 120.0f);
    /* Square button (30x30, AR=1.0 < 2.2) MUST be rejected! */
    ASSERT_TRUE(!rosie_cu_ground_compute_range_point(100.0f, 100.0f, 130.0f, 130.0f, 0.5f, &px, &py));

    /* Valid L-axis table intersection (col header above & right of row header) */
    ASSERT_TRUE(rosie_cu_ground_compute_intersection(600.0f, 100.0f, 80.0f, 450.0f, 1920, 1080, &px, &py));
    ASSERT_TRUE(fabsf(px - 600.0f) < 1.0f && fabsf(py - 450.0f) < 1.0f);
    /* Inverted headers (col header BELOW row header) MUST be rejected! */
    ASSERT_TRUE(!rosie_cu_ground_compute_intersection(600.0f, 700.0f, 80.0f, 200.0f, 1920, 1080, &px, &py));

    const int32_t W = 1920, H = 1080;
    uint8_t *img = (uint8_t *)calloc((size_t)W * (size_t)H * 3u, 1u);
    ASSERT_TRUE(img != NULL);

    const RosieCuVisionBackend vbe = {
        .name                    = "mock-m24",
        .ask_vision              = m24_ask1,
        .ask_vision_pair         = m24_ask2,
        .get_last_meta           = m24_get_meta,
        .route_geometry          = m24_route_geom,
        .expand_visual_prior_img = m24_expand_prior_img,
    };
    RosieCuGroundSpec spec;
    memset(&spec, 0, sizeof(spec));
    spec.max_stage1_side     = 2560;
    spec.enable_entropy_gate = true;
    spec.enable_cascade      = true;
    spec.enable_micro_zoom   = true;
    spec.enable_geom_router  = true;
    spec.enable_prior_expand = true;
    spec.enable_parallax     = false;

    /* 3. Tier 1B RANGE happy path + square-box invariant fallback to DIRECT */
    M24Mock mk;
    memset(&mk, 0, sizeof(mk));
    mk.scenario = 0;
    RosieGroundResult r0 = rosie_cu_ground_multiscale(&vbe, &mk, img, W, H, "Set volume to 75%", &spec);
    ASSERT_TRUE(r0.ok && r0.mode == ROSIE_GROUND_MODE_GEOM_RANGE);
    ASSERT_TRUE(r0.px > 400.0f && r0.px < 700.0f);

    memset(&mk, 0, sizeof(mk));
    mk.scenario = 1;
    RosieGroundResult r1 = rosie_cu_ground_multiscale(&vbe, &mk, img, W, H, "Set volume to 75%", &spec);
    ASSERT_TRUE(r1.ok && r1.mode != ROSIE_GROUND_MODE_GEOM_RANGE); /* cleanly fell back to DIRECT! */

    /* 4. Tier 1B INTERSECTION happy path + inverted L-axis fallback to DIRECT */
    memset(&mk, 0, sizeof(mk));
    mk.scenario = 2;
    RosieGroundResult r2 = rosie_cu_ground_multiscale(&vbe, &mk, img, W, H, "Click cell C5", &spec);
    ASSERT_TRUE(r2.ok && r2.mode == ROSIE_GROUND_MODE_GEOM_INTERSECT);
    ASSERT_TRUE(fabsf(r2.px - 600.0f) < 30.0f && fabsf(r2.py - 450.0f) < 30.0f);

    memset(&mk, 0, sizeof(mk));
    mk.scenario = 3;
    RosieGroundResult r3 = rosie_cu_ground_multiscale(&vbe, &mk, img, W, H, "Click cell C5", &spec);
    ASSERT_TRUE(r3.ok && r3.mode != ROSIE_GROUND_MODE_GEOM_INTERSECT);

    /* 5. Tier 1B CONTAINER 2-hop happy path + uncertain Hop-2 fallback to full-screen DIRECT */
    memset(&mk, 0, sizeof(mk));
    mk.scenario = 4;
    RosieGroundResult r4 = rosie_cu_ground_multiscale(&vbe, &mk, img, W, H, "Collapse right Properties pane", &spec);
    ASSERT_TRUE(r4.ok && r4.mode == ROSIE_GROUND_MODE_GEOM_CONTAINER);
    ASSERT_TRUE(r4.px > 1200.0f && r4.py > 200.0f && r4.py < 800.0f);

    memset(&mk, 0, sizeof(mk));
    mk.scenario = 5;
    RosieGroundResult r5 = rosie_cu_ground_multiscale(&vbe, &mk, img, W, H, "Collapse right Properties pane", &spec);
    ASSERT_TRUE(r5.ok && r5.mode != ROSIE_GROUND_MODE_GEOM_CONTAINER);
    ASSERT_TRUE(r5.px < 600.0f); /* fell back to full-screen DIRECT at (23%, 23%) */

    /* 6. Tier 1A 3.5x Optical Micro-Zoom on tiny <=44px control + >48px jump rejection guard */
    memset(&mk, 0, sizeof(mk));
    mk.scenario = 6;
    RosieGroundResult r6 = rosie_cu_ground_multiscale(&vbe, &mk, img, W, H, "Increment font size stepper", &spec);
    ASSERT_TRUE(r6.ok && r6.mode == ROSIE_GROUND_MODE_MICRO_ZOOM);
    ASSERT_EQ_INT(mk.micro_calls, 1);

    memset(&mk, 0, sizeof(mk));
    mk.scenario = 7;
    RosieGroundResult r7 = rosie_cu_ground_multiscale(&vbe, &mk, img, W, H, "Increment font size stepper", &spec);
    ASSERT_TRUE(r7.ok && r7.mode != ROSIE_GROUND_MODE_MICRO_ZOOM); /* wild 90px micro jump cleanly rejected! */
    ASSERT_EQ_INT(mk.micro_calls, 1);
    ASSERT_TRUE(fabsf(r7.px - 960.0f) < 25.0f && fabsf(r7.py - 540.0f) < 25.0f);

    /* 7. Tier 1C Post-Stage-2 Vision-Grounded Conceptual Cue: recovers uncertain miss, NEVER fires on confident hit! */
    memset(&mk, 0, sizeof(mk));
    mk.scenario = 8;
    RosieGroundResult r8 = rosie_cu_ground_multiscale(&vbe, &mk, img, W, H, "Round sharp corner", &spec);
    ASSERT_TRUE(r8.ok && r8.mode == ROSIE_GROUND_MODE_PRIOR_EXPAND);
    ASSERT_EQ_INT(mk.prior_img_calls, 1);
    ASSERT_TRUE(fabsf(r8.px - 1440.0f) < 60.0f && fabsf(r8.py - 324.0f) < 60.0f);

    memset(&mk, 0, sizeof(mk));
    mk.scenario = 9;
    RosieGroundResult r9 = rosie_cu_ground_multiscale(&vbe, &mk, img, W, H, "Save button", &spec);
    ASSERT_TRUE(r9.ok && r9.mode == ROSIE_GROUND_MODE_ZOOM_FAST);
    ASSERT_EQ_INT(mk.prior_img_calls, 0); /* ZERO calls on confident Stage-2 hit! */

    /* 8. Tier 1A Smart <=1480px gate: tiny 16x16px box on 1280x720 STILL zooms to Stage-2! */
    uint8_t *img_hd = (uint8_t *)calloc(1280u * 720u * 3u, 1u);
    ASSERT_TRUE(img_hd != NULL);
    memset(&mk, 0, sizeof(mk));
    mk.scenario = 10;
    RosieGroundResult r10 = rosie_cu_ground_multiscale(&vbe, &mk, img_hd, 1280, 720, "Tiny drag handle", &spec);
    ASSERT_TRUE(r10.ok && mk.s2_calls >= 1);
    free(img_hd);

    free(img);
    return true;
}

/* ---------- Milestone 25: OCR Contradiction/Anchor, Composable CONTAINER->RANGE, Cell Corners, Persistent Icon Atlas & Click Verify ---------- */

typedef struct {
    int               scenario; /* 0=OCR contradiction recovery, 1=OCR zero-reg when P1 has anchor,
                                   2=Composable CONTAINER->RANGE, 3=INTERSECTION bottom_right corner,
                                   4=Word-locked 3.5x micro-zoom */
    int               s2_calls;
    int               micro_calls;
    int               route_calls;
    RosieCuVisionMeta cur_meta;
} M25Mock;

static bool m25_route_geom(void *ctx, const char *sys_p, const char *instr, char *out, size_t cap) {
    (void)sys_p;
    M25Mock *m = (M25Mock *)ctx;
    m->route_calls++;
    if (m->scenario == 2) {
        if (strstr(instr, "Slide Transition")) {
            rosie_strlcpy(out, "{\"kind\":\"container\",\"primary\":\"Slide Transition panel\",\"secondary\":\"bottom of the scrollbar\"}", cap);
        } else {
            rosie_strlcpy(out, "{\"kind\":\"range\",\"primary\":\"vertical scrollbar\",\"t\":0.9}", cap);
        }
        return true;
    }
    if (m->scenario == 3) {
        rosie_strlcpy(out, "{\"kind\":\"intersection\",\"primary\":\"column I\",\"secondary\":\"row 27\",\"anchor\":\"bottom_right\"}", cap);
        return true;
    }
    rosie_strlcpy(out, "{\"kind\":\"direct\"}", cap);
    return true;
}

static bool m25_ask1(void *ctx, const uint8_t *rgb, int32_t w, int32_t h,
                     const char *sys_p, const char *usr_p, int max_tok, char *out, size_t cap) {
    (void)rgb; (void)w; (void)h; (void)sys_p; (void)max_tok;
    M25Mock *m = (M25Mock *)ctx;
    m->cur_meta = (RosieCuVisionMeta){ 0.06, 0.09, 0.92, 2u };
    if (m->scenario == 0) {
        /* VLM confidently guesses WRONG corner (15%, 15%) when "Master Objects" is at (1600, 480)! */
        rosie_strlcpy(out, "{\"box_2d\": [140, 140, 160, 160]}", cap);
        return true;
    }
    if (m->scenario == 1) {
        /* VLM already locks near "Master Objects" at (1600, 480) -> norm (833, 444) */
        rosie_strlcpy(out, "{\"box_2d\": [820, 430, 846, 458]}", cap);
        return true;
    }
    if (m->scenario == 2) {
        if (strstr(usr_p, "panel, pane, or window")) {
            /* Right panel x=[1400..1900], y=[100..900] -> norm [729, 93, 990, 833] */
            rosie_strlcpy(out, "{\"box_2d\": [729, 93, 990, 833]}", cap);
        } else {
            /* Vertical scrollbar inside cropped container (~600x992): x=[920..960], y=[150..850] */
            rosie_strlcpy(out, "{\"box_2d\": [920, 150, 960, 850]}", cap);
        }
        return true;
    }
    if (m->scenario == 3) {
        if (strstr(usr_p, "column I")) {
            /* Column I spans x=[700..820] -> center 760, width 120px */
            rosie_strlcpy(out, "{\"box_2d\": [365, 80, 427, 105]}", cap);
        } else {
            /* Row 27 spans y=[740..780] -> center 760, height 40px */
            rosie_strlcpy(out, "{\"box_2d\": [20, 685, 55, 722]}", cap);
        }
        return true;
    }
    /* Scenario 4: near quoted word "virtual" at (960, 540) */
    rosie_strlcpy(out, "{\"box_2d\": [480, 485, 520, 515]}", cap);
    return true;
}

static bool m25_ask2(void *ctx, const uint8_t *rgb1, int32_t w1, int32_t h1,
                     const uint8_t *rgb2, int32_t w2, int32_t h2,
                     const char *sys_p, const char *usr_p, int max_tok, char *out, size_t cap) {
    (void)rgb1; (void)rgb2; (void)w2; (void)h2; (void)sys_p; (void)max_tok;
    M25Mock *m = (M25Mock *)ctx;
    bool is_micro = (w1 <= 512 && h1 <= 512 && w1 == h1);
    if (is_micro) {
        m->micro_calls++;
        m->cur_meta = (RosieCuVisionMeta){ 0.05, 0.08, 0.94, 2u };
        rosie_strlcpy(out, "{\"box_2d\": [510, 495, 530, 515]}", cap);
        return true;
    }
    m->s2_calls++;
    m->cur_meta = (RosieCuVisionMeta){ 0.06, 0.10, 0.91, 2u };
    if (m->scenario == 2 && strstr(usr_p, "entire bar/track")) {
        /* Vertical scrollbar box inside Stage-2 crop: elongated vertical (AR > 10) */
        rosie_strlcpy(out, "{\"box_2d\": [485, 100, 515, 900]}", cap);
        return true;
    }
    if (m->scenario == 3) {
        if (strstr(usr_p, "column I")) {
            /* Column header width ~120px inside 520px crop: [385..615] -> width ~120px */
            rosie_strlcpy(out, "{\"box_2d\": [385, 470, 615, 530]}", cap);
        } else {
            /* Row header height ~40px inside 520px crop: [462..538] -> height ~40px */
            rosie_strlcpy(out, "{\"box_2d\": [450, 462, 550, 538]}", cap);
        }
        return true;
    }
    if (m->scenario == 4) {
        /* Comfortable 60x28px box -> normal micro-zoom wouldn't fire, ONLY word-locked micro-zoom fires! */
        rosie_strlcpy(out, "{\"box_2d\": [440, 475, 560, 525]}", cap);
        return true;
    }
    rosie_strlcpy(out, "{\"box_2d\": [440, 440, 560, 560]}", cap);
    return true;
}

static size_t m25_find_anchors(void *ctx, const uint8_t *rgb, int32_t W, int32_t H,
                               const char *instr, RosieCuTextAnchor *out, size_t max_out) {
    (void)rgb; (void)W; (void)H; (void)instr;
    M25Mock *m = (M25Mock *)ctx;
    if (max_out < 1u) return 0u;
    memset(&out[0], 0, sizeof(out[0]));
    if (m->scenario == 0 || m->scenario == 1) {
        out[0].rect = (RosieCuRect){ 1540, 468, 120, 24 };
        out[0].cx = 1600.0f; out[0].cy = 480.0f;
        out[0].score = 18.0f; out[0].quoted_match = true;
        rosie_strlcpy(out[0].label, "Master Objects", sizeof(out[0].label));
        return 1u;
    }
    if (m->scenario == 4) {
        out[0].rect = (RosieCuRect){ 930, 528, 60, 22 };
        out[0].cx = 960.0f; out[0].cy = 539.0f;
        out[0].score = 18.0f; out[0].quoted_match = true;
        rosie_strlcpy(out[0].label, "virtual", sizeof(out[0].label));
        return 1u;
    }
    return 0u;
}

static bool m25_get_meta(void *ctx, RosieCuVisionMeta *meta_out) {
    M25Mock *m = (M25Mock *)ctx;
    if (m->cur_meta.coord_tokens == 0u) return false;
    *meta_out = m->cur_meta;
    return true;
}

static int g_m25_clicks = 0;
static int32_t g_m25_last_cx = -1, g_m25_last_cy = -1;
static bool m25_mock_click(int32_t x, int32_t y, int btn, bool dbl) {
    (void)btn; (void)dbl;
    g_m25_clicks++; g_m25_last_cx = x; g_m25_last_cy = y;
    return true;
}
static bool m25_mock_vground(void *ctx, const char *q, int32_t *x, int32_t *y) {
    (void)ctx; (void)q; *x = 100; *y = 100; return true;
}
static bool m25_mock_verify_click(void *ctx, int32_t x, int32_t y, int32_t *rx, int32_t *ry) {
    (void)ctx; (void)x; (void)y;
    *rx = 220; *ry = 330;
    return false; /* simulate dead no-op click -> triggers ONE automatic recovery click at (220, 330)! */
}
static bool m25_mock_decide(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    (void)usr;
    int *st = (int *)ctx;
    if (sys && strstr(sys, "task planner")) { rosie_strlcpy(out, "Click icon", cap); return true; }
    if ((*st)++ == 0) rosie_strlcpy(out, "{\"thought\":\"click\",\"action\":\"FIND_CLICK\",\"arg\":\"icon\"}", cap);
    else              rosie_strlcpy(out, "{\"thought\":\"done\",\"action\":\"DONE\",\"arg\":\"ok\"}", cap);
    return true;
}

static bool test_core_m25_ocr_anchor_composable_container_atlas_and_click_verify(void) {
    /* 1. Config defaults + TOML round-trip for vision_ocr_anchor & vision_click_verify */
    char tmp_cfg[256];
    snprintf(tmp_cfg, sizeof(tmp_cfg), "/tmp/rosie_test_m25_cfg_%lld.toml", (long long)rosie_time_monotonic_us());
    remove(tmp_cfg);
    RosieConfig def_cfg = {0};
    rosie_config_load(&def_cfg, tmp_cfg, NULL, NULL);
    ASSERT_TRUE(def_cfg.agent_vision_ocr_anchor);
    ASSERT_TRUE(def_cfg.agent_vision_click_verify);
    rosie_config_clear(&def_cfg);

    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_ocr_anchor", "false"));
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_click_verify", "false"));
    RosieConfig cfg = {0};
    rosie_config_load(&cfg, tmp_cfg, NULL, NULL);
    ASSERT_TRUE(!cfg.agent_vision_ocr_anchor);
    ASSERT_TRUE(!cfg.agent_vision_click_verify);
    rosie_config_clear(&cfg);
    remove(tmp_cfg);

    /* 2. Sub-box anchor math + JSON anchor parsing */
    RosieGeomPlan pl;
    ASSERT_TRUE(rosie_cu_ground_parse_geom_plan(
        "{\"kind\":\"intersection\",\"primary\":\"I\",\"secondary\":\"27\",\"anchor\":\"bottom_right\"}", &pl));
    ASSERT_EQ_INT(pl.kind, ROSIE_GEOM_INTERSECTION);
    ASSERT_EQ_INT(pl.anchor, ROSIE_ANCHOR_BOTTOM_RIGHT);
    float ax = 0, ay = 0;
    ASSERT_TRUE(rosie_cu_ground_apply_anchor(100.0f, 200.0f, 200.0f, 240.0f, ROSIE_ANCHOR_BOTTOM_RIGHT, &ax, &ay));
    ASSERT_TRUE(fabsf(ax - 198.0f) < 0.5f && fabsf(ay - 238.0f) < 0.5f);
    ASSERT_TRUE(rosie_cu_ground_apply_anchor(100.0f, 200.0f, 200.0f, 240.0f, ROSIE_ANCHOR_TOP_LEFT, &ax, &ay));
    ASSERT_TRUE(fabsf(ax - 102.0f) < 0.5f && fabsf(ay - 202.0f) < 0.5f);

    /* 3. Pure-C17 post-click pixel diff check */
    uint8_t *fb0 = (uint8_t *)calloc(320u * 240u * 3u, 1u);
    uint8_t *fb1 = (uint8_t *)calloc(320u * 240u * 3u, 1u);
    ASSERT_TRUE(fb0 != NULL && fb1 != NULL);
    float diff_r = 0.0f;
    ASSERT_TRUE(!rosie_cu_rgb_patch_changed(fb0, fb1, 320, 240, 100, 100, 40, &diff_r));
    /* Paint a 20x20 changed badge inside patch -> >= 0.5% pixels mutated */
    for (int y = 90; y < 110; y++) {
        for (int x = 90; x < 110; x++) {
            fb1[(y * 320 + x) * 3 + 0] = 200u;
        }
    }
    ASSERT_TRUE(rosie_cu_rgb_patch_changed(fb0, fb1, 320, 240, 100, 100, 40, &diff_r) && diff_r > 0.05f);
    free(fb0); free(fb1);

    const int32_t W = 1920, H = 1080;
    uint8_t *img = (uint8_t *)calloc((size_t)W * (size_t)H * 3u, 1u);
    ASSERT_TRUE(img != NULL);

    const RosieCuVisionBackend vbe = {
        .name              = "mock-m25",
        .ask_vision        = m25_ask1,
        .ask_vision_pair   = m25_ask2,
        .get_last_meta     = m25_get_meta,
        .route_geometry    = m25_route_geom,
        .find_text_anchors = m25_find_anchors,
    };
    RosieCuGroundSpec spec;
    memset(&spec, 0, sizeof(spec));
    spec.max_stage1_side     = 2560;
    spec.enable_entropy_gate = true;
    spec.enable_cascade      = true;
    spec.enable_ocr_anchor   = true;
    spec.enable_micro_zoom   = true;
    spec.enable_geom_router  = true;
    spec.enable_parallax     = false;

    /* 4. OCR Contradiction Cross-Check recovers confidently-wrong VLM on quoted label! */
    M25Mock mk;
    memset(&mk, 0, sizeof(mk));
    mk.scenario = 0;
    RosieGroundResult r0 = rosie_cu_ground_multiscale(
        &vbe, &mk, img, W, H, "Click checkbox next to \"Master Objects\"", &spec);
    ASSERT_TRUE(r0.ok && r0.mode == ROSIE_GROUND_MODE_OCR_ANCHOR);
    ASSERT_TRUE(fabsf(r0.px - 1600.0f) < 40.0f && fabsf(r0.py - 480.0f) < 40.0f);

    /* 5. Zero-Regression Guarantee: when P1 already sits near the matching anchor, OCR does NOT re-run VISION2! */
    memset(&mk, 0, sizeof(mk));
    mk.scenario = 1;
    RosieGroundResult r1 = rosie_cu_ground_multiscale(
        &vbe, &mk, img, W, H, "Click checkbox next to \"Master Objects\"", &spec);
    ASSERT_TRUE(r1.ok && r1.mode != ROSIE_GROUND_MODE_OCR_ANCHOR);
    ASSERT_EQ_INT(mk.s2_calls, 1);

    /* 6. Composable 2-Hop CONTAINER -> RANGE (panel first, then scrollbar bottom inside panel!) */
    memset(&mk, 0, sizeof(mk));
    mk.scenario = 2;
    RosieGroundResult r2 = rosie_cu_ground_multiscale(
        &vbe, &mk, img, W, H, "Click bottom of scroll bar in the \"Slide Transition\" panel", &spec);
    ASSERT_TRUE(r2.ok && r2.mode == ROSIE_GROUND_MODE_GEOM_CONTAINER);
    ASSERT_EQ_INT(mk.route_calls, 2); /* depth 0 = CONTAINER, depth 1 = RANGE! */
    ASSERT_TRUE(r2.px > 1400.0f && r2.py > 650.0f);

    /* 7. Sub-Box INTERSECTION with anchor="bottom_right" hits exact lower-right corner of cell I27! */
    memset(&mk, 0, sizeof(mk));
    mk.scenario = 3;
    RosieGroundResult r3 = rosie_cu_ground_multiscale(
        &vbe, &mk, img, W, H, "Click lower right corner of cell I27", &spec);
    ASSERT_TRUE(r3.ok && r3.mode == ROSIE_GROUND_MODE_GEOM_INTERSECT);
    /* Column center ~760, width ~120 -> right corner ~818! Row center ~760, height ~40 -> bottom ~778! */
    ASSERT_TRUE(r3.px > 800.0f && r3.px < 830.0f);
    ASSERT_TRUE(r3.py > 770.0f && r3.py < 790.0f);

    /* 8. Word-Locked 3.5x Micro-Zoom fires on quoted word even when S2 box is 60x28px! */
    memset(&mk, 0, sizeof(mk));
    mk.scenario = 4;
    RosieGroundResult r4 = rosie_cu_ground_multiscale(
        &vbe, &mk, img, W, H, "Click letter 't' in the word \"virtual\"", &spec);
    ASSERT_TRUE(r4.ok && r4.mode == ROSIE_GROUND_MODE_MICRO_ZOOM);
    ASSERT_EQ_INT(mk.micro_calls, 1);

    /* 9. Persistent Self-Learning RosieIconAtlas (CRC32 save/load + live RGB888 dHash verification!) */
    uint8_t *icon_rgb = (uint8_t *)calloc(320u * 240u * 3u, 1u);
    ASSERT_TRUE(icon_rgb != NULL);
    /* Draw a distinct geometric icon glyph at (100, 100) */
    for (int y = 88; y < 112; y++) {
        for (int x = 88; x < 112; x++) {
            uint8_t v = ((x - 88) < 12) ? 230u : 40u;
            if (y == 99 || y == 100) v = 250u;
            icon_rgb[(y * 320 + x) * 3 + 0] = v;
            icon_rgb[(y * 320 + x) * 3 + 1] = (uint8_t)(v / 2u);
            icon_rgb[(y * 320 + x) * 3 + 2] = 180u;
        }
    }
    /* Compute exact dHash via RGBA extract so atlas entry matches live RGB pixels */
    uint8_t rgba_patch[28u * 28u * 4u];
    for (int y = 0; y < 28; y++) {
        for (int x = 0; x < 28; x++) {
            const uint8_t *sp = icon_rgb + ((size_t)(86 + y) * 320u + (size_t)(86 + x)) * 3u;
            uint8_t *dp = rgba_patch + ((size_t)y * 28u + (size_t)x) * 4u;
            dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2]; dp[3] = 255u;
        }
    }
    RosieCuPatchDesc pdesc;
    ASSERT_TRUE(rosie_cu_reid_extract(rgba_patch, 28, 28, 28 * 4, (RosieCuRect){ 0, 0, 28, 28 }, &pdesc));
    uint64_t dh = pdesc.grad_dhash ? pdesc.grad_dhash : pdesc.brief[0];
    ASSERT_TRUE(dh != 0ULL);

    RosieIconAtlas atlas;
    memset(&atlas, 0, sizeof(atlas));
    atlas.count = 1u;
    rosie_strlcpy(atlas.entries[0].app_id, "blender", sizeof(atlas.entries[0].app_id));
    atlas.entries[0].icon_dhash64 = dh;
    rosie_strlcpy(atlas.entries[0].tooltip, "Orthographic Projection", sizeof(atlas.entries[0].tooltip));
    atlas.entries[0].last_x = 100;
    atlas.entries[0].last_y = 100;
    atlas.entries[0].hits   = 1u;

    char atlas_path[256];
    snprintf(atlas_path, sizeof(atlas_path), "/tmp/rosie_test_atlas_%lld.bin", (long long)rosie_time_monotonic_us());
    ASSERT_TRUE(rosie_cu_atlas_save(&atlas, atlas_path));

    RosieIconAtlas loaded;
    memset(&loaded, 0, sizeof(loaded));
    ASSERT_TRUE(rosie_cu_atlas_load(&loaded, atlas_path));
    ASSERT_EQ_INT((int)loaded.count, 1);

    int32_t lx = -1, ly = -1;
    float lsc = 0.0f;
    ASSERT_TRUE(rosie_cu_atlas_find_by_query(&loaded, "blender", "Activate orthographic projection",
                                             icon_rgb, 320, 240, &lx, &ly, &lsc));
    ASSERT_EQ_INT(lx, 100);
    ASSERT_EQ_INT(ly, 100);
    ASSERT_TRUE(lsc >= 0.95f);

    /* Mutate the icon pixels (simulate window resize/layout change) -> live dHash guard MUST reject stale entry! */
    memset(icon_rgb, 128, 320u * 240u * 3u);
    ASSERT_TRUE(!rosie_cu_atlas_find_by_query(&loaded, "blender", "Activate orthographic projection",
                                              icon_rgb, 320, 240, &lx, &ly, &lsc));
    remove(atlas_path);
    free(icon_rgb);

    /* 10. Live Agent Post-Click No-Op Verification + Automatic Single Runner-Up Retry! */
    g_m25_clicks = 0; g_m25_last_cx = -1; g_m25_last_cy = -1;
    static const RosieCuInputBackend k_m25_in = { .name = "mock-in", .click = m25_mock_click };
    int m25_step = 0;
    RosieAgentHost ahost;
    memset(&ahost, 0, sizeof(ahost));
    ahost.name                = "m25-verify-host";
    ahost.capture_scene       = ma_capture_scene;
    ahost.visual_ground       = m25_mock_vground;
    ahost.verify_visual_click = m25_mock_verify_click;
    ahost.input               = &k_m25_in;
    ahost.decide_next         = m25_mock_decide;
    ahost.sleep_ms            = ma_sleep_zero;
    RosieAgent *ag = rosie_agent_new(&ahost, &m25_step);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Click the icon", 4u));
    for (int i = 0; i < 200 && rosie_agent_get_state(ag) != ROSIE_AGENT_DONE; i++) rosie_sleep_ms(5);
    ASSERT_EQ_INT(rosie_agent_get_state(ag), ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(g_m25_clicks, 2); /* 1 initial no-op click (100,100) + 1 runner-up recovery click (220,330)! */
    ASSERT_EQ_INT(g_m25_last_cx, 220);
    ASSERT_EQ_INT(g_m25_last_cy, 330);
    rosie_agent_free(ag);

    free(img);
    return true;
}

/* ---------- Milestone 26: Configurable VRAM-Aware RAM Offloading & Hybrid OCR Fast-Path Gate ---------- */

static bool test_core_m26_vram_ram_offload_and_hybrid_ocr_fastpath_gate(void) {
    /* 1. Config defaults + TOML round-trip for gpu_layers ("auto"/"all"/"cpu"/int), ram_offload, vram_reserve_mb, vision_gpu_layers */
    char tmp_cfg[256];
    snprintf(tmp_cfg, sizeof(tmp_cfg), "/tmp/rosie_test_m26_cfg_%lld.toml", (long long)rosie_time_monotonic_us());
    remove(tmp_cfg);

    RosieConfig def_cfg = {0};
    rosie_config_load(&def_cfg, tmp_cfg, NULL, NULL);
    ASSERT_EQ_INT(def_cfg.llm_gpu_layers, ROSIE_GPU_LAYERS_AUTO);
    ASSERT_TRUE(def_cfg.llm_ram_offload);
    ASSERT_EQ_INT(def_cfg.llm_vram_reserve_mb, 1024);
    ASSERT_EQ_INT(def_cfg.agent_vision_gpu_layers, ROSIE_GPU_LAYERS_AUTO);
    rosie_config_clear(&def_cfg);

    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "llm", "gpu_layers", "\"all\""));
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "llm", "ram_offload", "false"));
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "llm", "vram_reserve_mb", "1536"));
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_gpu_layers", "24"));
    RosieConfig cfg = {0};
    rosie_config_load(&cfg, tmp_cfg, NULL, NULL);
    ASSERT_EQ_INT(cfg.llm_gpu_layers, ROSIE_GPU_LAYERS_ALL);
    ASSERT_TRUE(!cfg.llm_ram_offload);
    ASSERT_EQ_INT(cfg.llm_vram_reserve_mb, 1536);
    ASSERT_EQ_INT(cfg.agent_vision_gpu_layers, 24);
    rosie_config_clear(&cfg);

    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "llm", "gpu_layers", "\"cpu\""));
    ASSERT_TRUE(rosie_config_write_key(tmp_cfg, "agent", "vision_gpu_layers", "\"auto\""));
    memset(&cfg, 0, sizeof(cfg));
    rosie_config_load(&cfg, tmp_cfg, NULL, NULL);
    ASSERT_EQ_INT(cfg.llm_gpu_layers, 0);
    ASSERT_EQ_INT(cfg.agent_vision_gpu_layers, ROSIE_GPU_LAYERS_AUTO);
    rosie_config_clear(&cfg);
    remove(tmp_cfg);

    /* 2. Pure-C17 VRAM-aware GPU/RAM layer planner across 4B/8B/30B-A3B & 4GB/8GB/16GB GPUs (F16 KV!) */
    const uint64_t GiB = 1024ULL * 1024ULL * 1024ULL;

    /* 2a. 16 GB GPU (9.3 GiB free alongside Gemma 4) + 8B Q4_K_M (5.0 GiB + 1.07 GiB F16 mmproj) -> 100% GPU! */
    RosieVramPlanInput in_fit = {
        .model_file_bytes   = 5ULL * GiB,
        .mmproj_file_bytes  = 1100ULL * 1024ULL * 1024ULL,
        .n_ctx              = 6144u,
        .total_layers       = 36u,
        .vram_free_mb       = 9300ULL,
        .ram_total_mb       = 16384ULL,
        .vram_reserve_mb    = 1024u,
        .requested_layers   = ROSIE_GPU_LAYERS_AUTO,
        .allow_ram_offload  = true,
        .keep_mmproj_on_gpu = true,
    };
    RosieVramPlan p_fit = rosie_hw_plan_vram_offload(&in_fit);
    ASSERT_EQ_INT(p_fit.gpu_layers, 999);
    ASSERT_EQ_INT(p_fit.ram_layers, 0);
    ASSERT_TRUE(p_fit.mmproj_on_gpu && !p_fit.offloaded_to_ram);

    /* 2b. 16 GB GPU (9.3 GiB free) + 30B-A3B MoE (17.5 GiB + 1.07 GiB mmproj, 48 layers) -> clean GPU+RAM split! */
    RosieVramPlanInput in_30b = in_fit;
    in_30b.model_file_bytes = 17920ULL * 1024ULL * 1024ULL;
    in_30b.total_layers     = 48u;
    RosieVramPlan p_30b = rosie_hw_plan_vram_offload(&in_30b);
    ASSERT_TRUE(p_30b.offloaded_to_ram && p_30b.mmproj_on_gpu);
    ASSERT_TRUE(p_30b.gpu_layers >= 8 && p_30b.gpu_layers <= 20);
    ASSERT_EQ_INT(p_30b.gpu_layers + p_30b.ram_layers, 48);
    ASSERT_TRUE(p_30b.est_vram_used_mb <= (in_30b.vram_free_mb - in_30b.vram_reserve_mb) + 64ULL);

    /* 2c. 8 GB GPU (6.8 GiB free) + 8B Q4_K_M (5.0 GiB + 1.07 GiB mmproj, 36 layers) -> partial RAM overflow! */
    RosieVramPlanInput in_8gb = in_fit;
    in_8gb.vram_free_mb    = 6800ULL;
    in_8gb.vram_reserve_mb = 768u;
    RosieVramPlan p_8gb = rosie_hw_plan_vram_offload(&in_8gb);
    ASSERT_TRUE(p_8gb.offloaded_to_ram && p_8gb.mmproj_on_gpu);
    ASSERT_TRUE(p_8gb.gpu_layers >= 20 && p_8gb.gpu_layers < 36);
    ASSERT_EQ_INT(p_8gb.gpu_layers + p_8gb.ram_layers, 36);

    /* 2d. 4 GB / tiny GPU (1.2 GiB free) -> safe pure-RAM fallback (zero OOM!) */
    RosieVramPlanInput in_tiny = in_fit;
    in_tiny.vram_free_mb = 1200ULL;
    RosieVramPlan p_tiny = rosie_hw_plan_vram_offload(&in_tiny);
    ASSERT_EQ_INT(p_tiny.gpu_layers, 0);
    ASSERT_TRUE(!p_tiny.mmproj_on_gpu && p_tiny.offloaded_to_ram);

    /* 2e. Explicit user overrides: disabled ram_offload -> 999; explicit 20 layers -> 20/16 split; 0 -> CPU */
    RosieVramPlanInput in_off = in_8gb;
    in_off.allow_ram_offload = false;
    ASSERT_EQ_INT(rosie_hw_plan_vram_offload(&in_off).gpu_layers, 999);

    RosieVramPlanInput in_pin = in_30b;
    in_pin.requested_layers = 20;
    RosieVramPlan p_pin = rosie_hw_plan_vram_offload(&in_pin);
    ASSERT_EQ_INT(p_pin.gpu_layers, 20);
    ASSERT_EQ_INT(p_pin.ram_layers, 28);
    ASSERT_TRUE(p_pin.offloaded_to_ram);

    RosieVramPlanInput in_cpu = in_fit;
    in_cpu.requested_layers = 0;
    RosieVramPlan p_cpu = rosie_hw_plan_vram_offload(&in_cpu);
    ASSERT_EQ_INT(p_cpu.gpu_layers, 0);
    ASSERT_TRUE(!p_cpu.mmproj_on_gpu);

    /* 3. Hybrid OCR Fast-Path Precision Gate (blocks partial-word hijacks, allows exact/multi-word/quoted!) */
    RosieSceneGraph sc;
    rosie_scene_init(&sc, 1u, 3840, 2160, "pro_app", "Workspace", 0ULL);
    RosieSceneNode n_ins = { .role = ROSIE_ROLE_TEXT_BLOCK, .rect = { 400, 20, 60, 20 }, .source_mask = ROSIE_SRC_OCR, .label = "Insert" };
    RosieSceneNode n_and = { .role = ROSIE_ROLE_TEXT_BLOCK, .rect = { 100, 20, 80, 20 }, .source_mask = ROSIE_SRC_OCR, .label = "Android" };
    RosieSceneNode n_pkg = { .role = ROSIE_ROLE_TEXT_BLOCK, .rect = { 1700, 1660, 180, 28 }, .source_mask = ROSIE_SRC_OCR, .label = "Python Packages" };
    RosieSceneNode n_clp = { .role = ROSIE_ROLE_TEXT_BLOCK, .rect = { 140, 48, 70, 22 }, .source_mask = ROSIE_SRC_OCR, .label = "Clipboard" };
    RosieSceneNode n_sav = { .role = ROSIE_ROLE_TEXT_BLOCK, .rect = { 200, 200, 80, 24 }, .source_mask = ROSIE_SRC_OCR, .label = "Save As" };
    rosie_scene_upsert_node(&sc, &n_ins, 0.5f);
    rosie_scene_upsert_node(&sc, &n_and, 0.5f);
    rosie_scene_upsert_node(&sc, &n_pkg, 0.5f);
    rosie_scene_upsert_node(&sc, &n_clp, 0.5f);
    rosie_scene_upsert_node(&sc, &n_sav, 0.5f);

    /* Partial 1-word matches MUST be rejected so 4B Gemma 4 never hijacks icon clicks! */
    ASSERT_TRUE(!rosie_cu_ground_should_try_ocr_fastpath(&sc, "insert legend to plot"));
    ASSERT_TRUE(!rosie_cu_ground_should_try_ocr_fastpath(&sc, "insert text box"));
    ASSERT_TRUE(!rosie_cu_ground_should_try_ocr_fastpath(&sc, "open contacts of the android machine"));
    /* Non-text widgets, spatial offsets, and sub-character queries MUST bypass upfront OCR-SoM
     * even when a quoted text landmark exists in the scene! */
    ASSERT_TRUE(!rosie_cu_ground_should_try_ocr_fastpath(&sc, "Click the \"Save As\" checkbox next to it"));
    ASSERT_TRUE(!rosie_cu_ground_should_try_ocr_fastpath(&sc, "Click the orange toggle on the top-right of \"Save As\""));
    ASSERT_TRUE(!rosie_cu_ground_should_try_ocr_fastpath(&sc, "Click the \"X\" button at the top right corner of \"Save As\""));
    ASSERT_TRUE(!rosie_cu_ground_should_try_ocr_fastpath(&sc, "Click on the exclamation mark of \"Save As\""));
    ASSERT_TRUE(!rosie_cu_ground_should_try_ocr_fastpath(&sc, "Click on the letter 'S' in \"Save As\""));
    ASSERT_TRUE(!rosie_cu_ground_should_try_ocr_fastpath(&sc, "Click the \"Save As\" dropdown menu"));
    ASSERT_TRUE(!rosie_cu_ground_should_try_ocr_fastpath(&sc, "Click the place right after \"Save As\""));
    ASSERT_TRUE(!rosie_cu_ground_should_try_ocr_fastpath(&sc, "Click \"Save\" in the menu"));
    /* Plain text labels (multi-word exact, single-word exact, quoted text) MUST still pass! */
    ASSERT_TRUE(rosie_cu_ground_should_try_ocr_fastpath(&sc, "add python packages in pycharm"));
    ASSERT_TRUE(rosie_cu_ground_should_try_ocr_fastpath(&sc, "clipboard"));
    ASSERT_TRUE(rosie_cu_ground_should_try_ocr_fastpath(&sc, "Click \"Save As\" in the menu"));

    /* Default hybrid split: Specialist owns 100% of visual clicks unless vision_ocr_fastpath = true */
    RosieConfig fp_def = {0};
    rosie_config_load(&fp_def, "/nonexistent_m26_ocr_fp.toml", NULL, NULL);
    ASSERT_TRUE(!fp_def.agent_vision_ocr_fastpath);
    rosie_config_clear(&fp_def);

    const char *tmp_fp = "/tmp/rosie_m26_ocr_fp.toml";
    remove(tmp_fp);
    ASSERT_TRUE(rosie_config_write_key(tmp_fp, "agent", "vision_ocr_fastpath", "true"));
    RosieConfig fp_cfg = {0};
    rosie_config_load(&fp_cfg, tmp_fp, NULL, NULL);
    ASSERT_TRUE(fp_cfg.agent_vision_ocr_fastpath);
    rosie_config_clear(&fp_cfg);
    remove(tmp_fp);

    return true;
}

typedef struct {
    int  step;
    int  switch_tab_calls;
    int  drag_calls;
    int  rclick_calls;
    int  dclick_calls;
    int  look_calls;
    int  seen_stale_warning_after_nav;
    int  last_drag[4];
    bool mode_reload_loop;
    char cur_url[128];
    bool restricted;
} M27Mock;

static M27Mock *g_m27 = NULL;

static bool m27_input_click(int32_t x, int32_t y, int btn, bool dbl) {
    (void)x; (void)y;
    if (!g_m27) return false;
    if (btn == 3) g_m27->rclick_calls++;
    if (dbl)      g_m27->dclick_calls++;
    return true;
}
static bool m27_input_drag(int32_t x1, int32_t y1, int32_t x2, int32_t y2, uint32_t ms) {
    (void)ms;
    if (!g_m27) return false;
    g_m27->drag_calls++;
    g_m27->last_drag[0] = x1; g_m27->last_drag[1] = y1;
    g_m27->last_drag[2] = x2; g_m27->last_drag[3] = y2;
    return true;
}
static bool m27_bridge_avail(void *ctx) { (void)ctx; return true; }
static bool m27_bridge_switch_tab(void *ctx, const char *q) {
    M27Mock *m = (M27Mock *)ctx;
    m->switch_tab_calls++;
    if (q && strstr(q, "Drive")) {
        rosie_strlcpy(m->cur_url, "https://drive.google.com/drive/u/0/home", sizeof(m->cur_url));
        m->restricted = false;
        return true;
    }
    return false;
}
static bool m27_bridge_click(void *ctx, uint32_t eid, const char *lbl) {
    (void)ctx; (void)eid; (void)lbl;
    return true;
}
static bool m27_capture_scene(void *ctx, RosieSceneGraph *sc, uint32_t *ct) {
    M27Mock *m = (M27Mock *)ctx;
    if (ct) *ct = 1u;
    rosie_scene_init(sc, 100u, 1920, 1080, "firefox", m->restricted ? "Warning: Security Risk" : "Google Drive", 0u);
    rosie_strlcpy(sc->url, m->cur_url, sizeof(sc->url));
    sc->page_restricted = m->restricted;
    sc->n_tabs = 2u;
    sc->tabs[0] = (RosieSceneTab){ .id = 1u, .active = m->restricted, .title = "Warning: Security Risk", .url = "https://google-drive.com/" };
    sc->tabs[1] = (RosieSceneTab){ .id = 2u, .active = !m->restricted, .title = "Google Drive", .url = "https://drive.google.com/drive/u/0/home" };
    if (!m->restricted) {
        RosieSceneNode n = {0};
        n.role = ROSIE_ROLE_BUTTON; n.source_mask = ROSIE_SRC_BRIDGE; n.bridge_elem_id = 2u;
        n.state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED;
        n.rect = (RosieCuRect){ 40, 80, 120, 36 };
        rosie_strlcpy(n.label, "Drive", sizeof(n.label));
        rosie_scene_upsert_node(sc, &n, 0.7f);
    }
    /* Flip node count slightly on reload-loop test to prove LoopGuard catches reload loops too! */
    if (m->mode_reload_loop && (m->step % 2 == 1)) {
        RosieSceneNode n2 = {0};
        n2.role = ROSIE_ROLE_LINK; n2.source_mask = ROSIE_SRC_BRIDGE; n2.bridge_elem_id = 3u;
        n2.state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED;
        n2.rect = (RosieCuRect){ 200, 80, 80, 32 };
        rosie_strlcpy(n2.label, "Home", sizeof(n2.label));
        rosie_scene_upsert_node(sc, &n2, 0.7f);
    }
    rosie_scene_finalize(sc, NULL, NULL);
    return true;
}
static bool m27_look(void *ctx, const char *q, const RosieCuRect *roi, char *out, size_t cap) {
    (void)q; (void)roi;
    M27Mock *m = (M27Mock *)ctx;
    m->look_calls++;
    rosie_strlcpy(out, m->restricted ? "SSL Security Warning page shown" : "Google Drive files shown", cap);
    return true;
}
static bool m27_visual_ground(void *ctx, const char *q, int32_t *x, int32_t *y) {
    (void)ctx;
    if (q && strstr(q, "slider")) { *x = 300; *y = 400; return true; }
    if (q && strstr(q, "end"))    { *x = 700; *y = 400; return true; }
    *x = 500; *y = 500;
    return true;
}
static bool m27_decide(void *ctx, const char *sys, const char *prompt, char *raw, size_t cap) {
    (void)sys;
    M27Mock *m = (M27Mock *)ctx;
    if (m->mode_reload_loop) {
        m->step++;
        rosie_strlcpy(raw, "{\"thought\":\"click logo\",\"action\":\"CLICK\",\"id\":1,\"arg\":\"\"}", cap);
        return true;
    }
    if (m->step == 0) {
        /* Step 1: on restricted page -> auto-look ran, OPEN_TABS must be visible -> SWITCH_TAB! */
        if (!strstr(prompt, "OPEN_TABS:") || !strstr(prompt, "PAGE_NOTE:")) return false;
        m->step++;
        rosie_strlcpy(raw, "{\"thought\":\"switch to drive tab\",\"action\":\"SWITCH_TAB\",\"id\":0,\"arg\":\"Drive\"}", cap);
        return true;
    }
    if (m->step == 1) {
        /* Step 2: AFTER SWITCH_TAB to Drive, stale SSL warning text MUST be invalidated! */
        if (strstr(prompt, "SSL Security Warning") != NULL) {
            m->seen_stale_warning_after_nav = 1;
        }
        m->step++;
        rosie_strlcpy(raw, "{\"thought\":\"drag slider\",\"action\":\"DRAG\",\"id\":0,\"arg\":\"volume slider\",\"arg2\":\"right end\"}", cap);
        return true;
    }
    if (m->step == 2) {
        m->step++;
        rosie_strlcpy(raw, "{\"thought\":\"right click\",\"action\":\"RIGHT_CLICK\",\"id\":1,\"arg\":\"\"}", cap);
        return true;
    }
    m->step++;
    rosie_strlcpy(raw, "{\"thought\":\"all done\",\"action\":\"DONE\",\"id\":0,\"arg\":\"Switched to Drive and adjusted slider\"}", cap);
    return true;
}

static bool test_core_m27_tabs_pointer_tools_and_loop_guard(void) {
    /* 1) Bridge observe JSON parser: restricted SSL page + open tabs[] */
    RosieSceneGraph sc = {0};
    rosie_scene_init(&sc, 1u, 1920, 1080, "firefox", "", 0u);
    const char *obs_json =
        "{\"id\":7,\"ok\":true,\"restricted\":true,\"url\":\"https://google-drive.com/\","
        "\"title\":\"Warning: Security Risk\",\"tabs\":["
        "{\"index\":1,\"active\":true,\"title\":\"Warning: Security Risk\",\"url\":\"https://google-drive.com/\"},"
        "{\"index\":2,\"active\":false,\"title\":\"Google Drive\",\"url\":\"https://drive.google.com/drive/u/0/home\"}"
        "],\"elements\":[]}";
    ASSERT_TRUE(rosie_cu_bridge_parse_observe_json(obs_json, &sc));
    ASSERT_TRUE(sc.page_restricted);
    ASSERT_EQ_INT((int)sc.n_tabs, 2);
    ASSERT_TRUE(sc.tabs[0].active && !sc.tabs[1].active);
    ASSERT_STR_EQ(sc.tabs[1].title, "Google Drive");

    /* 2) Action parser for new tools: SWITCH_TAB, NEW_TAB, CLOSE_TAB, DOUBLE_CLICK, RIGHT_CLICK, DRAG */
    RosieAgentAction a = {0};
    ASSERT_TRUE(rosie_agent_parse_action("{\"action\":\"SWITCH_TAB\",\"arg\":\"Drive\"}", &a));
    ASSERT_EQ_INT((int)a.kind, (int)ROSIE_AG_SWITCH_TAB);
    ASSERT_TRUE(rosie_agent_parse_action("{\"action\":\"NEW_TAB\",\"arg\":\"https://example.com\"}", &a));
    ASSERT_EQ_INT((int)a.kind, (int)ROSIE_AG_NEW_TAB);
    ASSERT_TRUE(rosie_agent_parse_action("{\"action\":\"CLOSE_TAB\",\"arg\":\"\"}", &a));
    ASSERT_EQ_INT((int)a.kind, (int)ROSIE_AG_CLOSE_TAB);
    ASSERT_TRUE(rosie_agent_parse_action("{\"action\":\"DOUBLE_CLICK\",\"id\":3}", &a));
    ASSERT_EQ_INT((int)a.kind, (int)ROSIE_AG_DOUBLE_CLICK);
    ASSERT_TRUE(rosie_agent_parse_action("{\"action\":\"RIGHT_CLICK\",\"arg\":\"folder icon\"}", &a));
    ASSERT_EQ_INT((int)a.kind, (int)ROSIE_AG_RIGHT_CLICK);
    ASSERT_TRUE(rosie_agent_parse_action("{\"action\":\"DRAG\",\"arg\":\"500,400\",\"arg2\":\"900,400\"}", &a));
    ASSERT_EQ_INT((int)a.kind, (int)ROSIE_AG_DRAG);

    /* 3) Full E2E: Auto-Visual on restricted page -> SWITCH_TAB -> Stale Perception Invalidated -> DRAG via Vision -> RIGHT_CLICK -> DONE */
    M27Mock mock = {0};
    rosie_strlcpy(mock.cur_url, "https://google-drive.com/", sizeof(mock.cur_url));
    mock.restricted = true;
    g_m27 = &mock;
    RosieCuInputBackend ib = { .name = "m27-in", .click = m27_input_click, .drag = m27_input_drag };
    RosieAgentHost host = {
        .name              = "m27-host",
        .capture_scene     = m27_capture_scene,
        .visual_ground     = m27_visual_ground,
        .look_screen       = m27_look,
        .decide_next       = m27_decide,
        .input             = &ib,
        .bridge_available  = m27_bridge_avail,
        .bridge_switch_tab = m27_bridge_switch_tab,
        .bridge_click      = m27_bridge_click,
    };
    RosieAgent *ag = rosie_agent_new(&host, &mock);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Switch to Google Drive tab and drag volume slider", 12u));
    for (int i = 0; i < 120 && rosie_agent_get_state(ag) == ROSIE_AGENT_RUNNING; i++) rosie_sleep_ms(20);
    ASSERT_EQ_INT((int)rosie_agent_get_state(ag), (int)ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(mock.look_calls, 1); /* auto-visual fallback ran once on restricted page! */
    ASSERT_EQ_INT(mock.switch_tab_calls, 1);
    ASSERT_EQ_INT(mock.seen_stale_warning_after_nav, 0); /* stale SSL warning wiped immediately! */
    ASSERT_EQ_INT(mock.drag_calls, 1);
    ASSERT_EQ_INT(mock.last_drag[0], 300);
    ASSERT_EQ_INT(mock.last_drag[2], 700);
    ASSERT_EQ_INT(mock.rclick_calls, 1);
    rosie_agent_free(ag);

    /* 4) Hard C17 Same-URL Reload-Loop Guard (stops in <= 4 steps instead of 20!) */
    memset(&mock, 0, sizeof(mock));
    rosie_strlcpy(mock.cur_url, "https://drive.google.com/drive/u/0/home", sizeof(mock.cur_url));
    mock.restricted = false;
    mock.mode_reload_loop = true;
    ag = rosie_agent_new(&host, &mock);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Click Drive logo repeatedly", 12u));
    for (int i = 0; i < 120 && rosie_agent_get_state(ag) == ROSIE_AGENT_RUNNING; i++) rosie_sleep_ms(20);
    ASSERT_EQ_INT((int)rosie_agent_get_state(ag), (int)ROSIE_AGENT_FAILED);
    ASSERT_TRUE(mock.step <= 4); /* hard loop breaker aborted cleanly instead of burning 20 steps! */
    rosie_agent_free(ag);
    g_m27 = NULL;
    return true;
}

typedef struct {
    int  look_calls;
    int  step;
    int  saw_auto_look_text;
    int  saw_native_vision_tools;
    int  saw_sparse_native_hint;
    char app_id[32];
    int  n_nodes;
} M28Mock;

static bool m28_capture_scene(void *ctx, RosieSceneGraph *out, uint32_t *changed) {
    M28Mock *m = (M28Mock *)ctx;
    rosie_scene_init(out, 28u, 1920, 1080, m->app_id, "Blender 4.3 - Scene.blend", 2801u);
    if (m->n_nodes > 0) {
        RosieSceneNode n = {0};
        n.role = ROSIE_ROLE_BUTTON;
        n.source_mask = ROSIE_SRC_A11Y;
        n.state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED;
        rosie_strlcpy(n.label, "File", sizeof(n.label));
        n.rect = (RosieCuRect){ 10, 10, 40, 24 };
        rosie_scene_upsert_node(out, &n, 0.7f);
    }
    rosie_scene_finalize(out, NULL, NULL);
    if (changed) *changed = 1u;
    return true;
}

static bool m28_look(void *ctx, const char *q, const RosieCuRect *roi, char *out, size_t cap) {
    (void)q; (void)roi;
    M28Mock *m = (M28Mock *)ctx;
    m->look_calls++;
    rosie_strlcpy(out, "Blender 3D Viewport with Outliner on right and Cube selected.", cap);
    return true;
}

static bool m28_decide(void *ctx, const char *sys, const char *prompt, char *raw, size_t cap) {
    (void)sys;
    M28Mock *m = (M28Mock *)ctx;
    if (strstr(prompt, "Blender 3D Viewport") != NULL) m->saw_auto_look_text = 1;
    if (strstr(prompt, "FIND_CLICK / DOUBLE_CLICK / RIGHT_CLICK / DRAG") != NULL) m->saw_native_vision_tools = 1;
    if (strstr(prompt, "NATIVE_VISUAL_HINT:") != NULL) m->saw_sparse_native_hint = 1;
    m->step++;
    rosie_strlcpy(raw, "{\"thought\":\"done\",\"action\":\"DONE\",\"id\":0,\"arg\":\"Inspected native app\"}", cap);
    return true;
}

static bool test_core_m28_live_chat_context_and_native_visual(void) {
    /* 1) Live Desktop Context injection inside Voice Chat (`rosie_chat_build_prompt_ex`) */
    RosieChatSession chat;
    rosie_chat_init(&chat);
    rosie_chat_start(&chat, "en");
    rosie_chat_append(&chat, ROSIE_CHAT_ROLE_USER, "Hey Rosie");
    rosie_chat_append(&chat, ROSIE_CHAT_ROLE_ASSISTANT, "Hey! What are we working on?");

    char pbuf[2048] = "";
    const char *dctx =
        "  ACTIVE_APP: blender | ACTIVE_WINDOW_TITLE: Scene.blend - Blender\n"
        "  OPEN_WINDOWS:\n"
        "  - [blender] Scene.blend - Blender\n"
        "  - [firefox] Google Drive\n";
    rosie_chat_build_prompt_ex(&chat, "What window am I in right now?", NULL, dctx, NULL, pbuf, sizeof(pbuf));
    ASSERT_TRUE(strstr(pbuf, "DESKTOP_CONTEXT:") != NULL);
    ASSERT_TRUE(strstr(pbuf, "ACTIVE_APP: blender") != NULL);
    ASSERT_TRUE(strstr(pbuf, "OPEN_WINDOWS:") != NULL);
    ASSERT_TRUE(strstr(pbuf, "USER_NOW: What window am I in right now?") != NULL);

    /* Backwards-compatible wrapper omits DESKTOP_CONTEXT cleanly */
    char pbuf_compat[2048] = "";
    rosie_chat_build_prompt(&chat, "Hello again", NULL, NULL, pbuf_compat, sizeof(pbuf_compat));
    ASSERT_TRUE(strstr(pbuf_compat, "DESKTOP_CONTEXT:") == NULL);
    ASSERT_TRUE(strstr(pbuf_compat, "USER_NOW: Hello again") != NULL);

    /* 2) Universal Native-App 0-A11y Auto-Visual Fallback (non-browser: url == "", app_id == "blender") */
    M28Mock mock = {0};
    rosie_strlcpy(mock.app_id, "blender", sizeof(mock.app_id));
    mock.n_nodes = 0;
    RosieAgentHost host = {
        .name          = "m28-host",
        .capture_scene = m28_capture_scene,
        .look_screen   = m28_look,
        .decide_next   = m28_decide,
    };
    RosieAgent *ag = rosie_agent_new(&host, &mock);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Check Blender viewport", 4u));
    for (int i = 0; i < 80 && rosie_agent_get_state(ag) == ROSIE_AGENT_RUNNING; i++) rosie_sleep_ms(20);
    ASSERT_EQ_INT((int)rosie_agent_get_state(ag), (int)ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(mock.look_calls, 1);
    ASSERT_EQ_INT(mock.saw_auto_look_text, 1);
    ASSERT_EQ_INT(mock.saw_native_vision_tools, 1);
    rosie_agent_free(ag);

    /* 3) Sparse Native-App (n_nodes == 1, url == "") emits NATIVE_VISUAL_HINT without unnecessary auto-look */
    memset(&mock, 0, sizeof(mock));
    rosie_strlcpy(mock.app_id, "gimp", sizeof(mock.app_id));
    mock.n_nodes = 1;
    ag = rosie_agent_new(&host, &mock);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Select brush tool in GIMP", 4u));
    for (int i = 0; i < 80 && rosie_agent_get_state(ag) == ROSIE_AGENT_RUNNING; i++) rosie_sleep_ms(20);
    ASSERT_EQ_INT((int)rosie_agent_get_state(ag), (int)ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(mock.look_calls, 0);
    ASSERT_EQ_INT(mock.saw_sparse_native_hint, 1);
    rosie_agent_free(ag);

    /* 4) Terminal apps (e.g. kitty) MUST skip auto-look even when n_nodes == 0 */
    memset(&mock, 0, sizeof(mock));
    rosie_strlcpy(mock.app_id, "kitty", sizeof(mock.app_id));
    mock.n_nodes = 0;
    ag = rosie_agent_new(&host, &mock);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Check git status in terminal", 4u));
    for (int i = 0; i < 80 && rosie_agent_get_state(ag) == ROSIE_AGENT_RUNNING; i++) rosie_sleep_ms(20);
    ASSERT_EQ_INT((int)rosie_agent_get_state(ag), (int)ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(mock.look_calls, 0);
    rosie_agent_free(ag);
    return true;
}

static bool test_core_m29_memory_pipelined_tts_and_portable_ctx(void) {
    /* 1) Persistent Cross-Session User Memory (upsert, dedup, forget, save/reload, prompt budget) */
    char mpath[256];
    snprintf(mpath, sizeof(mpath), "/tmp/rosie_test_usermem_%lld.jsonl",
             (long long)rosie_time_monotonic_us());
    remove(mpath);

    RosieUserMemory mem;
    rosie_usermem_init(&mem, mpath);
    ASSERT_TRUE(rosie_usermem_remember_note(&mem, "browser = Firefox on workspace 2"));
    ASSERT_TRUE(rosie_usermem_remember_note(&mem, "repo=~/Projects/Personal/volly"));
    ASSERT_TRUE(rosie_usermem_upsert(&mem, "Browser", "Firefox Nightly on workspace 2", "preference"));
    ASSERT_EQ_INT((int)mem.count, 2); /* case-insensitive key dedup */
    ASSERT_TRUE(rosie_usermem_save(&mem));

    RosieUserMemory reloaded;
    rosie_usermem_init(&reloaded, mpath);
    ASSERT_TRUE(rosie_usermem_load(&reloaded));
    ASSERT_EQ_INT((int)reloaded.count, 2);

    char mbuf[512] = "";
    ASSERT_TRUE(rosie_usermem_format_prompt(&reloaded, mbuf, sizeof(mbuf)) > 0u);
    ASSERT_TRUE(strstr(mbuf, "USER_MEMORY:") != NULL);
    ASSERT_TRUE(strstr(mbuf, "Firefox Nightly on workspace 2") != NULL);
    ASSERT_TRUE(strstr(mbuf, "~/Projects/Personal/volly") != NULL);

    ASSERT_EQ_INT((int)rosie_usermem_forget(&reloaded, "volly"), 1);
    ASSERT_EQ_INT((int)reloaded.count, 1);
    remove(mpath);

    /* 2) Pipelined TTS sentence splitter (splits 2-sentence >85-char replies, ignores decimals & Dr.) */
    const char *two_sent =
        "Sure, I checked Dr. Smith's folder and you used 10.98 GB out of 15 GB. Would you like me to clean old backups?";
    char c1[260] = "", c2[260] = "";
    const char *p = rosie_tts_next_chunk(two_sent, c1, sizeof(c1), true, true);
    ASSERT_TRUE(p != NULL && *p != '\0');
    ASSERT_TRUE(strstr(c1, "Dr. Smith") != NULL);
    ASSERT_TRUE(strstr(c1, "10.98 GB out of 15 GB.") != NULL);
    ASSERT_TRUE(strstr(c1, "Would you like") == NULL);
    p = rosie_tts_next_chunk(p, c2, sizeof(c2), false, true);
    ASSERT_TRUE(p != NULL);
    ASSERT_TRUE(strstr(c2, "Would you like me to clean old backups?") != NULL);

    /* Short single-sentence reply stays in one chunk */
    char cs[260] = "";
    const char *ps = rosie_tts_next_chunk("Sure, opening Google Drive now.", cs, sizeof(cs), true, true);
    ASSERT_TRUE(ps != NULL && *ps == '\0');
    ASSERT_STR_EQ(cs, "Sure, opening Google Drive now.");

    /* 3) Portable planner frame geometry & desktop context formatter */
    int32_t pw = 0, ph = 0;
    rosie_cu_planner_frame_dims(2560, 1440, false, &pw, &ph);
    ASSERT_EQ_INT(pw, 1120);
    ASSERT_EQ_INT(ph, 630); /* exact 16:9 aspect ratio! */
    rosie_cu_planner_frame_dims(2560, 1440, true, &pw, &ph);
    ASSERT_EQ_INT(pw, 1280);
    ASSERT_EQ_INT(ph, 720);
    ASSERT_TRUE(rosie_cu_app_is_browser("firefox"));
    ASSERT_TRUE(rosie_cu_app_is_browser("Brave-browser"));
    ASSERT_TRUE(!rosie_cu_app_is_browser("blender"));

    char dmod[16] = "", dtgt[64] = "";
    int dbtn = 0;
    rosie_cu_parse_drag_spec("shift+middle:400,300", dmod, sizeof(dmod), &dbtn, dtgt, sizeof(dtgt));
    ASSERT_STR_EQ(dmod, "shift");
    ASSERT_EQ_INT(dbtn, 2);
    ASSERT_STR_EQ(dtgt, "400,300");
    rosie_cu_parse_drag_spec("volume slider", dmod, sizeof(dmod), &dbtn, dtgt, sizeof(dtgt));
    ASSERT_STR_EQ(dmod, "");
    ASSERT_EQ_INT(dbtn, 1);
    ASSERT_STR_EQ(dtgt, "volume slider");

    /* 4) Chat remember / forget / micro_tool JSON parsing + prompt with USER_MEMORY */
    RosieChatReply crep;
    ASSERT_TRUE(rosie_chat_parse_reply(
        "{\"say\":\"Got it, I will remember that.\",\"task\":\"\",\"steer\":\"\",\"queue_op\":\"\","
        "\"remember\":\"editor=Neovim\",\"forget\":\"\",\"micro_tool\":\"\",\"look_cursor\":false,\"end_chat\":false}",
        &crep));
    ASSERT_STR_EQ(crep.remember, "editor=Neovim");
    ASSERT_TRUE(rosie_chat_parse_reply(
        "{\"say\":\"Pausing playback.\",\"micro_tool\":\"media_toggle\"}", &crep));
    ASSERT_STR_EQ(crep.micro_tool, "media_toggle");

    RosieChatSession csess;
    rosie_chat_init(&csess);
    rosie_chat_start(&csess, "en");
    char pbuf[1024] = "";
    rosie_chat_build_prompt_ctx(&csess, "What editor do I prefer?", NULL,
                                "  ACTIVE_APP: kitty | ACTIVE_WINDOW_TITLE: zsh\n",
                                "USER_MEMORY:\n  - editor: Neovim\n", NULL, pbuf, sizeof(pbuf));
    ASSERT_TRUE(strstr(pbuf, "USER_MEMORY:") != NULL);
    ASSERT_TRUE(strstr(pbuf, "editor: Neovim") != NULL);
    ASSERT_TRUE(strstr(pbuf, "DESKTOP_CONTEXT:") != NULL);
    return true;
}

typedef struct {
    int  step;
    int  scroll_x;
    int  scroll_y;
    int  scroll_dy;
    int  drag_btn;
    char drag_mod[16];
    int  drag_calls;
    int  saw_user_memory;
    int  saw_no_change_diff;
    int  saw_changed_diff;
    int  diff_calls;
} M30Mock;

static M30Mock *g_m30 = NULL;

static bool m30_scroll(int32_t x, int32_t y, int32_t dx, int32_t dy) {
    (void)dx;
    if (g_m30) { g_m30->scroll_x = x; g_m30->scroll_y = y; g_m30->scroll_dy = dy; }
    return true;
}
static bool m30_drag_ex(int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                        int button, const char *modifier, uint32_t duration_ms) {
    (void)x1; (void)y1; (void)x2; (void)y2; (void)duration_ms;
    if (g_m30) {
        g_m30->drag_calls++;
        g_m30->drag_btn = button;
        rosie_strlcpy(g_m30->drag_mod, modifier ? modifier : "", sizeof(g_m30->drag_mod));
    }
    return true;
}
static bool m30_click(int32_t x, int32_t y, int button, bool dbl) {
    (void)x; (void)y; (void)button; (void)dbl;
    return true;
}
static bool m30_capture_scene(void *ctx, RosieSceneGraph *sc, uint32_t *chg) {
    (void)ctx;
    rosie_scene_init(sc, 30u, 1920, 1080, "blender", "Blender 4.3 - Cube.blend", 3001u);
    RosieSceneNode n = {0};
    n.role = ROSIE_ROLE_BUTTON;
    n.source_mask = ROSIE_SRC_A11Y;
    n.state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED;
    n.rect = (RosieCuRect){ 1500, 120, 320, 400 };
    rosie_strlcpy(n.label, "Outliner", sizeof(n.label));
    rosie_scene_upsert_node(sc, &n, 0.8f);
    rosie_scene_finalize(sc, NULL, NULL);
    if (chg) *chg = 1u;
    return true;
}
static bool m30_visual_ground(void *ctx, const char *q, int32_t *x, int32_t *y) {
    (void)ctx;
    if (q && strstr(q, "outliner")) { *x = 1660; *y = 320; return true; }
    *x = 960; *y = 540;
    return true;
}
static bool m30_diff_after(void *ctx, RosieDiffResult *dres, char *new_txt, size_t cap) {
    M30Mock *m = (M30Mock *)ctx;
    m->diff_calls++;
    memset(dres, 0, sizeof(*dres));
    if (m->diff_calls == 1) {
        /* Simulate a dead click (0 visual change) to prove NO_VISUAL_CHANGE diagnostic! */
        dres->changed = false;
        dres->dirty_tiles = 0u;
        if (new_txt && cap > 0u) new_txt[0] = '\0';
    } else {
        dres->changed = true;
        dres->dirty_tiles = 12u;
        dres->changed_bbox = (RosieCuRect){ 1500, 140, 300, 360 };
        if (new_txt && cap > 0u) rosie_strlcpy(new_txt, "Camera Collection", cap);
    }
    return true;
}
static bool m30_decide(void *ctx, const char *sys, const char *prompt, char *raw, size_t cap) {
    (void)sys;
    M30Mock *m = (M30Mock *)ctx;
    if (strstr(prompt, "USER_MEMORY:") && strstr(prompt, "blender_orbit")) m->saw_user_memory = 1;
    if (strstr(prompt, "NO_VISUAL_CHANGE after")) m->saw_no_change_diff = 1;
    if (strstr(prompt, "changed bbox=(1500,140 300x360)")) m->saw_changed_diff = 1;
    if (m->step == 0) {
        m->step++;
        rosie_strlcpy(raw, "{\"thought\":\"click outliner\",\"action\":\"CLICK\",\"id\":1,\"arg\":\"\"}", cap);
        return true;
    }
    if (m->step == 1) {
        m->step++;
        rosie_strlcpy(raw, "{\"thought\":\"scroll outliner\",\"action\":\"SCROLL_AT\",\"arg\":\"outliner\",\"arg2\":\"down\",\"amount\":5}", cap);
        return true;
    }
    if (m->step == 2) {
        m->step++;
        rosie_strlcpy(raw, "{\"thought\":\"pan viewport\",\"action\":\"DRAG\",\"arg\":\"shift+middle:400,300\",\"arg2\":\"700,300\"}", cap);
        return true;
    }
    m->step++;
    rosie_strlcpy(raw, "{\"thought\":\"done\",\"action\":\"DONE\",\"arg\":\"Scrolled Outliner and panned viewport\"}", cap);
    return true;
}

static bool test_core_m30_scroll_at_mod_drag_click_diff_and_perception(void) {
    /* 1) Action parser checks for SCROLL_AT */
    RosieAgentAction act = {0};
    ASSERT_TRUE(rosie_agent_parse_action(
        "{\"action\":\"SCROLL_AT\",\"arg\":\"outliner\",\"arg2\":\"up\",\"amount\":6}", &act));
    ASSERT_EQ_INT((int)act.kind, (int)ROSIE_AG_SCROLL_AT);
    ASSERT_STR_EQ(act.arg1, "outliner");
    ASSERT_EQ_INT(act.scroll_dy, -6);

    /* 2) Full E2E native Blender run: USER_MEMORY -> dead CLICK diff -> SCROLL_AT -> Shift+Middle DRAG -> DONE */
    RosieUserMemory umem;
    rosie_usermem_init(&umem, NULL);
    ASSERT_TRUE(rosie_usermem_upsert(&umem, "blender_orbit", "Use shift+middle drag to pan", "preference"));

    M30Mock mock = {0};
    g_m30 = &mock;
    RosieCuInputBackend ib = {
        .name    = "m30-in",
        .click   = m30_click,
        .drag_ex = m30_drag_ex,
        .scroll  = m30_scroll,
    };
    RosieAgentHost host = {
        .name              = "m30-host",
        .capture_scene     = m30_capture_scene,
        .visual_ground     = m30_visual_ground,
        .diff_after_action = m30_diff_after,
        .decide_next       = m30_decide,
        .input             = &ib,
        .user_memory       = &umem,
    };
    RosieAgent *ag = rosie_agent_new(&host, &mock);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Scroll Blender outliner and pan the 3D viewport", 10u));
    for (int i = 0; i < 120 && rosie_agent_get_state(ag) == ROSIE_AGENT_RUNNING; i++) rosie_sleep_ms(20);
    ASSERT_EQ_INT((int)rosie_agent_get_state(ag), (int)ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(mock.saw_user_memory, 1);
    ASSERT_EQ_INT(mock.saw_no_change_diff, 1);
    ASSERT_EQ_INT(mock.saw_changed_diff, 1);
    ASSERT_EQ_INT(mock.scroll_x, 1660);
    ASSERT_EQ_INT(mock.scroll_y, 320);
    ASSERT_EQ_INT(mock.scroll_dy, 5);
    ASSERT_EQ_INT(mock.drag_calls, 1);
    ASSERT_EQ_INT(mock.drag_btn, 2);
    ASSERT_STR_EQ(mock.drag_mod, "shift");

    /* 3) Chat-to-Agent live perception bridge (`rosie_agent_get_last_perception`) */
    char pinfo[256] = "";
    ASSERT_TRUE(rosie_agent_get_last_perception(ag, pinfo, sizeof(pinfo)));
    ASSERT_TRUE(strstr(pinfo, "Last step #") != NULL);
    rosie_agent_free(ag);
    g_m30 = NULL;
    return true;
}

typedef struct {
    int  step;
    int  close_tab_calls;
    int  open_url_calls;
    int  saw_close_guard_hint;
    bool allow_close_scenario;
} M31Mock;

static bool m31_capture_scene(void *ctx, RosieSceneGraph *sc, uint32_t *chg) {
    (void)ctx;
    rosie_scene_init(sc, 31u, 1920, 1080, "firefox", "Google Drive - Mozilla Firefox", 3101u);
    rosie_strlcpy(sc->url, "https://drive.google.com/drive/u/0/my-drive", sizeof(sc->url));
    RosieSceneNode n = {0};
    n.role = ROSIE_ROLE_BUTTON;
    n.source_mask = ROSIE_SRC_BRIDGE;
    n.bridge_elem_id = 1u;
    n.state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED;
    n.rect = (RosieCuRect){ 20, 20, 100, 32 };
    rosie_strlcpy(n.label, "My Drive", sizeof(n.label));
    rosie_scene_upsert_node(sc, &n, 0.9f);
    rosie_scene_finalize(sc, NULL, NULL);
    if (chg) *chg = 1u;
    return true;
}
static bool m31_bridge_avail(void *ctx) { (void)ctx; return true; }
static bool m31_bridge_close(void *ctx, const char *q) {
    (void)q;
    ((M31Mock *)ctx)->close_tab_calls++;
    return true;
}
static bool m31_bridge_nav(void *ctx, const char *url) {
    (void)url;
    ((M31Mock *)ctx)->open_url_calls++;
    return true;
}
static bool m31_decide(void *ctx, const char *sys, const char *prompt, char *raw, size_t cap) {
    (void)sys;
    M31Mock *m = (M31Mock *)ctx;
    if (strstr(prompt, "did NOT ask to close any tab") != NULL) m->saw_close_guard_hint = 1;
    if (m->step == 0) {
        m->step++;
        rosie_strlcpy(raw, "{\"thought\":\"close tab\",\"action\":\"CLOSE_TAB\",\"id\":0,\"arg\":\"\"}", cap);
        return true;
    }
    if (!m->allow_close_scenario && m->step == 1) {
        m->step++;
        rosie_strlcpy(raw, "{\"thought\":\"open spotify\",\"action\":\"OPEN_URL\",\"id\":0,\"arg\":\"https://open.spotify.com\"}", cap);
        return true;
    }
    m->step++;
    rosie_strlcpy(raw, "{\"thought\":\"done\",\"action\":\"DONE\",\"id\":0,\"arg\":\"Completed cleanly\"}", cap);
    return true;
}

static bool test_core_m31_coherence_pass2_micro_router_and_tab_guard(void) {
    /* 1) Say-vs-Task Coherence Gate: permission/clarification question cancels contradictory task */
    RosieChatReply r;
    ASSERT_TRUE(rosie_chat_parse_reply(
        "{\"say\":\"I don't see a Spotify tab right now. Should I try to open Spotify for you?\","
        "\"task\":\"Open Spotify\"}", &r));
    ASSERT_STR_EQ(r.task, "");

    ASSERT_TRUE(rosie_chat_parse_reply(
        "{\"say\":\"Which workspace would you like me to switch to?\","
        "\"task\":\"Switch to workspace 2\"}", &r));
    ASSERT_STR_EQ(r.task, "");

    /* Polite closing question after a confirmation MUST preserve real task! */
    ASSERT_TRUE(rosie_chat_parse_reply(
        "{\"say\":\"Sure, opening Google Drive now. Anything else?\","
        "\"task\":\"Open https://drive.google.com\"}", &r));
    ASSERT_STR_EQ(r.task, "Open https://drive.google.com");

    /* 2) Pass-2 Look-Filler Guard prevents throwing away real vis_ans */
    RosieChatReply f1 = {0};
    rosie_strlcpy(f1.say, "Let me take a look at the screen for you.", sizeof(f1.say));
    f1.look_cursor = true;
    ASSERT_TRUE(rosie_chat_reply_is_look_filler(&f1));

    RosieChatReply f2 = {0};
    rosie_strlcpy(f2.say, "The first song listed is Belki Bir Gun Ozlersin.", sizeof(f2.say));
    f2.look_cursor = false;
    ASSERT_TRUE(!rosie_chat_reply_is_look_filler(&f2));

    /* 3) Deterministic Standalone Micro-Tool Pre-Router (with multi-step & agent-control guards!) */
    char mt[32] = "";
    ASSERT_TRUE(rosie_chat_detect_micro_tool("Pause the music", mt, sizeof(mt)));
    ASSERT_STR_EQ(mt, "media_toggle");
    ASSERT_TRUE(rosie_chat_detect_micro_tool("Müziği duraklat", mt, sizeof(mt)));
    ASSERT_STR_EQ(mt, "media_toggle");
    ASSERT_TRUE(rosie_chat_detect_micro_tool("Skip to next song", mt, sizeof(mt)));
    ASSERT_STR_EQ(mt, "media_next");
    ASSERT_TRUE(rosie_chat_detect_micro_tool("What time is it?", mt, sizeof(mt)));
    ASSERT_STR_EQ(mt, "time");
    ASSERT_TRUE(rosie_chat_detect_micro_tool("Read my clipboard", mt, sizeof(mt)));
    ASSERT_STR_EQ(mt, "clipboard_read");
    /* Edge cases that MUST NOT be hijacked as standalone micro-tools: */
    ASSERT_TRUE(!rosie_chat_detect_micro_tool("Open Spotify and pause music", mt, sizeof(mt)));
    ASSERT_TRUE(!rosie_chat_detect_micro_tool("Pause the agent task", mt, sizeof(mt)));
    ASSERT_TRUE(!rosie_chat_detect_micro_tool("Switch to workspace 2", mt, sizeof(mt)));

    /* 4) Unique-text OCR vs Icon/Offset classification */
    ASSERT_TRUE(!rosie_cu_ground_instruction_needs_vision("Liked Songs"));
    ASSERT_TRUE(rosie_cu_ground_instruction_needs_vision("gear icon next to Liked Songs"));

    /* 5) Non-Destructive CLOSE_TAB Guard E2E (replays real 14:07:16 failure!) */
    M31Mock mock = {0};
    RosieAgentHost host = {
        .name             = "m31-host",
        .capture_scene    = m31_capture_scene,
        .decide_next      = m31_decide,
        .sleep_ms         = ma_sleep_zero,
        .bridge_available = m31_bridge_avail,
        .bridge_close_tab = m31_bridge_close,
        .bridge_navigate  = m31_bridge_nav,
    };
    RosieAgent *ag = rosie_agent_new(&host, &mock);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Open Spotify", 8u));
    for (int i = 0; i < 80 && rosie_agent_get_state(ag) == ROSIE_AGENT_RUNNING; i++) rosie_sleep_ms(20);
    ASSERT_EQ_INT((int)rosie_agent_get_state(ag), (int)ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(mock.close_tab_calls, 0); /* Google Drive tab was NOT destroyed! */
    ASSERT_EQ_INT(mock.saw_close_guard_hint, 1);
    ASSERT_EQ_INT(mock.open_url_calls, 1);
    rosie_agent_free(ag);

    /* When user EXPLICITLY asks to close a tab, CLOSE_TAB succeeds normally */
    memset(&mock, 0, sizeof(mock));
    mock.allow_close_scenario = true;
    ag = rosie_agent_new(&host, &mock);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Close this tab", 6u));
    for (int i = 0; i < 80 && rosie_agent_get_state(ag) == ROSIE_AGENT_RUNNING; i++) rosie_sleep_ms(20);
    ASSERT_EQ_INT((int)rosie_agent_get_state(ag), (int)ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(mock.close_tab_calls, 1);
    rosie_agent_free(ag);

    /* 6) Queue-Op Intent Gate: blocks hallucinated resume_queue on casual greetings! */
    ASSERT_TRUE(!rosie_chat_user_allows_queue_op("How are you?", "resume_queue", false));
    ASSERT_TRUE(!rosie_chat_user_allows_queue_op("Hey Rosie, what's up?", "resume_queue", true));
    ASSERT_TRUE(!rosie_chat_user_allows_queue_op("How are you?", "stop", true));
    ASSERT_TRUE(!rosie_chat_user_allows_queue_op("Pause it", "pause", false));
    ASSERT_TRUE(rosie_chat_user_allows_queue_op("Resume the task please", "resume_queue", false));
    ASSERT_TRUE(rosie_chat_user_allows_queue_op("Göreve devam et", "resume_queue", false));
    ASSERT_TRUE(rosie_chat_user_allows_queue_op("Stop the agent", "stop", true));
    ASSERT_TRUE(rosie_chat_user_allows_queue_op("Skip this step", "skip", true));

    /* 7) New User Task Cleanly Preempts Stale PAUSED Mission (replays 14:34:42 bug!) */
    memset(&mock, 0, sizeof(mock));
    mock.allow_close_scenario = true;
    ag = rosie_agent_new(&host, &mock);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Close this tab", 6u));
    rosie_agent_pause(ag);
    for (int i = 0; i < 20 && rosie_agent_get_state(ag) == ROSIE_AGENT_RUNNING; i++) rosie_sleep_ms(5);
    ASSERT_TRUE(rosie_agent_start(ag, "Close this tab", 6u));
    for (int i = 0; i < 80 && rosie_agent_get_state(ag) == ROSIE_AGENT_RUNNING; i++) rosie_sleep_ms(20);
    ASSERT_EQ_INT((int)rosie_agent_get_state(ag), (int)ROSIE_AGENT_DONE);
    rosie_agent_free(ag);
    return true;
}

typedef struct {
    int  step;
    int  read_calls;
    int  saw_read_nudge;
} M33ReadMock;

static bool m33_capture_scene(void *ctx, RosieSceneGraph *out, uint32_t *t) {
    (void)ctx;
    if (t) *t = 1u;
    rosie_scene_init(out, 1u, 1280, 720, "firefox", "Coffee Caffeine Comparison", 100u);
    rosie_strlcpy(out->url, "https://example.org/search?q=coffee", sizeof(out->url));
    return true;
}

static bool m33_read_screen(void *ctx, char *out, size_t cap) {
    M33ReadMock *m = (M33ReadMock *)ctx;
    m->read_calls++;
    rosie_strlcpy(out, "Single espresso shot: ~63 mg caffeine (30 ml). Brewed filter coffee (240 ml): ~95-120 mg.", cap);
    return true;
}

static bool m33_decide(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    M33ReadMock *m = (M33ReadMock *)ctx;
    if (sys && strstr(sys, "task planner")) {
        rosie_strlcpy(out, "Search for espresso vs filter coffee caffeine\nRead results and report", cap);
        return true;
    }
    m->step++;
    if (usr && strstr(usr, "NOT read the actual result yet")) {
        m->saw_read_nudge = 1;
        rosie_strlcpy(out, "{\"thought\":\"read the page now\",\"action\":\"READ_SCREEN\",\"arg\":\"\"}", cap);
        return true;
    }
    if (m->read_calls > 0) {
        rosie_strlcpy(
            out,
            "{\"thought\":\"report extracted caffeine facts\",\"action\":\"DONE\",\"arg\":\"A single 30 ml espresso shot has about 63 mg of caffeine, while a 240 ml cup of filter coffee has roughly 95 to 120 mg.\"}",
            cap
        );
        return true;
    }
    /* Premature DONE right after navigation — must be blocked by Read-Before-Done invariant! */
    rosie_strlcpy(out, "{\"thought\":\"done\",\"action\":\"DONE\",\"arg\":\"Search is complete.\"}", cap);
    return true;
}

static bool test_core_m33_read_before_done_and_chat_handoff(void) {
    /* 1) Universal goal classifier (app-agnostic EN + TR) */
    ASSERT_TRUE(rosie_agent_goal_requires_reading("Search Google for espresso vs filter coffee caffeine"));
    ASSERT_TRUE(rosie_agent_goal_requires_reading("Research the latest Ryzen BIOS changelog and tell me"));
    ASSERT_TRUE(rosie_agent_goal_requires_reading("Compare RTX 5070 and RX 9070 XT performance"));
    ASSERT_TRUE(rosie_agent_goal_requires_reading("Kahve kafein oranlarını araştır ve bana söyle"));
    ASSERT_TRUE(!rosie_agent_goal_requires_reading("Open Spotify"));
    ASSERT_TRUE(!rosie_agent_goal_requires_reading("Switch to workspace 2"));
    ASSERT_TRUE(!rosie_agent_goal_requires_reading("Close this tab"));

    /* 2) E2E Read-Before-Done Invariant: premature DONE is blocked once -> forces READ_SCREEN -> real answer in DONE! */
    M33ReadMock m = {0};
    RosieAgentHost h = {
        .name             = "m33-host",
        .capture_scene    = m33_capture_scene,
        .decide_next      = m33_decide,
        .bridge_available = m31_bridge_avail,
        .bridge_read      = m33_read_screen,
        .sleep_ms         = ma_sleep_zero,
    };
    RosieAgent *ag = rosie_agent_new(&h, &m);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Search for espresso vs filter coffee caffeine and tell me", 8u));
    for (int i = 0; i < 80 && rosie_agent_get_state(ag) == ROSIE_AGENT_RUNNING; i++) rosie_sleep_ms(20);
    ASSERT_EQ_INT((int)rosie_agent_get_state(ag), (int)ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(m.saw_read_nudge, 1);
    ASSERT_EQ_INT(m.read_calls, 1);
    RosieAgentSnapshot snap = {0};
    rosie_agent_get_snapshot(ag, &snap);
    ASSERT_TRUE(strstr(snap.status_line, "63 mg") != NULL);
    ASSERT_TRUE(strstr(snap.status_line, "95 to 120 mg") != NULL);
    rosie_agent_free(ag);

    /* 3) Chat retains full extracted task findings in memory and prompt context */
    RosieChatSession cs;
    rosie_chat_init(&cs);
    rosie_chat_start(&cs, "en");
    rosie_chat_record_task_result(&cs, "Compare espresso vs filter coffee caffeine", snap.status_line);
    char pbuf[2048];
    rosie_chat_build_prompt(&cs, "Which one has more per ml?", NULL, NULL, pbuf, sizeof(pbuf));
    ASSERT_TRUE(strstr(pbuf, "63 mg") != NULL);
    ASSERT_TRUE(strstr(pbuf, "95 to 120 mg") != NULL);
    return true;
}

typedef struct {
    int  switch_calls;
    int  focus_calls;
    int  saw_fail_hint;
} M34StrikeMock;

static bool m34_switch_fail(void *ctx, const char *q) {
    (void)q;
    M34StrikeMock *m = (M34StrikeMock *)ctx;
    m->switch_calls++;
    return false; /* simulate failing action on step 1 */
}

static bool m34_focus_ok(void *ctx, const char *q) {
    (void)q;
    M34StrikeMock *m = (M34StrikeMock *)ctx;
    m->focus_calls++;
    return true;
}

static bool m34_decide(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    M34StrikeMock *m = (M34StrikeMock *)ctx;
    if (sys && strstr(sys, "task planner")) {
        rosie_strlcpy(out, "Switch to Firefox\nFocus browser", cap);
        return true;
    }
    if (m->focus_calls > 0) {
        rosie_strlcpy(out, "{\"thought\":\"done\",\"action\":\"DONE\",\"arg\":\"Focused Firefox cleanly.\"}", cap);
        return true;
    }
    if (usr && strstr(usr, "FAILED — do NOT repeat it")) {
        m->saw_fail_hint = 1;
        rosie_strlcpy(out, "{\"thought\":\"use focus instead\",\"action\":\"FOCUS_WIN\",\"arg\":\"firefox\"}", cap);
        return true;
    }
    rosie_strlcpy(out, "{\"thought\":\"try switch tab\",\"action\":\"SWITCH_TAB\",\"arg\":\"missing-tab\"}", cap);
    return true;
}

static bool test_core_m34_tagged_union_chat_thinking_strike_and_cancel(void) {
    /* 1) Tagged-Union Chat Schema: all 7 intents + Gemma 4 <|thought>...<thought|> stripping */
    RosieChatReply r;
    ASSERT_TRUE(rosie_chat_parse_reply(
        "<|thought>User just greeted me. No OS action requested.<thought|>\n"
        "{\"intent\":\"reply\",\"arg\":\"\",\"say\":\"Hey! I'm ready whenever you are.\"}", &r));
    ASSERT_STR_EQ(r.say, "Hey! I'm ready whenever you are.");
    ASSERT_TRUE(!r.look_cursor && !r.end_chat && !r.task[0] && !r.queue_op[0] && !r.micro_tool[0]);

    ASSERT_TRUE(rosie_chat_parse_reply(
        "<think>User asked what is on screen.</think>{\"intent\":\"look\",\"arg\":\"\",\"say\":\"Let me take a look.\"}", &r));
    ASSERT_TRUE(r.look_cursor && !r.task[0] && !r.end_chat);

    ASSERT_TRUE(rosie_chat_parse_reply(
        "{\"intent\":\"task\",\"arg\":\"Compare espresso vs filter caffeine and report findings\",\"say\":\"Sure, checking that now.\"}", &r));
    ASSERT_STR_EQ(r.task, "Compare espresso vs filter caffeine and report findings");
    ASSERT_TRUE(!r.look_cursor && !r.end_chat);

    ASSERT_TRUE(rosie_chat_parse_reply("{\"intent\":\"tool\",\"arg\":\"media_toggle\",\"say\":\"Paused.\"}", &r));
    ASSERT_STR_EQ(r.micro_tool, "media_toggle");
    ASSERT_TRUE(!r.task[0]);

    ASSERT_TRUE(rosie_chat_parse_reply("{\"intent\":\"memory\",\"arg\":\"save:editor=neovim\",\"say\":\"Got it.\"}", &r));
    ASSERT_STR_EQ(r.remember, "editor=neovim");
    ASSERT_TRUE(rosie_chat_parse_reply("{\"intent\":\"memory\",\"arg\":\"forget:editor\",\"say\":\"Forgotten.\"}", &r));
    ASSERT_STR_EQ(r.forget, "editor");

    ASSERT_TRUE(rosie_chat_parse_reply("{\"intent\":\"control\",\"arg\":\"add:run unit tests\",\"say\":\"Added.\"}", &r));
    ASSERT_STR_EQ(r.queue_op, "add");
    ASSERT_STR_EQ(r.steer, "run unit tests");
    ASSERT_TRUE(rosie_chat_parse_reply("{\"intent\":\"control\",\"arg\":\"steer:use branch dev\",\"say\":\"Steering.\"}", &r));
    ASSERT_TRUE(!r.queue_op[0]);
    ASSERT_STR_EQ(r.steer, "use branch dev");
    ASSERT_TRUE(rosie_chat_parse_reply("{\"intent\":\"control\",\"arg\":\"skip\",\"say\":\"Skipping.\"}", &r));
    ASSERT_STR_EQ(r.queue_op, "skip");

    ASSERT_TRUE(rosie_chat_parse_reply("{\"intent\":\"end\",\"arg\":\"\",\"say\":\"See you later!\"}", &r));
    ASSERT_TRUE(r.end_chat && !r.task[0] && !r.look_cursor);

    /* 2) Dynamic ALLOWED_INTENTS gating in chat prompt */
    RosieChatSession cs;
    rosie_chat_init(&cs);
    rosie_chat_start(&cs, "en");
    char pbuf[2048];
    rosie_chat_build_prompt_ctx(&cs, "I have a question about coffee", "idle", NULL, NULL, NULL, pbuf, sizeof(pbuf));
    ASSERT_TRUE(strstr(pbuf, "ALLOWED_INTENTS: reply, look, task, workflow, tool, memory, end") != NULL);
    ASSERT_TRUE(strstr(pbuf, "control") == NULL);

    rosie_chat_build_prompt_ctx(&cs, "Skip this step", "running: opening page", NULL, NULL, NULL, pbuf, sizeof(pbuf));
    ASSERT_TRUE(strstr(pbuf, "ALLOWED_INTENTS: reply, look, task, workflow, tool, memory, control, end") != NULL);

    rosie_chat_build_prompt_ctx(&cs, "What is on screen?", "idle", NULL, NULL, "Terminal showing tests", pbuf, sizeof(pbuf));
    ASSERT_TRUE(strstr(pbuf, "ALLOWED_INTENTS: reply\n") != NULL);

    /* 3) Configurable chat_thinking default + override */
    RosieConfig cfg = {0};
    rosie_config_load(&cfg, "/nonexistent/rosie_m34_missing.toml", NULL, NULL);
    ASSERT_TRUE(cfg.llm_chat_thinking);
    ASSERT_TRUE(cfg.llm_disable_thinking);
    rosie_config_clear(&cfg);

    /* 4) 1-Strike Failed-Action Guard E2E: fails ONCE -> immediate recovery hint -> adapts without 6x loop */
    M34StrikeMock sm = {0};
    RosieAgentHost sh = {
        .name              = "m34-host",
        .capture_scene     = m33_capture_scene,
        .decide_next       = m34_decide,
        .bridge_switch_tab = m34_switch_fail,
        .focus_window      = m34_focus_ok,
        .sleep_ms          = ma_sleep_zero,
    };
    RosieAgent *ag = rosie_agent_new(&sh, &sm);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Switch to Firefox", 8u));
    for (int i = 0; i < 80 && rosie_agent_get_state(ag) == ROSIE_AGENT_RUNNING; i++) rosie_sleep_ms(20);
    ASSERT_EQ_INT((int)rosie_agent_get_state(ag), (int)ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(sm.switch_calls, 1); /* failed ONCE, never repeated 6x! */
    ASSERT_EQ_INT(sm.saw_fail_hint, 1);
    ASSERT_EQ_INT(sm.focus_calls, 1);
    rosie_agent_free(ag);

    /* 5) Unified Single-Owner Cancel/Exit Semantics (ASK abort + active Chat exit) */
    char arg[128] = "";
    ASSERT_EQ_INT((int)rosie_voice_cmd_match_agent("I didn't say you should go and check", "asking", arg, sizeof(arg)),
                  (int)ROSIE_AVCMD_STOP);
    ASSERT_EQ_INT((int)rosie_voice_cmd_match_agent("Never mind, forget it", "asking", arg, sizeof(arg)),
                  (int)ROSIE_AVCMD_STOP);
    ASSERT_EQ_INT((int)rosie_voice_cmd_match_agent("Ben bunu istemedim", "asking", arg, sizeof(arg)),
                  (int)ROSIE_AVCMD_STOP);
    ASSERT_EQ_INT((int)rosie_voice_cmd_match_agent("Use workspace 2", "asking", arg, sizeof(arg)),
                  (int)ROSIE_AVCMD_REPLY);

    ASSERT_TRUE(rosie_voice_cmd_is_chat_exit("bye"));
    ASSERT_TRUE(rosie_voice_cmd_is_chat_exit("Stop it."));
    ASSERT_TRUE(rosie_voice_cmd_is_chat_exit("kapat"));
    ASSERT_TRUE(rosie_voice_cmd_is_chat_exit("Never mind"));
    ASSERT_TRUE(!rosie_voice_cmd_is_chat_exit("I have a question about coffee"));
    ASSERT_TRUE(!rosie_voice_cmd_is_chat_exit("Don't stop talking about caffeine"));
    return true;
}

static bool test_core_m35_calm_activity_and_balanced_caption_wrap(void) {
    /* 1) Calm high-level activity distillation (hides internal Contract/Guard/atomic spam!) */
    char lbl[80] = "";
    rosie_chat_summarize_activity("Blocked unrequested CLOSE_TAB", true, lbl, sizeof(lbl));
    ASSERT_STR_EQ(lbl, "Adjusting approach");
    rosie_chat_summarize_activity("Switching tab to coffee bean caffeine content - Google'da Ara", true, lbl, sizeof(lbl));
    ASSERT_STR_EQ(lbl, "Navigating");
    rosie_chat_summarize_activity("Read page (1023 chars)", true, lbl, sizeof(lbl));
    ASSERT_STR_EQ(lbl, "Reading results");
    rosie_chat_summarize_activity("Typing espresso vs filter caffeine", true, lbl, sizeof(lbl));
    ASSERT_STR_EQ(lbl, "Entering text");
    rosie_chat_summarize_activity("Switching to workspace 2", true, lbl, sizeof(lbl));
    ASSERT_STR_EQ(lbl, "Switching view");
    rosie_chat_summarize_activity("Single roasted Arabica coffee bean averages 1.2-1.9 mg of caffeine, while Robusta averages 2.2-2.9 mg.",
                                  false, lbl, sizeof(lbl));
    ASSERT_TRUE(strstr(lbl, "Arabica") != NULL && strstr(lbl, "\xE2\x80\xA6") != NULL);

    /* 2) UTF-8-safe balanced 4-line caption wrapper with clean ellipsis */
    char lines[4][96];
    int n = rosie_chat_wrap_caption(
        "Single roasted Arabica coffee bean averages 1.2 to 1.9 mg of caffeine, while Robusta beans contain approximately 2.2 to 2.9 mg. "
        "In terms of brewed cups, a single espresso shot has roughly 63 mg, whereas an 8 ounce cup of filter coffee delivers 95 to 120 mg depending on roast and grind size.",
        4, 72u, &lines[0][0], sizeof(lines[0])
    );
    ASSERT_EQ_INT(n, 4);
    ASSERT_TRUE(strstr(lines[0], "Arabica") != NULL);
    ASSERT_TRUE(strstr(lines[3], "\xE2\x80\xA6") != NULL);

    /* Short Turkish UTF-8 line must never split mid-codepoint or add bogus ellipsis */
    n = rosie_chat_wrap_caption("Şekerli filtre kahve ve espresso karşılaştırması hazır.", 4, 72u,
                                &lines[0][0], sizeof(lines[0]));
    ASSERT_EQ_INT(n, 1);
    ASSERT_STR_EQ(lines[0], "Şekerli filtre kahve ve espresso karşılaştırması hazır.");
    return true;
}

typedef struct {
    int  click_calls;
    int  open_url_calls;
    int  saw_redirect_hint;
} M36RedirectMock;

static bool m36_capture_scene(void *ctx, RosieSceneGraph *out, uint32_t *t) {
    M36RedirectMock *m = (M36RedirectMock *)ctx;
    if (t) *t = 1u;
    if (m->open_url_calls > 0) {
        rosie_scene_init(out, 2u, 1280, 720, "firefox", "LLM Explorer News", 100u);
        rosie_strlcpy(out->url, "https://llm-explorer.com/", sizeof(out->url));
        return true;
    }
    rosie_scene_init(out, 1u, 1280, 720, "firefox", "latest news on LLMs - Search", 100u);
    rosie_strlcpy(out->url, "https://www.google.com/search?q=latest+news+on+LLMs", sizeof(out->url));
    RosieSceneNode n = {0};
    n.role = ROSIE_ROLE_LINK;
    n.source_mask = ROSIE_SRC_BRIDGE;
    n.bridge_elem_id = 31u;
    n.state_flags = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED;
    n.rect = (RosieCuRect){ 120, 220, 260, 28 };
    rosie_strlcpy(n.label, "MasterClass", sizeof(n.label));
    rosie_scene_upsert_node(out, &n, 0.95f);
    rosie_scene_finalize(out, NULL, NULL);
    return true;
}

static bool m36_bridge_click(void *ctx, uint32_t elem_id, const char *label) {
    (void)elem_id; (void)label;
    M36RedirectMock *m = (M36RedirectMock *)ctx;
    m->click_calls++;
    return true; /* returns ok even though page URL does not change (replays 15:43:08 bug!) */
}

static bool m36_bridge_nav(void *ctx, const char *url) {
    (void)url;
    M36RedirectMock *m = (M36RedirectMock *)ctx;
    m->open_url_calls++;
    return true;
}

static bool m36_decide(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    M36RedirectMock *m = (M36RedirectMock *)ctx;
    if (sys && strstr(sys, "task planner")) {
        rosie_strlcpy(out, "Open LLM Explorer", cap);
        return true;
    }
    if (m->open_url_calls > 0) {
        rosie_strlcpy(out, "{\"thought\":\"arrived\",\"action\":\"DONE\",\"arg\":\"Opened LLM Explorer.\"}", cap);
        return true;
    }
    if (usr && strstr(usr, "page did not change")) {
        m->saw_redirect_hint = 1;
        rosie_strlcpy(out, "{\"thought\":\"navigate directly\",\"action\":\"OPEN_URL\",\"arg\":\"https://llm-explorer.com\"}", cap);
        return true;
    }
    /* First two attempts try clicking id:31 -> 2nd attempt must be redirected, NOT executed or killed! */
    rosie_strlcpy(out, "{\"thought\":\"click result\",\"action\":\"CLICK\",\"id\":1,\"arg\":\"MasterClass\"}", cap);
    return true;
}

static bool test_core_m36_same_url_2strike_redirect_recovery(void) {
    M36RedirectMock m = {0};
    RosieAgentHost h = {
        .name             = "m36-host",
        .capture_scene    = m36_capture_scene,
        .decide_next      = m36_decide,
        .bridge_available = m31_bridge_avail,
        .bridge_click     = m36_bridge_click,
        .bridge_navigate  = m36_bridge_nav,
        .sleep_ms         = ma_sleep_zero,
    };
    RosieAgent *ag = rosie_agent_new(&h, &m);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Open LLM Explorer", 8u));
    for (int i = 0; i < 80 && rosie_agent_get_state(ag) == ROSIE_AGENT_RUNNING; i++) rosie_sleep_ms(20);
    ASSERT_EQ_INT((int)rosie_agent_get_state(ag), (int)ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(m.click_calls, 1); /* duplicate click was blocked before executing a 2nd time! */
    ASSERT_EQ_INT(m.saw_redirect_hint, 1);
    ASSERT_EQ_INT(m.open_url_calls, 1);
    rosie_agent_free(ag);
    return true;
}

static bool test_core_m37_bridge_window_identity_orphan_steer_and_focus_yield(void) {
    /* 1) Universal Bridge-to-Focused-Window identity guard blocks cross-browser scene poisoning! */
    ASSERT_TRUE(!rosie_cu_bridge_matches_window(
        "helium", "Google - Helium",
        "firefox", "Debugging - Runtime / this-firefox", "about:debugging#/runtime/this-firefox"));
    ASSERT_TRUE(rosie_cu_bridge_matches_window(
        "firefox", "Debugging - Runtime / this-firefox — Mozilla Firefox",
        "firefox", "Debugging - Runtime / this-firefox", "about:debugging#/runtime/this-firefox"));
    ASSERT_TRUE(rosie_cu_bridge_matches_window(
        "org.mozilla.firefox", "New Tab — Mozilla Firefox",
        "firefox", "New Tab", "about:newtab"));
    /* Legacy/custom client without `host`: correlates by title, rejects unrelated apps */
    ASSERT_TRUE(rosie_cu_bridge_matches_window(
        "chromium", "GitHub - Google Chrome",
        "", "GitHub", "https://github.com/"));
    ASSERT_TRUE(!rosie_cu_bridge_matches_window(
        "code", "main.c - Visual Studio Code",
        "", "YouTube Music", "https://music.youtube.com/"));
    /* Headless / empty OS window metadata remains accepted */
    ASSERT_TRUE(rosie_cu_bridge_matches_window(
        "", "", "firefox", "Example", "https://example.com"));

    /* End-to-end JSON observe guard: refuses to overwrite Helium's scene with Firefox's DOM! */
    RosieSceneGraph sc = {0};
    rosie_strlcpy(sc.app_id, "helium", sizeof(sc.app_id));
    rosie_strlcpy(sc.title, "Google - Helium", sizeof(sc.title));
    const char *ff_json =
        "{\"id\":1,\"ok\":true,\"host\":\"firefox\",\"restricted\":true,"
        "\"url\":\"about:debugging#/runtime/this-firefox\","
        "\"title\":\"Debugging - Runtime / this-firefox\","
        "\"tabs\":[{\"index\":1,\"active\":true,\"title\":\"Gemini\",\"url\":\"https://gemini.google.com\"}],"
        "\"elements\":[{\"id\":1,\"role\":\"link\",\"label\":\"Reload\",\"x\":10,\"y\":10,\"w\":60,\"h\":24}]}";
    ASSERT_TRUE(!rosie_cu_bridge_parse_observe_json(ff_json, &sc));
    ASSERT_STR_EQ(sc.url, "");
    ASSERT_STR_EQ(sc.title, "Google - Helium");
    ASSERT_EQ_INT((int)sc.n_tabs, 0);
    ASSERT_EQ_INT((int)sc.n_nodes, 0);

    /* Same JSON accepted cleanly when Firefox actually IS the focused window */
    memset(&sc, 0, sizeof(sc));
    rosie_strlcpy(sc.app_id, "firefox", sizeof(sc.app_id));
    rosie_strlcpy(sc.title, "Debugging - Runtime / this-firefox — Mozilla Firefox", sizeof(sc.title));
    ASSERT_TRUE(rosie_cu_bridge_parse_observe_json(ff_json, &sc));
    ASSERT_STR_EQ(sc.url, "about:debugging#/runtime/this-firefox");
    ASSERT_EQ_INT((int)sc.n_tabs, 1);

    /* 2) Chat ALLOWED_INTENTS never unlocks `control` for dormant `saved_queue_paused` */
    RosieChatSession cs;
    rosie_chat_start(&cs, "en");
    char pbuf[4096];
    rosie_chat_build_prompt_ctx(&cs, "switch to workspace 2", "saved_queue_paused: 1/2",
                                NULL, NULL, NULL, pbuf, sizeof(pbuf));
    ASSERT_TRUE(strstr(pbuf, "ALLOWED_INTENTS: reply, look, task, workflow, tool, memory, end") != NULL);
    rosie_chat_build_prompt_ctx(&cs, "pause it", "running: step 2",
                                NULL, NULL, NULL, pbuf, sizeof(pbuf));
    ASSERT_TRUE(strstr(pbuf, "ALLOWED_INTENTS: reply, look, task, workflow, tool, memory, control, end") != NULL);

    /* 3) Orphan steer promotion guard: promotes real commands, rejects pure control verbs */
    ASSERT_TRUE(rosie_chat_should_promote_orphan_steer("switch to workspace 2"));
    ASSERT_TRUE(!rosie_chat_should_promote_orphan_steer("pause"));
    ASSERT_TRUE(!rosie_chat_should_promote_orphan_steer("stop"));
    ASSERT_TRUE(!rosie_chat_should_promote_orphan_steer("resume_queue"));
    ASSERT_TRUE(!rosie_chat_should_promote_orphan_steer("ok"));

    /* 4) Focus-jump yield suppression absorbs WM cursor warps yet still yields to real user motion */
    RosieYieldGuard yg;
    rosie_yield_init(&yg, 48);
    int64_t t0 = 1000000LL;
    rosie_yield_arm(&yg, 100, 100, t0);
    rosie_yield_note_focus_jump(&yg, t0 + 100000LL, 800u);
    /* Compositor warps cursor +600px at +350ms -> absorbed cleanly, baseline updated to (700, 500) */
    ASSERT_TRUE(!rosie_yield_check_pointer(&yg, 700, 500, t0 + 450000LL));
    ASSERT_TRUE(!rosie_yield_is_triggered(&yg));
    /* After suppression window expires (+1000ms), small jitter stays calm; real 120px move yields! */
    ASSERT_TRUE(!rosie_yield_check_pointer(&yg, 710, 505, t0 + 1100000LL));
    ASSERT_TRUE(rosie_yield_check_pointer(&yg, 830, 505, t0 + 1200000LL));
    ASSERT_TRUE(rosie_yield_is_triggered(&yg));
    return true;
}

static bool test_core_m38_asr_window_title_poisoning_and_chat_switch(void) {
    /* 1) Browser/prose window titles are NEVER injected into audio ASR prompts (prevents echo!) */
    RosieConfig cfg = {0};
    rosie_config_load(&cfg, NULL, NULL, NULL);
    const char *yt_title = "\"We Don't Believe in Divorce\" says the most delusional \"Pick Me.\" — Mozilla Firefox";
    char *prose_p = rosie_llm_build_audio_dictation_prompt_ex(&cfg, "en", "prose", yt_title, NULL);
    ASSERT_TRUE(prose_p != NULL);
    ASSERT_TRUE(strstr(prose_p, "Divorce") == NULL);
    ASSERT_TRUE(strstr(prose_p, "Pick Me") == NULL);
    free(prose_p);

    /* Code/terminal profiles still get safe unquoted filename context + anti-repeat rule */
    char *code_p = rosie_llm_build_audio_dictation_prompt_ex(&cfg, "en", "code", "\"hud.c\" — rosie", NULL);
    ASSERT_TRUE(code_p != NULL);
    ASSERT_TRUE(strstr(code_p, "hud.c") != NULL);
    ASSERT_TRUE(strstr(code_p, "NEVER transcribe or repeat") != NULL);
    ASSERT_TRUE(strstr(code_p, "\"hud.c\"") == NULL);
    free(code_p);
    rosie_config_clear(&cfg);

    /* 2) Post-ASR window-title echo detector catches verbatim & substring browser title leaks */
    ASSERT_TRUE(rosie_is_window_title_echo(
        "\"We Don't Believe in Divorce\" says the most delusional \"Pick Me.\"",
        yt_title));
    ASSERT_TRUE(!rosie_is_window_title_echo("chat", yt_title));
    ASSERT_TRUE(!rosie_is_window_title_echo("switch to chat", yt_title));
    ASSERT_TRUE(!rosie_is_window_title_echo("check the latest news on cars", yt_title));

    /* 3) Natural chat-switch phrases (EN + TR) all trigger ROSIE_AVCMD_CHAT_START */
    char arg[128] = "";
    ASSERT_EQ_INT((int)rosie_voice_cmd_match_agent("switch to chat", "idle", arg, sizeof(arg)),
                  (int)ROSIE_AVCMD_CHAT_START);
    ASSERT_EQ_INT((int)rosie_voice_cmd_match_agent("Hey Rosie, switch to chat mode.", "idle", arg, sizeof(arg)),
                  (int)ROSIE_AVCMD_CHAT_START);
    ASSERT_EQ_INT((int)rosie_voice_cmd_match_agent("open chat", "idle", arg, sizeof(arg)),
                  (int)ROSIE_AVCMD_CHAT_START);
    ASSERT_EQ_INT((int)rosie_voice_cmd_match_agent("sohbete geç", "idle", arg, sizeof(arg)),
                  (int)ROSIE_AVCMD_CHAT_START);
    ASSERT_EQ_INT((int)rosie_voice_cmd_match_agent("switch to chat how are you", "idle", arg, sizeof(arg)),
                  (int)ROSIE_AVCMD_CHAT_START);
    ASSERT_STR_EQ(arg, "how are you");
    return true;
}

typedef struct {
    int  decide_calls;
    int  click_calls;
    int  type_calls;
    int  saw_redirect_hint;
    bool mode_oscillate;
} M39LoopLockMock;

static bool m39_capture_scene(void *ctx, RosieSceneGraph *out, uint32_t *changed) {
    (void)ctx;
    if (changed) *changed = 1u;
    rosie_scene_init(out, 909u, 1280, 720, "firefox", "Gemini", 100u);
    rosie_strlcpy(out->url, "https://gemini.google.com/u/1/app", sizeof(out->url));
    RosieSceneNode n1 = {0};
    n1.role           = ROSIE_ROLE_TEXT_INPUT;
    n1.source_mask    = ROSIE_SRC_BRIDGE;
    n1.bridge_elem_id = 1u;
    n1.state_flags    = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED | ROSIE_UI_STATE_EDITABLE;
    n1.rect           = (RosieCuRect){ 200, 600, 500, 48 };
    rosie_strlcpy(n1.label, "Ask Gemini", sizeof(n1.label));
    RosieSceneNode n2 = {0};
    n2.role           = ROSIE_ROLE_BUTTON;
    n2.source_mask    = ROSIE_SRC_BRIDGE;
    n2.bridge_elem_id = 5u;
    n2.state_flags    = ROSIE_UI_STATE_VISIBLE | ROSIE_UI_STATE_ENABLED;
    n2.rect           = (RosieCuRect){ 20, 120, 140, 36 };
    rosie_strlcpy(n2.label, "Yeni sohbet", sizeof(n2.label));
    rosie_scene_upsert_node(out, &n1, 0.95f);
    rosie_scene_upsert_node(out, &n2, 0.95f);
    rosie_scene_finalize(out, NULL, NULL);
    return true;
}

static bool m39_bridge_click(void *ctx, uint32_t id, const char *label) {
    (void)id; (void)label;
    ((M39LoopLockMock *)ctx)->click_calls++;
    return true;
}

static bool m39_bridge_type(void *ctx, uint32_t id, const char *txt, bool submit) {
    (void)id; (void)txt; (void)submit;
    ((M39LoopLockMock *)ctx)->type_calls++;
    return true;
}

static bool m39_decide(void *ctx, const char *sys, const char *prompt, char *out, size_t cap) {
    M39LoopLockMock *m = (M39LoopLockMock *)ctx;
    if (sys && strstr(sys, "task planner")) {
        rosie_strlcpy(out, m->mode_oscillate ? "Submit coffee query" : "Open a new chat", cap);
        return true;
    }
    m->decide_calls++;
    if (prompt && strstr(prompt, "ALREADY") != NULL) m->saw_redirect_hint = 1;
    if (!m->mode_oscillate) {
        /* Reproduce alternating arg wording (`"Yeni sohbet"` vs `""`) on CLICK id:2 (bridge_elem_id=5) */
        if (m->decide_calls == 1) {
            snprintf(out, cap, "{\"action\":\"CLICK\",\"id\":2,\"arg\":\"Yeni sohbet\",\"submit\":false}");
        } else if (m->decide_calls == 2) {
            snprintf(out, cap, "{\"action\":\"CLICK\",\"id\":2,\"arg\":\"\",\"submit\":false}");
        } else {
            snprintf(out, cap, "{\"action\":\"DONE\",\"id\":0,\"arg\":\"New chat is already open\"}");
        }
    } else {
        /* Reproduce TYPE #1 <-> CLICK #1 oscillation with varying prompt strings */
        if (m->decide_calls == 1) {
            snprintf(out, cap, "{\"action\":\"TYPE\",\"id\":1,\"arg\":\"filter coffee vs americano\",\"submit\":true}");
        } else if (m->decide_calls == 2) {
            snprintf(out, cap, "{\"action\":\"CLICK\",\"id\":1,\"arg\":\"\",\"submit\":true}");
        } else if (m->decide_calls == 3) {
            snprintf(out, cap, "{\"action\":\"TYPE\",\"id\":1,\"arg\":\"for filter coffee vs americano\",\"submit\":true}");
        } else {
            snprintf(out, cap, "{\"action\":\"DONE\",\"id\":0,\"arg\":\"Submitted query\"}");
        }
    }
    return true;
}

static bool test_core_m39_elem_id_runaway_loop_lock(void) {
    /* 1) Alternating arg text on same CLICK id:5 is blocked at attempt #2 -> redirects cleanly! */
    M39LoopLockMock m1 = {0};
    RosieAgentHost h = {
        .name             = "m39-host",
        .capture_scene    = m39_capture_scene,
        .decide_next      = m39_decide,
        .bridge_available = m31_bridge_avail,
        .bridge_click     = m39_bridge_click,
        .bridge_type      = m39_bridge_type,
        .sleep_ms         = ma_sleep_zero,
    };
    RosieAgent *ag1 = rosie_agent_new(&h, &m1);
    ASSERT_TRUE(ag1 != NULL);
    ASSERT_TRUE(rosie_agent_start(ag1, "Open a new chat", 8u));
    for (int i = 0; i < 80 && rosie_agent_get_state(ag1) == ROSIE_AGENT_RUNNING; i++) rosie_sleep_ms(20);
    ASSERT_EQ_INT((int)rosie_agent_get_state(ag1), (int)ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(m1.click_calls, 1); /* 2nd CLICK id:5 with different arg was blocked! */
    ASSERT_EQ_INT(m1.saw_redirect_hint, 1);
    rosie_agent_free(ag1);

    /* 2) TYPE #1 <-> CLICK #1 oscillation on unchanged URL blocked at 3rd touch -> redirects cleanly! */
    M39LoopLockMock m2 = { .mode_oscillate = true };
    RosieAgent *ag2 = rosie_agent_new(&h, &m2);
    ASSERT_TRUE(ag2 != NULL);
    ASSERT_TRUE(rosie_agent_start(ag2, "Submit coffee query", 8u));
    for (int i = 0; i < 80 && rosie_agent_get_state(ag2) == ROSIE_AGENT_RUNNING; i++) rosie_sleep_ms(20);
    ASSERT_EQ_INT((int)rosie_agent_get_state(ag2), (int)ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(m2.type_calls, 1); /* 2nd TYPE #1 was blocked on 3rd touch of elem #1! */
    ASSERT_EQ_INT(m2.click_calls, 1);
    ASSERT_EQ_INT(m2.saw_redirect_hint, 1);
    rosie_agent_free(ag2);
    return true;
}

static bool test_core_m40_dynamic_brain_config_and_cooperative_vram_swap(void) {
    /* 1) Defaults stay backwards-compatible (`brain_model = "off"`, auto GPU layers, 8192 ctx, 120s idle) */
    RosieConfig def = {0};
    rosie_config_load(&def, NULL, NULL, NULL);
    ASSERT_STR_EQ(def.agent_brain_model, "off");
    ASSERT_EQ_INT(def.agent_brain_ctx, 8192);
    ASSERT_EQ_INT(def.agent_brain_gpu_layers, ROSIE_GPU_LAYERS_AUTO);
    ASSERT_EQ_INT(def.agent_brain_idle_secs, 120);
    rosie_config_clear(&def);

    /* 2) Custom [agent] brain_* TOML knobs parse and clamp cleanly */
    char *rdir = rosie_user_runtime_dir();
    char *tmp = rosie_fs_join(rdir ? rdir : "/tmp", "test_m40_brain.toml");
    free(rdir);
    const char *toml =
        "[agent]\n"
        "brain_model = \"Qwen3.5-9B-UD-Q4_K_XL.gguf\"\n"
        "brain_ctx = 12288\n"
        "brain_gpu_layers = \"all\"\n"
        "brain_idle_secs = 90\n";
    ASSERT_TRUE(rosie_fs_write_atomic(tmp, toml, strlen(toml)));
    RosieConfig cfg = {0};
    rosie_config_load(&cfg, tmp, NULL, NULL);
    ASSERT_STR_EQ(cfg.agent_brain_model, "Qwen3.5-9B-UD-Q4_K_XL.gguf");
    ASSERT_EQ_INT(cfg.agent_brain_ctx, 12288);
    ASSERT_EQ_INT(cfg.agent_brain_gpu_layers, ROSIE_GPU_LAYERS_ALL);
    ASSERT_EQ_INT(cfg.agent_brain_idle_secs, 90);
    rosie_config_clear(&cfg);
    rosie_fs_unlink(tmp);
    free(tmp);

    /* 3) Pure-C17 Cooperative VRAM Slot Eviction Policy (zero OS/GPU hardcoding) */
    /* 16 GB GPU with Gemma 4 + Brain already loaded (~3.5 GB free) vs 6.8 GB Vision Specialist -> MUST evict peer! */
    ASSERT_TRUE(rosie_hw_vram_should_evict_peer(3500u, 6800u, 1024u));
    /* 24+ GB GPU with 12 GB free vs 6.8 GB Vision Specialist -> plenty of headroom, keep both! */
    ASSERT_TRUE(!rosie_hw_vram_should_evict_peer(12000u, 6800u, 1024u));
    /* Unknown VRAM probe (0 MiB) -> safely evict peer slot */
    ASSERT_TRUE(rosie_hw_vram_should_evict_peer(0u, 6800u, 1024u));
    /* Zero incoming model -> never evict */
    ASSERT_TRUE(!rosie_hw_vram_should_evict_peer(1000u, 0u, 1024u));
    return true;
}

static bool test_core_m42_bilingual_tts_normalizer_and_sentence_chunks(void) {
    char buf[512] = "";

    /* 1) English: units, ranges, slashes, parentheses, percentages, temperature */
    rosie_tts_normalize_spoken(
        "Daily limit: 400mg (3-4 mugs filter/5-6 Turkish). Temp 25°C, 99.5% safe & fast vs. slow.",
        "en", buf, sizeof(buf));
    ASSERT_TRUE(strstr(buf, "400 milligrams") != NULL);
    ASSERT_TRUE(strstr(buf, "3 to 4") != NULL);
    ASSERT_TRUE(strstr(buf, "5 to 6") != NULL);
    ASSERT_TRUE(strstr(buf, "25 degrees Celsius") != NULL);
    ASSERT_TRUE(strstr(buf, "99.5 percent") != NULL);
    ASSERT_TRUE(strstr(buf, "and fast versus slow") != NULL);

    /* 2) Turkish: units, ranges ("ila"), both %50 and 50% -> "yüzde 50", temperature, connectors */
    rosie_tts_normalize_spoken(
        "Günlük limit 400mg (3-4 fincan), bellek 16GB, sıcaklık 25°C, %80 ve 50% başarı, hızlı & temiz.",
        "tr", buf, sizeof(buf));
    ASSERT_TRUE(strstr(buf, "400 miligram") != NULL);
    ASSERT_TRUE(strstr(buf, "3 ila 4") != NULL);
    ASSERT_TRUE(strstr(buf, "16 gigabayt") != NULL);
    ASSERT_TRUE(strstr(buf, "25 derece") != NULL);
    ASSERT_TRUE(strstr(buf, "yüzde 80") != NULL);
    ASSERT_TRUE(strstr(buf, "yüzde 50") != NULL);
    ASSERT_TRUE(strstr(buf, "hızlı ve temiz") != NULL);

    /* 3) Non-unit words & hyphenated prose stay untouched */
    rosie_tts_normalize_spoken("Well-known image file img.png and -5 degrees.", "en", buf, sizeof(buf));
    ASSERT_TRUE(strstr(buf, "Well-known") != NULL);
    ASSERT_TRUE(strstr(buf, "img.png") != NULL);
    ASSERT_TRUE(strstr(buf, "-5") != NULL);

    /* 4) Per-sentence chunking splits ALL sentences cleanly (<= 160 chars) so Supertonic-3 never clips */
    const char *three_s =
        "First sentence gives the daily coffee limit cleanly. "
        "Second sentence explains the health risks in simple language. "
        "Third sentence wraps up with a calm reminder.";
    char c1[260] = "", c2[260] = "", c3[260] = "";
    const char *p = rosie_tts_next_chunk(three_s, c1, sizeof(c1), true, true);
    ASSERT_TRUE(p && *p && strstr(c1, "First sentence") && !strstr(c1, "Second sentence"));
    p = rosie_tts_next_chunk(p, c2, sizeof(c2), false, true);
    ASSERT_TRUE(p && *p && strstr(c2, "Second sentence") && !strstr(c2, "Third sentence"));
    p = rosie_tts_next_chunk(p, c3, sizeof(c3), false, true);
    ASSERT_TRUE(p && *p == '\0' && strstr(c3, "Third sentence"));
    return true;
}

static bool test_core_m43_chat_streaming_say_and_full_multiline_display(void) {
    char out[1024] = "";

    /* 1) While still inside JSON preamble or <think> block, emit nothing (never flash JSON!) */
    ASSERT_TRUE(!rosie_chat_extract_streaming_say("{\"intent\":\"reply\",\"arg\":\"\",", out, sizeof(out)));
    ASSERT_TRUE(!rosie_chat_extract_streaming_say("<think>checking caffeine facts...", out, sizeof(out)));

    /* 2) As soon as `"say":"` begins streaming, extract live unescaped words cleanly! */
    ASSERT_TRUE(rosie_chat_extract_streaming_say(
        "{\"intent\":\"reply\",\"arg\":\"\",\"say\":\"Filter coffee has about 95 milligrams",
        out, sizeof(out)));
    ASSERT_STR_EQ(out, "Filter coffee has about 95 milligrams");

    /* Handles escaped quotes, newlines, and <think> prefix cleanly */
    ASSERT_TRUE(rosie_chat_extract_streaming_say(
        "<think>done</think>\n{\"intent\":\"reply\",\"arg\":\"\",\"say\":\"Called \\\"pour-over\\\"\\nin cafés",
        out, sizeof(out)));
    ASSERT_STR_EQ(out, "Called \"pour-over\" in cafés");

    /* 3) Streaming preview sets snapshot.streaming=true without polluting turn ring; commit clears it */
    RosieChatSession s;
    rosie_chat_start(&s, "en");
    rosie_chat_append(&s, ROSIE_CHAT_ROLE_USER, "explain filter coffee");
    rosie_chat_set_streaming_preview(&s, "Filter coffee is brewed slowly");
    RosieChatSnapshot snap;
    rosie_chat_get_snapshot(&s, &snap);
    ASSERT_TRUE(snap.streaming);
    ASSERT_STR_EQ(snap.last_rosie, "Filter coffee is brewed slowly");
    ASSERT_EQ_INT((int)snap.turn_count, 1);

    /* 4) Long multi-line explanation (>600 chars) fits cleanly without 4-line truncation! */
    const char *long_msg =
        "Daily limit is 400 milligrams of caffeine, which is roughly 3 to 4 mugs of filter coffee "
        "or 5 to 6 cups of Turkish coffee. During pregnancy, health guidelines recommend keeping intake "
        "below 200 milligrams per day. Drinking too much caffeine can trigger heart palpitations, "
        "insomnia, stomach acidity, and restlessness, especially if consumed late in the afternoon. "
        "Spacing your cups out by an hour or two with water helps keep energy steady without jitters.";
    rosie_chat_append(&s, ROSIE_CHAT_ROLE_ASSISTANT, long_msg);
    rosie_chat_get_snapshot(&s, &snap);
    ASSERT_TRUE(!snap.streaming);
    ASSERT_STR_EQ(snap.last_rosie, long_msg);

    char lines[12][112];
    int n_lines = rosie_chat_wrap_caption(snap.last_rosie, 12, 84u, &lines[0][0], 112u);
    ASSERT_TRUE(n_lines >= 5 && n_lines <= 12);
    ASSERT_TRUE(strstr(lines[n_lines - 1], "jitters.") != NULL); /* Zero ellipsis cut-off! */

    /* 5) Substantive agent findings surface straight into readable Chat last_rosie */
    rosie_chat_record_task_result(&s, "search coffee limits", long_msg);
    rosie_chat_get_snapshot(&s, &snap);
    ASSERT_STR_EQ(snap.last_rosie, long_msg);
    return true;
}

static bool test_core_m44_sentence_streaming_tts_and_queue_lifecycle(void) {
    /* 1) Early-speech gate blocks "look" / "tool" intents (where say gets replaced)
     *    and allows "reply" / "task" / plain-text streams immediately. */
    ASSERT_TRUE(!rosie_chat_stream_can_speak_early("{\"intent\":\"look\",\"arg\":\"\",\"say\":\"Let me look"));
    ASSERT_TRUE(!rosie_chat_stream_can_speak_early("{\"intent\":\"tool\",\"arg\":\"time\",\"say\":\"Checking"));
    ASSERT_TRUE(!rosie_chat_stream_can_speak_early("<think>thinking about coffee"));
    ASSERT_TRUE(rosie_chat_stream_can_speak_early("{\"intent\":\"reply\",\"arg\":\"\",\"say\":\"Filter coffee"));
    ASSERT_TRUE(rosie_chat_stream_can_speak_early("{\"intent\":\"task\",\"arg\":\"open firefox\",\"say\":\"Sure, opening"));
    ASSERT_TRUE(rosie_chat_stream_can_speak_early("Plain text response starting now."));

    /* 2) Incremental sentence popper respects decimals ("10.98"), abbreviations ("Dr.", "vs."),
     *    waits until trailing space arrives, and advances cleanly across multiple sentences. */
    char sent[256] = "";
    ASSERT_EQ_INT((int)rosie_chat_stream_pop_sentence("The price is 10.98 dollars", 0u, sent, sizeof(sent)), 0);
    ASSERT_EQ_INT((int)rosie_chat_stream_pop_sentence("Dr. Smith checked vs. tea", 0u, sent, sizeof(sent)), 0);
    ASSERT_EQ_INT((int)rosie_chat_stream_pop_sentence("Wait until space arrives.", 0u, sent, sizeof(sent)), 0);

    const char *streamed = "Filter coffee has about 95 milligrams of caffeine. "
                           "Espresso has around 63 milligrams per shot. "
                           "Dr. Smith recommends staying under 400 milligrams daily";
    size_t off1 = rosie_chat_stream_pop_sentence(streamed, 0u, sent, sizeof(sent));
    ASSERT_TRUE(off1 > 0u);
    ASSERT_STR_EQ(sent, "Filter coffee has about 95 milligrams of caffeine.");

    size_t off2 = rosie_chat_stream_pop_sentence(streamed, off1, sent, sizeof(sent));
    ASSERT_TRUE(off2 > off1);
    ASSERT_STR_EQ(sent, "Espresso has around 63 milligrams per shot.");

    /* Third sentence has no terminal punctuation + space yet -> returns 0 (tail spoken at finish!) */
    ASSERT_EQ_INT((int)rosie_chat_stream_pop_sentence(streamed, off2, sent, sizeof(sent)), 0);

    /* 3) Streaming TTS FIFO queue lifecycle (enqueue + stop + finish_stream -> 0 ASan leaks) */
    RosieConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    rosie_config_load(&cfg, NULL, NULL, NULL);
    RosieTts *tts = rosie_tts_new("/tmp/nonexistent-rosie-tts-m44");
    ASSERT_TRUE(tts != NULL);
    ASSERT_TRUE(rosie_tts_enqueue_async(tts, &cfg, "First streamed sentence.", "en"));
    ASSERT_TRUE(rosie_tts_enqueue_async(tts, &cfg, "Second streamed sentence.", "en"));
    rosie_tts_stop(tts);
    rosie_tts_finish_stream(tts, NULL, NULL);
    rosie_tts_free(tts);
    rosie_config_clear(&cfg);

    /* 4) Natural 210-char single sentence stays intact (NEVER chopped mid-sentence!), while
     *    an ultra-long >260-char run-on prefers a comma clause boundary over a raw space. */
    const char *long_single =
        "Microphones work by converting sound waves into electrical signals using a diaphragm "
        "that vibrates when hit by sound, which then moves a coil within a magnetic field "
        "to generate an audio waveform cleanly.";
    char cbuf[260] = "";
    const char *rem = rosie_tts_next_chunk(long_single, cbuf, sizeof(cbuf), true, true);
    ASSERT_TRUE(rem && *rem == '\0');
    ASSERT_STR_EQ(cbuf, long_single);

    const char *runon =
        "Early studio microphones from the seventies used vacuum tubes and simple analog circuits "
        "that introduced noticeable thermal noise floor and limited high-frequency response, "
        "whereas modern solid-state condenser capsules with precision digital converters capture "
        "every subtle vocal detail effortlessly without distortion.";
    char r1[260] = "", r2[260] = "";
    rem = rosie_tts_next_chunk(runon, r1, sizeof(r1), true, true);
    ASSERT_TRUE(rem && *rem != '\0');
    ASSERT_TRUE(r1[strlen(r1) - 1u] == ',' || r1[strlen(r1) - 2u] == ',');
    rem = rosie_tts_next_chunk(rem, r2, sizeof(r2), false, true);
    ASSERT_TRUE(rem && *rem == '\0' && strstr(r2, "distortion.") != NULL);
    return true;
}

static bool test_core_m49_zero_alloc_portable_caption_engine(void) {
    /* 1) Flat stack struct — ZERO heap allocations across init, waterfall, layout & clear! */
    RosieCaptionEngine eng;
    rosie_caption_init(&eng);
    rosie_caption_set_limits(&eng, 180u, 12u);
    ASSERT_TRUE(!rosie_caption_has_text(&eng));

    /* 2) Streaming whole-word hold-back holds incomplete trailing subword ("coffe") */
    rosie_caption_waterfall_set(&eng, "Filter coffee is brewed with hot wate", true);
    ASSERT_STR_EQ(eng.wf_target, "Filter coffee is brewed with hot");
    ASSERT_TRUE(rosie_caption_waterfall_step(&eng, 1.0 / 144.0));
    ASSERT_TRUE(eng.word_count >= 1u && eng.word_count <= 2u); /* hard <=2 words/tick cap! */
    ASSERT_STR_EQ(eng.words[0].text, "Filter");

    /* Step smoothly until all 6 words are revealed */
    for (int f = 0; f < 120; f++) {
        (void)rosie_caption_waterfall_step(&eng, 1.0 / 144.0);
        rosie_caption_step(&eng, 1.0 / 144.0);
    }
    ASSERT_EQ_INT((int)eng.word_count, 6);
    ASSERT_STR_EQ(eng.words[5].text, "hot");

    /* 3) Final stream commit preserves settled word 0's spring value & appends final word cleanly! */
    double settled_alpha = eng.words[0].alpha.value;
    ASSERT_TRUE(settled_alpha > 0.90);
    rosie_caption_waterfall_set(&eng, "Filter coffee is brewed with hot water.", false);
    for (int f = 0; f < 60; f++) {
        (void)rosie_caption_waterfall_step(&eng, 1.0 / 144.0);
        rosie_caption_step(&eng, 1.0 / 144.0);
    }
    ASSERT_EQ_INT((int)eng.word_count, 7);
    ASSERT_STR_EQ(eng.words[6].text, "water.");
    ASSERT_TRUE(eng.words[0].alpha.value >= 0.95); /* Never cleared or blinked! */

    /* 4) In-place trailing-word extension preserves active spring without respawning */
    uint32_t gen_before = eng.words[6].content_gen;
    eng.words[6].pos_init = true;
    rosie_caption_set_plain(&eng, "Filter coffee is brewed with hot water...", ROSIE_CAP_STREAMING);
    ASSERT_EQ_INT((int)eng.word_count, 7);
    ASSERT_STR_EQ(eng.words[6].text, "water...");
    ASSERT_TRUE(eng.words[6].content_gen != gen_before);
    ASSERT_TRUE(eng.words[6].pos_init); /* Preserved in-place! */

    /* 5) Portable line layout & bounds calculation (zero GLib / zero Cairo / zero malloc) */
    for (size_t i = 0u; i < eng.word_count; i++) {
        eng.words[i].width    = 64.0;
        eng.words[i].height   = 22.0;
        eng.words[i].baseline = 17.0;
    }
    rosie_caption_layout(&eng, 720.0, 520.0, 220.0, 8.0, 6.0, 18.0, true, ROSIE_CAP_ALIGN_CENTER);
    ASSERT_TRUE(eng.line_count >= 2u);
    double top_y = 0.0, total_h = 0.0;
    ASSERT_TRUE(rosie_caption_get_bounds(&eng, &top_y, &total_h));
    ASSERT_TRUE(total_h >= 48.0 && top_y > 14.0);

    rosie_caption_clear(&eng);
    ASSERT_TRUE(!rosie_caption_has_text(&eng));
    return true;
}

typedef struct {
    int  step_calls;
    int  vg_calls;
    int  key_paste_calls;
    bool saw_clip_paste_hint;
    bool saw_term_focus_hint;
} M51TermFastpathMock;

static bool m51_capture_scene(void *ctx, RosieSceneGraph *out, uint32_t *chg) {
    (void)ctx;
    rosie_scene_init(out, 901u, 2560, 1440, "kitty", "polat@arch:~/volly", 0u);
    if (chg) *chg = 1u;
    return true;
}

static bool m51_read_clipboard(void *ctx, char *out, size_t cap) {
    (void)ctx;
    /* > 120 chars to exercise truncated-preview paste guidance */
    rosie_strlcpy(out,
                  "This is a long dictated prompt that exceeds one hundred and twenty characters so the "
                  "agent must paste it via Ctrl+Shift+V rather than retyping the truncated preview.",
                  cap);
    return true;
}

static bool m51_visual_ground(void *ctx, const char *q, int32_t *x, int32_t *y) {
    M51TermFastpathMock *m = (M51TermFastpathMock *)ctx;
    (void)q;
    m->vg_calls++;
    if (x) *x = 500;
    if (y) *y = 500;
    return true;
}

static int g_m51_paste_hits = 0;
static bool m51_key_combo_track(const char *combo) {
    if (combo && rosie_str_ieq(combo, "Ctrl+Shift+V")) g_m51_paste_hits++;
    return true;
}

static bool m51_decide(void *ctx, const char *sys, const char *user, char *raw_out, size_t cap) {
    M51TermFastpathMock *m = (M51TermFastpathMock *)ctx;
    if (sys && strstr(sys, "task planner")) {
        rosie_strlcpy(raw_out, "Click terminal input\nPaste clipboard into terminal", cap);
        return true;
    }
    m->step_calls++;
    if (user && strstr(user, "truncated preview") && strstr(user, "Ctrl+Shift+V")) {
        m->saw_clip_paste_hint = true;
    }
    if (user && strstr(user, "ALREADY focused")) {
        m->saw_term_focus_hint = true;
    }
    if (m->step_calls == 1) {
        rosie_strlcpy(raw_out, "{\"thought\":\"click terminal\",\"action\":\"FIND_CLICK\",\"arg\":\"terminal input\"}", cap);
    } else if (m->step_calls == 2) {
        rosie_strlcpy(raw_out, "{\"thought\":\"paste clipboard\",\"action\":\"KEY\",\"arg\":\"Ctrl+Shift+V\"}", cap);
    } else {
        rosie_strlcpy(raw_out, "{\"thought\":\"done\",\"action\":\"DONE\",\"arg\":\"Pasted into kitty.\"}", cap);
    }
    return true;
}

static bool test_core_m51_terminal_fastpath_clipboard_and_subtask_budget(void) {
    /* 1) Pure terminal focus-click classifier: fast-paths generic terminal inputs, keeps UI chrome */
    ASSERT_TRUE(rosie_agent_is_terminal_focus_click("kitty", "terminal input"));
    ASSERT_TRUE(rosie_agent_is_terminal_focus_click("Alacritty", "command line prompt"));
    ASSERT_TRUE(rosie_agent_is_terminal_focus_click("wezterm", ""));
    ASSERT_TRUE(rosie_agent_is_terminal_focus_click("ghostty", "kitty window"));
    ASSERT_TRUE(!rosie_agent_is_terminal_focus_click("kitty", "close tab button"));
    ASSERT_TRUE(!rosie_agent_is_terminal_focus_click("kitty", "settings icon"));
    ASSERT_TRUE(!rosie_agent_is_terminal_focus_click("firefox", "terminal input"));
    ASSERT_TRUE(!rosie_agent_is_terminal_focus_click("code", "input box"));

    /* 2) End-to-end mock agent: FIND_CLICK "terminal input" on focused kitty bypasses visual_ground
     *    completely (0 Vision Specialist swaps!) and guides the model to KEY "Ctrl+Shift+V"! */
    g_m51_paste_hits = 0;
    M51TermFastpathMock m = {0};
    RosieCuInputBackend in = { .name = "m51-mock", .key_combo = m51_key_combo_track };
    RosieAgentHost h = {
        .name           = "m51-mock-host",
        .capture_scene  = m51_capture_scene,
        .read_clipboard = m51_read_clipboard,
        .visual_ground  = m51_visual_ground,
        .decide_next    = m51_decide,
        .input          = &in,
        .sleep_ms       = ma_sleep_zero,
    };
    RosieAgent *ag = rosie_agent_new(&h, &m);
    ASSERT_TRUE(ag != NULL);
    ASSERT_TRUE(rosie_agent_start(ag, "Paste my clipboard into kitty", 10u));
    for (int i = 0; i < 80 && rosie_agent_get_state(ag) == ROSIE_AGENT_RUNNING; i++) rosie_sleep_ms(20);
    ASSERT_EQ_INT((int)rosie_agent_get_state(ag), (int)ROSIE_AGENT_DONE);
    ASSERT_EQ_INT(m.vg_calls, 0);          /* ZERO visual_ground calls on already-focused terminal! */
    ASSERT_EQ_INT(g_m51_paste_hits, 1);    /* Pasted cleanly via Ctrl+Shift+V */
    ASSERT_TRUE(m.saw_clip_paste_hint);    /* Long clipboard advertised truncated-preview paste hint */
    ASSERT_TRUE(m.saw_term_focus_hint);    /* Fast-path injected ALREADY focused recovery hint */

    /* 3) Dynamic follow-up subtask queueing grows step budget cleanly */
    RosieAgentSnapshot before, after;
    rosie_agent_get_snapshot(ag, &before);
    ASSERT_TRUE(rosie_agent_add_subtask(ag, "Follow-up", "Run tests and install"));
    rosie_agent_get_snapshot(ag, &after);
    ASSERT_TRUE(after.phase_total == before.phase_total + 1u);
    ASSERT_TRUE(after.max_steps > before.max_steps);
    rosie_agent_free(ag);
    return true;
}

/* ---------- Milestone 52: Deterministic Hybrid Workflows, Crop Anchors & Bridge v3 E2E ---------- */

static void m52_draw_distinct_button(uint8_t *rgb, int32_t W, int32_t H,
                                     int32_t x0, int32_t y0, int32_t bw, int32_t bh) {
    for (int32_t y = y0; y < y0 + bh && y < H; y++) {
        if (y < 0) continue;
        for (int32_t x = x0; x < x0 + bw && x < W; x++) {
            if (x < 0) continue;
            int32_t lx = x - x0, ly = y - y0;
            bool border = (lx < 3 || lx >= bw - 3 || ly < 3 || ly >= bh - 3);
            bool chevron = (lx > bw / 3 && lx < (2 * bw) / 3 && abs(ly - bh / 2) < (lx - bw / 3) / 2);
            uint8_t r = border ? 227u : (chevron ? 250u : (uint8_t)(40 + (lx * 140) / bw));
            uint8_t g = border ? 87u  : (chevron ? 240u : (uint8_t)(30 + (ly * 90) / bh));
            uint8_t b = border ? 109u : (chevron ? 245u : 75u);
            size_t off = ((size_t)y * (size_t)W + (size_t)x) * 3u;
            rgb[off + 0u] = r;
            rgb[off + 1u] = g;
            rgb[off + 2u] = b;
        }
    }
}

static bool test_core_m52a_workflow_yaml_vars_and_native_crop_dhash(void) {
    /* 1) Full 11-step hybrid workflow YAML parse -> format -> re-parse round-trip */
    const char *sample_yaml =
        "name: \"Instagram DM Helper via Claude\"\n"
        "description: \"Silent background browser workflow with Claude reply & native export\"\n"
        "lane: browser_background\n"
        "gate: confirm\n"
        "schedule: \"every 30m\"\n"
        "enabled: true\n"
        "triggers:\n"
        "  - \"check instagram dms\"\n"
        "  - \"reply to instagram\"\n"
        "steps:\n"
        "  - id: open_ig\n"
        "    action: tab\n"
        "    tab: ig\n"
        "    url: \"https://www.instagram.com/direct/inbox/\"\n"
        "    reuse: true\n"
        "    background: true\n"
        "  - id: wait_unread\n"
        "    action: wait\n"
        "    tab: ig\n"
        "    until: \"Unread\"\n"
        "    timeout_ms: 8000\n"
        "    on_timeout: stop_quietly\n"
        "  - id: click_thread\n"
        "    action: click\n"
        "    tab: ig\n"
        "    anchor:\n"
        "      role: \"button\"\n"
        "      aria_label: \"Unread thread\"\n"
        "      landmark: \"main\"\n"
        "      fallback_intent: \"first unread Instagram DM thread\"\n"
        "  - id: read_dm\n"
        "    action: extract\n"
        "    tab: ig\n"
        "    into: incoming_dm\n"
        "    anchor:\n"
        "      role: \"listitem\"\n"
        "      landmark: \"main\"\n"
        "      nth: -1\n"
        "      fallback_intent: \"latest incoming DM bubble\"\n"
        "  - id: filter_spam\n"
        "    action: think\n"
        "    prompt: \"Is this a real question? Reply yes or no: {{incoming_dm}}\"\n"
        "    into: is_real\n"
        "    if_contains: \"yes\"\n"
        "    on_false: stop_quietly\n"
        "  - id: open_claude\n"
        "    action: tab\n"
        "    tab: claude\n"
        "    url: \"https://claude.ai/new\"\n"
        "    reuse: true\n"
        "    background: true\n"
        "  - id: ask_claude\n"
        "    action: type\n"
        "    tab: claude\n"
        "    text: \"Draft short reply to: {{incoming_dm}}\"\n"
        "    submit: true\n"
        "    anchor:\n"
        "      role: \"textbox\"\n"
        "      contenteditable: true\n"
        "      landmark: \"main\"\n"
        "      fallback_intent: \"Claude prompt input\"\n"
        "  - id: wait_claude\n"
        "    action: wait\n"
        "    tab: claude\n"
        "    until: dom_calm\n"
        "    quiet_ms: 2200\n"
        "    timeout_ms: 45000\n"
        "  - id: read_claude\n"
        "    action: extract\n"
        "    tab: claude\n"
        "    into: draft_reply\n"
        "    anchor:\n"
        "      role: \"article\"\n"
        "      nth: -1\n"
        "      fallback_intent: \"last Claude assistant response\"\n"
        "  - id: approve_send\n"
        "    action: gate\n"
        "    gate_mode: confirm\n"
        "    prompt: \"Send reply: {{draft_reply}}?\"\n"
        "  - id: native_export\n"
        "    action: click\n"
        "    visual:\n"
        "      app_id: \"blender\"\n"
        "      norm_x: 0.250000\n"
        "      norm_y: 0.300000\n"
        "      norm_w: 0.125000\n"
        "      norm_h: 0.083333\n"
        "      dhash64: \"a1b2c3d4e5f60718\"\n"
        "      luma_mean: 112\n"
        "      luma_contrast: 94\n"
        "      ocr_label: \"Export\"\n"
        "      intent: \"Export button in Blender\"\n";

    RosieWorkflow wf1, wf2;
    ASSERT_TRUE(rosie_workflow_parse_yaml(sample_yaml, "ig-claude", "/tmp/ig-claude.yaml", &wf1));
    ASSERT_STR_EQ(wf1.name, "Instagram DM Helper via Claude");
    ASSERT_EQ_INT((int)wf1.lane, (int)ROSIE_WF_LANE_BROWSER_BG);
    ASSERT_EQ_INT((int)wf1.default_gate, (int)ROSIE_WF_GATE_CONFIRM);
    ASSERT_STR_EQ(wf1.schedule, "every 30m");
    ASSERT_EQ_INT((int)wf1.n_triggers, 2);
    ASSERT_EQ_INT((int)wf1.n_steps, 11);
    ASSERT_EQ_INT((int)wf1.steps[3].semantic.nth, -1);
    ASSERT_TRUE(wf1.steps[6].semantic.contenteditable);
    ASSERT_TRUE(wf1.steps[10].has_visual);
    ASSERT_TRUE(wf1.steps[10].visual.dhash64 == UINT64_C(0xa1b2c3d4e5f60718));

    char yaml_out[16384];
    size_t ylen = rosie_workflow_format_yaml(&wf1, yaml_out, sizeof(yaml_out));
    ASSERT_TRUE(ylen > 200u);
    ASSERT_TRUE(rosie_workflow_parse_yaml(yaml_out, "ig-claude", "/tmp/ig-claude.yaml", &wf2));
    ASSERT_EQ_INT((int)wf2.n_steps, 11);
    ASSERT_STR_EQ(wf2.steps[6].text, "Draft short reply to: {{incoming_dm}}");
    ASSERT_EQ_INT((int)wf2.steps[8].semantic.nth, -1);
    ASSERT_TRUE(wf2.steps[10].visual.dhash64 == UINT64_C(0xa1b2c3d4e5f60718));
    ASSERT_STR_EQ(wf2.steps[10].visual.ocr_label, "Export");

    /* Verify default workflow directory lives under `<config>/rosie/workflows` */
    char *def_wdir = rosie_workflow_default_dir();
    ASSERT_TRUE(def_wdir != NULL && strstr(def_wdir, "rosie") != NULL && strstr(def_wdir, "workflows") != NULL);
    free(def_wdir);

    /* 2) Variable store & safe `{{var}}` interpolation */
    RosieWorkflowVars vars;
    rosie_wf_vars_init(&vars);
    ASSERT_TRUE(rosie_wf_vars_set(&vars, "user", "Alex"));
    ASSERT_TRUE(rosie_wf_vars_set(&vars, "msg", "When does it ship?"));
    char exp[128] = "";
    rosie_wf_expand_vars(&vars, "Hi {{user}}: {{msg}} ({{missing}}) {{unclosed", exp, sizeof(exp));
    ASSERT_STR_EQ(exp, "Hi Alex: When does it ship? () {{unclosed");

    /* 3) Native Screenshot Crop-Anchor: exact match, local shifted relocation (+22,-16 px), and miss! */
    const int32_t W = 640, H = 480;
    uint8_t *frame1 = (uint8_t *)calloc((size_t)W * (size_t)H * 3u, 1u);
    uint8_t *frame2 = (uint8_t *)calloc((size_t)W * (size_t)H * 3u, 1u);
    uint8_t *frame3 = (uint8_t *)calloc((size_t)W * (size_t)H * 3u, 1u);
    ASSERT_TRUE(frame1 && frame2 && frame3);
    memset(frame1, 24, (size_t)W * (size_t)H * 3u);
    memset(frame2, 24, (size_t)W * (size_t)H * 3u);
    memset(frame3, 24, (size_t)W * (size_t)H * 3u);

    RosieCuRect orig = { 160, 144, 80, 40 };
    m52_draw_distinct_button(frame1, W, H, orig.x, orig.y, orig.w, orig.h);
    /* Frame 2 shifts the button by (+22, -16) px! */
    m52_draw_distinct_button(frame2, W, H, orig.x + 22, orig.y - 16, orig.w, orig.h);

    RosieVisualAnchor va;
    ASSERT_TRUE(rosie_wf_visual_build_anchor(frame1, W, H, orig, "blender", "Scene.blend",
                                             "Export", "Export button", &va));
    ASSERT_TRUE(rosie_wf_visual_anchor_valid(&va));

    int32_t cx = 0, cy = 0;
    uint32_t ham = 64u;
    /* Exact location -> Hamming 0! */
    ASSERT_TRUE(rosie_wf_visual_locate(&va, frame1, W, H, 48, 10u, &cx, &cy, &ham));
    ASSERT_EQ_INT((int)ham, 0);
    ASSERT_EQ_INT(cx, orig.x + orig.w / 2);
    ASSERT_EQ_INT(cy, orig.y + orig.h / 2);

    /* Shifted location (+22, -16 px) -> coarse-to-fine local search relocates it at 0 VRAM! */
    ASSERT_TRUE(rosie_wf_visual_locate(&va, frame2, W, H, 48, 10u, &cx, &cy, &ham));
    ASSERT_TRUE(ham <= 4u);
    ASSERT_TRUE(abs(cx - (orig.x + 22 + orig.w / 2)) <= 2);
    ASSERT_TRUE(abs(cy - (orig.y - 16 + orig.h / 2)) <= 2);

    /* Completely absent/blank frame -> clean miss! */
    ASSERT_TRUE(!rosie_wf_visual_locate(&va, frame3, W, H, 48, 10u, &cx, &cy, &ham));

    free(frame1);
    free(frame2);
    free(frame3);
    return true;
}

typedef struct {
    bool     user_busy;
    bool     fail_first_click;
    bool     wait_should_timeout;
    bool     approve_gate;
    char     think_reply[64];
    int      bg_tab_calls;
    int      click_calls;
    int      heal_browser_calls;
    int      type_calls;
    int      key_calls;
    int      vision_ground_calls;
    int      native_click_calls;
    char     last_typed[256];
    char     last_key[32];
    uint8_t *native_frame;
    int32_t  fw;
    int32_t  fh;
    int32_t  heal_x;
    int32_t  heal_y;
} M52WfMock;

static bool m52_is_busy(void *ctx) { return ((M52WfMock *)ctx)->user_busy; }
static bool m52_bg_tab(void *ctx, const char *url, bool reuse, int32_t *tid, int tmo) {
    M52WfMock *m = (M52WfMock *)ctx;
    (void)reuse; (void)tmo;
    m->bg_tab_calls++;
    *tid = (strstr(url, "claude") != NULL) ? 202 : 101;
    return true;
}
static bool m52_br_click(void *ctx, int32_t tid, const RosieSemanticAnchor *a, int tmo) {
    M52WfMock *m = (M52WfMock *)ctx;
    (void)tid; (void)tmo;
    m->click_calls++;
    if (m->fail_first_click && strcmp(a->aria_label, "Healed Thread") != 0) return false;
    return true;
}
static bool m52_br_heal(void *ctx, int32_t tid, const char *intent, RosieSemanticAnchor *out) {
    M52WfMock *m = (M52WfMock *)ctx;
    (void)tid;
    m->heal_browser_calls++;
    memset(out, 0, sizeof(*out));
    rosie_strlcpy(out->role, "button", sizeof(out->role));
    rosie_strlcpy(out->aria_label, "Healed Thread", sizeof(out->aria_label));
    rosie_strlcpy(out->fallback_intent, intent ? intent : "", sizeof(out->fallback_intent));
    return true;
}
static bool m52_br_type(void *ctx, int32_t tid, const RosieSemanticAnchor *a,
                        const char *txt, bool submit, int tmo) {
    M52WfMock *m = (M52WfMock *)ctx;
    (void)tid; (void)a; (void)submit; (void)tmo;
    m->type_calls++;
    rosie_strlcpy(m->last_typed, txt, sizeof(m->last_typed));
    return true;
}
static bool m52_br_key(void *ctx, int32_t tid, const RosieSemanticAnchor *a, const char *key, int tmo) {
    M52WfMock *m = (M52WfMock *)ctx;
    (void)tid; (void)a; (void)tmo;
    m->key_calls++;
    rosie_strlcpy(m->last_key, key, sizeof(m->last_key));
    return true;
}
static bool m52_br_extract(void *ctx, int32_t tid, const RosieSemanticAnchor *a,
                           char *out, size_t cap, int tmo) {
    (void)ctx; (void)a; (void)tmo;
    if (tid == 101) rosie_strlcpy(out, "Hey, is the blue jacket in stock?", cap);
    else            rosie_strlcpy(out, "Yes! The blue jacket is in stock and ships tomorrow.", cap);
    return true;
}
static bool m52_br_wait(void *ctx, int32_t tid, const char *needle, int q, int tmo) {
    M52WfMock *m = (M52WfMock *)ctx;
    (void)tid; (void)needle; (void)q; (void)tmo;
    return !m->wait_should_timeout;
}
static bool m52_think(void *ctx, const char *prompt, char *out, size_t cap) {
    M52WfMock *m = (M52WfMock *)ctx;
    (void)prompt;
    rosie_strlcpy(out, m->think_reply[0] ? m->think_reply : "yes", cap);
    return true;
}
static bool m52_gate(void *ctx, const char *prompt) {
    (void)prompt;
    return ((M52WfMock *)ctx)->approve_gate;
}
static bool m52_capture_rgb(void *ctx, uint8_t **rgb_out, int32_t *w_out, int32_t *h_out) {
    M52WfMock *m = (M52WfMock *)ctx;
    if (!m->native_frame) return false;
    size_t nb = (size_t)m->fw * (size_t)m->fh * 3u;
    uint8_t *cp = (uint8_t *)malloc(nb);
    if (!cp) return false;
    memcpy(cp, m->native_frame, nb);
    *rgb_out = cp;
    *w_out = m->fw;
    *h_out = m->fh;
    return true;
}
static bool m52_vision_ground(void *ctx, const char *intent, int32_t *cx, int32_t *cy) {
    M52WfMock *m = (M52WfMock *)ctx;
    (void)intent;
    m->vision_ground_calls++;
    *cx = m->heal_x;
    *cy = m->heal_y;
    return true;
}
static bool m52_native_click(void *ctx, int32_t x, int32_t y) {
    (void)x; (void)y;
    ((M52WfMock *)ctx)->native_click_calls++;
    return true;
}
static bool m52_focus_app(void *ctx, const char *app_id, const char *cmd) {
    (void)ctx; (void)app_id; (void)cmd;
    return true;
}

static bool test_core_m52b_workflow_engine_e2e_bg_lane_self_heal_and_gates(void) {
    char *rdir = rosie_user_runtime_dir();
    char *wf_path = rosie_fs_join(rdir ? rdir : "/tmp", "test_m52_ig_claude.yaml");
    char *nat_path = rosie_fs_join(rdir ? rdir : "/tmp", "test_m52_native.yaml");
    free(rdir);

    const char *ig_yaml =
        "name: \"IG Claude Reply\"\n"
        "lane: browser_background\n"
        "gate: confirm\n"
        "steps:\n"
        "  - id: ig_tab\n"
        "    action: tab\n"
        "    tab: ig\n"
        "    url: \"https://www.instagram.com/direct/inbox/\"\n"
        "  - id: wait_unread\n"
        "    action: wait\n"
        "    tab: ig\n"
        "    until: \"Unread\"\n"
        "    on_timeout: stop_quietly\n"
        "  - id: open_thread\n"
        "    action: click\n"
        "    tab: ig\n"
        "    anchor:\n"
        "      role: \"button\"\n"
        "      aria_label: \"Old Broken Label\"\n"
        "      fallback_intent: \"first unread DM thread\"\n"
        "  - id: read_dm\n"
        "    action: extract\n"
        "    tab: ig\n"
        "    into: incoming_dm\n"
        "  - id: check_question\n"
        "    action: think\n"
        "    prompt: \"Question? {{incoming_dm}}\"\n"
        "    into: verdict\n"
        "    if_equals: \"yes\"\n"
        "    on_false: stop_quietly\n"
        "  - id: claude_tab\n"
        "    action: tab\n"
        "    tab: claude\n"
        "    url: \"https://claude.ai/new\"\n"
        "  - id: ask_claude\n"
        "    action: type\n"
        "    tab: claude\n"
        "    text: \"Reply to: {{incoming_dm}}\"\n"
        "    submit: true\n"
        "    anchor:\n"
        "      role: \"textbox\"\n"
        "      contenteditable: true\n"
        "  - id: wait_claude\n"
        "    action: wait\n"
        "    tab: claude\n"
        "    until: dom_calm\n"
        "    quiet_ms: 1200\n"
        "  - id: read_claude\n"
        "    action: extract\n"
        "    tab: claude\n"
        "    into: draft_reply\n"
        "  - id: paste_ig\n"
        "    action: type\n"
        "    tab: ig\n"
        "    text: \"{{draft_reply}}\"\n"
        "    anchor:\n"
        "      role: \"textbox\"\n"
        "      aria_label: \"Message...\"\n"
        "  - id: confirm_send\n"
        "    action: gate\n"
        "    gate_mode: confirm\n"
        "    prompt: \"Send {{draft_reply}}?\"\n"
        "  - id: hit_send\n"
        "    action: key\n"
        "    tab: ig\n"
        "    key: \"Return\"\n";

    RosieWorkflowHost h = {
        .name                = "m52-mock",
        .is_user_busy        = m52_is_busy,
        .bg_tab              = m52_bg_tab,
        .browser_click       = m52_br_click,
        .browser_type        = m52_br_type,
        .browser_key         = m52_br_key,
        .browser_extract     = m52_br_extract,
        .browser_wait_calm   = m52_br_wait,
        .heal_browser_anchor = m52_br_heal,
        .focus_or_open_app   = m52_focus_app,
        .capture_rgb         = m52_capture_rgb,
        .vision_ground       = m52_vision_ground,
        .native_click        = m52_native_click,
        .sleep_ms            = ma_sleep_zero,
        .think_local         = m52_think,
        .confirm_gate        = m52_gate,
    };

    /* 1) Browser BG lane runs EVEN WHEN user is gaming (`user_busy=true`) + self-heals broken anchor! */
    RosieWorkflow wf;
    ASSERT_TRUE(rosie_workflow_parse_yaml(ig_yaml, "ig-claude", wf_path, &wf));
    M52WfMock m = { .user_busy = true, .fail_first_click = true, .approve_gate = true };
    RosieWorkflowRunOpts ropts = { .triggered_by_schedule = true, .dry_run = false, .persist_healed = true };
    RosieWorkflowVars vars;
    rosie_wf_vars_init(&vars);
    RosieWorkflowRunReport rep;
    ASSERT_EQ_INT((int)rosie_workflow_run(&wf, &h, &m, &ropts, &vars, &rep), (int)ROSIE_WF_STATUS_OK);
    ASSERT_EQ_INT((int)rep.steps_healed, 1);
    ASSERT_TRUE(rep.persisted_healed);
    ASSERT_EQ_INT(m.heal_browser_calls, 1);
    ASSERT_STR_EQ(m.last_typed, "Yes! The blue jacket is in stock and ships tomorrow.");
    ASSERT_STR_EQ(m.last_key, "Return");
    ASSERT_STR_EQ(rosie_wf_vars_get(&vars, "incoming_dm"), "Hey, is the blue jacket in stock?");

    /* Reload persisted healed YAML -> Run #2 uses healed anchor directly (0 heal calls!) */
    size_t flen = 0u;
    char *healed_raw = rosie_fs_read_file(wf_path, &flen);
    ASSERT_TRUE(healed_raw != NULL && strstr(healed_raw, "Healed Thread") != NULL);
    RosieWorkflow wf_reloaded;
    ASSERT_TRUE(rosie_workflow_parse_yaml(healed_raw, "ig-claude", wf_path, &wf_reloaded));
    free(healed_raw);
    M52WfMock m2 = { .user_busy = true, .fail_first_click = true, .approve_gate = true };
    ASSERT_EQ_INT((int)rosie_workflow_run(&wf_reloaded, &h, &m2, &ropts, NULL, &rep), (int)ROSIE_WF_STATUS_OK);
    ASSERT_EQ_INT(m2.heal_browser_calls, 0);

    /* 2) Confirm gate DENIED stops BEFORE hitting Send (`key_calls == 0`)! */
    M52WfMock m_deny = { .approve_gate = false };
    ASSERT_EQ_INT((int)rosie_workflow_run(&wf_reloaded, &h, &m_deny, &ropts, NULL, &rep), (int)ROSIE_WF_STATUS_DENIED);
    ASSERT_EQ_INT(m_deny.key_calls, 0);

    /* 3) Think branch false -> stops quietly without touching Claude! */
    M52WfMock m_spam = { .approve_gate = true };
    rosie_strlcpy(m_spam.think_reply, "no", sizeof(m_spam.think_reply));
    ASSERT_EQ_INT((int)rosie_workflow_run(&wf_reloaded, &h, &m_spam, &ropts, NULL, &rep), (int)ROSIE_WF_STATUS_STOPPED_QUIETLY);
    ASSERT_EQ_INT(m_spam.type_calls, 0);

    /* 4) Dry-run executes 0 real clicks / types / keys! */
    RosieWorkflowRunOpts dry_opts = { .dry_run = true };
    M52WfMock m_dry = {0};
    ASSERT_EQ_INT((int)rosie_workflow_run(&wf_reloaded, &h, &m_dry, &dry_opts, NULL, &rep), (int)ROSIE_WF_STATUS_OK);
    ASSERT_EQ_INT(m_dry.bg_tab_calls, 0);
    ASSERT_EQ_INT(m_dry.click_calls, 0);
    ASSERT_EQ_INT(m_dry.type_calls, 0);
    ASSERT_EQ_INT(m_dry.key_calls, 0);

    /* 5) Native Foreground Lane: DEFERRED when scheduled while gaming, SELF-HEALS crop when button moved far! */
    const int32_t W = 640, H = 480;
    uint8_t *nframe = (uint8_t *)calloc((size_t)W * (size_t)H * 3u, 1u);
    ASSERT_TRUE(nframe != NULL);
    memset(nframe, 20, (size_t)W * (size_t)H * 3u);
    m52_draw_distinct_button(nframe, W, H, 440, 320, 80, 40); /* Moved far away from (40,40)! */

    const char *nat_yaml =
        "name: \"Blender Export\"\n"
        "lane: native_fg\n"
        "gate: auto\n"
        "steps:\n"
        "  - id: focus_blender\n"
        "    action: app\n"
        "    app: \"blender\"\n"
        "  - id: click_export\n"
        "    action: click\n"
        "    visual:\n"
        "      app_id: \"blender\"\n"
        "      norm_x: 0.062500\n"
        "      norm_y: 0.083333\n"
        "      norm_w: 0.125000\n"
        "      norm_h: 0.083333\n"
        "      dhash64: \"1122334455667788\"\n"
        "      luma_mean: 120\n"
        "      luma_contrast: 90\n"
        "      intent: \"Export button\"\n";
    RosieWorkflow nwf;
    ASSERT_TRUE(rosie_workflow_parse_yaml(nat_yaml, "blender-export", nat_path, &nwf));

    /* Scheduled while busy -> DEFERRED (0 clicks!) */
    M52WfMock mn = { .user_busy = true, .native_frame = nframe, .fw = W, .fh = H, .heal_x = 480, .heal_y = 340 };
    ASSERT_EQ_INT((int)rosie_workflow_run(&nwf, &h, &mn, &ropts, NULL, &rep), (int)ROSIE_WF_STATUS_DEFERRED);
    ASSERT_EQ_INT(mn.native_click_calls, 0);

    /* Idle -> Tier-3 Vision self-heals the moved button & persists updated dHash + norm coords! */
    mn.user_busy = false;
    ASSERT_EQ_INT((int)rosie_workflow_run(&nwf, &h, &mn, &ropts, NULL, &rep), (int)ROSIE_WF_STATUS_OK);
    ASSERT_EQ_INT(mn.vision_ground_calls, 1);
    ASSERT_EQ_INT(mn.native_click_calls, 1);
    ASSERT_TRUE(rep.persisted_healed);

    /* Run #2 from disk -> hits Tier-1 Patch-dHash with ZERO Vision calls! */
    char *nat_healed = rosie_fs_read_file(nat_path, &flen);
    ASSERT_TRUE(nat_healed != NULL);
    RosieWorkflow nwf2;
    ASSERT_TRUE(rosie_workflow_parse_yaml(nat_healed, "blender-export", nat_path, &nwf2));
    free(nat_healed);
    mn.vision_ground_calls = 0;
    mn.native_click_calls = 0;
    ASSERT_EQ_INT((int)rosie_workflow_run(&nwf2, &h, &mn, &ropts, NULL, &rep), (int)ROSIE_WF_STATUS_OK);
    ASSERT_EQ_INT(mn.vision_ground_calls, 0);
    ASSERT_EQ_INT(mn.native_click_calls, 1);
    ASSERT_STR_EQ(rep.log[1].tier, "Patch-dHash");

    free(nframe);
    rosie_fs_unlink(wf_path);
    rosie_fs_unlink(nat_path);
    free(wf_path);
    free(nat_path);
    return true;
}

typedef struct {
    uint16_t port;
    char     token[65];
    bool     stop;
    int      bg_tab_hits;
    int      anchor_click_hits;
    int      anchor_type_hits;
    int      anchor_key_hits;
    int      anchor_extract_hits;
    int      wait_calm_hits;
    int      pick_hits;
} M52BridgeV3Mock;

static void m52_bridge_v3_client_run(M52BridgeV3Mock *mb) {
    RosieSocket fd = rosie_sock_connect("127.0.0.1", (int)mb->port, 2000);
    if (fd == ROSIE_INVALID_SOCKET) return;
    char hs[512];
    snprintf(hs, sizeof(hs),
        "GET /bridge HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\n"
        "Connection: Upgrade\r\nX-Rosie-Token: %s\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n",
        mb->token);
    if (!m17_raw_send_all(fd, (const uint8_t *)hs, strlen(hs))) { rosie_sock_close(fd); return; }

    char rbuf[1024];
    size_t rlen = 0u;
    char *hend = NULL;
    while (!hend && rlen < sizeof(rbuf) - 1u) {
        if (!rosie_sock_wait_io(fd, true, false, 1500)) break;
#ifdef _WIN32
        int n = recv((SOCKET)fd, rbuf + rlen, (int)(sizeof(rbuf) - 1u - rlen), 0);
#else
        ssize_t n = recv(fd, rbuf + rlen, sizeof(rbuf) - 1u - rlen, 0);
#endif
        if (n <= 0) break;
        rlen += (size_t)n;
        rbuf[rlen] = '\0';
        hend = strstr(rbuf, "\r\n\r\n");
    }
    if (!hend || !strstr(rbuf, "101")) { rosie_sock_close(fd); return; }

    RosieWsReader r;
    rosie_ws_reader_init(&r, false);
    r.allow_text = true;
    size_t hbytes = (size_t)(hend - rbuf) + 4u;
    if (rlen > hbytes) rosie_ws_reader_push(&r, (const uint8_t *)(rbuf + hbytes), rlen - hbytes);

    while (!mb->stop) {
        RosieWsEvent ev = rosie_ws_reader_next(&r);
        if (ev == ROSIE_WS_MSG_NONE) {
            if (!rosie_sock_wait_io(fd, true, false, 40)) continue;
            uint8_t tmp[2048];
#ifdef _WIN32
            int n = recv((SOCKET)fd, (char *)tmp, (int)sizeof(tmp), 0);
#else
            ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
#endif
            if (n <= 0) break;
            rosie_ws_reader_push(&r, tmp, (size_t)n);
            continue;
        }
        if (ev != ROSIE_WS_MSG_TEXT) {
            if (ev == ROSIE_WS_MSG_CLOSE || ev == ROSIE_WS_MSG_ERR) break;
            continue;
        }
        char req[2048];
        size_t cp = r.msg_len < sizeof(req) - 1u ? r.msg_len : sizeof(req) - 1u;
        memcpy(req, r.msg_buf, cp);
        req[cp] = '\0';

        int id = 0;
        const char *idp = strstr(req, "\"id\":");
        if (idp) id = atoi(idp + 5);

        char resp[1024] = "";
        if (strstr(req, "\"op\":\"bg_tab\"")) {
            mb->bg_tab_hits++;
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"tab_id\":42,\"url\":\"https://claude.ai/new\"}", id);
        } else if (strstr(req, "\"op\":\"anchor_click\"")) {
            mb->anchor_click_hits++;
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true}", id);
        } else if (strstr(req, "\"op\":\"anchor_type\"")) {
            mb->anchor_type_hits++;
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true}", id);
        } else if (strstr(req, "\"op\":\"anchor_key\"")) {
            mb->anchor_key_hits++;
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true}", id);
        } else if (strstr(req, "\"op\":\"anchor_extract\"")) {
            mb->anchor_extract_hits++;
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"text\":\"Extracted from background tab!\"}", id);
        } else if (strstr(req, "\"op\":\"wait_calm\"")) {
            mb->wait_calm_hits++;
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true,\"settled\":true}", id);
        } else if (strstr(req, "\"op\":\"pick_element\"")) {
            mb->pick_hits++;
            snprintf(resp, sizeof(resp),
                     "{\"id\":%d,\"ok\":true,\"url\":\"https://www.instagram.com/direct/inbox/\","
                     "\"anchor\":{\"role\":\"textbox\",\"aria_label\":\"Message...\",\"landmark\":\"main\","
                     "\"near_text\":\"Send\",\"contenteditable\":true,\"nth\":0}}", id);
        } else {
            snprintf(resp, sizeof(resp), "{\"id\":%d,\"ok\":true}", id);
        }
        uint8_t frame[1280];
        size_t flen = rosie_ws_encode_frame(frame, sizeof(frame), ROSIE_WS_OP_TEXT, true,
                                            (const uint8_t *)resp, strlen(resp));
        if (flen > 0u) (void)m17_raw_send_all(fd, frame, flen);
    }
    rosie_ws_reader_clear(&r);
    rosie_sock_close(fd);
}

#ifdef _WIN32
static DWORD WINAPI m52_br_thread(LPVOID p) { m52_bridge_v3_client_run((M52BridgeV3Mock *)p); return 0; }
#else
static void *m52_br_thread(void *p) { m52_bridge_v3_client_run((M52BridgeV3Mock *)p); return NULL; }
#endif

static bool test_core_m52c_bridge_v3_loopback_ws_e2e(void) {
    RosieCuBridge *br = rosie_cu_bridge_start(0u);
    ASSERT_TRUE(br != NULL);
    M52BridgeV3Mock mb = { .port = rosie_cu_bridge_port(br) };
    ASSERT_TRUE(rosie_cu_bridge_get_token(br, mb.token));

#ifdef _WIN32
    HANDLE th = CreateThread(NULL, 0, m52_br_thread, &mb, 0, NULL);
#else
    pthread_t th;
    ASSERT_TRUE(pthread_create(&th, NULL, m52_br_thread, &mb) == 0);
#endif
    for (int i = 0; i < 60 && !rosie_cu_bridge_connected(br); i++) rosie_sleep_ms(20);
    ASSERT_TRUE(rosie_cu_bridge_connected(br));

    int32_t tab_id = 0;
    ASSERT_TRUE(rosie_cu_bridge_bg_tab(br, "https://claude.ai/new", true, &tab_id, 2000));
    ASSERT_EQ_INT((int)tab_id, 42);

    RosieSemanticAnchor a = { .role = "textbox", .aria_label = "Message...", .landmark = "main", .contenteditable = true };
    ASSERT_TRUE(rosie_cu_bridge_anchor_click(br, tab_id, &a, 2000));
    ASSERT_TRUE(rosie_cu_bridge_anchor_type(br, tab_id, &a, "Hello from background lane!", true, 2000));
    ASSERT_TRUE(rosie_cu_bridge_anchor_key(br, tab_id, &a, "Return", 2000));
    ASSERT_TRUE(rosie_cu_bridge_wait_calm(br, tab_id, NULL, 1200, 3000));

    char ext[128] = "";
    ASSERT_TRUE(rosie_cu_bridge_anchor_extract(br, tab_id, &a, ext, sizeof(ext), 2000));
    ASSERT_STR_EQ(ext, "Extracted from background tab!");

    RosieSemanticAnchor picked;
    char purl[128] = "";
    ASSERT_TRUE(rosie_cu_bridge_pick_element(br, "Select DM box", &picked, purl, sizeof(purl), 2000));
    ASSERT_STR_EQ(purl, "https://www.instagram.com/direct/inbox/");
    ASSERT_STR_EQ(picked.role, "textbox");
    ASSERT_STR_EQ(picked.aria_label, "Message...");
    ASSERT_STR_EQ(picked.near_text, "Send");
    ASSERT_TRUE(picked.contenteditable);

    ASSERT_EQ_INT(mb.bg_tab_hits, 1);
    ASSERT_EQ_INT(mb.anchor_click_hits, 1);
    ASSERT_EQ_INT(mb.anchor_type_hits, 1);
    ASSERT_EQ_INT(mb.anchor_key_hits, 1);
    ASSERT_EQ_INT(mb.anchor_extract_hits, 1);
    ASSERT_EQ_INT(mb.wait_calm_hits, 1);
    ASSERT_EQ_INT(mb.pick_hits, 1);

    mb.stop = true;
    rosie_cu_bridge_stop(br);
#ifdef _WIN32
    WaitForSingleObject(th, 2000);
    CloseHandle(th);
#else
    pthread_join(th, NULL);
#endif
    return true;
}

/* ---------- Milestone 53: Stuck-Step Obstacle Recovery Escalator (Parser, Safety & E2E) ---------- */

static bool test_core_m53a_workflow_recovery_parser_and_safety_gate(void) {
    RosieWfRecoveryPlan plan;
    char reason[160] = "";

    /* 1) Parses <think> + fenced JSON benign modal dismissal cleanly */
    const char *raw_modal =
        "<think>A notification dialog is covering the inbox.</think>\n"
        "```json\n"
        "{\"kind\":\"dismiss_modal\",\"diagnosis\":\"Instagram Turn on Notifications popup blocks inbox\","
        "\"action\":\"click_anchor\",\"role\":\"button\",\"aria_label\":\"Not Now\",\"landmark\":\"dialog\"}\n"
        "```";
    ASSERT_TRUE(rosie_wf_recover_parse_plan(raw_modal, &plan));
    ASSERT_EQ_INT((int)plan.kind, (int)ROSIE_WF_OBS_DISMISS_MODAL);
    ASSERT_EQ_INT((int)plan.action, (int)ROSIE_WF_RACT_CLICK_ANCHOR);
    ASSERT_STR_EQ(plan.anchor.aria_label, "Not Now");
    ASSERT_STR_EQ(plan.anchor.landmark, "dialog");
    ASSERT_TRUE(rosie_wf_recover_is_safe_autonomous(&plan, reason, sizeof(reason)));

    /* 2) Benign native Escape key & https URL navigation pass safety gate */
    ASSERT_TRUE(rosie_wf_recover_parse_plan(
        "{\"kind\":\"dismiss_modal\",\"diagnosis\":\"Blender splash screen\",\"action\":\"key\",\"key\":\"Escape\"}",
        &plan));
    ASSERT_TRUE(rosie_wf_recover_is_safe_autonomous(&plan, reason, sizeof(reason)));

    ASSERT_TRUE(rosie_wf_recover_parse_plan(
        "{\"kind\":\"unblock_nav\",\"diagnosis\":\"Landed on Home instead of inbox\",\"action\":\"navigate\",\"target\":\"https://www.instagram.com/direct/inbox/\"}",
        &plan));
    ASSERT_TRUE(rosie_wf_recover_is_safe_autonomous(&plan, reason, sizeof(reason)));

    /* 3) Hard Deterministic Safety Gate MUST reject CAPTCHA, login, 2FA, payment, delete, perms & unsafe keys */
    static const char *const k_unsafe_plans[] = {
        "{\"kind\":\"dismiss_modal\",\"diagnosis\":\"Cloudflare check\",\"action\":\"click_anchor\",\"aria_label\":\"Verify you are human\"}",
        "{\"kind\":\"dismiss_modal\",\"diagnosis\":\"reCAPTCHA box\",\"action\":\"click_target\",\"target\":\"I am not a robot\"}",
        "{\"kind\":\"unblock_nav\",\"diagnosis\":\"Session expired\",\"action\":\"click_anchor\",\"aria_label\":\"Log In\"}",
        "{\"kind\":\"dismiss_modal\",\"diagnosis\":\"Enter 2FA code\",\"action\":\"click_target\",\"target\":\"Continue\"}",
        "{\"kind\":\"dismiss_modal\",\"diagnosis\":\"Upsell dialog\",\"action\":\"click_anchor\",\"aria_label\":\"Confirm payment\"}",
        "{\"kind\":\"dismiss_modal\",\"diagnosis\":\"Confirm dialog\",\"action\":\"click_anchor\",\"aria_label\":\"Delete permanently\"}",
        "{\"kind\":\"dismiss_modal\",\"diagnosis\":\"Browser bar\",\"action\":\"click_anchor\",\"aria_label\":\"Allow microphone\"}",
        "{\"kind\":\"dismiss_modal\",\"diagnosis\":\"Close window\",\"action\":\"key\",\"key\":\"Alt+F4\"}",
        "{\"kind\":\"dismiss_modal\",\"diagnosis\":\"Close tab\",\"action\":\"key\",\"key\":\"Ctrl+W\"}",
        "{\"kind\":\"unblock_nav\",\"diagnosis\":\"Bad scheme\",\"action\":\"navigate\",\"target\":\"javascript:alert(1)\"}"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_unsafe_plans); i++) {
        ASSERT_TRUE(rosie_wf_recover_parse_plan(k_unsafe_plans[i], &plan));
        ASSERT_TRUE(!rosie_wf_recover_is_safe_autonomous(&plan, reason, sizeof(reason)));
        ASSERT_TRUE(reason[0] != '\0');
    }

    /* 4) Explicit needs_user & unrecoverable parse cleanly */
    ASSERT_TRUE(rosie_wf_recover_parse_plan(
        "{\"kind\":\"needs_user\",\"diagnosis\":\"Instagram requires 2FA code\",\"action\":\"none\"}", &plan));
    ASSERT_EQ_INT((int)plan.kind, (int)ROSIE_WF_OBS_NEEDS_USER);
    ASSERT_TRUE(!rosie_wf_recover_is_safe_autonomous(&plan, reason, sizeof(reason)));

    ASSERT_TRUE(rosie_wf_recover_parse_plan(
        "{\"kind\":\"unrecoverable\",\"diagnosis\":\"HTTP 503 Service Unavailable\",\"action\":\"none\"}", &plan));
    ASSERT_EQ_INT((int)plan.kind, (int)ROSIE_WF_OBS_UNRECOVERABLE);
    return true;
}

typedef struct {
    int      scenario;           /* 1=modal, 2=2hop_nav, 3=native_splash, 4=captcha_block, 5=loop_cap, 6=happy */
    bool     modal_blocking;
    bool     cookie_blocking;
    bool     wrong_screen;
    bool     splash_blocking;
    int      diagnose_calls;
    int      dismiss_clicks;
    int      nav_calls;
    int      native_keys;
    int      native_clicks;
    uint8_t *frame_clean;
    uint8_t *frame_splash;
    int32_t  fw;
    int32_t  fh;
} M53RecMock;

static bool m53_bg_tab(void *ctx, const char *url, bool reuse, int32_t *tid, int tmo) {
    (void)ctx; (void)url; (void)reuse; (void)tmo;
    *tid = 77;
    return true;
}

static bool m53_br_click(void *ctx, int32_t tid, const RosieSemanticAnchor *a, int tmo) {
    M53RecMock *m = (M53RecMock *)ctx;
    (void)tid; (void)tmo;
    if (a && rosie_str_ieq(a->aria_label, "Not Now")) {
        m->dismiss_clicks++;
        m->modal_blocking = false;
        return true;
    }
    if (a && rosie_str_ieq(a->aria_label, "Accept Cookies")) {
        m->dismiss_clicks++;
        m->cookie_blocking = false;
        return true;
    }
    if (m->modal_blocking || m->cookie_blocking || m->wrong_screen) return false;
    return true;
}

static bool m53_br_nav(void *ctx, int32_t tid, const char *url, int tmo) {
    M53RecMock *m = (M53RecMock *)ctx;
    (void)tid; (void)tmo;
    if (url && strstr(url, "direct/inbox")) {
        m->nav_calls++;
        m->wrong_screen = false;
        return true;
    }
    return false;
}

static bool m53_br_wait(void *ctx, int32_t tid, const char *needle, int q, int tmo) {
    M53RecMock *m = (M53RecMock *)ctx;
    (void)tid; (void)needle; (void)q; (void)tmo;
    return (m->scenario != 6); /* Scenario 6 exercises wait stop_quietly = 0 diagnose calls */
}

static bool m53_capture_rgb(void *ctx, uint8_t **rgb_out, int32_t *w_out, int32_t *h_out) {
    M53RecMock *m = (M53RecMock *)ctx;
    const uint8_t *src = m->splash_blocking ? m->frame_splash : m->frame_clean;
    if (!src) return false;
    size_t nb = (size_t)m->fw * (size_t)m->fh * 3u;
    uint8_t *cp = (uint8_t *)malloc(nb);
    if (!cp) return false;
    memcpy(cp, src, nb);
    *rgb_out = cp;
    *w_out = m->fw;
    *h_out = m->fh;
    return true;
}

static bool m53_native_key(void *ctx, const char *combo) {
    M53RecMock *m = (M53RecMock *)ctx;
    m->native_keys++;
    if (combo && rosie_str_ieq(combo, "Escape")) m->splash_blocking = false;
    return true;
}

static bool m53_native_click(void *ctx, int32_t x, int32_t y) {
    (void)x; (void)y;
    ((M53RecMock *)ctx)->native_clicks++;
    return true;
}

static bool m53_focus_app(void *ctx, const char *app, const char *cmd) {
    (void)ctx; (void)app; (void)cmd;
    return true;
}

static bool m53_diagnose(void *ctx, bool is_browser, int32_t tab_id,
                         const char *sys, const char *user, char *out, size_t cap) {
    M53RecMock *m = (M53RecMock *)ctx;
    (void)tab_id; (void)sys; (void)user;
    m->diagnose_calls++;
    if (m->scenario == 1) {
        rosie_strlcpy(out,
                      "{\"kind\":\"dismiss_modal\",\"diagnosis\":\"Turn on Notifications modal\","
                      "\"action\":\"click_anchor\",\"role\":\"button\",\"aria_label\":\"Not Now\"}",
                      cap);
        return true;
    }
    if (m->scenario == 2) {
        if (m->cookie_blocking) {
            rosie_strlcpy(out,
                          "{\"kind\":\"dismiss_modal\",\"diagnosis\":\"Cookie consent banner\","
                          "\"action\":\"click_anchor\",\"role\":\"button\",\"aria_label\":\"Accept Cookies\"}",
                          cap);
        } else {
            rosie_strlcpy(out,
                          "{\"kind\":\"unblock_nav\",\"diagnosis\":\"Landed on Home instead of inbox\","
                          "\"action\":\"navigate\",\"target\":\"https://www.instagram.com/direct/inbox/\"}",
                          cap);
        }
        return true;
    }
    if (m->scenario == 3 && !is_browser) {
        rosie_strlcpy(out,
                      "{\"kind\":\"dismiss_modal\",\"diagnosis\":\"Blender startup splash screen\","
                      "\"action\":\"key\",\"key\":\"Escape\"}",
                      cap);
        return true;
    }
    if (m->scenario == 4) {
        /* Hostile/hallucinated LLM attempts to click CAPTCHA — deterministic safety gate MUST block! */
        rosie_strlcpy(out,
                      "{\"kind\":\"dismiss_modal\",\"diagnosis\":\"Cloudflare anti-bot gate\","
                      "\"action\":\"click_anchor\",\"role\":\"button\",\"aria_label\":\"Verify you are human\"}",
                      cap);
        return true;
    }
    if (m->scenario == 5) {
        /* Always returns a benign key that doesn't fix the permanently missing element -> tests budget cap! */
        rosie_strlcpy(out,
                      "{\"kind\":\"dismiss_modal\",\"diagnosis\":\"Persistent overlay\",\"action\":\"key\",\"key\":\"Escape\"}",
                      cap);
        return true;
    }
    return false;
}

static bool test_core_m53b_workflow_obstacle_recovery_e2e(void) {
    RosieWorkflowHost h = {
        .name                = "m53-mock",
        .bg_tab              = m53_bg_tab,
        .browser_click       = m53_br_click,
        .browser_navigate    = m53_br_nav,
        .browser_wait_calm   = m53_br_wait,
        .focus_or_open_app   = m53_focus_app,
        .capture_rgb         = m53_capture_rgb,
        .native_key          = m53_native_key,
        .native_click        = m53_native_click,
        .sleep_ms            = ma_sleep_zero,
        .diagnose_stuck_step = m53_diagnose,
    };

    const char *br_yaml =
        "name: \"IG Inbox Open\"\n"
        "lane: browser_background\n"
        "steps:\n"
        "  - id: open_ig\n"
        "    action: tab\n"
        "    tab: ig\n"
        "    url: \"https://www.instagram.com/direct/inbox/\"\n"
        "  - id: click_thread\n"
        "    action: click\n"
        "    tab: ig\n"
        "    anchor:\n"
        "      role: \"button\"\n"
        "      aria_label: \"Unread thread\"\n";

    /* 1) Browser notification modal cleared -> original click retried & SUCCEEDS! */
    RosieWorkflow wf;
    ASSERT_TRUE(rosie_workflow_parse_yaml(br_yaml, "ig", "", &wf));
    M53RecMock m1 = { .scenario = 1, .modal_blocking = true };
    RosieWorkflowRunReport rep;
    ASSERT_EQ_INT((int)rosie_workflow_run(&wf, &h, &m1, NULL, NULL, &rep), (int)ROSIE_WF_STATUS_OK);
    ASSERT_EQ_INT(m1.diagnose_calls, 1);
    ASSERT_EQ_INT(m1.dismiss_clicks, 1);
    ASSERT_EQ_INT((int)rep.steps_recovered, 1);
    ASSERT_STR_EQ(rep.log[1].tier, "Obstacle-Cleared");

    /* 2) 2-hop recovery: dismiss Cookie banner (hop 1) + navigate from Home to Inbox (hop 2) -> SUCCEEDS! */
    M53RecMock m2 = { .scenario = 2, .cookie_blocking = true, .wrong_screen = true };
    ASSERT_EQ_INT((int)rosie_workflow_run(&wf, &h, &m2, NULL, NULL, &rep), (int)ROSIE_WF_STATUS_OK);
    ASSERT_EQ_INT(m2.diagnose_calls, 2);
    ASSERT_EQ_INT(m2.dismiss_clicks, 1);
    ASSERT_EQ_INT(m2.nav_calls, 1);
    ASSERT_EQ_INT((int)rep.steps_recovered, 1);

    /* 3) Native Splash Screen: Vision sees splash -> Escape clears it -> Tier-1 Patch-dHash clicks Export! */
    const int32_t W = 640, H = 480;
    uint8_t *f_clean  = (uint8_t *)calloc((size_t)W * (size_t)H * 3u, 1u);
    uint8_t *f_splash = (uint8_t *)calloc((size_t)W * (size_t)H * 3u, 1u);
    ASSERT_TRUE(f_clean && f_splash);
    memset(f_clean, 24, (size_t)W * (size_t)H * 3u);
    memset(f_splash, 90, (size_t)W * (size_t)H * 3u); /* Splash covers entire button */
    RosieCuRect btn_r = { 200, 160, 80, 40 };
    m52_draw_distinct_button(f_clean, W, H, btn_r.x, btn_r.y, btn_r.w, btn_r.h);

    RosieWorkflow nwf;
    memset(&nwf, 0, sizeof(nwf));
    rosie_strlcpy(nwf.name, "Blender Export", sizeof(nwf.name));
    nwf.lane = ROSIE_WF_LANE_NATIVE_FG;
    nwf.enabled = true;
    nwf.n_steps = 2u;
    nwf.steps[0].kind = ROSIE_WF_STEP_APP;
    rosie_strlcpy(nwf.steps[0].id, "focus", sizeof(nwf.steps[0].id));
    rosie_strlcpy(nwf.steps[0].app_id, "blender", sizeof(nwf.steps[0].app_id));
    nwf.steps[1].kind = ROSIE_WF_STEP_CLICK;
    rosie_strlcpy(nwf.steps[1].id, "export", sizeof(nwf.steps[1].id));
    nwf.steps[1].has_visual = true;
    ASSERT_TRUE(rosie_wf_visual_build_anchor(f_clean, W, H, btn_r, "blender", "Scene", "Export",
                                             "Export button", &nwf.steps[1].visual));

    M53RecMock m3 = {
        .scenario = 3, .splash_blocking = true,
        .frame_clean = f_clean, .frame_splash = f_splash, .fw = W, .fh = H
    };
    ASSERT_EQ_INT((int)rosie_workflow_run(&nwf, &h, &m3, NULL, NULL, &rep), (int)ROSIE_WF_STATUS_OK);
    ASSERT_EQ_INT(m3.diagnose_calls, 1);
    ASSERT_EQ_INT(m3.native_keys, 1);
    ASSERT_EQ_INT(m3.native_clicks, 1);
    ASSERT_EQ_INT((int)rep.steps_recovered, 1);
    ASSERT_STR_EQ(rep.log[1].tier, "Obstacle-Cleared");

    /* 4) Hallucinated CAPTCHA click blocked by deterministic safety gate -> NEEDS_USER with 0 clicks! */
    M53RecMock m4 = { .scenario = 4, .modal_blocking = true };
    ASSERT_EQ_INT((int)rosie_workflow_run(&wf, &h, &m4, NULL, NULL, &rep), (int)ROSIE_WF_STATUS_NEEDS_USER);
    ASSERT_EQ_INT(m4.dismiss_clicks, 0);
    ASSERT_TRUE(strstr(rep.summary, "needs your attention") != NULL);

    /* 5) Bounded budget cap: persistent unfixable obstacle stops cleanly after 2 attempts (no loop!) */
    M53RecMock m5 = { .scenario = 5, .modal_blocking = true };
    ASSERT_EQ_INT((int)rosie_workflow_run(&wf, &h, &m5, NULL, NULL, &rep), (int)ROSIE_WF_STATUS_FAILED);
    ASSERT_EQ_INT(m5.diagnose_calls, 2);

    /* 6) Expected wait `on_timeout: stop_quietly` uses 0 Vision/Brain escalation calls! */
    const char *wait_yaml =
        "name: \"Quiet Poll\"\n"
        "lane: browser_background\n"
        "steps:\n"
        "  - id: open_ig\n"
        "    action: tab\n"
        "    tab: ig\n"
        "    url: \"https://www.instagram.com/direct/inbox/\"\n"
        "  - id: check_unread\n"
        "    action: wait\n"
        "    tab: ig\n"
        "    until: \"Unread\"\n"
        "    on_timeout: stop_quietly\n";
    RosieWorkflow wwf;
    ASSERT_TRUE(rosie_workflow_parse_yaml(wait_yaml, "poll", "", &wwf));
    M53RecMock m6 = { .scenario = 6 };
    ASSERT_EQ_INT((int)rosie_workflow_run(&wwf, &h, &m6, NULL, NULL, &rep), (int)ROSIE_WF_STATUS_STOPPED_QUIETLY);
    ASSERT_EQ_INT(m6.diagnose_calls, 0);

    free(f_clean);
    free(f_splash);
    return true;
}

/* ---------- Milestone 54: Universal Systems-Engineering Reliability Primitives ---------- */

static bool test_core_m54a_workflow_state_store_dedupe_breaker_ckpt(void) {
    /* 1) Deterministic FNV-1a64 with whitespace normalization */
    uint64_t h1 = rosie_wf_fnv1a64_normalized("  Hello   world!\n\t ");
    uint64_t h2 = rosie_wf_fnv1a64_normalized("Hello world!");
    uint64_t h3 = rosie_wf_fnv1a64_normalized("Hello world?");
    ASSERT_TRUE(h1 != 0u);
    ASSERT_TRUE(h1 == h2);
    ASSERT_TRUE(h1 != h3);

    /* 2) 64-slot FIFO dedupe ring wrap-around & duplicate-insert guard */
    RosieWorkflowState st;
    rosie_wf_state_init(&st);
    uint64_t hashes[80];
    for (uint32_t i = 0u; i < 80u; i++) {
        char buf[32];
        snprintf(buf, sizeof(buf), "msg-item-%u", i);
        hashes[i] = rosie_wf_fnv1a64_normalized(buf);
        rosie_wf_state_dedupe_record(&st, hashes[i]);
    }
    ASSERT_EQ_INT((int)st.dedupe_count, (int)ROSIE_WF_DEDUPE_RING_CAP);
    for (uint32_t i = 0u; i < 16u; i++) {
        ASSERT_TRUE(!rosie_wf_state_dedupe_seen(&st, hashes[i]));
    }
    for (uint32_t i = 16u; i < 80u; i++) {
        ASSERT_TRUE(rosie_wf_state_dedupe_seen(&st, hashes[i]));
    }
    /* Recording an already-present hash must NOT evict another entry */
    rosie_wf_state_dedupe_record(&st, hashes[79]);
    ASSERT_TRUE(rosie_wf_state_dedupe_seen(&st, hashes[16]));

    /* 3) SRE Circuit Breaker state machine */
    ASSERT_TRUE(rosie_wf_state_circuit_allows(&st, true));
    rosie_wf_state_record_failure(&st, "timeout 1", 1000, 3u);
    ASSERT_TRUE(!st.circuit_open);
    ASSERT_TRUE(rosie_wf_state_circuit_allows(&st, true));
    rosie_wf_state_record_failure(&st, "timeout 2", 2000, 3u);
    ASSERT_TRUE(!st.circuit_open);
    rosie_wf_state_record_failure(&st, "login wall", 3000, 3u);
    ASSERT_TRUE(st.circuit_open);
    ASSERT_EQ_INT((int)st.consecutive_failures, 3);
    ASSERT_TRUE(!rosie_wf_state_circuit_allows(&st, true));   /* Scheduled blocked! */
    ASSERT_TRUE(rosie_wf_state_circuit_allows(&st, false));   /* Manual always allowed! */
    ASSERT_STR_EQ(st.last_error, "login wall");

    /* 4) Step checkpoint with multiline & escaped chars + atomic disk round-trip */
    RosieWorkflowVars vars;
    rosie_wf_vars_init(&vars);
    rosie_wf_vars_set(&vars, "dm", "Line 1\nLine 2\twith\\slash=ok");
    rosie_wf_vars_set(&vars, "sender", "alice");
    rosie_wf_state_save_checkpoint(&st, 4u, &vars, 4000);

    const char *spath = "/tmp/rosie_test_m54a.state";
    (void)rosie_fs_unlink(spath);
    ASSERT_TRUE(rosie_wf_state_save(&st, spath));

    RosieWorkflowState loaded;
    ASSERT_TRUE(rosie_wf_state_load(&loaded, spath));
    ASSERT_EQ_INT((int)loaded.dedupe_count, (int)ROSIE_WF_DEDUPE_RING_CAP);
    ASSERT_TRUE(rosie_wf_state_dedupe_seen(&loaded, hashes[16]));
    ASSERT_TRUE(rosie_wf_state_dedupe_seen(&loaded, hashes[79]));
    ASSERT_TRUE(!rosie_wf_state_dedupe_seen(&loaded, hashes[0]));
    ASSERT_TRUE(loaded.circuit_open);
    ASSERT_EQ_INT((int)loaded.consecutive_failures, 3);
    ASSERT_STR_EQ(loaded.last_error, "login wall");
    ASSERT_TRUE(loaded.ckpt.valid);
    ASSERT_EQ_INT((int)loaded.ckpt.next_step_idx, 4);
    ASSERT_STR_EQ(rosie_wf_vars_get(&loaded.ckpt.vars, "dm"), "Line 1\nLine 2\twith\\slash=ok");
    ASSERT_STR_EQ(rosie_wf_vars_get(&loaded.ckpt.vars, "sender"), "alice");

    /* 5) reset_health clears breaker without wiping dedupe ring; record_success clears ckpt too */
    rosie_wf_state_reset_health(&loaded);
    ASSERT_TRUE(!loaded.circuit_open);
    ASSERT_EQ_INT((int)loaded.consecutive_failures, 0);
    ASSERT_TRUE(rosie_wf_state_dedupe_seen(&loaded, hashes[79]));

    rosie_wf_state_record_success(&loaded, 5000);
    ASSERT_TRUE(!loaded.ckpt.valid);
    ASSERT_EQ_INT((int)loaded.last_success_us, 5000);

    (void)rosie_fs_unlink(spath);
    return true;
}

static bool test_core_m54b_window_relative_and_polarity_invariant_visual(void) {
    const int32_t W = 1600, H = 900;
    size_t sz = (size_t)W * (size_t)H * 3u;
    uint8_t *f1 = (uint8_t *)malloc(sz);
    uint8_t *f2 = (uint8_t *)malloc(sz);
    uint8_t *f3 = (uint8_t *)malloc(sz);
    uint8_t *f_flat = (uint8_t *)malloc(sz);
    ASSERT_TRUE(f1 && f2 && f3 && f_flat);

    /* Original window at (100, 80, 500, 360) with button at window-relative (+180, +140) */
    memset(f1, 28, sz);
    RosieCuRect win1 = { 100, 80, 500, 360 };
    RosieCuRect btn1 = { win1.x + 180, win1.y + 140, 84, 42 };
    m52_draw_distinct_button(f1, W, H, btn1.x, btn1.y, btn1.w, btn1.h);

    RosieVisualAnchor va;
    ASSERT_TRUE(rosie_wf_visual_build_anchor_in_frame(f1, W, H, win1, btn1, true,
                                                      "blender", "Scene", "Render",
                                                      "Render button", &va));
    ASSERT_TRUE(va.window_relative);
    ASSERT_TRUE(va.norm_x > 0.35f && va.norm_x < 0.37f); /* 180/500 = 0.36 */

    /* A) Window moved 820 px right & 330 px down -> window-relative locates with hamming == 0! */
    memset(f2, 28, sz);
    RosieCuRect win2 = { 920, 410, 500, 360 };
    RosieCuRect btn2 = { win2.x + 180, win2.y + 140, 84, 42 };
    m52_draw_distinct_button(f2, W, H, btn2.x, btn2.y, btn2.w, btn2.h);

    int32_t cx = 0, cy = 0;
    uint32_t ham = 64u;
    ASSERT_TRUE(rosie_wf_visual_locate_in_frame(&va, f2, W, H, &win2, 48, 11u, &cx, &cy, &ham));
    ASSERT_EQ_INT((int)ham, 0);
    ASSERT_TRUE(abs(cx - (btn2.x + btn2.w / 2)) <= 1);
    ASSERT_TRUE(abs(cy - (btn2.y + btn2.h / 2)) <= 1);

    /* B) Dark <-> Light Theme Flip (255 - rgb) + (+14, -10) px layout shift inside moved window! */
    memset(f3, 28, sz);
    RosieCuRect btn3 = { win2.x + 180 + 14, win2.y + 140 - 10, 84, 42 };
    m52_draw_distinct_button(f3, W, H, btn3.x, btn3.y, btn3.w, btn3.h);
    for (size_t i = 0u; i < sz; i++) f3[i] = (uint8_t)(255u - f3[i]);

    cx = 0; cy = 0; ham = 64u;
    ASSERT_TRUE(rosie_wf_visual_locate_in_frame(&va, f3, W, H, &win2, 48, 11u, &cx, &cy, &ham));
    ASSERT_TRUE(ham <= 2u);
    ASSERT_TRUE(abs(cx - (btn3.x + btn3.w / 2)) <= 2);
    ASSERT_TRUE(abs(cy - (btn3.y + btn3.h / 2)) <= 2);

    /* C) Flat uniform light-gray frame MUST NOT falsely match via polarity inversion */
    memset(f_flat, 210, sz);
    ASSERT_TRUE(!rosie_wf_visual_locate_in_frame(&va, f_flat, W, H, &win2, 48, 11u, &cx, &cy, &ham));

    /* D) YAML round-trip of all M54 fields */
    const char *yaml =
        "name: \"M54 YAML Check\"\n"
        "lane: hybrid\n"
        "max_failures: 4\n"
        "steps:\n"
        "  - id: open_bg\n"
        "    action: tab\n"
        "    tab: tmp\n"
        "    url: \"https://example.org\"\n"
        "    close_on_finish: true\n"
        "  - id: read_msg\n"
        "    action: extract\n"
        "    tab: tmp\n"
        "    into: msg\n"
        "    dedupe_on: \"{{msg}}\"\n"
        "    retries: 3\n"
        "    retry_delay_ms: 250\n"
        "  - id: click_native\n"
        "    action: click\n"
        "    retries: 0\n"
        "    visual:\n"
        "      app_id: \"blender\"\n"
        "      window_relative: true\n"
        "      norm_x: 0.360000\n"
        "      norm_y: 0.388889\n"
        "      norm_w: 0.168000\n"
        "      norm_h: 0.116667\n"
        "      dhash64: \"0123456789abcdef\"\n"
        "      luma_mean: 90\n"
        "      luma_contrast: 45\n";
    RosieWorkflow wf1, wf2;
    ASSERT_TRUE(rosie_workflow_parse_yaml(yaml, "m54-yaml", "", &wf1));
    ASSERT_EQ_INT((int)wf1.max_failures, 4);
    ASSERT_TRUE(wf1.steps[0].close_on_finish);
    ASSERT_STR_EQ(wf1.steps[1].dedupe_on, "{{msg}}");
    ASSERT_EQ_INT((int)wf1.steps[1].retries, 3);
    ASSERT_EQ_INT((int)wf1.steps[1].retry_delay_ms, 250);
    ASSERT_EQ_INT((int)wf1.steps[2].retries, 0);
    ASSERT_TRUE(wf1.steps[2].visual.window_relative);

    char out[4096];
    ASSERT_TRUE(rosie_workflow_format_yaml(&wf1, out, sizeof(out)) > 0u);
    ASSERT_TRUE(rosie_workflow_parse_yaml(out, "m54-yaml", "", &wf2));
    ASSERT_EQ_INT((int)wf2.max_failures, 4);
    ASSERT_TRUE(wf2.steps[0].close_on_finish);
    ASSERT_STR_EQ(wf2.steps[1].dedupe_on, "{{msg}}");
    ASSERT_EQ_INT((int)wf2.steps[1].retries, 3);
    ASSERT_EQ_INT((int)wf2.steps[1].retry_delay_ms, 250);
    ASSERT_EQ_INT((int)wf2.steps[2].retries, 0);
    ASSERT_TRUE(wf2.steps[2].visual.window_relative);

    free(f1); free(f2); free(f3); free(f_flat);
    return true;
}

typedef struct {
    int      bg_tab_calls;
    int32_t  next_tab_id;
    int32_t  alive_tab_id;
    int32_t  last_closed_tab;
    int      close_calls;
    int      extract_calls;
    int      click_calls;
    int      type_calls;
    int      confirm_calls;
    int      diagnose_calls;
    int      heal_calls;
    int      fail_clicks_left;
    bool     approve_gate;
    bool     trigger_needs_user;
    bool     always_fail_click;
    bool     kill_tab_on_first_click;
    bool     cancel_after_extract;
    bool     cancelled;
    uint32_t sleep_log[8];
    int      sleep_count;
    char     extract_payload[128];
    char     last_typed[256];
} M54Mock;

static bool m54_is_cancelled(void *ctx) { return ((M54Mock *)ctx)->cancelled; }
static bool m54_bg_tab(void *ctx, const char *url, bool reuse, int32_t *tid, int ms) {
    (void)url; (void)ms;
    M54Mock *m = (M54Mock *)ctx;
    m->bg_tab_calls++;
    if (reuse && m->alive_tab_id > 0) {
        *tid = m->alive_tab_id;
        return true;
    }
    m->alive_tab_id = m->next_tab_id;
    m->next_tab_id += 32;
    *tid = m->alive_tab_id;
    return true;
}
static bool m54_close_tab(void *ctx, int32_t tid, int ms) {
    (void)ms;
    M54Mock *m = (M54Mock *)ctx;
    m->close_calls++;
    m->last_closed_tab = tid;
    if (m->alive_tab_id == tid) m->alive_tab_id = 0;
    return true;
}
static bool m54_extract(void *ctx, int32_t tid, const RosieSemanticAnchor *a, char *out, size_t cap, int ms) {
    (void)tid; (void)a; (void)ms;
    M54Mock *m = (M54Mock *)ctx;
    m->extract_calls++;
    rosie_strlcpy(out, m->extract_payload, cap);
    if (m->cancel_after_extract) m->cancelled = true;
    return true;
}
static bool m54_click(void *ctx, int32_t tid, const RosieSemanticAnchor *a, int ms) {
    (void)a; (void)ms;
    M54Mock *m = (M54Mock *)ctx;
    m->click_calls++;
    if (m->kill_tab_on_first_click) {
        m->kill_tab_on_first_click = false;
        m->alive_tab_id = 0; /* simulate user closing the bound tab mid-run */
        return false;
    }
    if (m->alive_tab_id > 0 && tid != m->alive_tab_id) return false;
    if (m->always_fail_click || m->trigger_needs_user) return false;
    if (m->fail_clicks_left > 0) {
        m->fail_clicks_left--;
        return false;
    }
    return true;
}
static bool m54_type(void *ctx, int32_t tid, const RosieSemanticAnchor *a, const char *txt, bool sub, int ms) {
    (void)tid; (void)a; (void)sub; (void)ms;
    M54Mock *m = (M54Mock *)ctx;
    m->type_calls++;
    rosie_strlcpy(m->last_typed, txt ? txt : "", sizeof(m->last_typed));
    return true;
}
static bool m54_confirm(void *ctx, const char *p) {
    (void)p;
    M54Mock *m = (M54Mock *)ctx;
    m->confirm_calls++;
    return m->approve_gate;
}
static bool m54_heal(void *ctx, int32_t tid, const char *intent, RosieSemanticAnchor *out) {
    (void)tid; (void)intent; (void)out;
    ((M54Mock *)ctx)->heal_calls++;
    return false;
}
static bool m54_diagnose(void *ctx, bool br, int32_t tid, const char *sys, const char *usr, char *out, size_t cap) {
    (void)br; (void)tid; (void)sys; (void)usr;
    M54Mock *m = (M54Mock *)ctx;
    m->diagnose_calls++;
    if (m->trigger_needs_user) {
        rosie_strlcpy(out, "{\"kind\":\"needs_user\",\"action\":\"none\",\"diagnosis\":\"Login expired\"}", cap);
        return true;
    }
    rosie_strlcpy(out, "{\"kind\":\"unrecoverable\",\"action\":\"none\",\"diagnosis\":\"Server 500\"}", cap);
    return true;
}
static void m54_sleep(void *ctx, uint32_t ms) {
    M54Mock *m = (M54Mock *)ctx;
    if (m->sleep_count < 8) m->sleep_log[m->sleep_count++] = ms;
}

static bool test_core_m54c_workflow_reliability_primitives_e2e(void) {
    RosieWorkflowHost h = {
        .name                = "m54-mock",
        .is_cancelled        = m54_is_cancelled,
        .bg_tab              = m54_bg_tab,
        .browser_close_tab   = m54_close_tab,
        .browser_click       = m54_click,
        .browser_type        = m54_type,
        .browser_extract     = m54_extract,
        .heal_browser_anchor = m54_heal,
        .diagnose_stuck_step = m54_diagnose,
        .confirm_gate        = m54_confirm,
        .sleep_ms            = m54_sleep,
    };

    /* Case 1: Exact-Once Dedupe Commit Invariant (DENIED must NOT commit; OK commits; 3rd skips!) */
    const char *st1 = "/tmp/rosie_test_m54c_dedupe.state";
    (void)rosie_fs_unlink(st1);
    const char *dedupe_yaml =
        "name: \"DM Auto Reply\"\n"
        "lane: browser_background\n"
        "gate: confirm\n"
        "steps:\n"
        "  - id: open_tab\n"
        "    action: tab\n"
        "    tab: dm\n"
        "    url: \"https://chat.example/inbox\"\n"
        "    close_on_finish: true\n"
        "  - id: read_dm\n"
        "    action: extract\n"
        "    tab: dm\n"
        "    into: msg\n"
        "    dedupe_on: \"{{msg}}\"\n"
        "  - id: ask_ok\n"
        "    action: gate\n"
        "    prompt: \"Send reply to {{msg}}?\"\n"
        "  - id: send_reply\n"
        "    action: type\n"
        "    tab: dm\n"
        "    text: \"ACK: {{msg}}\"\n"
        "    submit: true\n";
    RosieWorkflow dwf;
    ASSERT_TRUE(rosie_workflow_parse_yaml(dedupe_yaml, "dm-reply", "", &dwf));
    RosieWorkflowRunOpts dopts = { .state_path_opt = st1 };
    RosieWorkflowRunReport rep;

    M54Mock m1 = { .next_tab_id = 10, .approve_gate = false };
    rosie_strlcpy(m1.extract_payload, "Hey! Price?", sizeof(m1.extract_payload));
    ASSERT_EQ_INT((int)rosie_workflow_run(&dwf, &h, &m1, &dopts, NULL, &rep), (int)ROSIE_WF_STATUS_DENIED);
    ASSERT_EQ_INT(m1.type_calls, 0);
    ASSERT_EQ_INT((int)rep.tabs_closed, 1); /* RAII closed tab even on DENIED! */

    /* Run 2: User approves -> succeeds & commits dedupe hash */
    m1.approve_gate = true;
    ASSERT_EQ_INT((int)rosie_workflow_run(&dwf, &h, &m1, &dopts, NULL, &rep), (int)ROSIE_WF_STATUS_OK);
    ASSERT_EQ_INT(m1.type_calls, 1);
    ASSERT_STR_EQ(m1.last_typed, "ACK: Hey! Price?");
    ASSERT_EQ_INT((int)rep.tabs_closed, 1);

    /* Run 3: Same message with whitespace jitter -> skipped quietly, 0 sends, 0 confirm prompts! */
    rosie_strlcpy(m1.extract_payload, "  Hey!   Price?\n ", sizeof(m1.extract_payload));
    int confirms_before = m1.confirm_calls;
    ASSERT_EQ_INT((int)rosie_workflow_run(&dwf, &h, &m1, &dopts, NULL, &rep), (int)ROSIE_WF_STATUS_STOPPED_QUIETLY);
    ASSERT_TRUE(rep.dedupe_skipped);
    ASSERT_EQ_INT(m1.type_calls, 1);
    ASSERT_EQ_INT(m1.confirm_calls, confirms_before);
    ASSERT_EQ_INT((int)rep.tabs_closed, 1);
    (void)rosie_fs_unlink(st1);

    /* Case 2: Bounded Hydration Backoff Retries (2 transient fails -> 3rd succeeds, 0 LLM/heal!) */
    const char *retry_yaml =
        "name: \"SPA Hydration Retry\"\n"
        "lane: browser_background\n"
        "steps:\n"
        "  - id: open\n"
        "    action: tab\n"
        "    tab: spa\n"
        "    url: \"https://spa.example\"\n"
        "  - id: click_btn\n"
        "    action: click\n"
        "    tab: spa\n"
        "    retries: 2\n"
        "    retry_delay_ms: 50\n"
        "    anchor:\n"
        "      role: \"button\"\n"
        "      aria_label: \"Submit\"\n"
        "      fallback_intent: \"Submit button\"\n";
    RosieWorkflow rwf;
    ASSERT_TRUE(rosie_workflow_parse_yaml(retry_yaml, "spa", "", &rwf));
    M54Mock m2 = { .next_tab_id = 10, .fail_clicks_left = 2 };
    ASSERT_EQ_INT((int)rosie_workflow_run(&rwf, &h, &m2, NULL, NULL, &rep), (int)ROSIE_WF_STATUS_OK);
    ASSERT_EQ_INT((int)rep.retries_used, 2);
    ASSERT_EQ_INT(m2.click_calls, 3);
    ASSERT_EQ_INT(m2.diagnose_calls, 0);
    ASSERT_EQ_INT(m2.heal_calls, 0);
    ASSERT_EQ_INT(m2.sleep_count, 2);
    ASSERT_EQ_INT((int)m2.sleep_log[0], 50);
    ASSERT_EQ_INT((int)m2.sleep_log[1], 100);

    /* Case 3: Step Checkpoint & Clean Mid-Run Resume (skips Step 1, keeps {{msg}}, re-binds tab!) */
    const char *st3 = "/tmp/rosie_test_m54c_ckpt.state";
    (void)rosie_fs_unlink(st3);
    const char *ckpt_yaml =
        "name: \"Checkpoint Resume\"\n"
        "lane: browser_background\n"
        "steps:\n"
        "  - id: open\n"
        "    action: tab\n"
        "    tab: app\n"
        "    url: \"https://app.example\"\n"
        "    close_on_finish: true\n"
        "  - id: fetch\n"
        "    action: extract\n"
        "    tab: app\n"
        "    into: payload\n"
        "  - id: auth_step\n"
        "    action: click\n"
        "    tab: app\n"
        "    retries: 0\n"
        "    anchor:\n"
        "      aria_label: \"Continue\"\n"
        "  - id: post_step\n"
        "    action: type\n"
        "    tab: app\n"
        "    text: \"POST={{payload}}\"\n";
    RosieWorkflow cwf;
    ASSERT_TRUE(rosie_workflow_parse_yaml(ckpt_yaml, "ckpt", "", &cwf));
    M54Mock m3 = { .next_tab_id = 10, .trigger_needs_user = true };
    rosie_strlcpy(m3.extract_payload, "saved-secret-42", sizeof(m3.extract_payload));
    RosieWorkflowRunOpts copts = { .state_path_opt = st3 };
    ASSERT_EQ_INT((int)rosie_workflow_run(&cwf, &h, &m3, &copts, NULL, &rep), (int)ROSIE_WF_STATUS_NEEDS_USER);
    ASSERT_EQ_INT(m3.extract_calls, 1);
    ASSERT_EQ_INT((int)rep.tabs_closed, 1);

    /* User logs in -> resume skips extract (Step 1), rebinds tab (Step 0), runs Steps 2..3! */
    m3.trigger_needs_user = false;
    copts.resume_from_checkpoint = true;
    ASSERT_EQ_INT((int)rosie_workflow_run(&cwf, &h, &m3, &copts, NULL, &rep), (int)ROSIE_WF_STATUS_OK);
    ASSERT_EQ_INT((int)rep.resumed_from_step, 2);
    ASSERT_EQ_INT(m3.extract_calls, 1); /* Step 1 was SKIPPED! */
    ASSERT_STR_EQ(m3.last_typed, "POST=saved-secret-42");
    ASSERT_EQ_INT((int)rep.tabs_closed, 1);
    (void)rosie_fs_unlink(st3);

    /* Case 4: Cooperative Cancellation mid-run + RAII tab cleanup */
    M54Mock m4 = { .next_tab_id = 10, .cancel_after_extract = true };
    rosie_strlcpy(m4.extract_payload, "hi", sizeof(m4.extract_payload));
    ASSERT_EQ_INT((int)rosie_workflow_run(&cwf, &h, &m4, NULL, NULL, &rep), (int)ROSIE_WF_STATUS_CANCELLED);
    ASSERT_EQ_INT(m4.click_calls, 0);
    ASSERT_EQ_INT((int)rep.tabs_closed, 1);

    /* Case 5: SRE Circuit Breaker E2E (3 scheduled fails -> 4th blocked -> manual OK resets!) */
    const char *st5 = "/tmp/rosie_test_m54c_breaker.state";
    (void)rosie_fs_unlink(st5);
    const char *brk_yaml =
        "name: \"Breaker Job\"\n"
        "lane: browser_background\n"
        "max_failures: 3\n"
        "steps:\n"
        "  - id: open\n"
        "    action: tab\n"
        "    tab: b\n"
        "    url: \"https://svc.example\"\n"
        "  - id: act\n"
        "    action: click\n"
        "    tab: b\n"
        "    retries: 0\n"
        "    anchor:\n"
        "      aria_label: \"Go\"\n";
    RosieWorkflow bwf;
    ASSERT_TRUE(rosie_workflow_parse_yaml(brk_yaml, "brk", "", &bwf));
    M54Mock m5 = { .next_tab_id = 10, .always_fail_click = true };
    RosieWorkflowRunOpts bopts = { .triggered_by_schedule = true, .state_path_opt = st5 };
    for (int k = 0; k < 3; k++) {
        ASSERT_EQ_INT((int)rosie_workflow_run(&bwf, &h, &m5, &bopts, NULL, &rep), (int)ROSIE_WF_STATUS_FAILED);
    }
    int clicks_before = m5.click_calls;
    ASSERT_EQ_INT((int)rosie_workflow_run(&bwf, &h, &m5, &bopts, NULL, &rep), (int)ROSIE_WF_STATUS_CIRCUIT_OPEN);
    ASSERT_EQ_INT((int)rep.steps_executed, 0);
    ASSERT_EQ_INT(m5.click_calls, clicks_before); /* Zero work done while circuit open! */

    /* Manual run succeeds and closes the circuit breaker cleanly */
    m5.always_fail_click = false;
    bopts.triggered_by_schedule = false;
    ASSERT_EQ_INT((int)rosie_workflow_run(&bwf, &h, &m5, &bopts, NULL, &rep), (int)ROSIE_WF_STATUS_OK);
    bopts.triggered_by_schedule = true;
    ASSERT_EQ_INT((int)rosie_workflow_run(&bwf, &h, &m5, &bopts, NULL, &rep), (int)ROSIE_WF_STATUS_OK);
    (void)rosie_fs_unlink(st5);

    /* Case 6: Stale-Tab Auto-Rebind (0 LLM!) + RAII closes the NEW rebound tab_id! */
    const char *rebind_yaml =
        "name: \"Stale Tab Rebind\"\n"
        "lane: browser_background\n"
        "steps:\n"
        "  - id: open\n"
        "    action: tab\n"
        "    tab: live\n"
        "    url: \"https://live.example\"\n"
        "    close_on_finish: true\n"
        "  - id: act\n"
        "    action: click\n"
        "    tab: live\n"
        "    retries: 0\n"
        "    anchor:\n"
        "      aria_label: \"Refresh\"\n";
    RosieWorkflow swf;
    ASSERT_TRUE(rosie_workflow_parse_yaml(rebind_yaml, "rebind", "", &swf));
    M54Mock m6 = { .next_tab_id = 10, .kill_tab_on_first_click = true };
    ASSERT_EQ_INT((int)rosie_workflow_run(&swf, &h, &m6, NULL, NULL, &rep), (int)ROSIE_WF_STATUS_OK);
    ASSERT_EQ_INT(m6.bg_tab_calls, 2);       /* 10 opened -> died -> 42 rebound! */
    ASSERT_EQ_INT(m6.diagnose_calls, 0);     /* 0 LLM calls needed! */
    ASSERT_STR_EQ(rep.log[1].tier, "Tab-Rebound");
    ASSERT_EQ_INT((int)rep.tabs_closed, 1);
    ASSERT_EQ_INT((int)m6.last_closed_tab, 42); /* RAII closed the NEW rebound tab_id! */
    return true;
}

static bool test_core_m55_unified_json_core_and_nested_isolation(void) {
    /* 1) Key-vs-value collision immunity (`"action":"key"` MUST NOT match key `"key"`!) */
    const char *j1 = "{\"action\":\"key\",\"key\":\"Escape\",\"ok\":true,\"count\":-42}";
    char val[128] = "";
    bool bv = false;
    int64_t iv = 0;
    ASSERT_TRUE(rosie_json_get_str(j1, "action", val, sizeof(val)));
    ASSERT_STR_EQ(val, "key");
    ASSERT_TRUE(rosie_json_get_str(j1, "key", val, sizeof(val)));
    ASSERT_STR_EQ(val, "Escape");
    ASSERT_TRUE(rosie_json_get_bool(j1, "ok", &bv) && bv == true);
    ASSERT_TRUE(rosie_json_get_int(j1, "count", &iv) && iv == -42);

    /* 2) Shallow depth-0 isolation: nested `"title"` inside `"tabs":[...]` MUST NOT shadow top-level `"title"` */
    const char *j2 = "{\"tabs\":[{\"title\":\"Nested Tab\",\"active\":false}],\"title\":\"Main Page\",\"active\":true}";
    ASSERT_TRUE(rosie_json_get_str(j2, "title", val, sizeof(val)));
    ASSERT_STR_EQ(val, "Main Page");
    ASSERT_TRUE(rosie_json_get_bool(j2, "active", &bv) && bv == true);
    /* Key inside string literal MUST NOT spoof a real JSON key */
    const char *j3 = "{\"say\":\"User wrote \\\"task\\\": \\\"rm -rf\\\"\",\"intent\":\"chat\"}";
    ASSERT_TRUE(!rosie_json_get_str(j3, "task", val, sizeof(val)));
    ASSERT_TRUE(rosie_json_get_str(j3, "intent", val, sizeof(val)));
    ASSERT_STR_EQ(val, "chat");

    /* 3) Full UTF-8 \uXXXX decoding (Turkish ç, ğ, ş, ö, ü + quotes/newlines) with zero heap allocs */
    const char *j4 = "{\"text\":\"G\\u00fcnayd\\u0131n \\\"Rosie\\\"\\n\\u00c7ok g\\u00fczel\"}";
    ASSERT_TRUE(rosie_json_get_str(j4, "text", val, sizeof(val)));
    ASSERT_STR_EQ(val, "Günaydın \"Rosie\"\nÇok güzel");

    /* 4) Streaming partial/truncated JSON object + type-mismatch guards */
    const char *j5 = "{\"intent\":\"chat\",\"say\":\"Hello streaming";
    ASSERT_TRUE(rosie_json_get_str(j5, "intent", val, sizeof(val)));
    ASSERT_STR_EQ(val, "chat");
    ASSERT_TRUE(rosie_json_get_str(j5, "say", val, sizeof(val)));
    ASSERT_STR_EQ(val, "Hello streaming");
    ASSERT_TRUE(!rosie_json_get_bool("{\"ok\":\"true\"}", "ok", &bv));
    ASSERT_TRUE(!rosie_json_get_bool("{\"ok\":trueish}", "ok", &bv));
    ASSERT_TRUE(!rosie_json_get_int("{\"n\":\"123\"}", "n", &iv));
    ASSERT_TRUE(!rosie_json_get_str(j1, "key", val, 0u));

    /* 5) Recovery plan nested `"anchor":{...}` isolation: inner role/aria_label parsed cleanly */
    RosieWfRecoveryPlan plan;
    const char *j6 = "{\"kind\":\"dismiss_modal\",\"diagnosis\":\"Promo\",\"action\":\"click_anchor\","
                     "\"anchor\":{\"role\":\"button\",\"aria_label\":\"Not Now\"}}";
    ASSERT_TRUE(rosie_wf_recover_parse_plan(j6, &plan));
    ASSERT_EQ_INT((int)plan.action, (int)ROSIE_WF_RACT_CLICK_ANCHOR);
    ASSERT_STR_EQ(plan.anchor.role, "button");
    ASSERT_STR_EQ(plan.anchor.aria_label, "Not Now");
    return true;
}

static bool test_core_m56_cross_platform_keys_and_x11_ewmh_parsers(void) {
    /* 1) Portable key combo normalization -> X11 xdotool + Win32 VK codes */
    RosiePlatformKeyCombo kc;
    char xfmt[64] = "";
    ASSERT_TRUE(rosie_platform_parse_key_combo("Ctrl+Shift+V", &kc));
    ASSERT_TRUE(kc.ctrl && kc.shift && !kc.alt && !kc.super_key);
    ASSERT_STR_EQ(kc.key, "v");
    ASSERT_TRUE(rosie_platform_format_xdotool_combo(&kc, xfmt, sizeof(xfmt)));
    ASSERT_STR_EQ(xfmt, "ctrl+shift+v");
    ASSERT_EQ_INT((int)rosie_platform_key_to_vk(kc.key), (int)'V');

    ASSERT_TRUE(rosie_platform_parse_key_combo("Win+1", &kc));
    ASSERT_TRUE(kc.super_key && !kc.ctrl);
    ASSERT_STR_EQ(kc.key, "1");
    ASSERT_TRUE(rosie_platform_format_xdotool_combo(&kc, xfmt, sizeof(xfmt)));
    ASSERT_STR_EQ(xfmt, "super+1");
    ASSERT_EQ_INT((int)rosie_platform_key_to_vk(kc.key), (int)'1');

    ASSERT_TRUE(rosie_platform_parse_key_combo("Alt+Tab", &kc));
    ASSERT_TRUE(rosie_platform_format_xdotool_combo(&kc, xfmt, sizeof(xfmt)));
    ASSERT_STR_EQ(xfmt, "alt+Tab");
    ASSERT_EQ_INT((int)rosie_platform_key_to_vk(kc.key), 0x09);

    ASSERT_TRUE(rosie_platform_parse_key_combo("Enter", &kc));
    ASSERT_STR_EQ(kc.key, "Return");
    ASSERT_EQ_INT((int)rosie_platform_key_to_vk(kc.key), 0x0D);
    ASSERT_EQ_INT((int)rosie_platform_key_to_vk("Escape"), 0x1B);
    ASSERT_EQ_INT((int)rosie_platform_key_to_vk("Delete"), 0x2E);
    ASSERT_EQ_INT((int)rosie_platform_key_to_vk("F12"), 0x7B);
    ASSERT_EQ_INT((int)rosie_platform_key_to_vk("Prior"), 0x21);
    ASSERT_EQ_INT((int)rosie_platform_key_to_vk("NotAKey"), 0);

    ASSERT_TRUE(rosie_platform_parse_key_combo("Super", &kc));
    ASSERT_TRUE(rosie_platform_format_xdotool_combo(&kc, xfmt, sizeof(xfmt)));
    ASSERT_STR_EQ(xfmt, "Super_L");

    /* 2) X11 `xdotool getwindowgeometry --shell` parser */
    int32_t gx = 0, gy = 0, gw = 0, gh = 0;
    const char *geo = "WINDOW=37748743\nX=120\nY=64\nWIDTH=1280\nHEIGHT=720\nSCREEN=0\n";
    ASSERT_TRUE(rosie_platform_parse_x11_geometry(geo, &gx, &gy, &gw, &gh));
    ASSERT_EQ_INT(gx, 120); ASSERT_EQ_INT(gy, 64);
    ASSERT_EQ_INT(gw, 1280); ASSERT_EQ_INT(gh, 720);
    ASSERT_TRUE(!rosie_platform_parse_x11_geometry("X=0\nY=0\nWIDTH=0\nHEIGHT=100\n", &gx, &gy, &gw, &gh));

    /* 3) X11 EWMH `xprop` parser (WM_CLASS, _NET_WM_NAME with escaped quotes, _NET_WM_STATE_FULLSCREEN) */
    RosiePlatformWindowInfo wi;
    memset(&wi, 0, sizeof(wi));
    const char *xp =
        "WM_CLASS(STRING) = \"firefox\", \"Firefox\"\n"
        "_NET_WM_NAME(UTF8_STRING) = \"Rosie \\\"Docs\\\" — Mozilla Firefox\"\n"
        "_NET_WM_STATE(ATOM) = _NET_WM_STATE_ABOVE, _NET_WM_STATE_FULLSCREEN\n";
    ASSERT_TRUE(rosie_platform_parse_x11_xprop(xp, &wi));
    ASSERT_STR_EQ(wi.app_class, "Firefox");
    ASSERT_STR_EQ(wi.title, "Rosie \"Docs\" — Mozilla Firefox");
    ASSERT_TRUE(wi.fullscreen);

    /* 4) X11 `wmctrl -lpGx` window list parser (i3/XFCE/MATE/KDE-X11/GNOME-X11) */
    const char *wmlist =
        "0x02400007  0 4123   100  80   1200 800  kitty.kitty          archbox ~/Projects/volly\n"
        "0x03800012  1 5200   0    0    1920 1080 Navigator.firefox    archbox GitHub - Rosie\n";
    RosiePlatformWindowInfo wins[8];
    uint32_t nw = rosie_platform_parse_wmctrl_list(wmlist, wins, 8u);
    ASSERT_EQ_INT((int)nw, 2);
    ASSERT_STR_EQ(wins[0].win_id, "0x02400007");
    ASSERT_EQ_INT((int)wins[0].workspace, 0);
    ASSERT_STR_EQ(wins[0].app_class, "kitty");
    ASSERT_STR_EQ(wins[0].title, "~/Projects/volly");
    ASSERT_TRUE(wins[0].has_rect && wins[0].x == 100 && wins[0].w == 1200);
    ASSERT_STR_EQ(wins[1].win_id, "0x03800012");
    ASSERT_EQ_INT((int)wins[1].workspace, 1);
    ASSERT_STR_EQ(wins[1].app_class, "firefox");
    ASSERT_STR_EQ(wins[1].title, "GitHub - Rosie");
    return true;
}

static bool test_core_m57_voice_workflow_studio_and_chat_intent(void) {
    /* 1) Idle utterance parsing: 1-turn create, 2-turn unnamed create, list, stop, dry-run */
    RosieWfBuilderCmd cmd;
    ASSERT_TRUE(rosie_wf_builder_parse_utterance("Create a workflow to like YouTube videos", false, NULL, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_START);
    ASSERT_STR_EQ(cmd.arg, "like YouTube videos");

    ASSERT_TRUE(rosie_wf_builder_parse_utterance("create a workflow", false, NULL, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_START);
    ASSERT_STR_EQ(cmd.arg, "");

    ASSERT_TRUE(rosie_wf_builder_parse_utterance("list my workflows", false, NULL, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_LIST);

    ASSERT_TRUE(rosie_wf_builder_parse_utterance("stop workflow", false, NULL, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_STOP);

    /* Non-workflow casual speech must NEVER trigger builder when idle */
    ASSERT_TRUE(!rosie_wf_builder_parse_utterance("how is the weather today?", false, NULL, &cmd));

    /* 2) Active builder voice step commands */
    ASSERT_TRUE(rosie_wf_builder_parse_utterance("click the like button", true, NULL, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_PICK_CLICK);
    ASSERT_TRUE(!cmd.prefer_native);

    ASSERT_TRUE(rosie_wf_builder_parse_utterance("click export button on screen", true, NULL, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_PICK_CLICK);
    ASSERT_TRUE(cmd.prefer_native);

    ASSERT_TRUE(rosie_wf_builder_parse_utterance("type hello world and submit", true, NULL, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_PICK_TYPE);
    ASSERT_STR_EQ(cmd.arg, "hello world");
    ASSERT_TRUE(cmd.submit);

    ASSERT_TRUE(rosie_wf_builder_parse_utterance("extract video title", true, NULL, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_PICK_EXTRACT);
    ASSERT_STR_EQ(cmd.arg, "video-title");

    ASSERT_TRUE(rosie_wf_builder_parse_utterance("wait 3 seconds", true, NULL, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_WAIT);
    ASSERT_EQ_INT(cmd.wait_ms, 3000);

    ASSERT_TRUE(rosie_wf_builder_parse_utterance("press enter", true, NULL, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_KEY);
    ASSERT_STR_EQ(cmd.arg, "Return");

    ASSERT_TRUE(rosie_wf_builder_parse_utterance("scroll down", true, NULL, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_SCROLL);
    ASSERT_EQ_INT(cmd.scroll_dy, 6);

    ASSERT_TRUE(rosie_wf_builder_parse_utterance("undo last step", true, NULL, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_UNDO);

    ASSERT_TRUE(rosie_wf_builder_parse_utterance("save and run", true, NULL, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_SAVE_AND_RUN);

    /* 3) Full 2-turn Builder Lifecycle: start unnamed -> rename -> web dedup -> native hybrid -> save -> reload */
    char dir[256];
    const char *tmp = getenv("TEMP");
    if (!tmp || !*tmp) tmp = "/tmp";
    snprintf(dir, sizeof(dir), "%s/rosie_test_m57_wf", tmp);

    RosieWfBuilder b;
    rosie_wf_builder_init(&b);
    ASSERT_TRUE(rosie_wf_builder_start(&b, "", dir));
    ASSERT_TRUE(b.active && b.awaiting_name);
    ASSERT_TRUE(rosie_wf_builder_rename(&b, "like YouTube videos", dir));
    ASSERT_TRUE(!b.awaiting_name);
    ASSERT_STR_EQ(b.draft.slug, "like-youtube-videos");

    RosieSemanticAnchor a1;
    memset(&a1, 0, sizeof(a1));
    rosie_strlcpy(a1.role, "button", sizeof(a1.role));
    rosie_strlcpy(a1.aria_label, "like this video", sizeof(a1.aria_label));

    char sum[192] = "";
    ASSERT_TRUE(rosie_wf_builder_add_web_step(&b, ROSIE_WF_STEP_CLICK,
                                              "https://www.youtube.com/watch?v=abc123",
                                              &a1, NULL, false, sum, sizeof(sum)));
    ASSERT_EQ_INT((int)b.draft.n_steps, 2); /* auto tab + click */
    ASSERT_EQ_INT(b.draft.steps[0].kind, ROSIE_WF_STEP_TAB);
    ASSERT_STR_EQ(b.draft.steps[0].tab_alias, "youtube");
    ASSERT_EQ_INT(b.draft.lane, ROSIE_WF_LANE_BROWSER_BG);

    /* Second step on same host MUST deduplicate the `tab` step */
    RosieSemanticAnchor a2 = a1;
    rosie_strlcpy(a2.aria_label, "Subscribe", sizeof(a2.aria_label));
    ASSERT_TRUE(rosie_wf_builder_add_web_step(&b, ROSIE_WF_STEP_CLICK,
                                              "https://www.youtube.com/watch?v=abc123",
                                              &a2, NULL, false, sum, sizeof(sum)));
    ASSERT_EQ_INT((int)b.draft.n_steps, 3);

    /* Native crop step auto-inserts APP focus and upgrades lane to HYBRID */
    RosieVisualAnchor va;
    memset(&va, 0, sizeof(va));
    rosie_strlcpy(va.app_id, "blender", sizeof(va.app_id));
    rosie_strlcpy(va.ocr_label, "Render", sizeof(va.ocr_label));
    va.norm_x = 0.5f; va.norm_y = 0.2f; va.norm_w = 0.08f; va.norm_h = 0.04f;
    va.dhash64 = 0x123456789ABCDEF0ULL;
    va.window_relative = true;
    ASSERT_TRUE(rosie_wf_builder_add_native_step(&b, ROSIE_WF_STEP_CLICK, &va, NULL, false, sum, sizeof(sum)));
    ASSERT_EQ_INT((int)b.draft.n_steps, 5);
    ASSERT_EQ_INT(b.draft.lane, ROSIE_WF_LANE_HYBRID);

    ASSERT_TRUE(rosie_wf_builder_add_wait(&b, NULL, 1500));
    ASSERT_TRUE(rosie_wf_builder_add_key(&b, "Return"));
    ASSERT_TRUE(rosie_wf_builder_add_scroll(&b, 6));
    ASSERT_EQ_INT((int)b.draft.n_steps, 8);
    ASSERT_TRUE(rosie_wf_builder_undo(&b));
    ASSERT_EQ_INT((int)b.draft.n_steps, 7);

    char saved_path[512] = "";
    ASSERT_TRUE(rosie_wf_builder_save(&b, saved_path, sizeof(saved_path)));
    ASSERT_TRUE(!b.active);
    ASSERT_TRUE(saved_path[0] != '\0');

    RosieWorkflowStore *st = (RosieWorkflowStore *)calloc(1u, sizeof(RosieWorkflowStore));
    ASSERT_TRUE(st != NULL);
    ASSERT_TRUE(rosie_workflow_load_dir(st, dir) >= 1u);
    ASSERT_TRUE(st->count >= 1u);
    const RosieWorkflow *loaded = rosie_workflow_find(st, "like-youtube-videos");
    ASSERT_TRUE(loaded != NULL);
    ASSERT_EQ_INT((int)loaded->n_steps, 7);
    ASSERT_EQ_INT(loaded->lane, ROSIE_WF_LANE_HYBRID);

    /* Saved workflow voice trigger matches directly! */
    ASSERT_TRUE(rosie_wf_builder_parse_utterance("run like youtube videos", false, st, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_RUN);
    ASSERT_STR_EQ(cmd.arg, "like-youtube-videos");
    ASSERT_TRUE(rosie_wf_builder_parse_utterance("dry run like youtube videos", false, st, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_DRY_RUN);
    ASSERT_STR_EQ(cmd.arg, "like-youtube-videos");
    free(st);
    (void)remove(saved_path);

    /* 4) Chat first-class "workflow" intent & early-speech block */
    RosieChatReply rep;
    const char *wf_json = "{\"intent\":\"workflow\",\"arg\":\"create:like YouTube videos\",\"say\":\"Sure, starting workflow studio.\"}";
    ASSERT_TRUE(rosie_chat_parse_reply(wf_json, &rep));
    ASSERT_STR_EQ(rep.workflow_op, "create:like YouTube videos");
    ASSERT_STR_EQ(rep.task, "");
    ASSERT_TRUE(!rosie_chat_stream_can_speak_early(wf_json));

    /* 5) Regression guard: clarifying question in `say` MUST clear contradictory `task`! */
    const char *bad_q_task =
        "{\"intent\":\"task\",\"arg\":\"set up a workflow to automatically like YouTube videos\","
        "\"say\":\"What specific criteria should the likes be based on, or do you want it to like every video you open?\"}";
    ASSERT_TRUE(rosie_chat_parse_reply(bad_q_task, &rep));
    ASSERT_STR_EQ(rep.task, "");

    /* Polite closing question after a confirmation MUST still allow the task to run */
    const char *ok_close_task =
        "{\"intent\":\"task\",\"arg\":\"open google drive\",\"say\":\"Opening Drive now. Anything else?\"}";
    ASSERT_TRUE(rosie_chat_parse_reply(ok_close_task, &rep));
    ASSERT_STR_EQ(rep.task, "open google drive");
    return true;
}

static void m58_draw_gradient_btn(uint8_t *rgb, int32_t W, int32_t H,
                                  int32_t x0, int32_t y0, int32_t bw, int32_t bh, bool invert) {
    for (int32_t y = y0; y < y0 + bh && y < H; y++) {
        if (y < 0) continue;
        for (int32_t x = x0; x < x0 + bw && x < W; x++) {
            if (x < 0) continue;
            int32_t lx = x - x0, ly = y - y0;
            bool border = (lx < 3 || lx >= bw - 3 || ly < 3 || ly >= bh - 3);
            bool icon = (lx > bw / 3 && lx < (2 * bw) / 3 && abs(ly - bh / 2) < (lx - bw / 3) / 2);
            uint8_t r = border ? 227u : (icon ? 250u : (uint8_t)(40 + (lx * 140) / bw));
            uint8_t g = border ? 87u  : (icon ? 240u : (uint8_t)(30 + (ly * 90) / bh));
            uint8_t b = border ? 109u : (icon ? 245u : 75u);
            if (invert) { r = (uint8_t)(255 - r); g = (uint8_t)(255 - g); b = (uint8_t)(255 - b); }
            size_t off = ((size_t)y * (size_t)W + (size_t)x) * 3u;
            rgb[off] = r; rgb[off + 1] = g; rgb[off + 2] = b;
        }
    }
}

static bool test_core_m58_universal_workflow_hardening(void) {
    /* 1) Hybrid 2D dHash+aHash & Boundary-Peak Rejection (no 43-px off-center false clicks!) */
    const int32_t W = 1280, H = 720;
    size_t sz = (size_t)W * (size_t)H * 3u;
    uint8_t *f_orig = (uint8_t *)malloc(sz);
    uint8_t *f_far  = (uint8_t *)malloc(sz);
    uint8_t *f_flip = (uint8_t *)malloc(sz);
    uint8_t *f_flat = (uint8_t *)malloc(sz);
    ASSERT_TRUE(f_orig && f_far && f_flip && f_flat);
    memset(f_orig, 24, sz);
    memset(f_far,  24, sz);
    memset(f_flip, 230, sz);
    memset(f_flat, 24, sz);

    RosieCuRect r0 = { 320, 180, 120, 48 };
    m58_draw_gradient_btn(f_orig, W, H, r0.x, r0.y, r0.w, r0.h, false);
    m58_draw_gradient_btn(f_far,  W, H, r0.x + 80, r0.y + 10, r0.w, r0.h, false); /* shifted > 48px radius */
    m58_draw_gradient_btn(f_flip, W, H, r0.x, r0.y, r0.w, r0.h, true);            /* Dark->Light flip */
    for (int32_t y = r0.y; y < r0.y + r0.h; y++) {
        for (int32_t x = r0.x; x < r0.x + r0.w; x++) {
            size_t o = ((size_t)y * (size_t)W + (size_t)x) * 3u;
            f_flat[o] = 60u; f_flat[o + 1] = 120u; f_flat[o + 2] = 220u;
        }
    }

    RosieVisualAnchor a_btn, a_flat;
    ASSERT_TRUE(rosie_wf_visual_build_anchor(f_orig, W, H, r0, "app", "", "Go", "Go btn", &a_btn));
    ASSERT_TRUE(rosie_wf_visual_build_anchor(f_flat, W, H, r0, "app", "", "",   "Flat",   &a_flat));
    ASSERT_EQ_INT((int)a_flat.luma_contrast, 0);
    ASSERT_TRUE(a_flat.dhash64 == 0u);

    int32_t cx = 0, cy = 0;
    uint32_t ham = 64u;
    /* Out-of-radius 80px shift MUST cleanly miss so Tier-2 OCR / Tier-3 Vision self-heals */
    ASSERT_TRUE(!rosie_wf_visual_locate(&a_btn, f_far, W, H, 48, 11u, &cx, &cy, &ham));
    /* Dark->Light invert MUST hit exact center with hamming==0 */
    ASSERT_TRUE(rosie_wf_visual_locate(&a_btn, f_flip, W, H, 48, 11u, &cx, &cy, &ham));
    ASSERT_EQ_INT((int)ham, 0);
    ASSERT_EQ_INT(cx, r0.x + r0.w / 2);
    ASSERT_EQ_INT(cy, r0.y + r0.h / 2);
    /* Flat solid button MUST NOT false-match */
    ASSERT_TRUE(!rosie_wf_visual_locate(&a_flat, f_flat, W, H, 48, 11u, &cx, &cy, &ham));

    /* 1.5x Resolution/DPI scale MUST still hit within 2px */
    const int32_t W2 = 1920, H2 = 1080;
    uint8_t *f_1080 = (uint8_t *)malloc((size_t)W2 * (size_t)H2 * 3u);
    ASSERT_TRUE(f_1080 != NULL);
    memset(f_1080, 24, (size_t)W2 * (size_t)H2 * 3u);
    m58_draw_gradient_btn(f_1080, W2, H2, 480, 270, 180, 72, false);
    ASSERT_TRUE(rosie_wf_visual_locate(&a_btn, f_1080, W2, H2, 48, 11u, &cx, &cy, &ham));
    ASSERT_TRUE(ham <= 4u);
    ASSERT_TRUE(abs(cx - 570) <= 2 && abs(cy - 306) <= 2);
    free(f_orig); free(f_far); free(f_flip); free(f_flat); free(f_1080);

    /* 2) Hybrid Web -> Native Lane Isolation & Undo Restoration */
    RosieWfBuilder b;
    rosie_wf_builder_init(&b);
    ASSERT_TRUE(rosie_wf_builder_start(&b, "Hybrid Isolation", "/tmp"));
    RosieSemanticAnchor sa;
    memset(&sa, 0, sizeof(sa));
    rosie_strlcpy(sa.role, "button", sizeof(sa.role));
    rosie_strlcpy(sa.aria_label, "Copy", sizeof(sa.aria_label));
    ASSERT_TRUE(rosie_wf_builder_add_web_step(&b, ROSIE_WF_STEP_EXTRACT,
                                              "https://claude.ai/new", &sa, "draft", false, NULL, 0u));
    ASSERT_TRUE(!b.last_target_is_native);
    ASSERT_STR_EQ(b.last_tab_alias, "claude");

    RosieVisualAnchor va;
    memset(&va, 0, sizeof(va));
    rosie_strlcpy(va.app_id, "kitty", sizeof(va.app_id));
    va.norm_x = 0.1f; va.norm_y = 0.1f; va.norm_w = 0.2f; va.norm_h = 0.1f;
    va.dhash64 = 0x1122334455667788ULL;
    ASSERT_TRUE(rosie_wf_builder_add_native_step(&b, ROSIE_WF_STEP_CLICK, &va, NULL, false, NULL, 0u));
    ASSERT_TRUE(b.last_target_is_native);
    ASSERT_STR_EQ(b.last_tab_alias, "");

    /* Subsequent key, wait, scroll MUST stay on native lane (empty tab_alias!) */
    ASSERT_TRUE(rosie_wf_builder_add_key(&b, "Ctrl+V"));
    ASSERT_STR_EQ(b.draft.steps[b.draft.n_steps - 1u].tab_alias, "");
    ASSERT_TRUE(rosie_wf_builder_add_wait(&b, NULL, 1000));
    ASSERT_STR_EQ(b.draft.steps[b.draft.n_steps - 1u].tab_alias, "");
    ASSERT_TRUE(rosie_wf_builder_add_scroll(&b, 4));
    ASSERT_STR_EQ(b.draft.steps[b.draft.n_steps - 1u].tab_alias, "");

    /* Undo back past native steps restores browser tab lane cleanly */
    ASSERT_TRUE(rosie_wf_builder_undo(&b)); /* scroll */
    ASSERT_TRUE(rosie_wf_builder_undo(&b)); /* wait */
    ASSERT_TRUE(rosie_wf_builder_undo(&b)); /* key */
    ASSERT_TRUE(rosie_wf_builder_undo(&b)); /* native click */
    ASSERT_TRUE(rosie_wf_builder_undo(&b)); /* native app */
    ASSERT_TRUE(!b.last_target_is_native);
    ASSERT_STR_EQ(b.last_tab_alias, "claude");

    /* 3) Universal Language-Agnostic LLM Studio Prompt & JSON Parser (EN + TR + <think>) */
    char studio_prompt[1536] = "";
    ASSERT_TRUE(rosie_wf_builder_build_llm_prompt(&b, "kopyaladigin cevabi yapistirip gonder",
                                                  "tr", studio_prompt, sizeof(studio_prompt)) > 0u);
    ASSERT_TRUE(strstr(studio_prompt, "{{draft}}") != NULL);
    ASSERT_TRUE(strstr(studio_prompt, "USER_LANG: tr") != NULL);

    RosieWfBuilderCmd cmd;
    const char *tr_type_json =
        "<think>user wants to paste {{draft}} and submit</think>\n"
        "{\"action\":\"pick_type\",\"arg\":\"{{draft}}\",\"submit\":true,\"native\":false,"
        "\"say\":\"Kopyalanan taslagi yazip gondermek icin alani sec.\"}";
    ASSERT_TRUE(rosie_wf_builder_parse_llm_json(tr_type_json, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_PICK_TYPE);
    ASSERT_STR_EQ(cmd.arg, "{{draft}}");
    ASSERT_TRUE(cmd.submit && !cmd.prefer_native);
    ASSERT_TRUE(strstr(cmd.say, "taslagi") != NULL);

    const char *calm_wait_json =
        "{\"action\":\"wait\",\"arg\":\"\",\"wait_ms\":2000,\"say\":\"Claude bitene kadar bekleyecegim.\"}";
    ASSERT_TRUE(rosie_wf_builder_parse_llm_json(calm_wait_json, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_WAIT);
    ASSERT_STR_EQ(cmd.arg, "");
    ASSERT_EQ_INT(cmd.wait_ms, 2000);

    const char *key_json = "{\"action\":\"key\",\"arg\":\"Ctrl+V\"}";
    ASSERT_TRUE(rosie_wf_builder_parse_llm_json(key_json, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_KEY);
    ASSERT_STR_EQ(cmd.arg, "Ctrl+V");

    const char *think_json =
        "{\"action\":\"think\",\"arg\":\"Reply warmly to: {{draft}}\",\"var\":\"final reply\",\"if_contains\":\"yes\"}";
    ASSERT_TRUE(rosie_wf_builder_parse_llm_json(think_json, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_THINK);
    ASSERT_STR_EQ(cmd.var_name, "final_reply");
    ASSERT_STR_EQ(cmd.if_contains, "yes");
    ASSERT_TRUE(rosie_wf_builder_add_think(&b, cmd.arg, cmd.var_name, cmd.if_contains));

    const char *gate_json = "{\"action\":\"gate\",\"arg\":\"Gondermeden once onaylayayim mi?\"}";
    ASSERT_TRUE(rosie_wf_builder_parse_llm_json(gate_json, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_GATE);
    ASSERT_TRUE(rosie_wf_builder_add_gate(&b, cmd.arg, ROSIE_WF_GATE_CONFIRM));

    const char *chat_json = "{\"action\":\"chat\",\"say\":\"Su an 4 adim kayitli.\"}";
    ASSERT_TRUE(rosie_wf_builder_parse_llm_json(chat_json, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_CHAT);
    ASSERT_STR_EQ(cmd.say, "Su an 4 adim kayitli.");

    /* 4) Offline fallback fixes ("stop the workflow" & "press Ctrl+V") */
    ASSERT_TRUE(rosie_wf_builder_parse_utterance("stop the workflow", false, NULL, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_STOP);
    ASSERT_STR_EQ(cmd.arg, "");
    ASSERT_TRUE(rosie_wf_builder_parse_utterance("press Ctrl+V", true, NULL, &cmd));
    ASSERT_EQ_INT(cmd.action, ROSIE_WFB_KEY);
    ASSERT_STR_EQ(cmd.arg, "Ctrl+V");

    /* 5) Portable Schedule Normalizer */
    char cal[128] = "";
    ASSERT_TRUE(rosie_workflow_normalize_schedule("every 30m", cal, sizeof(cal)));
    ASSERT_STR_EQ(cal, "*:0/30");
    ASSERT_TRUE(rosie_workflow_normalize_schedule("every 2 hours", cal, sizeof(cal)));
    ASSERT_STR_EQ(cal, "0/2:00");
    ASSERT_TRUE(rosie_workflow_normalize_schedule("every 1 hour", cal, sizeof(cal)));
    ASSERT_STR_EQ(cal, "hourly");
    ASSERT_TRUE(rosie_workflow_normalize_schedule("daily at 9:05", cal, sizeof(cal)));
    ASSERT_STR_EQ(cal, "*-*-* 09:05:00");
    ASSERT_TRUE(rosie_workflow_normalize_schedule("weekdays 08:30", cal, sizeof(cal)));
    ASSERT_STR_EQ(cal, "Mon..Fri *-*-* 08:30:00");
    ASSERT_TRUE(rosie_workflow_normalize_schedule("*:0/15", cal, sizeof(cal)));
    ASSERT_STR_EQ(cal, "*:0/15");
    ASSERT_TRUE(!rosie_workflow_normalize_schedule("whenever", cal, sizeof(cal)));
    ASSERT_TRUE(!rosie_workflow_normalize_schedule("every 0m", cal, sizeof(cal)));
    ASSERT_TRUE(!rosie_workflow_normalize_schedule("every 99m", cal, sizeof(cal)));
    ASSERT_TRUE(!rosie_workflow_normalize_schedule("daily 25:99", cal, sizeof(cal)));
    ASSERT_TRUE(!rosie_workflow_normalize_schedule("every 30m; rm -rf /", cal, sizeof(cal)));
    return true;
}

typedef struct {
    int  lock_depth;
    int  llm_calls;
    int  web_picks;
    int  run_calls;
    int  stop_calls;
    bool saw_var_in_prompt;
    char last_run_slug[64];
    char last_stop_arg[64];
    char last_cue[256];
} M59StudioMock;

static void m59_lock(void *c)   { ((M59StudioMock *)c)->lock_depth++; }
static void m59_unlock(void *c) { ((M59StudioMock *)c)->lock_depth--; }
static bool m59_br_conn(void *c) { (void)c; return true; }
static void m59_cue(void *c, const char *s) {
    rosie_strlcpy(((M59StudioMock *)c)->last_cue, s ? s : "", sizeof(((M59StudioMock *)c)->last_cue));
}
static bool m59_pick_web(void *c, const char *prompt, RosieSemanticAnchor *a, char *url, size_t ucap) {
    M59StudioMock *m = (M59StudioMock *)c;
    m->web_picks++;
    memset(a, 0, sizeof(*a));
    rosie_strlcpy(a->role, (m->web_picks == 3) ? "textbox" : "button", sizeof(a->role));
    rosie_strlcpy(a->aria_label, (prompt && *prompt) ? prompt : "Element", sizeof(a->aria_label));
    rosie_strlcpy(url, "https://www.instagram.com/direct/inbox/", ucap);
    return true;
}
static bool m59_llm(void *c, const char *sys, const char *usr, char *out, size_t cap) {
    (void)sys;
    M59StudioMock *m = (M59StudioMock *)c;
    m->llm_calls++;
    if (strstr(usr, "{{msg}}") != NULL) m->saw_var_in_prompt = true;
    if (strstr(usr, "son mesaji") != NULL) {
        rosie_strlcpy(out, "<think>extract latest dm</think>{\"action\":\"pick_extract\",\"arg\":\"latest message\",\"var\":\"msg\"}", cap);
        return true;
    }
    if (strstr(usr, "cevap yazip") != NULL) {
        rosie_strlcpy(out, "{\"action\":\"pick_type\",\"arg\":\"{{msg}}\",\"submit\":true}", cap);
        return true;
    }
    if (strstr(usr, "onay al") != NULL) {
        rosie_strlcpy(out, "{\"action\":\"gate\",\"arg\":\"Mesaji gondereyim mi?\",\"say\":\"Onay kapisi eklendi.\"}", cap);
        return true;
    }
    if (strstr(usr, "kaydet ve calistir") != NULL) {
        rosie_strlcpy(out, "{\"action\":\"save_and_run\"}", cap);
        return true;
    }
    return false;
}
static bool m59_run(void *c, const char *slug, bool dry) {
    (void)dry;
    M59StudioMock *m = (M59StudioMock *)c;
    m->run_calls++;
    rosie_strlcpy(m->last_run_slug, slug ? slug : "", sizeof(m->last_run_slug));
    return true;
}
static uint32_t m59_stop(void *c, const char *slug) {
    M59StudioMock *m = (M59StudioMock *)c;
    m->stop_calls++;
    rosie_strlcpy(m->last_stop_arg, slug ? slug : "<ALL>", sizeof(m->last_stop_arg));
    return 1u;
}

static bool test_core_m59_unified_intent_and_portable_studio_e2e(void) {
    /* 1) Shared `<think>` / `<thought>`-safe JSON object locator */
    const char *nested = "<think>draft {fake:1}</think>\n```json\n{\"action\":\"recap\",\"arg\":\"last 5m\"}\n```";
    const char *obj = rosie_json_find_llm_object(nested);
    ASSERT_TRUE(obj != NULL);
    ASSERT_TRUE(strstr(obj, "\"recap\"") != NULL);

    /* 2) Unified `rosie_intent` engine reused for Meeting schema (with alias matching!) */
    char msys[1536] = "";
    ASSERT_TRUE(rosie_intent_build_system_prompt(rosie_intent_meeting_schema(), msys, sizeof(msys)) > 80u);
    ASSERT_TRUE(strstr(msys, "bookmark") != NULL && strstr(msys, "summarize") != NULL);

    RosieIntentResult mres;
    ASSERT_TRUE(rosie_intent_parse_json(rosie_intent_meeting_schema(), nested, &mres));
    ASSERT_EQ_INT(mres.action_id, ROSIE_MEET_INTENT_SUMMARIZE);
    ASSERT_STR_EQ(mres.arg, "last 5m");

    ASSERT_TRUE(rosie_intent_parse_json(rosie_intent_meeting_schema(),
                                        "{\"intent\":\"mark\",\"arg\":\"budget decision\",\"say\":\"Isaretledim.\"}",
                                        &mres));
    ASSERT_EQ_INT(mres.action_id, ROSIE_MEET_INTENT_BOOKMARK);
    ASSERT_STR_EQ(mres.arg, "budget decision");
    ASSERT_STR_EQ(mres.say, "Isaretledim.");

    /* 3) Agent mid-flight steer parser now backed by unified `rosie_intent` (`<think>`-safe!) */
    RosieSteerIntent si;
    ASSERT_TRUE(rosie_cu_queue_parse_steer_intent(
        "<thought>user wants extra step</thought>{\"intent\":\"add_phase\",\"title\":\"Verify\",\"arg\":\"check output\"}",
        "fallback", &si));
    ASSERT_EQ_INT(si.kind, ROSIE_STEER_ADD_PHASE);
    ASSERT_STR_EQ(si.title, "Verify");
    ASSERT_STR_EQ(si.arg, "check output");

    /* 4) Portable `RosieWfStudioHost` full multi-turn E2E (ZERO Linux/GTK/Win32 deps!) */
    char dir[256];
    const char *tmp = getenv("TEMP");
    if (!tmp || !*tmp) tmp = "/tmp";
    snprintf(dir, sizeof(dir), "%s/rosie_test_m59_studio", tmp);

    M59StudioMock mock;
    memset(&mock, 0, sizeof(mock));
    RosieWfStudioHost host = {
        .lock              = m59_lock,
        .unlock            = m59_unlock,
        .bridge_connected  = m59_br_conn,
        .speak_cue         = m59_cue,
        .llm_decide        = m59_llm,
        .pick_web          = m59_pick_web,
        .pick_native       = NULL,
        .run_workflow      = m59_run,
        .resume_workflow   = NULL,
        .stop_workflow     = m59_stop,
        .workflows_dir_opt = dir,
    };

    RosieWfBuilder b;
    rosie_wf_builder_init(&b);
    char say[512] = "";

    /* Turn 1: Chat Brain emits `workflow_op = "create"` -> asks for name */
    ASSERT_TRUE(rosie_wf_studio_handle_llm_op(&b, &host, &mock, "create", "tr", say, sizeof(say)));
    ASSERT_TRUE(b.active && b.awaiting_name);
    ASSERT_EQ_INT(mock.lock_depth, 0);

    /* Turn 2: User names workflow -> renames & runs picker #1 (auto tab + click) */
    ASSERT_TRUE(rosie_wf_studio_handle_utterance(&b, &host, &mock, "Instagram DM Yardimcisi", "tr", say, sizeof(say)));
    ASSERT_TRUE(b.active && !b.awaiting_name);
    ASSERT_EQ_INT(mock.web_picks, 1);
    ASSERT_EQ_INT((int)b.draft.n_steps, 2);

    /* Turn 3: Turkish extract step via unified LLM -> picker #2 extracts `{{msg}}` */
    ASSERT_TRUE(rosie_wf_studio_handle_utterance(&b, &host, &mock, "son mesaji oku", "tr", say, sizeof(say)));
    ASSERT_EQ_INT(mock.web_picks, 2);
    ASSERT_STR_EQ(b.draft.steps[2].into_var, "msg");

    /* Turn 4: Turkish type step -> LLM prompt includes `{{msg}}`, picker #3 writes `{{msg}}` */
    ASSERT_TRUE(rosie_wf_studio_handle_utterance(&b, &host, &mock, "cevap yazip gonder", "tr", say, sizeof(say)));
    ASSERT_TRUE(mock.saw_var_in_prompt);
    ASSERT_EQ_INT(mock.web_picks, 3);
    ASSERT_STR_EQ(b.draft.steps[3].text, "{{msg}}");
    ASSERT_TRUE(b.draft.steps[3].submit);

    /* Turn 5: Turkish confirmation gate step */
    ASSERT_TRUE(rosie_wf_studio_handle_utterance(&b, &host, &mock, "gondermeden onay al", "tr", say, sizeof(say)));
    ASSERT_EQ_INT(b.draft.steps[4].kind, ROSIE_WF_STEP_GATE);
    ASSERT_STR_EQ(say, "Onay kapisi eklendi.");

    /* Turn 6: Save and run -> persists YAML to disk and triggers run_workflow */
    char saved_file[512];
    rosie_strlcpy(saved_file, b.draft.path, sizeof(saved_file));
    ASSERT_TRUE(rosie_wf_studio_handle_utterance(&b, &host, &mock, "kaydet ve calistir", "tr", say, sizeof(say)));
    ASSERT_TRUE(!b.active);
    ASSERT_EQ_INT(mock.run_calls, 1);
    ASSERT_STR_EQ(mock.last_run_slug, "instagram-dm-yardimcisi");
    ASSERT_EQ_INT(mock.lock_depth, 0);

    /* Turn 7: Idle exact trigger fast-path runs saved workflow with ZERO extra LLM calls! */
    int llm_before = mock.llm_calls;
    ASSERT_TRUE(rosie_wf_studio_handle_utterance(&b, &host, &mock, "instagram dm yardimcisi", "tr", say, sizeof(say)));
    ASSERT_EQ_INT(mock.llm_calls, llm_before);
    ASSERT_EQ_INT(mock.run_calls, 2);

    /* Turn 8: `stop:workflow` clears generic "workflow" noun and stops ALL active workflows */
    ASSERT_TRUE(rosie_wf_studio_handle_llm_op(&b, &host, &mock, "stop:workflow", "en", say, sizeof(say)));
    ASSERT_EQ_INT(mock.stop_calls, 1);
    ASSERT_STR_EQ(mock.last_stop_arg, "<ALL>");

    (void)remove(saved_file);
    return true;
}

/* ---------- Milestone 60: First-Class Portable Meetings, Neural Speaker ID, AHC & Vault RAG ---------- */
static void m60_synth_voice(float *pcm, size_t n, float f0_hz, float form1_hz, float form2_hz, float amp) {
    const float sr = 16000.0f;
    for (size_t i = 0u; i < n; i++) {
        float t = (float)i / sr;
        /* Harmonic glottal pulse modulated by distinct formant envelope */
        float env = 0.55f + 0.45f * sinf(2.0f * 3.14159265f * 3.2f * t);
        float s = 0.50f * sinf(2.0f * 3.14159265f * f0_hz * t)
                + 0.35f * sinf(2.0f * 3.14159265f * form1_hz * t)
                + 0.25f * sinf(2.0f * 3.14159265f * form2_hz * t)
                + 0.15f * sinf(2.0f * 3.14159265f * (form2_hz + f0_hz) * t);
        pcm[i] = amp * env * s;
    }
}

static bool test_core_m60_meetings_and_speaker_id(void) {
    /* 1. Pure-C17 80-bin Kaldi log-Mel filterbank + CMVN */
    float pcm_a[32000], pcm_a2[32000], pcm_b[32000];
    m60_synth_voice(pcm_a,  32000u, 115.0f, 480.0f, 1150.0f, 0.35f);
    m60_synth_voice(pcm_a2, 32000u, 118.0f, 495.0f, 1180.0f, 0.28f);
    m60_synth_voice(pcm_b,  32000u, 245.0f, 820.0f, 2450.0f, 0.35f);

    float *fb = NULL;
    size_t n_frames = 0u;
    ASSERT_TRUE(rosie_spk_compute_fbank80(pcm_a, 32000u, &fb, &n_frames));
    ASSERT_TRUE(fb != NULL && n_frames >= 190u);
    /* Verify CMVN zero-mean property on bin 10 */
    double mean10 = 0.0;
    for (size_t f = 0u; f < n_frames; f++) mean10 += fb[f * 80u + 10u];
    mean10 /= (double)n_frames;
    ASSERT_TRUE(fabs(mean10) < 1e-3);
    free(fb);

    /* 2. Speaker encoder extraction (always works even with NULL -> pure-C17 dsp32 fallback) */
    float emb_a[ROSIE_SPK_MAX_DIM], emb_a2[ROSIE_SPK_MAX_DIM], emb_b[ROSIE_SPK_MAX_DIM];
    uint32_t dim_a = 0, dim_a2 = 0, dim_b = 0;
    float q_a = 0, q_b = 0;
    bool ov_a = false, ov_b = false;
    ASSERT_TRUE(rosie_spk_encoder_extract(NULL, pcm_a,  32000u, emb_a,  &dim_a,  &q_a, &ov_a));
    ASSERT_TRUE(rosie_spk_encoder_extract(NULL, pcm_a2, 32000u, emb_a2, &dim_a2, NULL, NULL));
    ASSERT_TRUE(rosie_spk_encoder_extract(NULL, pcm_b,  32000u, emb_b,  &dim_b,  &q_b, &ov_b));
    ASSERT_EQ_INT((int)dim_a, ROSIE_SPK_DSP_DIM);
    ASSERT_EQ_INT((int)dim_b, ROSIE_SPK_DSP_DIM);
    float sim_same = rosie_spk_cosine(emb_a, emb_a2, dim_a);
    float sim_diff = rosie_spk_cosine(emb_a, emb_b,  dim_a);
    ASSERT_TRUE(sim_same > 0.90f);
    ASSERT_TRUE(sim_same > sim_diff + 0.15f);

    /* 3. Persistent Multi-Prototype Voiceprint Vault + Margin-Gated Tiers + Backend Isolation */
    char tmp_dir[256], vp_path[320];
    const char *base_tmp = getenv("TMPDIR");
    if (!base_tmp || !*base_tmp) base_tmp = "/tmp";
    snprintf(tmp_dir, sizeof(tmp_dir), "%s/rosie_test_m60", base_tmp);
    rosie_fs_mkdir_p(tmp_dir);
    snprintf(vp_path, sizeof(vp_path), "%s/speakers.json", tmp_dir);
    rosie_fs_unlink(vp_path);

    RosieSpeakerVault vault;
    rosie_spk_vault_init(&vault);
    ASSERT_TRUE(rosie_spk_vault_enroll(&vault, "Alex", "dsp32", emb_a, dim_a));
    ASSERT_TRUE(rosie_spk_vault_enroll(&vault, "Maya", "dsp32", emb_b, dim_b));
    ASSERT_EQ_INT((int)vault.count, 2);
    ASSERT_TRUE(rosie_spk_vault_save(&vault, vp_path));

    RosieSpeakerVault loaded;
    rosie_spk_vault_init(&loaded);
    ASSERT_TRUE(rosie_spk_vault_load(&loaded, vp_path));
    ASSERT_EQ_INT((int)loaded.count, 2);

    char hit_name[64] = "";
    float hit_sim = 0.0f;
    RosieSpkMatchTier tier = rosie_spk_vault_match(&loaded, "dsp32", emb_a2, dim_a2, hit_name, sizeof(hit_name), &hit_sim);
    ASSERT_TRUE(tier == ROSIE_SPK_MATCH_HIGH || tier == ROSIE_SPK_MATCH_MEDIUM);
    ASSERT_STR_EQ(hit_name, "Alex");
    /* Cross-backend query MUST NOT collide! */
    ASSERT_EQ_INT((int)rosie_spk_vault_match(&loaded, "onnx", emb_a2, dim_a2, hit_name, sizeof(hit_name), NULL),
                  (int)ROSIE_SPK_MATCH_NONE);
    ASSERT_TRUE(rosie_spk_vault_rename(&loaded, "Maya", "Maya Lin"));
    ASSERT_TRUE(rosie_spk_vault_delete(&loaded, "Maya Lin"));
    ASSERT_EQ_INT((int)loaded.count, 1);

    /* 4. Two-Phase Session: Online + Retroactive AHC Clustering + You Cannot-Link + Rename & Enroll */
    RosieSpkSession sess;
    rosie_spk_session_init(&sess, "dsp32", dim_a, "You");
    char lbl[64] = "";
    ASSERT_TRUE(rosie_spk_session_add_obs(&sess, 0u, emb_a,  dim_a,  2.0f, 0.9f, true,  false, NULL, lbl, sizeof(lbl), NULL));
    ASSERT_STR_EQ(lbl, "You");
    ASSERT_TRUE(rosie_spk_session_add_obs(&sess, 1u, emb_a,  dim_a,  2.0f, 0.9f, false, false, NULL, lbl, sizeof(lbl), NULL));
    ASSERT_STR_EQ(lbl, "Speaker 1");
    ASSERT_TRUE(rosie_spk_session_add_obs(&sess, 2u, emb_b,  dim_b,  2.0f, 0.9f, false, false, NULL, lbl, sizeof(lbl), NULL));
    ASSERT_STR_EQ(lbl, "Speaker 2");
    ASSERT_TRUE(rosie_spk_session_add_obs(&sess, 3u, emb_a2, dim_a2, 2.0f, 0.9f, false, false, NULL, lbl, sizeof(lbl), NULL));
    ASSERT_STR_EQ(lbl, "Speaker 1");
    /* Run retroactive AHC with vault containing Alex (emb_a): Speaker 1 segments -> "Alex", You stays "You"! */
    (void)rosie_spk_session_recluster(&sess, &loaded);
    ASSERT_STR_EQ(sess.obs[0].label, "You");
    ASSERT_TRUE(strncmp(sess.obs[1].label, "Alex", 4) == 0);
    ASSERT_STR_EQ(sess.obs[1].label, sess.obs[3].label);
    ASSERT_TRUE(strcmp(sess.obs[2].label, sess.obs[1].label) != 0);

    /* Rename Speaker 2 -> "Sam" & verify enrollment into vault */
    size_t ren = rosie_spk_session_rename_and_enroll(&sess, sess.obs[2].label, "Sam", &loaded, vp_path);
    ASSERT_EQ_INT((int)ren, 1);
    ASSERT_STR_EQ(sess.obs[2].label, "Sam");
    ASSERT_EQ_INT((int)loaded.count, 2);
    rosie_spk_session_clear(&sess);

    /* 5. Dual-Track Soft-Clipping Mixer & Chunker Overlap Retention */
    RosieDualTrackMixer mixer;
    rosie_dual_mixer_init(&mixer);
    float mic_in[320], sys_in[320], mixed[320];
    for (int i = 0; i < 320; i++) { mic_in[i] = 0.7f; sys_in[i] = 0.7f; }
    rosie_dual_mixer_push_mic(&mixer, mic_in, 320u);
    rosie_dual_mixer_mix_sys(&mixer, sys_in, 320u, mixed);
    ASSERT_TRUE(mixed[100] > 0.85f && mixed[100] <= 1.0f); /* soft-clipped, zero distortion overflow */

    RosieTrackChunker chk;
    rosie_track_chunker_init(&chk);
    chk.min_chunk_ms = 600;
    chk.max_chunk_ms = 1500;
    chk.overlap_ms   = 300; /* 1.5s hard slice, 300ms overlap */
    float *chunk_pcm = NULL;
    size_t chunk_n = 0u;
    int64_t chunk_ms = 0;
    bool fired = false;
    for (int step = 0; step < 60 && !fired; step++) {
        fired = rosie_track_chunker_feed(&chk, pcm_a + (step % 10) * 1600, 800u,
                                         (int64_t)step * 50, false, &chunk_pcm, &chunk_n, &chunk_ms);
    }
    ASSERT_TRUE(fired && chunk_pcm != NULL && chunk_n >= 24000u);
    /* Verify overlap pre-roll retained cleanly for next chunk! */
    ASSERT_TRUE(chk.len > 0u && chk.in_speech);
    free(chunk_pcm);
    rosie_track_chunker_clear(&chk);

    /* 6. Storage: Persisted Q&A, Speaker Rename, None-Action Filtering, Live Miss Cutoff & Vault RAG */
    char vdir[320];
    snprintf(vdir, sizeof(vdir), "%s/vault", tmp_dir);
    rosie_fs_mkdir_p(vdir);
    RosieMeetingRecord rec = {0};
    ASSERT_TRUE(rosie_meeting_create(vdir, ROSIE_MEETING_DUAL, "general", false, &rec));
    ASSERT_TRUE(rosie_meeting_append_segment(vdir, &rec, 5000,   4000, "Speaker 1", "We decided to ship Quantum Engine on Friday."));
    ASSERT_TRUE(rosie_meeting_append_segment(vdir, &rec, 185000, 4000, "Speaker 2", "Great, I will handle the Vulkan shader audit."));
    ASSERT_TRUE(rosie_meeting_append_qa(vdir, &rec, 190000, "What did I miss?", "Vulkan shader audit was assigned."));

    /* Verify live_now_ms cutoff slices ONLY the last 120s (excludes the 5s segment!) */
    char *miss_prompt = rosie_meeting_build_qa_user_at(&rec, "What did I miss?", 120000, 190000);
    ASSERT_TRUE(miss_prompt != NULL);
    ASSERT_TRUE(strstr(miss_prompt, "Vulkan shader audit") != NULL);
    ASSERT_TRUE(strstr(miss_prompt, "Quantum Engine") == NULL);
    free(miss_prompt);

    /* Verify None: None action item filtering */
    char *t_out = NULL, *s_out = NULL, *a_out = NULL;
    rosie_meeting_parse_summary_output(
        "TITLE: Quantum Launch Sync\n"
        "SUMMARY:\n- Shipping Quantum Engine on Friday.\n"
        "ACTION ITEMS:\n- [ ] None: None\n- [ ] N/A\n",
        &t_out, &s_out, &a_out
    );
    ASSERT_STR_EQ(t_out, "Quantum Launch Sync");
    ASSERT_TRUE(a_out == NULL || a_out[0] == '\0');
    ASSERT_TRUE(rosie_meeting_set_summary(vdir, &rec, "general", t_out, s_out, a_out));
    free(t_out); free(s_out); free(a_out);

    /* Verify retroactive speaker rename persists across reload */
    ASSERT_EQ_INT((int)rosie_meeting_rename_speaker(vdir, &rec, "Speaker 2", "Alex"), 1);
    RosieMeetingRecord rec2;
    rosie_meeting_record_init(&rec2);
    ASSERT_TRUE(rosie_meeting_load(vdir, rec.id, &rec2));
    ASSERT_EQ_INT((int)rec2.qas.len, 1);
    ASSERT_STR_EQ(((RosieMeetingSegment *)rec2.segments.items[1])->speaker, "Alex");

    /* Verify Cross-Meeting Vault RAG hits Quantum Engine AND stays silent on unrelated chat */
    char rag[1024] = "";
    ASSERT_TRUE(rosie_meeting_build_vault_rag_context(vdir, "What did Alex say about Quantum Engine?", rag, sizeof(rag)) > 0u);
    ASSERT_TRUE(strstr(rag, "Quantum Launch Sync") != NULL);
    ASSERT_TRUE(strstr(rag, "Alex") != NULL);
    ASSERT_EQ_INT((int)rosie_meeting_build_vault_rag_context(vdir, "hi there", rag, sizeof(rag)), 0);

    /* 7. Updated Meeting Hub (2-step Discard, Missed?, Passive Nudge) & Vault (2-step Delete) */
    RosieMeetingHubUi mhub;
    rosie_mhub_ui_init(&mhub);
    mhub.mode = ROSIE_MHUB_CALL_NUDGE;
    ASSERT_TRUE(!rosie_mhub_ui_wants_keyboard(&mhub)); /* passive nudge never steals keyboard! */
    ASSERT_TRUE(rosie_mhub_ui_toggle(&mhub, true, ROSIE_MEETING_DUAL));
    ASSERT_EQ_INT(rosie_mhub_ui_item_count(&mhub), 8);
    ASSERT_EQ_INT(rosie_mhub_ui_confirm(&mhub, 3, "general"), ROSIE_MACT_MISS);
    ASSERT_TRUE(rosie_mhub_ui_toggle(&mhub, true, ROSIE_MEETING_DUAL));
    ASSERT_STR_EQ(rosie_mhub_ui_item_label(&mhub, 7, false), "Discard");
    ASSERT_EQ_INT(rosie_mhub_ui_confirm(&mhub, 7, "general"), ROSIE_MACT_NONE); /* 1st click arms */
    ASSERT_STR_EQ(rosie_mhub_ui_item_label(&mhub, 7, false), "Discard?");
    ASSERT_EQ_INT(rosie_mhub_ui_confirm(&mhub, 7, "general"), ROSIE_MACT_CANCEL_MEETING); /* 2nd click confirms */

    RosieVaultUi vui2;
    rosie_vault_ui_init(&vui2);
    vui2.mode = ROSIE_VUI_INSPECT;
    vui2.action_idx = ROSIE_VACT_DELETE;
    ASSERT_STR_EQ(rosie_vault_ui_dock_label(&vui2, ROSIE_VACT_DELETE), "Delete");
    vui2.delete_armed = true;
    ASSERT_STR_EQ(rosie_vault_ui_dock_label(&vui2, ROSIE_VACT_DELETE), "Confirm?");
    rosie_vault_ui_dock_step(&vui2, -1);
    ASSERT_TRUE(!vui2.delete_armed); /* stepping away auto-disarms */

    ASSERT_TRUE(rosie_meeting_delete(vdir, rec.id));
    rosie_meeting_record_clear(&rec);
    rosie_meeting_record_clear(&rec2);
    rosie_spk_vault_clear(&vault);
    rosie_spk_vault_clear(&loaded);
    rosie_fs_unlink(vp_path);
    return true;
}

static void m60b_apply_telephony_degrade(const float *in, float *out, size_t n, uint32_t seed) {
    /* 300 Hz HPF + 3400 Hz LPF + -10 dB gain + 8-bit quantization + light hiss */
    float hp_prev_in = 0.0f, hp_prev_out = 0.0f;
    float lp_prev = 0.0f;
    const float hp_a = 0.89f;   /* ~300 Hz @ 16 kHz */
    const float lp_a = 0.57f;   /* ~3400 Hz @ 16 kHz */
    uint32_t rng = seed ? seed : 0x12345678u;
    for (size_t i = 0u; i < n; i++) {
        float x = in[i];
        float hp = hp_a * (hp_prev_out + x - hp_prev_in);
        hp_prev_in = x;
        hp_prev_out = hp;
        float lp = lp_prev + lp_a * (hp - lp_prev);
        lp_prev = lp;
        /* Attenuate -10 dB, add hiss, quantize to ~7-bit VoIP step */
        rng = rng * 1664525u + 1013904223u;
        float noise = (((float)(rng >> 16) / 32768.0f) - 1.0f) * 0.004f;
        float y = lp * 0.32f + noise;
        y = floorf(y * 96.0f + 0.5f) / 96.0f;
        out[i] = y;
    }
}

static bool test_core_m60b_hard_adversarial_meeting_and_speaker(void) {
    const size_t N2S = 32000u; /* 2.0 s @ 16 kHz */
    float *v1 = (float *)calloc(N2S, sizeof(float));
    float *v2 = (float *)calloc(N2S, sizeof(float));
    float *v3 = (float *)calloc(N2S, sizeof(float));
    float *v4 = (float *)calloc(N2S, sizeof(float));
    float *v1_low = (float *)calloc(N2S, sizeof(float));
    float *v2_low = (float *)calloc(N2S, sizeof(float));
    float *ov = (float *)calloc(N2S, sizeof(float));
    ASSERT_TRUE(v1 && v2 && v3 && v4 && v1_low && v2_low && ov);

    /* 4 distinct speakers across male/female formant & pitch space */
    m60_synth_voice(v1, N2S, 108.0f, 430.0f, 1080.0f, 0.35f); /* Low male */
    m60_synth_voice(v2, N2S, 248.0f, 840.0f, 2550.0f, 0.35f); /* High female */
    m60_synth_voice(v3, N2S, 148.0f, 610.0f, 1780.0f, 0.35f); /* Baritone / mid */
    m60_synth_voice(v4, N2S, 198.0f, 520.0f, 2100.0f, 0.35f); /* Alto female */

    /* 1. Low-bitrate telephony degradation (300-3400 Hz bandpass + -10 dB + 7-bit quant + hiss) */
    m60b_apply_telephony_degrade(v1, v1_low, N2S, 111u);
    m60b_apply_telephony_degrade(v2, v2_low, N2S, 222u);

    float e1[ROSIE_SPK_MAX_DIM], e2[ROSIE_SPK_MAX_DIM], e3[ROSIE_SPK_MAX_DIM], e4[ROSIE_SPK_MAX_DIM];
    float e1_low[ROSIE_SPK_MAX_DIM], e2_low[ROSIE_SPK_MAX_DIM], e_ov[ROSIE_SPK_MAX_DIM];
    uint32_t d1 = 0, d2 = 0, d3 = 0, d4 = 0, d1l = 0, d2l = 0, dov = 0;
    ASSERT_TRUE(rosie_spk_encoder_extract(NULL, v1,     N2S, e1,     &d1,  NULL, NULL));
    ASSERT_TRUE(rosie_spk_encoder_extract(NULL, v2,     N2S, e2,     &d2,  NULL, NULL));
    ASSERT_TRUE(rosie_spk_encoder_extract(NULL, v3,     N2S, e3,     &d3,  NULL, NULL));
    ASSERT_TRUE(rosie_spk_encoder_extract(NULL, v4,     N2S, e4,     &d4,  NULL, NULL));
    ASSERT_TRUE(rosie_spk_encoder_extract(NULL, v1_low, N2S, e1_low, &d1l, NULL, NULL));
    ASSERT_TRUE(rosie_spk_encoder_extract(NULL, v2_low, N2S, e2_low, &d2l, NULL, NULL));

    /* Same voice under telephony degradation must still beat cross-voice similarity cleanly! */
    float s11_low = rosie_spk_cosine(e1, e1_low, d1);
    float s12_low = rosie_spk_cosine(e1, e2_low, d1);
    float s22_low = rosie_spk_cosine(e2, e2_low, d2);
    float s21_low = rosie_spk_cosine(e2, e1_low, d2);
    ASSERT_TRUE(s11_low > s12_low + 0.15f);
    ASSERT_TRUE(s22_low > s21_low + 0.15f);

    /* Multi-prototype vault: enroll clean + telephony prototype -> matches degraded speech cleanly */
    RosieSpeakerVault mv;
    rosie_spk_vault_init(&mv);
    ASSERT_TRUE(rosie_spk_vault_enroll(&mv, "Alex", "dsp32", e1, d1));
    ASSERT_TRUE(rosie_spk_vault_enroll(&mv, "Alex", "dsp32", e1_low, d1l));
    ASSERT_TRUE(rosie_spk_vault_enroll(&mv, "Maya", "dsp32", e2, d2));
    ASSERT_TRUE(rosie_spk_vault_enroll(&mv, "Maya", "dsp32", e2_low, d2l));
    char mname[64] = "";
    ASSERT_TRUE(rosie_spk_vault_match(&mv, "dsp32", e1_low, d1l, mname, sizeof(mname), NULL) >= ROSIE_SPK_MATCH_MEDIUM);
    ASSERT_STR_EQ(mname, "Alex");
    ASSERT_TRUE(rosie_spk_vault_match(&mv, "dsp32", e2_low, d2l, mname, sizeof(mname), NULL) >= ROSIE_SPK_MATCH_MEDIUM);
    ASSERT_STR_EQ(mname, "Maya");

    /* 2. Overlapping simultaneous crosstalk + 4-speaker retroactive AHC + 1-to-1 vault matching */
    for (size_t i = 0u; i < N2S; i++) ov[i] = 0.5f * v1[i] + 0.5f * v2[i];
    ASSERT_TRUE(rosie_spk_encoder_extract(NULL, ov, N2S, e_ov, &dov, NULL, NULL));

    RosieSpkSession sess;
    rosie_spk_session_init(&sess, "dsp32", d1, "You");
    char lb[64] = "";
    ASSERT_TRUE(rosie_spk_session_add_obs(&sess, 0u, e1,     d1,  2.5f, 0.9f, true,  false, &mv, lb, sizeof(lb), NULL)); /* You */
    ASSERT_TRUE(rosie_spk_session_add_obs(&sess, 1u, e1,     d1,  2.5f, 0.9f, false, false, &mv, lb, sizeof(lb), NULL)); /* Alex */
    ASSERT_TRUE(rosie_spk_session_add_obs(&sess, 2u, e_ov,   dov, 2.0f, 0.5f, false, true,  &mv, lb, sizeof(lb), NULL)); /* Overlap! */
    ASSERT_TRUE(rosie_spk_session_add_obs(&sess, 3u, e2,     d2,  2.5f, 0.9f, false, false, &mv, lb, sizeof(lb), NULL)); /* Maya */
    ASSERT_TRUE(rosie_spk_session_add_obs(&sess, 4u, e3,     d3,  2.5f, 0.9f, false, false, &mv, lb, sizeof(lb), NULL)); /* Unknown 3 */
    ASSERT_TRUE(rosie_spk_session_add_obs(&sess, 5u, e4,     d4,  2.5f, 0.9f, false, false, &mv, lb, sizeof(lb), NULL)); /* Unknown 4 */
    ASSERT_TRUE(rosie_spk_session_add_obs(&sess, 6u, e1_low, d1l, 2.0f, 0.7f, false, false, &mv, lb, sizeof(lb), NULL)); /* Alex degraded */
    ASSERT_TRUE(rosie_spk_session_add_obs(&sess, 7u, e2_low, d2l, 2.0f, 0.7f, false, false, &mv, lb, sizeof(lb), NULL)); /* Maya degraded */

    (void)rosie_spk_session_recluster(&sess, &mv);
    ASSERT_STR_EQ(sess.obs[0].label, "You");
    ASSERT_TRUE(strncmp(sess.obs[1].label, "Alex", 4) == 0);
    ASSERT_TRUE(strncmp(sess.obs[3].label, "Maya", 4) == 0);
    /* Overlap MUST NOT merge Alex and Maya into the same cluster! */
    ASSERT_TRUE(sess.obs[1].cluster_id != sess.obs[3].cluster_id);
    ASSERT_TRUE(sess.obs[4].cluster_id != sess.obs[1].cluster_id);
    ASSERT_TRUE(sess.obs[4].cluster_id != sess.obs[3].cluster_id);
    /* 1-to-1 vault uniqueness: Unknown speakers MUST NOT steal Alex or Maya! */
    ASSERT_TRUE(strncmp(sess.obs[4].label, "Alex", 4) != 0 && strncmp(sess.obs[4].label, "Maya", 4) != 0);
    ASSERT_TRUE(strncmp(sess.obs[5].label, "Alex", 4) != 0 && strncmp(sess.obs[5].label, "Maya", 4) != 0);
    rosie_spk_session_clear(&sess);

    /* 3. Long continuous zero-silence monologue (36 seconds -> multiple hard slices with overlap) */
    RosieTrackChunker long_chk;
    rosie_track_chunker_init(&long_chk);
    long_chk.min_chunk_ms   = 2000;
    long_chk.pause_flush_ms = 900;
    long_chk.max_chunk_ms   = 10000; /* 10s hard slice */
    long_chk.overlap_ms     = 1200;  /* 1.2s pre-roll overlap */
    int long_chunks = 0;
    int64_t prev_start = -1;
    for (int step = 0; step < 720; step++) { /* 720 * 50 ms = 36 s non-stop speech */
        float *cp = NULL;
        size_t cl = 0u;
        int64_t cms = 0;
        if (rosie_track_chunker_feed(&long_chk, v1 + ((step % 40) * 800), 800u,
                                     (int64_t)step * 50, false, &cp, &cl, &cms)) {
            ASSERT_TRUE(cp != NULL && cl >= 150000u);
            if (prev_start >= 0) {
                /* Each next chunk starts ~8.8s after previous (10s - 1.2s overlap)! */
                ASSERT_TRUE(cms > prev_start + 7000 && cms < prev_start + 10000);
            }
            prev_start = cms;
            long_chunks++;
            free(cp);
        }
    }
    ASSERT_TRUE(long_chunks >= 3);
    /* Final flush recovers trailing tail cleanly */
    float *tail_p = NULL; size_t tail_l = 0u; int64_t tail_ms = 0;
    ASSERT_TRUE(rosie_track_chunker_flush(&long_chk, &tail_p, &tail_l, &tail_ms));
    ASSERT_TRUE(tail_p != NULL && tail_l > 0u);
    free(tail_p);
    rosie_track_chunker_clear(&long_chk);

    /* 4. Scattered / audio-gated / click bursts + Echo Gate suppression */
    RosieEchoGate eg;
    rosie_echo_gate_init(&eg);
    float sil[800];
    memset(sil, 0, sizeof(sil));
    float click[800];
    memset(click, 0, sizeof(click));
    for (int i = 0; i < 40; i++) click[i] = 0.45f * sinf((float)i * 0.9f); /* 2.5 ms pop */

    RosieTrackChunker scat_chk;
    rosie_track_chunker_init(&scat_chk);
    scat_chk.min_chunk_ms   = 800;
    scat_chk.pause_flush_ms = 700;
    int scat_chunks = 0;
    int64_t t_ms = 0;
    /* Feed 20 frames silence + 2 brief clicks + 20 frames echo-bleed gated + 2s real speech + 1.5s silence
     * + 2 clicks + 2s real speech + 1.5s silence */
    for (int f = 0; f < 220; f++, t_ms += 50) {
        const float *blk = sil;
        bool gated = false;
        if (f == 10 || f == 14 || f == 125) {
            blk = click;
        } else if (f >= 25 && f < 45) {
            /* Strong speaker bleed into mic -> Echo Gate MUST flag as bleed! */
            (void)rosie_echo_gate_feed_sys(&eg, v2 + ((f - 25) * 800), 800u);
            float bleed[800];
            for (int k = 0; k < 800; k++) bleed[k] = v2[(f - 25) * 800 + k] * 0.25f;
            float mrms = 0.0f;
            gated = rosie_echo_gate_is_bleed(&eg, bleed, 800u, &mrms);
            if (f >= 27) ASSERT_TRUE(gated); /* after 100ms echo ring fills */
            blk = bleed;
            float *cp = NULL; size_t cl = 0u; int64_t cms = 0;
            if (rosie_track_chunker_feed(&scat_chk, blk, 800u, t_ms, gated, &cp, &cl, &cms)) {
                scat_chunks++;
                free(cp);
            }
            continue;
        } else if (f >= 55 && f < 95) {
            blk = v1 + ((f - 55) * 800);
        } else if (f >= 140 && f < 180) {
            blk = v2 + ((f - 140) * 800);
        }
        float *cp = NULL; size_t cl = 0u; int64_t cms = 0;
        if (rosie_track_chunker_feed(&scat_chk, blk, 800u, t_ms, gated, &cp, &cl, &cms)) {
            scat_chunks++;
            free(cp);
        }
    }
    ASSERT_EQ_INT(scat_chunks, 2); /* Exactly the 2 real speech bursts — ZERO clicks, ZERO bleed! */
    rosie_track_chunker_clear(&scat_chk);

    /* 5. Huge 2-hour transcript (250 segments, >45 KB) -> QA prompt cap <= 22 KB + accurate 2-min miss */
    RosieMeetingRecord big;
    rosie_meeting_record_init(&big);
    big.id = rosie_strdup("2026-12-27_big");
    big.title = rosie_strdup("Two Hour Architecture Review");
    for (int i = 0; i < 250; i++) {
        RosieMeetingSegment *seg = (RosieMeetingSegment *)calloc(1, sizeof(RosieMeetingSegment));
        ASSERT_TRUE(seg != NULL);
        seg->offset_ms = (int64_t)i * 28800; /* spans 0 .. 7,171,200 ms (~2 hours) */
        seg->duration_ms = 5000;
        seg->speaker = rosie_strdup((i % 2 == 0) ? "Alex" : "Maya");
        char txt[220];
        snprintf(txt, sizeof(txt),
                 "Segment %03d discussing distributed Vulkan pipeline caching, memory arenas, and latency budgets.",
                 i);
        seg->text = rosie_strdup(txt);
        rosie_vec_push(&big.segments, seg);
    }
    char *qa_full = rosie_meeting_build_qa_user_at(&big, "What was decided at the end?", 0, 7200000);
    ASSERT_TRUE(qa_full != NULL);
    ASSERT_TRUE(strlen(qa_full) <= 23000u);            /* Bounded cap prevents LLM context overflow! */
    ASSERT_TRUE(strstr(qa_full, "Segment 249") != NULL); /* Keeps latest segments! */
    ASSERT_TRUE(strstr(qa_full, "Segment 000") != NULL); /* H-13: Preserves opening Head context too! */
    free(qa_full);

    char *qa_miss = rosie_meeting_build_qa_user_at(&big, "What did I miss?", 120000, 7200000);
    ASSERT_TRUE(qa_miss != NULL);
    ASSERT_TRUE(strstr(qa_miss, "Segment 249") != NULL);
    ASSERT_TRUE(strstr(qa_miss, "Segment 200") == NULL); /* Strictly within last 2 minutes! */
    free(qa_miss);
    rosie_meeting_record_clear(&big);
    rosie_spk_vault_clear(&mv);

    free(v1); free(v2); free(v3); free(v4); free(v1_low); free(v2_low); free(ov);
    return true;
}

static void m61_fill_slide(uint8_t *rgb, int w, int h, int pattern_id) {
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint8_t r = 24, g = 28, b = 36;
            if (pattern_id == 0) {
                /* Slide A: bright left sidebar + dark right code pane */
                if (x < w / 3) { r = 230; g = 232; b = 240; }
            } else if (pattern_id == 1) {
                /* Slide B: bright top banner + large center chart box */
                if (y < h / 4) { r = 240; g = 210; b = 180; }
                else if (x > w / 4 && x < (w * 3) / 4 && y > h / 3 && y < (h * 4) / 5) {
                    r = 210; g = 235; b = 250;
                }
            } else if (pattern_id == 2) {
                /* Slide C: inverted dark top + bright bottom split */
                if (y > h / 2) { r = 235; g = 240; b = 245; }
            } else {
                /* Moving video frame: checkerboard phase-shifted by pattern_id */
                int blk = (((x + pattern_id * 19) / 16) + ((y + pattern_id * 13) / 16)) & 1;
                r = g = b = blk ? 220 : 30;
            }
            size_t off = ((size_t)y * (size_t)w + (size_t)x) * 3u;
            rgb[off] = r; rgb[off + 1] = g; rgb[off + 2] = b;
        }
    }
}

static bool test_core_m61_autonomous_meetings_turn_split_tasks_export(void) {
    /* 1. Sub-segment turn-change diarization (single speaker = 1 span; back-to-back 2 speakers = 2 spans!) */
    const size_t N6S = 96000u; /* 6.0 s @ 16 kHz */
    float *mono_1spk = (float *)calloc(N6S, sizeof(float));
    float *turn_2spk = (float *)calloc(N6S, sizeof(float));
    ASSERT_TRUE(mono_1spk && turn_2spk);

    m60_synth_voice(mono_1spk, N6S, 112.0f, 450.0f, 1120.0f, 0.35f);
    /* First 3.0s = voice A (low male), 80ms quiet dip, next 3.0s = voice B (high female) */
    m60_synth_voice(turn_2spk, 47360u, 112.0f, 450.0f, 1120.0f, 0.35f);
    m60_synth_voice(turn_2spk + 48640u, N6S - 48640u, 250.0f, 840.0f, 2550.0f, 0.35f);

    RosieSpkSpan sp1[ROSIE_SPK_MAX_SPLITS], sp2[ROSIE_SPK_MAX_SPLITS];
    ASSERT_EQ_INT((int)rosie_spk_detect_turn_splits(NULL, mono_1spk, N6S, sp1, ROSIE_SPK_MAX_SPLITS), 1);
    size_t n2 = rosie_spk_detect_turn_splits(NULL, turn_2spk, N6S, sp2, ROSIE_SPK_MAX_SPLITS);
    ASSERT_EQ_INT((int)n2, 2);
    ASSERT_EQ_INT((int)sp2[0].start_sample, 0);
    ASSERT_EQ_INT((int)sp2[1].end_sample, (int)N6S);
    /* Split snapped cleanly near the 3.0 s (48000) speaker change! */
    ASSERT_TRUE(sp2[0].end_sample > 36000u && sp2[0].end_sample < 60000u);

    /* 2. Direct PCM enrollment (`rosie_spk_enroll_pcm`) */
    RosieSpeakerVault ev;
    rosie_spk_vault_init(&ev);
    size_t added = rosie_spk_enroll_pcm(NULL, &ev, "Polat", mono_1spk, N6S);
    ASSERT_TRUE(added >= 1u && ev.count == 1u);
    ASSERT_STR_EQ(ev.items[0].name, "Polat");
    rosie_spk_vault_clear(&ev);

    /* 3. Autonomous Slide-Change Watcher (rejects video motion, captures settled slides, respects cooldown) */
    const int SW = 160, SH = 90;
    uint8_t *fr = (uint8_t *)malloc((size_t)SW * (size_t)SH * 3u);
    ASSERT_TRUE(fr != NULL);
    RosieSlideWatcher sw;
    rosie_slide_watcher_init(&sw);

    m61_fill_slide(fr, SW, SH, 0);
    ASSERT_TRUE(!rosie_slide_watcher_feed(&sw, fr, SW, SH, 3, 4000)); /* baseline */
    ASSERT_TRUE(!rosie_slide_watcher_feed(&sw, fr, SW, SH, 3, 8000)); /* unchanged */

    /* Continuous video motion (different pattern every probe) -> MUST NEVER fire! */
    for (int p = 3; p <= 8; p++) {
        m61_fill_slide(fr, SW, SH, p);
        ASSERT_TRUE(!rosie_slide_watcher_feed(&sw, fr, SW, SH, 3, (int64_t)p * 4000));
    }

    /* New static Slide B: probe 1 arms settle, probe 2 fires! */
    m61_fill_slide(fr, SW, SH, 1);
    ASSERT_TRUE(!rosie_slide_watcher_feed(&sw, fr, SW, SH, 3, 40000));
    ASSERT_TRUE(rosie_slide_watcher_feed(&sw, fr, SW, SH, 3, 44000));
    ASSERT_EQ_INT(sw.auto_count, 1);

    /* Slide C within 25s cooldown -> suppressed until cooldown expires! */
    m61_fill_slide(fr, SW, SH, 2);
    ASSERT_TRUE(!rosie_slide_watcher_feed(&sw, fr, SW, SH, 3, 52000));
    ASSERT_TRUE(!rosie_slide_watcher_feed(&sw, fr, SW, SH, 3, 56000));
    ASSERT_TRUE(rosie_slide_watcher_feed(&sw, fr, SW, SH, 3, 72000));
    ASSERT_EQ_INT(sw.auto_count, 2);
    free(fr);

    /* 4. Autonomous Key-Moment Watcher (EN + TR + cooldown + dedupe) */
    RosieMomentWatcher mw;
    rosie_moment_watcher_init(&mw);
    char mlbl[256] = "";
    ASSERT_EQ_INT((int)rosie_moment_watcher_eval(&mw, 1000, "Alex", "Good morning everyone, nice weather today.", mlbl, sizeof(mlbl)),
                  (int)ROSIE_MOMENT_NONE);
    ASSERT_EQ_INT((int)rosie_moment_watcher_eval(&mw, 5000, "Alex", "We have a critical bug blocking the release right now.", mlbl, sizeof(mlbl)),
                  (int)ROSIE_MOMENT_BLOCKER);
    ASSERT_TRUE(strstr(mlbl, "★ Blocker (Alex):") != NULL);
    /* Within 12s cooldown -> suppressed */
    ASSERT_EQ_INT((int)rosie_moment_watcher_eval(&mw, 9000, "Sam", "I will finish the audit by Friday.", mlbl, sizeof(mlbl)),
                  (int)ROSIE_MOMENT_NONE);
    /* After cooldown -> Turkish deadline caught! */
    ASSERT_EQ_INT((int)rosie_moment_watcher_eval(&mw, 20000, "Polat", "Cuma gününe kadar yeni sürümü teslim edeceğiz.", mlbl, sizeof(mlbl)),
                  (int)ROSIE_MOMENT_DEADLINE);
    ASSERT_TRUE(strstr(mlbl, "★ Deadline (Polat):") != NULL);

    /* 5. Action Toggle, Cross-Meeting Task Aggregator, Auto-Task Chat RAG & Multi-Format Export */
    const char *base_tmp = getenv("TMPDIR");
    if (!base_tmp || !*base_tmp) base_tmp = "/tmp";
    char vdir[256];
    snprintf(vdir, sizeof(vdir), "%s/rosie_test_m61_vault", base_tmp);
    rosie_fs_mkdir_p(vdir);

    RosieMeetingRecord rec = {0};
    ASSERT_TRUE(rosie_meeting_create(vdir, ROSIE_MEETING_DUAL, "engineering", false, &rec));
    ASSERT_TRUE(rosie_meeting_append_segment(vdir, &rec, 1000, 4200, "Alex", "Let us ship the shader cache audit."));
    ASSERT_TRUE(rosie_meeting_append_segment(vdir, &rec, 6000, 3800, "Maya", "I will update the architecture docs tomorrow."));
    ASSERT_TRUE(rosie_meeting_set_summary(vdir, &rec, "engineering", "Shader Audit Sync",
                                          "- Reviewed shader cache audit.",
                                          "- [ ] Alex: Ship shader cache audit\n- [ ] Maya: Update architecture docs"));

    RosieMeetingTask parsed[8];
    ASSERT_EQ_INT((int)rosie_meeting_parse_actions(&rec, parsed, 8u), 2);
    ASSERT_STR_EQ(parsed[0].owner, "Alex");
    ASSERT_TRUE(!parsed[0].done);

    bool now_done = false;
    ASSERT_TRUE(rosie_meeting_toggle_action(vdir, &rec, 0u, &now_done));
    ASSERT_TRUE(now_done);

    /* Reload from disk and verify checkbox toggle persisted! */
    RosieMeetingRecord rec2;
    rosie_meeting_record_init(&rec2);
    ASSERT_TRUE(rosie_meeting_load(vdir, rec.id, &rec2));
    ASSERT_EQ_INT((int)rosie_meeting_parse_actions(&rec2, parsed, 8u), 2);
    ASSERT_TRUE(parsed[0].done);
    ASSERT_TRUE(!parsed[1].done);

    /* Cross-meeting open tasks aggregator & Chat RAG task injection */
    RosieMeetingTask open_tasks[16];
    ASSERT_EQ_INT((int)rosie_meeting_collect_tasks(vdir, false, NULL, open_tasks, 16u), 1);
    ASSERT_STR_EQ(open_tasks[0].owner, "Maya");
    ASSERT_EQ_INT((int)rosie_meeting_collect_tasks(vdir, true, NULL, open_tasks, 16u), 2);

    char rag[1024] = "";
    ASSERT_TRUE(rosie_meeting_build_vault_rag_context(vdir, "What open tasks do we still have?", rag, sizeof(rag)) > 0u);
    ASSERT_TRUE(strstr(rag, "OPEN ACTION ITEMS ACROSS MEETINGS") != NULL);
    ASSERT_TRUE(strstr(rag, "Update architecture docs") != NULL);

    /* Multi-format exports: SRT, VTT, Slack, JSON */
    char *srt = rosie_meeting_export_format(&rec2, ROSIE_EXPORT_SRT);
    char *vtt = rosie_meeting_export_format(&rec2, ROSIE_EXPORT_VTT);
    char *slk = rosie_meeting_export_format(&rec2, ROSIE_EXPORT_SLACK);
    char *jsn = rosie_meeting_export_format(&rec2, ROSIE_EXPORT_JSON);
    ASSERT_TRUE(srt && strstr(srt, "00:00:01,000 --> 00:00:05,200") && strstr(srt, "Alex: Let us ship"));
    ASSERT_TRUE(vtt && strncmp(vtt, "WEBVTT", 6) == 0 && strstr(vtt, "00:00:06.000 -->"));
    ASSERT_TRUE(slk && strstr(slk, "*Shader Audit Sync*") && strstr(slk, "*Action Items*"));
    ASSERT_TRUE(jsn && strstr(jsn, "\"title\":\"Shader Audit Sync\"") && strstr(jsn, "\"segments\":["));
    free(srt); free(vtt); free(slk); free(jsn);

    /* Regression guards caught by live torture suite:
     *  - Markdown `**Action Items**` heading inside summary extracts cleanly into actions_out
     *  - Prompt hint echo `(or write 'None'...)` stripped cleanly
     *  - `rename_speaker` also updates auto-highlighted notes (`★ Blocker (Speaker 1)` -> `Alex`) */
    char *rt2 = NULL, *rs2 = NULL, *ra2 = NULL;
    rosie_meeting_parse_summary_output(
        "TITLE: Bilingual Sync\n"
        "SUMMARY:\n- Key takeaway.\n\n**Action Items**\n"
        "- [ ] Speaker 1: Ship fix (or write 'None' if there are no concrete actions)\n",
        &rt2, &rs2, &ra2
    );
    ASSERT_STR_EQ(rt2, "Bilingual Sync");
    ASSERT_TRUE(ra2 && strstr(ra2, "Ship fix") != NULL && strstr(ra2, "or write") == NULL);
    free(rt2); free(rs2); free(ra2);

    ASSERT_TRUE(rosie_meeting_append_note(vdir, &rec, 1200, "★ Blocker (Alex): critical bug"));
    ASSERT_TRUE(rosie_meeting_rename_speaker(vdir, &rec, "Alex", "Polat") >= 1u);
    ASSERT_TRUE(strstr(((RosieMeetingNote *)rec.notes.items[0])->text, "★ Blocker (Polat):") != NULL);

    ASSERT_TRUE(rosie_meeting_delete(vdir, rec.id));
    rosie_meeting_record_clear(&rec);
    rosie_meeting_record_clear(&rec2);
    free(mono_1spk); free(turn_2spk);
    return true;
}

static void m62_make_unit_vec(float *out, uint32_t dim, const float *base, uint32_t orth_axis, float alpha) {
    /* Blend `base` (weight cos) with unit orthogonal perturbation on `orth_axis` (weight sin) */
    double n2 = 0.0;
    for (uint32_t i = 0u; i < dim; i++) {
        float v = base[i] * cosf(alpha) + ((i == orth_axis) ? sinf(alpha) : 0.0f);
        out[i] = v;
        n2 += (double)v * (double)v;
    }
    float inv = (float)(1.0 / sqrt(n2));
    for (uint32_t i = 0u; i < dim; i++) out[i] *= inv;
}

static bool test_core_m62_continuous_adaptation_anchor_guard_and_owner_verify(void) {
    const uint32_t D = 32u;
    float anchor[32] = {0};
    anchor[0] = 1.0f;

    /* 1. Anchor-Protected 8-Slot Diversity Bank & Redundancy-Pair Merge */
    RosieSpeakerVault v;
    rosie_spk_vault_init(&v);
    /* Unsupervised adapt MUST NOT invent a brand-new profile */
    ASSERT_TRUE(!rosie_spk_vault_adapt(&v, "Ghost", "onnx", anchor, D, false));
    ASSERT_EQ_INT((int)v.count, 0);

    /* Confirmed enrollment creates locked slot-0 anchor */
    ASSERT_TRUE(rosie_spk_vault_enroll(&v, "You", "onnx", anchor, D));
    ASSERT_EQ_INT((int)v.count, 1);
    ASSERT_TRUE(v.items[0].anchor_locked);
    ASSERT_EQ_INT((int)v.items[0].n_protos, 1);
    ASSERT_EQ_INT((int)v.items[0].total_samples, 1);

    /* Feed ROSIE_SPK_MAX_PROTOS+1 genuinely diverse conditions across axes 1..17:
     * bank fills to 16 slots, then merges redundant non-anchor pairs WITHOUT EVER mutating slot 0! */
    float cond[32];
    const uint32_t n_cond = (uint32_t)ROSIE_SPK_MAX_PROTOS + 1u;
    for (uint32_t ax = 1u; ax <= n_cond; ax++) {
        m62_make_unit_vec(cond, D, anchor, ax, 0.75f);
        ASSERT_TRUE(rosie_spk_vault_adapt(&v, "You", "onnx", cond, D, false));
    }
    ASSERT_EQ_INT((int)v.items[0].n_protos, ROSIE_SPK_MAX_PROTOS);
    ASSERT_EQ_INT((int)v.items[0].total_samples, (int)(1u + n_cond));
    /* Slot 0 (anchor) MUST be 100% immutable! */
    ASSERT_TRUE(rosie_spk_cosine(v.items[0].protos[0], anchor, D) > 0.9999f);

    /* 2. Adversarial Anti-Drift Attack: 20 gradual impostors (orthogonal / far from anchor) */
    float imp[32] = {0};
    imp[25] = 1.0f;
    for (int step = 0; step < 20; step++) {
        /* Try angles far beyond anchor_floor (cos(1.15) ~= 0.41 < 0.56) */
        m62_make_unit_vec(cond, D, anchor, (uint32_t)(20 + (step % 8)), 1.15f);
        ASSERT_TRUE(!rosie_spk_vault_adapt(&v, "You", "onnx", cond, D, false));
    }
    ASSERT_TRUE(!rosie_spk_vault_adapt(&v, "You", "onnx", imp, D, false));
    /* Sample count unchanged and anchor intact! */
    ASSERT_EQ_INT((int)v.items[0].total_samples, (int)(1u + n_cond));
    ASSERT_TRUE(rosie_spk_cosine(v.items[0].protos[0], anchor, D) > 0.9999f);

    /* Impostor MUST NOT match "You" */
    char mname[64] = "";
    float msim = 0.0f, mmarg = 0.0f;
    ASSERT_EQ_INT((int)rosie_spk_vault_match_ex(&v, "onnx", imp, D, mname, sizeof(mname), &msim, &mmarg),
                  (int)ROSIE_SPK_MATCH_NONE);

    /* 3. JSON v2 Persistence Round-Trip (even under comma-decimal LC_NUMERIC!) + Legacy v1 Compat */
    const char *base_tmp = getenv("TMPDIR");
    if (!base_tmp || !*base_tmp) base_tmp = "/tmp";
    char v2_path[256], v1_path[256];
    snprintf(v2_path, sizeof(v2_path), "%s/rosie_test_m62_v2.json", base_tmp);
    snprintf(v1_path, sizeof(v1_path), "%s/rosie_test_m62_v1.json", base_tmp);
    const char *saved_loc = setlocale(LC_NUMERIC, NULL);
    char saved_loc_buf[64] = "C";
    if (saved_loc) rosie_strlcpy(saved_loc_buf, saved_loc, sizeof(saved_loc_buf));
    (void)setlocale(LC_NUMERIC, "tr_TR.UTF-8"); /* exercises comma-decimal locale when installed! */
    ASSERT_TRUE(rosie_spk_vault_save(&v, v2_path));

    RosieSpeakerVault v_reloaded;
    rosie_spk_vault_init(&v_reloaded);
    ASSERT_TRUE(rosie_spk_vault_load(&v_reloaded, v2_path));
    (void)setlocale(LC_NUMERIC, saved_loc_buf);
    ASSERT_EQ_INT((int)v_reloaded.count, 1);
    ASSERT_TRUE(v_reloaded.items[0].anchor_locked);
    ASSERT_EQ_INT((int)v_reloaded.items[0].n_protos, ROSIE_SPK_MAX_PROTOS);
    ASSERT_EQ_INT((int)v_reloaded.items[0].total_samples, (int)(1u + n_cond));
    ASSERT_TRUE(v_reloaded.items[0].created_ts > 0);
    ASSERT_TRUE(rosie_spk_cosine(v_reloaded.items[0].protos[0], anchor, D) > 0.9995f);

    /* Legacy v1 JSON (no anchor_locked / total_samples / created_ts) loads cleanly with anchor locked! */
    const char *v1_json =
        "{\n  \"version\": 1,\n  \"profiles\": [\n"
        "    {\"name\":\"Legacy\",\"backend\":\"onnx\",\"dim\":8,\"updated_ts\":1700000000,\"counts\":[3],"
        "\"protos\":[[1,0,0,0,0,0,0,0]]}\n"
        "  ]\n}\n";
    ASSERT_TRUE(rosie_fs_write_atomic(v1_path, v1_json, strlen(v1_json)));
    RosieSpeakerVault v1_loaded;
    rosie_spk_vault_init(&v1_loaded);
    ASSERT_TRUE(rosie_spk_vault_load(&v1_loaded, v1_path));
    ASSERT_EQ_INT((int)v1_loaded.count, 1);
    ASSERT_STR_EQ(v1_loaded.items[0].name, "Legacy");
    ASSERT_TRUE(v1_loaded.items[0].anchor_locked);
    ASSERT_EQ_INT((int)v1_loaded.items[0].total_samples, 3);
    rosie_spk_vault_clear(&v1_loaded);

    /* 4. Post-Meeting Continuous Adaptation (`rosie_spk_session_adapt_vault`) + `"Alex?"` Confirmation */
    float alex_anc[32] = {0}; alex_anc[20] = 1.0f;
    float alex_hi[32], alex_med[32], you_mic[32];
    m62_make_unit_vec(alex_hi,  D, alex_anc, 21u, 0.45f); /* cos ~= 0.90 -> strict HIGH -> auto-adapts! */
    m62_make_unit_vec(alex_med, D, alex_anc, 22u, 0.96f); /* cos ~= 0.57 -> MEDIUM "Alex?" -> MUST NOT auto-adapt! */
    m62_make_unit_vec(you_mic,  D, anchor,   10u, 0.60f); /* cos ~= 0.83 -> adapts "You"! */

    ASSERT_TRUE(rosie_spk_vault_enroll(&v_reloaded, "Alex", "onnx", alex_anc, D));
    uint32_t alex_samples_before = rosie_spk_vault_find(&v_reloaded, "Alex", "onnx")->total_samples;

    /* Session A: MEDIUM-only "Alex?" MUST NOT auto-adapt unsupervised! */
    RosieSpkSession s_med;
    rosie_spk_session_init(&s_med, "onnx", D, "You");
    char lbl[64] = "";
    ASSERT_TRUE(rosie_spk_session_add_obs(&s_med, 0u, alex_med, D, 3.0f, 0.9f, false, false, &v_reloaded, lbl, sizeof(lbl), NULL));
    ASSERT_STR_EQ(lbl, "Alex?");
    (void)rosie_spk_session_recluster(&s_med, &v_reloaded);
    ASSERT_EQ_INT((int)rosie_spk_session_adapt_vault(&s_med, &v_reloaded, NULL), 0);
    ASSERT_EQ_INT((int)rosie_spk_vault_find(&v_reloaded, "Alex", "onnx")->total_samples, (int)alex_samples_before);

    /* User confirms "Alex?" -> "Alex" (even passing "Alex" without '?' matches "Alex?"!) */
    ASSERT_EQ_INT((int)rosie_spk_session_rename_and_enroll(&s_med, "Alex", "Alex", &v_reloaded, v2_path), 1);
    ASSERT_STR_EQ(s_med.obs[0].label, "Alex");
    ASSERT_TRUE(rosie_spk_vault_find(&v_reloaded, "Alex", "onnx")->n_protos == 2u);
    rosie_spk_session_clear(&s_med);

    /* Session B: High-confidence Alex + Dual-Call "You" -> both auto-adapt & persist! */
    RosieSpkSession s_hi;
    rosie_spk_session_init(&s_hi, "onnx", D, "You");
    ASSERT_TRUE(rosie_spk_session_add_obs(&s_hi, 0u, you_mic, D, 3.0f, 0.9f, true,  false, &v_reloaded, lbl, sizeof(lbl), NULL));
    ASSERT_STR_EQ(lbl, "You");
    ASSERT_TRUE(rosie_spk_session_add_obs(&s_hi, 1u, alex_hi, D, 3.0f, 0.9f, false, false, &v_reloaded, lbl, sizeof(lbl), NULL));
    ASSERT_STR_EQ(lbl, "Alex");
    (void)rosie_spk_session_recluster(&s_hi, &v_reloaded);
    uint32_t you_before = rosie_spk_vault_find(&v_reloaded, "You", "onnx")->total_samples;
    size_t n_ad = rosie_spk_session_adapt_vault(&s_hi, &v_reloaded, v2_path);
    ASSERT_TRUE(n_ad >= 2u);
    ASSERT_TRUE(rosie_spk_vault_find(&v_reloaded, "You", "onnx")->total_samples > you_before);
    rosie_spk_session_clear(&s_hi);

    /* 5. Reusable Fast One-Call Owner Verification & Speaker ID (`identify_pcm` + `verify_speaker`) */
    const size_t N3S = 48000u; /* 3.0 s @ 16 kHz */
    float *owner_pcm = (float *)calloc(N3S, sizeof(float));
    float *owner_q2  = (float *)calloc(N3S, sizeof(float));
    float *other_pcm = (float *)calloc(N3S, sizeof(float));
    ASSERT_TRUE(owner_pcm && owner_q2 && other_pcm);
    m60_synth_voice(owner_pcm, N3S, 128.0f, 480.0f, 1250.0f, 0.35f);
    m60_synth_voice(owner_q2,  N3S, 130.0f, 490.0f, 1270.0f, 0.22f); /* Quieter unseen owner sample */
    m60_synth_voice(other_pcm, N3S, 245.0f, 830.0f, 2520.0f, 0.35f); /* Impostor / colleague */

    RosieSpeakerVault pv;
    rosie_spk_vault_init(&pv);
    ASSERT_TRUE(rosie_spk_enroll_pcm(NULL, &pv, "You",       owner_pcm, N3S) >= 1u);
    ASSERT_TRUE(rosie_spk_enroll_pcm(NULL, &pv, "Colleague", other_pcm, N3S) >= 1u);

    float vsim = 0.0f, vmarg = 0.0f;
    ASSERT_TRUE(rosie_spk_verify_speaker(NULL, &pv, "You", owner_q2, N3S, &vsim, &vmarg));
    ASSERT_TRUE(vsim >= 0.85f && vmarg >= 0.05f);
    ASSERT_TRUE(!rosie_spk_verify_speaker(NULL, &pv, "You", other_pcm, N3S, &vsim, &vmarg));

    char id_name[64] = "";
    RosieSpkMatchTier id_tier = rosie_spk_identify_pcm(NULL, &pv, owner_q2, N3S, id_name, sizeof(id_name), &vsim, &vmarg);
    ASSERT_EQ_INT((int)id_tier, (int)ROSIE_SPK_MATCH_HIGH);
    ASSERT_STR_EQ(id_name, "You");

    free(owner_pcm);
    free(owner_q2);
    free(other_pcm);
    rosie_spk_vault_clear(&pv);
    rosie_spk_vault_clear(&v);
    rosie_spk_vault_clear(&v_reloaded);
    rosie_fs_unlink(v2_path);
    rosie_fs_unlink(v1_path);
    return true;
}

static bool test_core_m63_pqc_authz_jail_and_privacy_guard(void) {
    /* 1. RFC 7748 X25519 Official Test Vector (Alice/Bob DH) */
    const uint8_t x_alice_sk[32] = {
        0x77,0x07,0x6d,0x0a,0x73,0x18,0xa5,0x7d,0x3c,0x16,0xc1,0x72,0x51,0xb2,0x66,0x45,
        0xdf,0x4c,0x2f,0x87,0xeb,0xc0,0x99,0x2a,0xb1,0x77,0xfb,0xa5,0x1d,0xb9,0x2c,0x2a
    };
    const uint8_t x_alice_pk_exp[32] = {
        0x85,0x20,0xf0,0x09,0x89,0x30,0xa7,0x54,0x74,0x8b,0x7d,0xdc,0xb4,0x3e,0xf7,0x5a,
        0x0d,0xbf,0x3a,0x0d,0x26,0x38,0x1a,0xf4,0xeb,0xa4,0xa9,0x8e,0xaa,0x9b,0x4e,0x6a
    };
    uint8_t x_alice_pk[32] = {0};
    rosie_x25519_base(x_alice_pk, x_alice_sk);
    ASSERT_TRUE(rosie_ct_memeq(x_alice_pk, x_alice_pk_exp, 32u));

    /* 2. NIST FIPS 203 ML-KEM-768 Deterministic KAT + Implicit Rejection + ek Modulus Guard */
    uint8_t d_seed[32], z_seed[32], m_seed[32];
    for (int i = 0; i < 32; i++) {
        d_seed[i] = (uint8_t)i;
        z_seed[i] = (uint8_t)(0x20 + i);
        m_seed[i] = (uint8_t)(0x40 + i);
    }
    uint8_t *ml_pk = (uint8_t *)malloc(ROSIE_MLKEM768_PK_BYTES);
    uint8_t *ml_sk = (uint8_t *)malloc(ROSIE_MLKEM768_SK_BYTES);
    uint8_t *ml_ct = (uint8_t *)malloc(ROSIE_MLKEM768_CT_BYTES);
    ASSERT_TRUE(ml_pk && ml_sk && ml_ct);
    uint8_t ss_enc[32] = {0}, ss_dec[32] = {0}, ss_bad[32] = {0};
    ASSERT_TRUE(rosie_mlkem768_keygen_derand(ml_pk, ml_sk, d_seed, z_seed));
    ASSERT_TRUE(rosie_mlkem768_encaps_derand(ml_ct, ss_enc, ml_pk, m_seed));
    ASSERT_TRUE(rosie_mlkem768_decaps(ss_dec, ml_ct, ml_sk));
    ASSERT_TRUE(rosie_ct_memeq(ss_enc, ss_dec, 32u));

    /* Tampered ciphertext MUST trigger implicit rejection (different deterministic key, never crashes!) */
    ml_ct[17] ^= 0x01u;
    ASSERT_TRUE(rosie_mlkem768_decaps(ss_bad, ml_ct, ml_sk));
    ASSERT_TRUE(!rosie_ct_memeq(ss_enc, ss_bad, 32u));

    /* Corrupted ek coefficient >= 3329 MUST be rejected by encaps */
    uint8_t saved0 = ml_pk[0], saved1 = ml_pk[1];
    ml_pk[0] = 0xFFu; ml_pk[1] = 0x0Fu; /* 4095 >= 3329 */
    ASSERT_TRUE(!rosie_mlkem768_encaps(ml_ct, ss_enc, ml_pk));
    ml_pk[0] = saved0; ml_pk[1] = saved1;
    free(ml_pk); free(ml_sk); free(ml_ct);

    /* 3. Hybrid X25519 + ML-KEM-768 KEM + Context Binding + AES-256-GCM RSE1 Envelope + Argon2id */
    uint8_t *h_pk = (uint8_t *)malloc(ROSIE_HYBRID_PK_BYTES);
    uint8_t *h_sk = (uint8_t *)malloc(ROSIE_HYBRID_SK_BYTES);
    uint8_t *h_ct = (uint8_t *)malloc(ROSIE_HYBRID_CT_BYTES);
    ASSERT_TRUE(h_pk && h_sk && h_ct);
    uint8_t h_ss1[32] = {0}, h_ss2[32] = {0}, h_ss_wrong_ctx[32] = {0};
    const uint8_t ctx_a[] = "rosie-vwp1.2-session-alpha";
    const uint8_t ctx_b[] = "rosie-vwp1.2-session-beta";
    ASSERT_TRUE(rosie_pq_hybrid_keygen(h_pk, h_sk));
    ASSERT_TRUE(rosie_pq_hybrid_encaps(h_ct, h_ss1, h_pk, ctx_a, sizeof(ctx_a) - 1u));
    ASSERT_TRUE(rosie_pq_hybrid_decaps(h_ss2, h_ct, h_sk, ctx_a, sizeof(ctx_a) - 1u));
    ASSERT_TRUE(rosie_ct_memeq(h_ss1, h_ss2, 32u));
    /* Context mismatch MUST produce a completely different session key */
    ASSERT_TRUE(rosie_pq_hybrid_decaps(h_ss_wrong_ctx, h_ct, h_sk, ctx_b, sizeof(ctx_b) - 1u));
    ASSERT_TRUE(!rosie_ct_memeq(h_ss1, h_ss_wrong_ctx, 32u));
    /* All-zero X25519 peer public key MUST be rejected */
    memset(h_pk, 0, ROSIE_X25519_KEY_BYTES);
    ASSERT_TRUE(!rosie_pq_hybrid_encaps(h_ct, h_ss1, h_pk, ctx_a, sizeof(ctx_a) - 1u));

    /* RSE1 AES-256-GCM Envelope seal/open/tamper/AAD check */
    const uint8_t aad[] = "owner|files/owner/secret.md|v1";
    const uint8_t pt[]  = "Top secret architecture note with Turkish: Şifre 2026!";
    uint8_t *env = NULL; size_t env_len = 0u;
    uint8_t *dec = NULL; size_t dec_len = 0u;
    ASSERT_TRUE(rosie_pqc_seal_envelope(h_ss2, aad, sizeof(aad) - 1u, pt, sizeof(pt) - 1u, &env, &env_len));
    ASSERT_TRUE(env && env_len == (sizeof(pt) - 1u) + ROSIE_ENV_OVERHEAD_BYTES);
    ASSERT_TRUE(rosie_pqc_open_envelope(h_ss2, aad, sizeof(aad) - 1u, env, env_len, &dec, &dec_len));
    ASSERT_EQ_INT((int)dec_len, (int)(sizeof(pt) - 1u));
    ASSERT_TRUE(memcmp(dec, pt, dec_len) == 0);
    free(dec); dec = NULL;
    /* Wrong AAD or 1-bit ciphertext tamper MUST fail cleanly */
    ASSERT_TRUE(!rosie_pqc_open_envelope(h_ss2, (const uint8_t *)"wrong-aad", 9u, env, env_len, &dec, &dec_len));
    env[ROSIE_ENV_HDR_BYTES + 3u] ^= 0x80u;
    ASSERT_TRUE(!rosie_pqc_open_envelope(h_ss2, aad, sizeof(aad) - 1u, env, env_len, &dec, &dec_len));
    free(env);

    /* Argon2id KDF deterministic & salt-sensitive */
    uint8_t kdf1[32] = {0}, kdf2[32] = {0}, kdf3[32] = {0};
    ASSERT_TRUE(rosie_argon2id_derive((const uint8_t *)"hunter2", 7u, (const uint8_t *)"saltsalt12345678", 16u, 1u, 64u, 2u, kdf1, 32u));
    ASSERT_TRUE(rosie_argon2id_derive((const uint8_t *)"hunter2", 7u, (const uint8_t *)"saltsalt12345678", 16u, 1u, 64u, 2u, kdf2, 32u));
    ASSERT_TRUE(rosie_argon2id_derive((const uint8_t *)"hunter3", 7u, (const uint8_t *)"saltsalt12345678", 16u, 1u, 64u, 2u, kdf3, 32u));
    ASSERT_TRUE(rosie_ct_memeq(kdf1, kdf2, 32u));
    ASSERT_TRUE(!rosie_ct_memeq(kdf1, kdf3, 32u));
    rosie_secure_zero(h_sk, ROSIE_HYBRID_SK_BYTES);
    free(h_pk); free(h_sk); free(h_ct);

    /* 4. Domain-Agnostic RBAC, Meeting Contact Isolation, Co-Presence Ceiling & Rule-of-Two Taint */
    ASSERT_EQ_INT((int)rosie_role_default_caps(ROSIE_ROLE_CONTACT), 0);
    ASSERT_EQ_INT((int)rosie_role_parse("contact"), (int)ROSIE_ROLE_CONTACT);
    ASSERT_EQ_INT((int)rosie_role_parse("unknown-role"), (int)ROSIE_ROLE_SANDBOX);

    const char *base_tmp = getenv("TMPDIR");
    if (!base_tmp || !*base_tmp) base_tmp = "/tmp";
    char root_dir[256];
    snprintf(root_dir, sizeof(root_dir), "%s/rosie_test_m63", base_tmp);
    char owner_dir[320], furkan_dir[320], everyone_dir[320], locked_dir[320], hidden_dir[320];
    snprintf(owner_dir,    sizeof(owner_dir),    "%s/files/owner", root_dir);
    snprintf(furkan_dir,   sizeof(furkan_dir),   "%s/files/furkan", root_dir);
    snprintf(everyone_dir, sizeof(everyone_dir), "%s/files/everyone", root_dir);
    snprintf(locked_dir,   sizeof(locked_dir),   "%s/files/owner/taxes", root_dir);
    snprintf(hidden_dir,   sizeof(hidden_dir),   "%s/files/owner/noai", root_dir);
    rosie_fs_mkdir_p(owner_dir);
    rosie_fs_mkdir_p(furkan_dir);
    rosie_fs_mkdir_p(everyone_dir);
    rosie_fs_mkdir_p(locked_dir);
    rosie_fs_mkdir_p(hidden_dir);

    char p_owner[384], p_furkan[384], p_everyone[384], p_locked[384], p_hidden[384], p_acc[384];
    snprintf(p_owner,    sizeof(p_owner),    "%s/note.md", owner_dir);
    snprintf(p_furkan,   sizeof(p_furkan),   "%s/plan.md", furkan_dir);
    snprintf(p_everyone, sizeof(p_everyone), "%s/shared.md", everyone_dir);
    snprintf(p_locked,   sizeof(p_locked),   "%s/2026.txt", locked_dir);
    snprintf(p_hidden,   sizeof(p_hidden),   "%s/secret.txt", hidden_dir);
    ASSERT_TRUE(rosie_fs_write_atomic(p_owner,    "owner note", 10u));
    ASSERT_TRUE(rosie_fs_write_atomic(p_furkan,   "furkan plan", 11u));
    ASSERT_TRUE(rosie_fs_write_atomic(p_everyone, "shared info", 11u));
    ASSERT_TRUE(rosie_fs_write_atomic(p_locked,   "tax record", 10u));
    ASSERT_TRUE(rosie_fs_write_atomic(p_hidden,   "hidden info", 11u));
    snprintf(p_acc, sizeof(p_acc), "%s/.access.toml", locked_dir);
    ASSERT_TRUE(rosie_fs_write_atomic(p_acc, "locked = true\n", 14u));
    snprintf(p_acc, sizeof(p_acc), "%s/.access.toml", hidden_dir);
    ASSERT_TRUE(rosie_fs_write_atomic(p_acc, "deny_agent = true\n", 18u));

    RosieAuthzCtx owner_ctx, furkan_ctx, contact_ctx, copres_ctx;
    rosie_authz_ctx_init(&owner_ctx,   "owner",  ROSIE_ROLE_OWNER,   root_dir);
    rosie_authz_ctx_init(&furkan_ctx,  "furkan", ROSIE_ROLE_TRUSTED, root_dir);
    rosie_authz_ctx_init(&contact_ctx, "alex",   ROSIE_ROLE_CONTACT, root_dir);
    copres_ctx = owner_ctx;
    rosie_authz_apply_copresence_cap(&copres_ctx, ROSIE_ROLE_TRUSTED);

    char canon[512] = "", rsn[128] = "";
    /* Owner reads own & everyone, needs Tier-2 for locked, DENIED for deny_agent & ~/.ssh & .env! */
    ASSERT_EQ_INT((int)rosie_authz_check_path(&owner_ctx, p_owner,    ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_ALLOW);
    ASSERT_EQ_INT((int)rosie_authz_check_path(&owner_ctx, p_everyone, ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_ALLOW);
    ASSERT_EQ_INT((int)rosie_authz_check_path(&owner_ctx, p_locked,   ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_NEEDS_TIER2);
    ASSERT_EQ_INT((int)rosie_authz_check_path(&owner_ctx, p_hidden,   ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_DENY);
    ASSERT_EQ_INT((int)rosie_authz_check_path(&owner_ctx, p_owner,    ROSIE_OP_DELETE, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_NEEDS_TIER2);

    /* Trusted user reads own & everyone, HARD-DENIED owner private files & traversal! */
    ASSERT_EQ_INT((int)rosie_authz_check_path(&furkan_ctx, p_furkan,   ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_ALLOW);
    ASSERT_EQ_INT((int)rosie_authz_check_path(&furkan_ctx, p_everyone, ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_ALLOW);
    ASSERT_EQ_INT((int)rosie_authz_check_path(&furkan_ctx, p_owner,    ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_DENY);
    char trav[420];
    snprintf(trav, sizeof(trav), "%s/../owner/note.md", furkan_dir);
    ASSERT_EQ_INT((int)rosie_authz_check_path(&furkan_ctx, trav, ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_DENY);

    /* Meeting CONTACT gets ZERO access even to everyone! */
    ASSERT_EQ_INT((int)rosie_authz_check_path(&contact_ctx, p_everyone, ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_DENY);
    ASSERT_EQ_INT((int)rosie_authz_check_cap(&contact_ctx, ROSIE_CAP_CHAT, false, rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_DENY);

    /* Co-presence ceiling strips Owner's private & shell/desktop access! */
    ASSERT_EQ_INT((int)rosie_authz_check_path(&copres_ctx, p_owner,    ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_DENY);
    ASSERT_EQ_INT((int)rosie_authz_check_path(&copres_ctx, p_everyone, ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_ALLOW);
    ASSERT_EQ_INT((int)rosie_authz_check_cap(&copres_ctx, ROSIE_CAP_TERMINAL, false, rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_DENY);

    /* Hard sensitive-path deny-list + Rule-of-Two taint elevation */
    char p_env[384];
    snprintf(p_env, sizeof(p_env), "%s/.env", owner_dir);
    ASSERT_EQ_INT((int)rosie_authz_check_path(&owner_ctx, p_env, ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_DENY);
    ASSERT_EQ_INT((int)rosie_authz_check_path(&owner_ctx, "/home/polat/.ssh/id_ed25519", ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_DENY);
    owner_ctx.taint_untrusted = true;
    ASSERT_EQ_INT((int)rosie_authz_check_path(&owner_ctx, p_owner, ROSIE_OP_WRITE, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_NEEDS_TIER2);
    ASSERT_EQ_INT((int)rosie_authz_check_cap(&owner_ctx, ROSIE_CAP_TERMINAL, false, rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_NEEDS_TIER2);
    owner_ctx.tier2_confirmed = true;
    ASSERT_EQ_INT((int)rosie_authz_check_path(&owner_ctx, p_locked, ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_ALLOW);
    owner_ctx.taint_untrusted = false;
    owner_ctx.tier2_confirmed = false;

#ifndef _WIN32
    /* Adversarial symlink escape from vault -> /etc/passwd MUST be hard-denied! */
    char sym_esc[384];
    snprintf(sym_esc, sizeof(sym_esc), "%s/escape_link", owner_dir);
    rosie_fs_unlink(sym_esc);
    if (symlink("/etc/passwd", sym_esc) == 0) {
        ASSERT_EQ_INT((int)rosie_authz_check_path(&owner_ctx, sym_esc, ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)),
                      (int)ROSIE_AUTHZ_DENY);
        rosie_fs_unlink(sym_esc);
    }
#endif

    /* Executable launch guard */
    ASSERT_TRUE(rosie_authz_is_executable_path("/tmp/install.sh"));
    ASSERT_TRUE(rosie_authz_is_executable_path("C:\\Users\\a\\evil.BAT"));
    ASSERT_TRUE(rosie_authz_is_executable_path("/Applications/Tool.app/"));
    ASSERT_TRUE(!rosie_authz_is_executable_path("/tmp/notes.md"));

    /* 5. SHA-256 Hash-Chained Audit Log + Incognito Zero-Write + Tamper Detection */
    char audit_path[384];
    snprintf(audit_path, sizeof(audit_path), "%s/audit.jsonl", root_dir);
    rosie_fs_unlink(audit_path);
    ASSERT_TRUE(rosie_audit_append(audit_path, &owner_ctx, "os.fs_read", p_owner, ROSIE_AUTHZ_ALLOW, "ok"));
    ASSERT_TRUE(rosie_audit_append(audit_path, &furkan_ctx, "os.fs_read", p_owner, ROSIE_AUTHZ_DENY, "jail"));
    owner_ctx.incognito = true;
    ASSERT_TRUE(rosie_audit_append(audit_path, &owner_ctx, "secret_op", "ram", ROSIE_AUTHZ_ALLOW, "ephemeral"));
    owner_ctx.incognito = false;
    size_t n_ent = 0u, bad_ln = 0u;
    ASSERT_TRUE(rosie_audit_verify_file(audit_path, &n_ent, &bad_ln));
    ASSERT_EQ_INT((int)n_ent, 2); /* Incognito line was NEVER written to disk! */

    /* Tamper 1 byte in line 2 -> verify MUST catch bad_line == 2! */
    size_t alen = 0u;
    char *araw = rosie_fs_read_file(audit_path, &alen);
    ASSERT_TRUE(araw != NULL);
    char *hit_jail = strstr(araw, "\"jail\"");
    ASSERT_TRUE(hit_jail != NULL);
    hit_jail[1] = 'k'; /* "kail" */
    ASSERT_TRUE(rosie_fs_write_atomic(audit_path, araw, alen));
    free(araw);
    ASSERT_TRUE(!rosie_audit_verify_file(audit_path, &n_ent, &bad_ln));
    ASSERT_EQ_INT((int)bad_ln, 2);
    rosie_fs_unlink(audit_path);

    /* 6. Privacy Guardrails: Auto-Hush, Panic Lock, Halo, Whisper/Quiet-Hours, PII Redactor & Tactile Foley */
    RosiePrivacyState pst;
    rosie_privacy_init(&pst);
    ASSERT_TRUE(rosie_privacy_allows_disk_write(&pst));
    ASSERT_EQ_INT((int)rosie_privacy_get_halo(&pst, ROSIE_ROLE_OWNER, false), (int)ROSIE_HALO_OWNER);
    ASSERT_TRUE(rosie_privacy_update_window(&pst, "bitwarden", "Vault - Bitwarden"));
    ASSERT_TRUE(!rosie_privacy_allows_disk_write(&pst));
    ASSERT_TRUE(!rosie_privacy_update_window(&pst, "code", "pseudocode evaluation.c - VS Code"));
    ASSERT_TRUE(rosie_privacy_allows_disk_write(&pst));
    rosie_privacy_set_incognito(&pst, true);
    ASSERT_EQ_INT((int)rosie_privacy_get_halo(&pst, ROSIE_ROLE_OWNER, false), (int)ROSIE_HALO_INCOGNITO);
    ASSERT_TRUE(!rosie_privacy_allows_disk_write(&pst));
    rosie_privacy_panic_lock(&pst);
    ASSERT_EQ_INT((int)rosie_privacy_get_halo(&pst, ROSIE_ROLE_OWNER, false), (int)ROSIE_HALO_LOCKED);
    pst.locked = false;
    ASSERT_EQ_INT((int)rosie_privacy_get_halo(&pst, ROSIE_ROLE_OWNER, true), (int)ROSIE_HALO_APPROVAL);

    bool text_only = false;
    float g_whisp = rosie_privacy_tts_gain(&pst, 14, 0.012f, &text_only);
    ASSERT_TRUE(text_only && g_whisp < 0.35f);
    float g_night = rosie_privacy_tts_gain(&pst, 2, 0.15f, &text_only);
    ASSERT_TRUE(!text_only && g_night < 0.55f);
    float g_day   = rosie_privacy_tts_gain(&pst, 14, 0.15f, &text_only);
    ASSERT_TRUE(!text_only && g_day > 0.95f);

    /* Local PII & Secret Redactor */
    const char *dirty =
        "Key sk-proj-abc1234567890XYZ999 email polat@example.com "
        "IBAN TR330006100519786457841326 card 4111-1111-1111-1111 "
        "phone +90 532 123 45 67 version 2026.12.28 safe 1234567890123456";
    char clean[1024] = "";
    uint32_t red_n = 0u;
    (void)rosie_privacy_redact_text(dirty, clean, sizeof(clean), &red_n);
    ASSERT_TRUE(red_n >= 5u);
    ASSERT_TRUE(strstr(clean, "sk-proj-") == NULL);
    ASSERT_TRUE(strstr(clean, "polat@example.com") == NULL);
    ASSERT_TRUE(strstr(clean, "TR3300061") == NULL);
    ASSERT_TRUE(strstr(clean, "4111-1111") == NULL);
    ASSERT_TRUE(strstr(clean, "[REDACTED_EMAIL]") != NULL);
    ASSERT_TRUE(strstr(clean, "[REDACTED_IBAN]") != NULL);
    ASSERT_TRUE(strstr(clean, "[REDACTED_CARD]") != NULL);
    ASSERT_TRUE(strstr(clean, "[REDACTED_PHONE]") != NULL);
    ASSERT_TRUE(strstr(clean, "2026.12.28") != NULL);        /* Dates/versions untouched! */
    ASSERT_TRUE(strstr(clean, "1234567890123456") != NULL);  /* Non-Luhn 16-digit ID untouched! */

    /* Verify all 4 new tactile privacy micro-foley cues render cleanly without clipping */
    float sfx_buf[ROSIE_SFX_MAX_SAMPLES];
    ASSERT_TRUE(rosie_synth_render(ROSIE_SFX_UNLOCK,    sfx_buf, ROSIE_SFX_MAX_SAMPLES, 48000, 0.8) > 1000u);
    ASSERT_TRUE(rosie_synth_render(ROSIE_SFX_LOCK,      sfx_buf, ROSIE_SFX_MAX_SAMPLES, 48000, 0.8) > 500u);
    ASSERT_TRUE(rosie_synth_render(ROSIE_SFX_COSPEAKER, sfx_buf, ROSIE_SFX_MAX_SAMPLES, 48000, 0.8) > 500u);
    ASSERT_TRUE(rosie_synth_render(ROSIE_SFX_APPROVAL,  sfx_buf, ROSIE_SFX_MAX_SAMPLES, 48000, 0.8) > 1000u);

    rosie_fs_unlink(p_owner); rosie_fs_unlink(p_furkan); rosie_fs_unlink(p_everyone);
    rosie_fs_unlink(p_locked); rosie_fs_unlink(p_hidden);
    return true;
}

static float m64_fake_spoof_high(const float *pcm, size_t n, void *ud) {
    (void)pcm; (void)n; (void)ud;
    return 0.91f; /* Simulated AI clone / phone replay detection! */
}

static bool test_core_m64_copresence_identity_meeting_isolation_and_tier2(void) {
    /* 1. Vault v3 Role Default Isolation: "You" -> OWNER, meeting contacts -> CONTACT (NEVER auto-trusted!) */
    const size_t N3S = 48000u; /* 3.0 s @ 16 kHz */
    float *pcm_you    = (float *)calloc(N3S, sizeof(float));
    float *pcm_furkan = (float *)calloc(N3S, sizeof(float));
    float *pcm_alex   = (float *)calloc(N3S, sizeof(float));
    ASSERT_TRUE(pcm_you && pcm_furkan && pcm_alex);
    m60_synth_voice(pcm_you,    N3S, 125.0f, 470.0f, 1220.0f, 0.35f);
    m60_synth_voice(pcm_furkan, N3S, 240.0f, 820.0f, 2480.0f, 0.35f);
    m60_synth_voice(pcm_alex,   N3S, 175.0f, 640.0f, 1850.0f, 0.35f);

    RosieSpeakerVault v;
    rosie_spk_vault_init(&v);
    ASSERT_TRUE(rosie_spk_enroll_pcm(NULL, &v, "You",    pcm_you,    N3S) >= 1u);
    ASSERT_TRUE(rosie_spk_enroll_pcm(NULL, &v, "Furkan", pcm_furkan, N3S) >= 1u);
    ASSERT_TRUE(rosie_spk_enroll_pcm(NULL, &v, "Alex",   pcm_alex,   N3S) >= 1u);

    const RosieSpeakerProfile *p_you    = rosie_spk_vault_find(&v, "You",    NULL);
    const RosieSpeakerProfile *p_furkan = rosie_spk_vault_find(&v, "Furkan", NULL);
    const RosieSpeakerProfile *p_alex   = rosie_spk_vault_find(&v, "Alex",   NULL);
    ASSERT_TRUE(p_you && p_furkan && p_alex);
    ASSERT_EQ_INT((int)p_you->role,    (int)ROSIE_ROLE_OWNER);
    ASSERT_EQ_INT((int)p_furkan->role, (int)ROSIE_ROLE_CONTACT); /* Never auto-trusted! */
    ASSERT_EQ_INT((int)p_alex->role,   (int)ROSIE_ROLE_CONTACT);

    /* Explicit Owner grant promotes ONLY Furkan to TRUSTED; Alex stays CONTACT! */
    ASSERT_TRUE(rosie_spk_vault_set_role(&v, "Furkan", ROSIE_ROLE_TRUSTED));
    ASSERT_TRUE(rosie_spk_vault_set_prefs(&v, "Furkan", "tr", "tr_f1"));
    ASSERT_TRUE(rosie_spk_vault_set_prefs(&v, "You",    "en", "en_m1"));

    /* v3 persistence round-trip preserves roles + prefs */
    const char *base_tmp = getenv("TMPDIR");
    if (!base_tmp || !*base_tmp) base_tmp = "/tmp";
    char v3_path[256];
    snprintf(v3_path, sizeof(v3_path), "%s/rosie_test_m64_v3.json", base_tmp);
    ASSERT_TRUE(rosie_spk_vault_save(&v, v3_path));
    RosieSpeakerVault v3;
    rosie_spk_vault_init(&v3);
    ASSERT_TRUE(rosie_spk_vault_load(&v3, v3_path));
    ASSERT_EQ_INT((int)rosie_spk_vault_find(&v3, "You",    NULL)->role, (int)ROSIE_ROLE_OWNER);
    ASSERT_EQ_INT((int)rosie_spk_vault_find(&v3, "Furkan", NULL)->role, (int)ROSIE_ROLE_TRUSTED);
    ASSERT_EQ_INT((int)rosie_spk_vault_find(&v3, "Alex",   NULL)->role, (int)ROSIE_ROLE_CONTACT);
    ASSERT_STR_EQ(rosie_spk_vault_find(&v3, "Furkan", NULL)->preferred_lang, "tr");

    /* 2. Duration Gate (<1.2s rejected), AS-Norm z-score & Anti-Spoof Rejection */
    RosieSpkIdResult id_short = {0}, id_you = {0}, id_spoof = {0};
    ASSERT_EQ_INT((int)rosie_spk_identify_pcm_ex(NULL, &v3, pcm_you, 16000u, NULL, NULL, &id_short),
                  (int)ROSIE_SPK_MATCH_NONE); /* 1.0s < 1.2s -> NEVER elevates! */
    ASSERT_EQ_INT((int)rosie_spk_identify_pcm_ex(NULL, &v3, pcm_you, N3S, NULL, NULL, &id_you),
                  (int)ROSIE_SPK_MATCH_HIGH);
    ASSERT_STR_EQ(id_you.name, "You");
    ASSERT_EQ_INT((int)id_you.role, (int)ROSIE_ROLE_OWNER);
    ASSERT_TRUE(id_you.asnorm_z > 0.5f);
    ASSERT_EQ_INT((int)rosie_spk_identify_pcm_ex(NULL, &v3, pcm_you, N3S, m64_fake_spoof_high, NULL, &id_spoof),
                  (int)ROSIE_SPK_MATCH_NONE);
    ASSERT_TRUE(id_spoof.spoof_suspected);

    /* 3. Decoupled Session Owner + Turn Speaker Co-Presence FSM */
    RosieSessionAuth sa;
    rosie_identity_init(&sa, "/tmp/rosie_m64_data", true);
    int64_t t = 100000;

    RosieSpkIdResult spk_you = id_you;
    RosieSpkIdResult spk_furkan = {0};
    rosie_strlcpy(spk_furkan.name, "Furkan", sizeof(spk_furkan.name));
    spk_furkan.tier = ROSIE_SPK_MATCH_HIGH; spk_furkan.role = ROSIE_ROLE_TRUSTED;
    spk_furkan.duration_s = 2.6f; spk_furkan.quality = 0.9f;
    rosie_strlcpy(spk_furkan.preferred_lang, "tr", sizeof(spk_furkan.preferred_lang));

    RosieSpkIdResult spk_alex = {0};
    rosie_strlcpy(spk_alex.name, "Alex", sizeof(spk_alex.name));
    spk_alex.tier = ROSIE_SPK_MATCH_HIGH; spk_alex.role = ROSIE_ROLE_CONTACT;
    spk_alex.duration_s = 2.8f; spk_alex.quality = 0.9f;

    /* Turn 1: Owner ("You") starts session cleanly */
    RosieTurnInput in = { .spk = &spk_you, .utterance_text = "Check my notes", .mic_rms = 0.14f, .local_hour = 14, .now_ms = t };
    RosieTurnOutcome out = {0};
    rosie_identity_eval_turn(&sa, &in, &out);
    ASSERT_STR_EQ(sa.session_owner, "You");
    ASSERT_EQ_INT((int)out.effective_role, (int)ROSIE_ROLE_OWNER);
    ASSERT_TRUE(!out.is_co_speaker && out.allow_voiceprint_adapt);
    ASSERT_EQ_INT((int)out.sfx_cue, (int)ROSIE_SFX_UNLOCK);

    /* Turn 2 (ADVERSARIAL): Meeting CONTACT ("Alex") speaks -> HARD SANDBOX, ZERO switch offer, ZERO everyone access! */
    t += 3000;
    in.spk = &spk_alex; in.utterance_text = "Open my notes"; in.now_ms = t;
    rosie_identity_eval_turn(&sa, &in, &out);
    ASSERT_STR_EQ(sa.session_owner, "You"); /* Polat's session NOT killed! */
    ASSERT_EQ_INT((int)out.effective_role, (int)ROSIE_ROLE_SANDBOX);
    ASSERT_TRUE(!out.should_offer_switch && !out.allow_voiceprint_adapt);
    ASSERT_EQ_INT((int)rosie_authz_check_cap(&out.authz, ROSIE_CAP_FILES_EVERYONE, false, NULL, 0u), (int)ROSIE_AUTHZ_DENY);

    /* Turn 3 (CO-PRESENCE SILENT GUARD): Owner speaks right after Alex -> prefers silent display! */
    t += 4000;
    in.spk = &spk_you; in.utterance_text = "Read my private vault"; in.now_ms = t;
    rosie_identity_eval_turn(&sa, &in, &out);
    ASSERT_EQ_INT((int)out.effective_role, (int)ROSIE_ROLE_OWNER);
    ASSERT_TRUE(out.prefer_silent_display);

    /* Turn 4: Trusted Furkan chimes in collaboratively -> Polat's chat stays alive, Polat private caps STRIPPED! */
    t += 3000;
    in.spk = &spk_furkan; in.utterance_text = "Also check the Vulkan latency"; in.now_ms = t;
    rosie_identity_eval_turn(&sa, &in, &out);
    ASSERT_STR_EQ(sa.session_owner, "You"); /* Still Polat's session! */
    ASSERT_TRUE(out.is_co_speaker && !out.should_offer_switch && !out.allow_voiceprint_adapt);
    ASSERT_EQ_INT((int)rosie_authz_check_cap(&out.authz, ROSIE_CAP_FILES_PRIVATE, false, NULL, 0u), (int)ROSIE_AUTHZ_DENY);
    ASSERT_EQ_INT((int)rosie_authz_check_cap(&out.authz, ROSIE_CAP_TERMINAL,      false, NULL, 0u), (int)ROSIE_AUTHZ_DENY);

    /* Turn 5: Furkan speaks 2nd consecutive turn -> polite switch offer! */
    t += 3000;
    in.spk = &spk_furkan; in.utterance_text = "And what about my notes?"; in.now_ms = t;
    rosie_identity_eval_turn(&sa, &in, &out);
    ASSERT_TRUE(out.should_offer_switch);
    ASSERT_TRUE(strstr(out.switch_prompt, "Furkan") != NULL);
    /* Only Furkan can confirm Furkan's switch (Alex cannot hijack!) */
    ASSERT_TRUE(!rosie_identity_confirm_switch(&sa, "Alex", t + 1000));
    ASSERT_TRUE(rosie_identity_confirm_switch(&sa, "Furkan", t + 1000));
    ASSERT_STR_EQ(sa.session_owner, "Furkan");

    /* Turn 6 (ADVERSARIAL): Echo bleed & Vault playback of "You" -> IGNORED, ZERO unlock! */
    rosie_identity_panic_lock(&sa);
    t += 2000;
    in.spk = &spk_you; in.echo_bleed = true; in.now_ms = t;
    rosie_identity_eval_turn(&sa, &in, &out);
    ASSERT_TRUE(out.bleed_or_playback_ignored);
    ASSERT_EQ_INT((int)out.effective_role, (int)ROSIE_ROLE_SANDBOX);
    ASSERT_TRUE(sa.privacy.locked); /* Bleed MUST NOT unlock panic lock! */
    in.echo_bleed = false;

    rosie_identity_set_playback_active(&sa, true);
    t += 2000; in.now_ms = t;
    rosie_identity_eval_turn(&sa, &in, &out);
    ASSERT_TRUE(out.bleed_or_playback_ignored && sa.privacy.locked);
    rosie_identity_set_playback_active(&sa, false);

    /* Clean Owner voice unlocks panic lock cleanly */
    t += 2000; in.now_ms = t;
    rosie_identity_eval_turn(&sa, &in, &out);
    ASSERT_TRUE(!sa.privacy.locked && out.effective_role == ROSIE_ROLE_OWNER);

    /* Active meeting FREEZES profile switching! */
    rosie_identity_set_meeting_active(&sa, true);
    t += 2000; in.spk = &spk_furkan; in.utterance_text = "Switch to my profile"; in.now_ms = t;
    rosie_identity_eval_turn(&sa, &in, &out);
    ASSERT_TRUE(!out.should_offer_switch);
    rosie_identity_set_meeting_active(&sa, false);

    /* Cold/hoarse voice MEDIUM on personal desktop -> calm confirm -> temporary grace without voiceprint adapt! */
    RosieSpkIdResult spk_cold = spk_you;
    spk_cold.tier = ROSIE_SPK_MATCH_MEDIUM;
    t += 2000; in.spk = &spk_cold; in.utterance_text = "Open notes"; in.now_ms = t;
    rosie_identity_eval_turn(&sa, &in, &out);
    ASSERT_TRUE(out.needs_cold_voice_confirm && out.effective_role == ROSIE_ROLE_SANDBOX);
    rosie_identity_grant_cold_voice_grace(&sa, "You", t + 500, 3600000);
    t += 1000; in.now_ms = t;
    rosie_identity_eval_turn(&sa, &in, &out);
    ASSERT_EQ_INT((int)out.effective_role, (int)ROSIE_ROLE_OWNER);
    ASSERT_TRUE(!out.allow_voiceprint_adapt); /* NEVER pollutes anchor while sick! */

    /* 4. Tier-2 Dynamic 4-Digit CSPRNG Liveness Challenge (EN + TR + single-use + expiry!) */
    char code[8] = "";
    ASSERT_TRUE(rosie_identity_start_tier2_challenge(&sa, "Delete archive", t, code));
    ASSERT_EQ_INT((int)strlen(code), 4);
    /* Wrong speaker (Furkan) speaking the right code MUST FAIL! */
    ASSERT_TRUE(!rosie_identity_verify_tier2_challenge(&sa, code, "Furkan", false, t + 1000));
    /* Build Turkish spoken digits for the CSPRNG code */
    static const char *const k_tr_digits[10] = {
        "sıfır", "bir", "iki", "üç", "dört", "beş", "altı", "yedi", "sekiz", "dokuz"
    };
    char tr_spoken[128];
    snprintf(tr_spoken, sizeof(tr_spoken), "%s %s %s %s",
             k_tr_digits[code[0] - '0'], k_tr_digits[code[1] - '0'],
             k_tr_digits[code[2] - '0'], k_tr_digits[code[3] - '0']);
    ASSERT_TRUE(rosie_identity_verify_tier2_challenge(&sa, tr_spoken, "You", false, t + 2000));
    /* Single-use: replaying the same code MUST FAIL! */
    ASSERT_TRUE(!rosie_identity_verify_tier2_challenge(&sa, tr_spoken, "You", false, t + 3000));

    /* Mid-session revocation immediately wipes active session */
    rosie_identity_revoke(&sa, "You");
    ASSERT_STR_EQ(sa.session_owner, "");

    /* 5. M75 Short-Reply (< 1.2s) Conversational Continuity & Fail-Closed Security Invariants */
    {
        RosieSessionAuth sa75;
        rosie_identity_init(&sa75, "/tmp/rosie_m75_data", true);
        int64_t t75 = 500000;

        RosieSpkIdResult spk_short = {0};
        spk_short.tier       = ROSIE_SPK_MATCH_NONE;
        spk_short.role       = ROSIE_ROLE_SANDBOX;
        spk_short.duration_s = 0.65f;

        RosieSpkIdResult spk_short_claimed_owner = spk_you;
        spk_short_claimed_owner.duration_s = 0.70f;

        RosieTurnInput in75 = { .spk = &spk_short, .utterance_text = "Yes.", .mic_rms = 0.12f, .local_hour = 15, .now_ms = t75 };
        RosieTurnOutcome out75 = {0};

        /* Starting from sandbox: < 1.2s MUST stay SANDBOX (never elevates!) */
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        ASSERT_EQ_INT((int)out75.effective_role, (int)ROSIE_ROLE_SANDBOX);
        ASSERT_STR_EQ(sa75.session_owner, "");
        ASSERT_TRUE(!out75.allow_voiceprint_adapt && !out75.should_offer_switch);

        t75 += 1000;
        in75.spk = &spk_short_claimed_owner; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        ASSERT_EQ_INT((int)out75.effective_role, (int)ROSIE_ROLE_SANDBOX);
        ASSERT_STR_EQ(sa75.session_owner, "");

        /* Open active un-co-occupied OWNER session with clean >= 1.2s turn */
        t75 += 2000;
        in75.spk = &spk_you; in75.utterance_text = "Remember my name"; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        ASSERT_EQ_INT((int)out75.effective_role, (int)ROSIE_ROLE_OWNER);
        ASSERT_STR_EQ(sa75.session_owner, "You");

        /* Chained < 1.2s replies ("Polat.", "Yes.", "No.") across 45s + 55s + 55s (= 155s total > 120s)
         * MUST stay OWNER with CHAT | MEMORY_PRIVATE | FILES_PRIVATE intact and destructive/exec/admin stripped! */
        const char *short_replies[3] = { "Polat.", "Yes.", "No." };
        const int64_t reply_gaps[3]  = { 45000, 55000, 55000 };
        const float reply_durs[3]    = { 0.72f, 0.55f, 0.48f };
        for (int i = 0; i < 3; i++) {
            t75 += reply_gaps[i];
            spk_short.duration_s = reply_durs[i];
            in75.spk = &spk_short; in75.utterance_text = short_replies[i]; in75.now_ms = t75;
            rosie_identity_eval_turn(&sa75, &in75, &out75);
            ASSERT_EQ_INT((int)out75.effective_role, (int)ROSIE_ROLE_OWNER);
            ASSERT_EQ_INT((int)out75.authz.role,     (int)ROSIE_ROLE_OWNER);
            ASSERT_STR_EQ(out75.turn_speaker, "You");
            ASSERT_STR_EQ(sa75.session_owner, "You");
            ASSERT_EQ_INT(sa75.last_turn_ms, t75);
            ASSERT_TRUE(!out75.authz.tier2_confirmed);
            ASSERT_TRUE(!out75.allow_voiceprint_adapt && !out75.should_offer_switch);
            /* Read-only personal context caps MUST remain intact */
            ASSERT_EQ_INT((int)rosie_authz_check_cap(&out75.authz, ROSIE_CAP_CHAT,            false, NULL, 0u), (int)ROSIE_AUTHZ_ALLOW);
            ASSERT_EQ_INT((int)rosie_authz_check_cap(&out75.authz, ROSIE_CAP_MEMORY_PRIVATE,  false, NULL, 0u), (int)ROSIE_AUTHZ_ALLOW);
            ASSERT_EQ_INT((int)rosie_authz_check_cap(&out75.authz, ROSIE_CAP_MEMORY_EVERYONE, false, NULL, 0u), (int)ROSIE_AUTHZ_ALLOW);
            ASSERT_EQ_INT((int)rosie_authz_check_cap(&out75.authz, ROSIE_CAP_FILES_PRIVATE,   false, NULL, 0u), (int)ROSIE_AUTHZ_ALLOW);
            ASSERT_EQ_INT((int)rosie_authz_check_cap(&out75.authz, ROSIE_CAP_FILES_EVERYONE,  false, NULL, 0u), (int)ROSIE_AUTHZ_ALLOW);
            /* Destructive / write / exec / privileged caps MUST stay strictly stripped */
            ASSERT_EQ_INT((int)rosie_authz_check_cap(&out75.authz, ROSIE_CAP_OS_WRITE,     false, NULL, 0u), (int)ROSIE_AUTHZ_DENY);
            ASSERT_EQ_INT((int)rosie_authz_check_cap(&out75.authz, ROSIE_CAP_OS_EXEC,      false, NULL, 0u), (int)ROSIE_AUTHZ_DENY);
            ASSERT_EQ_INT((int)rosie_authz_check_cap(&out75.authz, ROSIE_CAP_TERMINAL,     false, NULL, 0u), (int)ROSIE_AUTHZ_DENY);
            ASSERT_EQ_INT((int)rosie_authz_check_cap(&out75.authz, ROSIE_CAP_DESKTOP_ACT,  false, NULL, 0u), (int)ROSIE_AUTHZ_DENY);
            ASSERT_EQ_INT((int)rosie_authz_check_cap(&out75.authz, ROSIE_CAP_WORKFLOW,     false, NULL, 0u), (int)ROSIE_AUTHZ_DENY);
            ASSERT_EQ_INT((int)rosie_authz_check_cap(&out75.authz, ROSIE_CAP_IOT,          false, NULL, 0u), (int)ROSIE_AUTHZ_DENY);
            ASSERT_EQ_INT((int)rosie_authz_check_cap(&out75.authz, ROSIE_CAP_IOT_CRITICAL, false, NULL, 0u), (int)ROSIE_AUTHZ_DENY);
            ASSERT_EQ_INT((int)rosie_authz_check_cap(&out75.authz, ROSIE_CAP_ADMIN,        false, NULL, 0u), (int)ROSIE_AUTHZ_DENY);
        }

        /* Short-cue grace expiry (> 120 s gap): MUST fail closed to SANDBOX */
        t75 += 125000;
        spk_short.duration_s = 0.60f;
        in75.spk = &spk_short; in75.utterance_text = "Yes."; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        ASSERT_EQ_INT((int)out75.effective_role, (int)ROSIE_ROLE_SANDBOX);
        ASSERT_EQ_INT((int)out75.authz.role,     (int)ROSIE_ROLE_SANDBOX);

        /* Idle-TTL expiry: MUST seal session and fail closed to SANDBOX on < 1.2s */
        t75 += 2000;
        in75.spk = &spk_you; in75.utterance_text = "Still here"; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        ASSERT_EQ_INT((int)out75.effective_role, (int)ROSIE_ROLE_OWNER);
        t75 += sa75.idle_lock_ms + 5000;
        in75.spk = &spk_short; in75.utterance_text = "Yes."; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        ASSERT_EQ_INT((int)out75.effective_role, (int)ROSIE_ROLE_SANDBOX);
        ASSERT_STR_EQ(sa75.session_owner, "");

        /* Panic-locked and screen-locked: < 1.2s MUST fail closed to SANDBOX */
        t75 += 2000;
        in75.spk = &spk_you; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        ASSERT_EQ_INT((int)out75.effective_role, (int)ROSIE_ROLE_OWNER);
        rosie_identity_panic_lock(&sa75);
        t75 += 1000;
        in75.spk = &spk_short_claimed_owner; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        ASSERT_EQ_INT((int)out75.effective_role, (int)ROSIE_ROLE_SANDBOX);
        ASSERT_TRUE(sa75.privacy.locked);

        t75 += 2000;
        in75.spk = &spk_you; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        ASSERT_EQ_INT((int)out75.effective_role, (int)ROSIE_ROLE_OWNER);
        rosie_identity_on_screen_lock(&sa75);
        t75 += 1000;
        in75.spk = &spk_short; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        ASSERT_EQ_INT((int)out75.effective_role, (int)ROSIE_ROLE_SANDBOX);
        ASSERT_STR_EQ(sa75.session_owner, "");

        /* Co-occupied room (after trusted co-speaker): < 1.2s MUST fail closed to SANDBOX */
        t75 += 2000;
        in75.spk = &spk_you; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        ASSERT_EQ_INT((int)out75.effective_role, (int)ROSIE_ROLE_OWNER);
        t75 += 2000;
        in75.spk = &spk_furkan; in75.utterance_text = "Hey"; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        t75 += 2000;
        in75.spk = &spk_you; in75.utterance_text = "Back to me"; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        t75 += 2000;
        in75.spk = &spk_short; in75.utterance_text = "Yes."; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        ASSERT_EQ_INT((int)out75.effective_role, (int)ROSIE_ROLE_SANDBOX);

        /* Wait past 90s co-occupancy, re-establish OWNER, then test contact-preceded + contact short clip */
        t75 += 100000;
        in75.spk = &spk_you; in75.utterance_text = "Alone again"; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        ASSERT_EQ_INT((int)out75.effective_role, (int)ROSIE_ROLE_OWNER);

        RosieSpkIdResult spk_short_contact = spk_alex;
        spk_short_contact.duration_s = 0.65f;
        t75 += 2000;
        in75.spk = &spk_short_contact; in75.utterance_text = "Yes."; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        ASSERT_EQ_INT((int)out75.effective_role, (int)ROSIE_ROLE_SANDBOX);

        RosieSpkIdResult spk_short_other = spk_furkan;
        spk_short_other.duration_s = 0.65f;
        t75 += 2000;
        in75.spk = &spk_short_other; in75.utterance_text = "Yes."; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        ASSERT_EQ_INT((int)out75.effective_role, (int)ROSIE_ROLE_SANDBOX);

        t75 += 2000;
        in75.spk = &spk_alex; in75.utterance_text = "Meeting voice"; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        t75 += 2000;
        in75.spk = &spk_short; in75.utterance_text = "Yes."; in75.now_ms = t75;
        rosie_identity_eval_turn(&sa75, &in75, &out75);
        ASSERT_EQ_INT((int)out75.effective_role, (int)ROSIE_ROLE_SANDBOX);
    }

    rosie_spk_vault_clear(&v);
    rosie_spk_vault_clear(&v3);
    rosie_fs_unlink(v3_path);
    free(pcm_you); free(pcm_furkan); free(pcm_alex);
    return true;
}

typedef struct {
    const char *os_name;
    const char *avail_exe;
    char        last_uri[160];
    char        last_exe[64];
    char        win_title_after[128];
    int         uri_calls;
    int         spawn_calls;
    int         trash_calls;
    bool        win_changed;
} M65MockOsCtx;

static bool m65_mock_probe(void *ctx, const char *exe) {
    M65MockOsCtx *m = (M65MockOsCtx *)ctx;
    return m && m->avail_exe && exe && rosie_str_ieq(m->avail_exe, exe);
}
static bool m65_mock_spawn(void *ctx, const char *wd, const char *const *argv, bool wait_exit,
                           int timeout_ms, int *exit_code, char *out, size_t out_cap) {
    (void)wd; (void)wait_exit; (void)timeout_ms;
    M65MockOsCtx *m = (M65MockOsCtx *)ctx;
    if (m && argv && argv[0]) rosie_strlcpy(m->last_exe, argv[0], sizeof(m->last_exe));
    if (m) { m->spawn_calls++; m->win_changed = true; }
    if (exit_code) *exit_code = 0;
    if (out && out_cap > 0u) rosie_strlcpy(out, "mock-ok", out_cap);
    return true;
}
static bool m65_mock_open_uri(void *ctx, const char *uri) {
    M65MockOsCtx *m = (M65MockOsCtx *)ctx;
    if (m && uri) { rosie_strlcpy(m->last_uri, uri, sizeof(m->last_uri)); m->uri_calls++; m->win_changed = true; }
    return true;
}
static bool m65_mock_active_win(void *ctx, char *app, size_t acap, char *title, size_t tcap) {
    M65MockOsCtx *m = (M65MockOsCtx *)ctx;
    if (app && acap > 0u) rosie_strlcpy(app, m && m->win_changed ? "settings" : "desktop", acap);
    if (title && tcap > 0u) rosie_strlcpy(title, (m && m->win_changed) ? m->win_title_after : "Desktop", tcap);
    return true;
}
static bool m65_mock_trash(void *ctx, const char *canon_path) {
    M65MockOsCtx *m = (M65MockOsCtx *)ctx;
    if (m) m->trash_calls++;
    return rosie_fs_unlink(canon_path);
}
static void m65_mock_sleep(void *ctx, uint32_t ms) { (void)ctx; (void)ms; }

static bool test_core_m65_action_bus_os_actions_deeplinks_chat_and_vault_rag(void) {
    /* 1. Terminal Adapter (14 terminals, ZERO sh -c, literal argv[] with hostile injection payload!) */
    RosieTerminalPlan tp = {0};
    const char *evil_cmd[] = { "echo", "$(rm -rf /); Şifre" };
    ASSERT_TRUE(rosie_os_build_terminal_plan("kitty", "/tmp/proj dir", evil_cmd, 2u, false, &tp));
    ASSERT_STR_EQ(tp.exe, "kitty");
    ASSERT_TRUE(tp.argc >= 5u);
    ASSERT_STR_EQ(tp.argv[tp.argc - 1u], "$(rm -rf /); Şifre"); /* 100% literal, zero shell expansion! */
    ASSERT_TRUE(rosie_os_build_terminal_plan("wt.exe", "C:\\Work", evil_cmd, 2u, false, &tp));
    ASSERT_STR_EQ(tp.exe, "wt.exe");

    /* 2. Cross-Platform Verified Deep-Link Registry (Win32 bounce detection + Linux DE probe) */
    M65MockOsCtx mock_win = { .os_name = "win32", .win_title_after = "Settings" }; /* Generic home -> bounce! */
    RosieOsActionsHost host_win = {
        .os_name = "win32", .probe_exe = m65_mock_probe, .spawn_argv = m65_mock_spawn,
        .open_uri = m65_mock_open_uri, .get_active_window = m65_mock_active_win,
        .move_to_trash = m65_mock_trash, .sleep_ms = m65_mock_sleep
    };
    const char *base_tmp = getenv("TMPDIR");
    if (!base_tmp || !*base_tmp) base_tmp = "/tmp";
    char root_dir[256];
    snprintf(root_dir, sizeof(root_dir), "%s/rosie_test_m65", base_tmp);
    char owner_dir[320], furkan_dir[320], shared_dir[320];
    snprintf(owner_dir,  sizeof(owner_dir),  "%s/files/owner", root_dir);
    snprintf(furkan_dir, sizeof(furkan_dir), "%s/files/furkan", root_dir);
    snprintf(shared_dir, sizeof(shared_dir), "%s/files/everyone", root_dir);
    rosie_fs_mkdir_p(owner_dir); rosie_fs_mkdir_p(furkan_dir); rosie_fs_mkdir_p(shared_dir);

    RosieAuthzCtx owner_ctx, furkan_ctx;
    rosie_authz_ctx_init(&owner_ctx,  "owner",  ROSIE_ROLE_OWNER,   root_dir);
    rosie_authz_ctx_init(&furkan_ctx, "furkan", ROSIE_ROLE_TRUSTED, root_dir);

    RosieOsActions oa_win;
    rosie_os_actions_init(&oa_win, &host_win, &mock_win);
    RosieOsActionResult r = {0};
    /* Generic "Settings" home bounce -> returns false AND flags needs_vision_fallback cleanly! */
    ASSERT_TRUE(!rosie_os_open_deeplink(&oa_win, &owner_ctx, ROSIE_DL_SETTINGS_BLUETOOTH, NULL, &r));
    ASSERT_STR_EQ(mock_win.last_uri, "ms-settings:bluetooth");
    ASSERT_TRUE(r.needs_vision_fallback);

    /* Now land on actual Bluetooth page -> verified landing, NO vision fallback needed! */
    mock_win.win_changed = false;
    rosie_strlcpy(mock_win.win_title_after, "Bluetooth & devices - Settings", sizeof(mock_win.win_title_after));
    ASSERT_TRUE(rosie_os_open_deeplink(&oa_win, &owner_ctx, ROSIE_DL_SETTINGS_BLUETOOTH, NULL, &r));
    ASSERT_TRUE(!r.needs_vision_fallback);

    /* Linux runtime DE probe: chooses installed blueman-manager on Hyprland/Sway! */
    M65MockOsCtx mock_lin = { .os_name = "linux", .avail_exe = "blueman-manager", .win_title_after = "Bluetooth Devices" };
    RosieOsActionsHost host_lin = host_win;
    host_lin.os_name = "linux";
    RosieOsActions oa_lin;
    rosie_os_actions_init(&oa_lin, &host_lin, &mock_lin);
    ASSERT_TRUE(rosie_os_open_deeplink(&oa_lin, &owner_ctx, ROSIE_DL_SETTINGS_BLUETOOTH, NULL, &r));
    ASSERT_STR_EQ(mock_lin.last_exe, "blueman-manager");
    ASSERT_TRUE(!r.needs_vision_fallback);

    /* 3. Structured OS File Ops, Overwrite Guard, Trash Delete, Exec Open Guard & Tier-3 Blocklist */
    char f_src[384], f_dst[384], f_sh[384];
    snprintf(f_src, sizeof(f_src), "%s/report.md", owner_dir);
    snprintf(f_dst, sizeof(f_dst), "%s/report_copy.md", owner_dir);
    snprintf(f_sh,  sizeof(f_sh),  "%s/run.sh", owner_dir);
    rosie_fs_unlink(f_dst);
    ASSERT_TRUE(rosie_fs_write_atomic(f_src, "Vulkan shader benchmark passed with 0 leaks!", 44u));
    ASSERT_TRUE(rosie_fs_write_atomic(f_sh,  "#!/bin/sh\necho hi\n", 18u));

    ASSERT_TRUE(rosie_os_fs_copy(&oa_lin, &owner_ctx, f_src, f_dst, false, &r));
    ASSERT_TRUE(rosie_fs_exists(f_dst));
    /* Overwrite existing file without Tier-2 MUST pause for Tier-2! */
    ASSERT_TRUE(!rosie_os_fs_copy(&oa_lin, &owner_ctx, f_src, f_dst, true, &r));
    ASSERT_EQ_INT((int)r.authz, (int)ROSIE_AUTHZ_NEEDS_TIER2);
    /* Executable open_file MUST require Tier-2! */
    ASSERT_TRUE(!rosie_os_open_file(&oa_lin, &owner_ctx, f_sh, &r));
    ASSERT_EQ_INT((int)r.authz, (int)ROSIE_AUTHZ_NEEDS_TIER2);
    /* M75: Directory open_file delegates to native GUI file manager (NEVER xdg-open/open_uri)! */
    {
        mock_lin.avail_exe   = "nautilus";
        mock_lin.uri_calls   = 0;
        mock_lin.spawn_calls = 0;
        mock_lin.last_exe[0] = '\0';
        ASSERT_TRUE(rosie_os_open_file(&oa_lin, &owner_ctx, owner_dir, &r));
        ASSERT_EQ_INT((int)r.authz, (int)ROSIE_AUTHZ_ALLOW);
        ASSERT_STR_EQ(mock_lin.last_exe, "nautilus");
        ASSERT_EQ_INT(mock_lin.spawn_calls, 1);
        ASSERT_EQ_INT(mock_lin.uri_calls, 0);
        /* Regular non-executable file still uses open_uri */
        ASSERT_TRUE(rosie_os_open_file(&oa_lin, &owner_ctx, f_src, &r));
        ASSERT_EQ_INT(mock_lin.uri_calls, 1);
        /* Cross-identity private directory still hard-denied before folder dispatch */
        ASSERT_TRUE(!rosie_os_open_file(&oa_lin, &furkan_ctx, owner_dir, &r));
        ASSERT_EQ_INT((int)r.authz, (int)ROSIE_AUTHZ_DENY);
        ASSERT_EQ_INT(mock_lin.spawn_calls, 1);
        ASSERT_EQ_INT(mock_lin.uri_calls, 1);
        mock_lin.avail_exe = "blueman-manager";
    }
    /* Catastrophic rm -rf / MUST be HARD-DENIED (Tier-3) even with tier2_confirmed! */
    owner_ctx.tier2_confirmed = true;
    const char *nuke_argv[] = { "rm", "-rf", "/", NULL };
    ASSERT_TRUE(!rosie_os_run_argv(&oa_lin, &owner_ctx, owner_dir, nuke_argv, 1000, &r));
    ASSERT_EQ_INT((int)r.authz, (int)ROSIE_AUTHZ_DENY);
    /* Trash delete succeeds once Tier-2 confirmed! */
    ASSERT_TRUE(rosie_os_fs_delete(&oa_lin, &owner_ctx, f_dst, true, &r));
    ASSERT_EQ_INT(mock_lin.trash_calls, 1);
    owner_ctx.tier2_confirmed = false;

    /* 4. Scoped Persistent Chat Store (Encrypted at Rest + Cross-Chat Search + Forget Last + Export) */
    uint8_t store_key[32];
    for (int i = 0; i < 32; i++) store_key[i] = (uint8_t)(0xA5 + i);
    RosieChatStore cs;
    ASSERT_TRUE(rosie_chat_store_init(&cs, root_dir, NULL, NULL));
    rosie_chat_store_set_enc_key(&cs, store_key);

    ASSERT_TRUE(rosie_chat_store_mem_remember(&cs, &owner_ctx,  ROSIE_SCOPE_PRIVATE,  "editor", "Neovim on Hyprland"));
    ASSERT_TRUE(rosie_chat_store_mem_remember(&cs, &owner_ctx,  ROSIE_SCOPE_EVERYONE, "wifi",   "Studio5G"));
    ASSERT_TRUE(rosie_chat_store_mem_remember(&cs, &furkan_ctx, ROSIE_SCOPE_PRIVATE,  "editor", "VS Code"));

    char mem_buf[512] = "";
    (void)rosie_chat_store_mem_format_prompt(&cs, &furkan_ctx, mem_buf, sizeof(mem_buf));
    ASSERT_TRUE(strstr(mem_buf, "VS Code") != NULL && strstr(mem_buf, "Studio5G") != NULL);
    ASSERT_TRUE(strstr(mem_buf, "Neovim") == NULL); /* Zero cross-identity private memory leak! */

    char sid[64] = "";
    ASSERT_TRUE(rosie_chat_store_create_session(&cs, &owner_ctx, "Vulkan Debug", sid));
    ASSERT_TRUE(rosie_chat_store_append_msg(&cs, &owner_ctx, sid, "user", "You", "Şifre yönetimini ve Vulkan belleğini inceleyelim", NULL));
    ASSERT_TRUE(rosie_chat_store_append_msg(&cs, &owner_ctx, sid, "assistant", "Rosie", "Vulkan bellek havuzu temiz.", NULL));
    ASSERT_TRUE(rosie_chat_store_append_msg(&cs, &owner_ctx, sid, "user", "You", "Forget me temporary line", NULL));
    ASSERT_TRUE(rosie_chat_store_forget_last(&cs, &owner_ctx, sid));

    RosieChatSearchHit chits[4];
    ASSERT_TRUE(rosie_chat_store_search(&cs, &owner_ctx, "sifre vulkan", chits, 4u) >= 1u);
    ASSERT_EQ_INT((int)rosie_chat_store_search(&cs, &furkan_ctx, "sifre vulkan", chits, 4u), 0); /* Isolated! */
    ASSERT_EQ_INT((int)rosie_chat_store_search(&cs, &owner_ctx, "temporary line", chits, 4u), 0); /* Forgotten! */

    char *md_exp = NULL;
    ASSERT_TRUE(rosie_chat_store_export(&cs, &owner_ctx, sid, true, &md_exp) && md_exp != NULL);
    ASSERT_TRUE(strstr(md_exp, "Vulkan Debug") != NULL);
    free(md_exp);

    /* 5. Per-Identity Personal File Vault Hybrid RAG (Cross-Identity Isolation + Encrypted .enc File!) */
    char f_secret[384], f_shared[384], f_enc[384];
    snprintf(f_secret, sizeof(f_secret), "%s/router_guide.md", owner_dir);
    snprintf(f_shared, sizeof(f_shared), "%s/team_handbook.md", shared_dir);
    snprintf(f_enc,    sizeof(f_enc),    "%s/private_keys_note.md.enc", owner_dir);
    ASSERT_TRUE(rosie_fs_write_atomic(f_secret, "MikroTik WireGuard endpoint runs on port 51820.", 47u));
    ASSERT_TRUE(rosie_fs_write_atomic(f_shared, "Shared printer IP is 192.168.1.50 in studio.", 44u));
    uint8_t *ebuf = NULL; size_t elen = 0u;
    const char *enc_pt = "Quantum vault backup passphrase hint is WildRose.";
    ASSERT_TRUE(rosie_pqc_seal_envelope(store_key, NULL, 0u, (const uint8_t *)enc_pt, strlen(enc_pt), &ebuf, &elen));
    ASSERT_TRUE(rosie_fs_write_atomic(f_enc, (const char *)ebuf, elen));
    free(ebuf);

    RosieRagHit rhits[4];
    ASSERT_TRUE(rosie_vault_rag_search(&owner_ctx, NULL, store_key, "WireGuard 51820", rhits, 4u) >= 1u);
    ASSERT_TRUE(strstr(rhits[0].citation, "router_guide.md") != NULL);
    ASSERT_TRUE(rosie_vault_rag_search(&owner_ctx, NULL, store_key, "WildRose quantum", rhits, 4u) >= 1u);
    /* Furkan MUST see shared file, MUST get 0 hits on owner's private & encrypted files! */
    ASSERT_EQ_INT((int)rosie_vault_rag_search(&furkan_ctx, NULL, store_key, "WireGuard 51820", rhits, 4u), 0);
    ASSERT_EQ_INT((int)rosie_vault_rag_search(&furkan_ctx, NULL, store_key, "WildRose quantum", rhits, 4u), 0);
    ASSERT_TRUE(rosie_vault_rag_search(&furkan_ctx, NULL, store_key, "printer 192.168.1.50", rhits, 4u) >= 1u);

    /* 6. Unified RosieActionBus: 4-Way Router + Dispatch + Hash-Chained Audit Verification! */
    char audit_p[384];
    snprintf(audit_p, sizeof(audit_p), "%s/bus_audit.jsonl", root_dir);
    rosie_fs_unlink(audit_p);
    RosieActionBus bus;
    rosie_action_bus_init(&bus);
    bus.os_actions    = &oa_lin;
    bus.chat_store    = &cs;
    bus.vault_enc_key = store_key;
    rosie_strlcpy(bus.audit_path, audit_p, sizeof(bus.audit_path));

    RosieRouteDecision rd = {0};
    rosie_action_bus_route(&bus, "Open Bluetooth settings", &rd);
    ASSERT_EQ_INT((int)rd.kind, (int)ROSIE_ROUTE_FAST_PATH);
    ASSERT_STR_EQ(rd.verb, "os.deep_link");
    ASSERT_STR_EQ(rd.arg1, "settings.bluetooth");

    rosie_action_bus_route(&bus, "Check my notes for WireGuard", &rd);
    ASSERT_EQ_INT((int)rd.kind, (int)ROSIE_ROUTE_FAST_PATH);
    ASSERT_STR_EQ(rd.verb, "vault.search");

    RosieActionReq areq = {0};
    RosieActionRes ares = {0};
    rosie_strlcpy(areq.verb, "vault.search", sizeof(areq.verb));
    rosie_strlcpy(areq.arg1, "WireGuard 51820", sizeof(areq.arg1));
    ASSERT_TRUE(rosie_action_bus_dispatch(&bus, &owner_ctx, &areq, &ares));
    ASSERT_TRUE(strstr(ares.output, "router_guide.md") != NULL);

    size_t a_cnt = 0u, a_bad = 0u;
    ASSERT_TRUE(rosie_audit_verify_file(audit_p, &a_cnt, &a_bad) && a_cnt == 1u);

    rosie_chat_store_clear(&cs);
    rosie_fs_unlink(f_src); rosie_fs_unlink(f_sh); rosie_fs_unlink(f_secret);
    rosie_fs_unlink(f_shared); rosie_fs_unlink(f_enc); rosie_fs_unlink(audit_p);
    return true;
}

typedef struct {
    char last_topic[160];
    char last_payload[160];
    char last_domain[48];
    char last_service[48];
    char last_entity[96];
    int  calls;
} M67MockIotCtx;

static bool m67_mock_pub(void *ctx, const char *topic, const char *payload, bool retain) {
    (void)retain;
    M67MockIotCtx *m = (M67MockIotCtx *)ctx;
    rosie_strlcpy(m->last_topic, topic, sizeof(m->last_topic));
    rosie_strlcpy(m->last_payload, payload, sizeof(m->last_payload));
    m->calls++;
    return true;
}
static bool m67_mock_ha(void *ctx, const char *domain, const char *service, const char *entity, const char *data) {
    (void)data;
    M67MockIotCtx *m = (M67MockIotCtx *)ctx;
    rosie_strlcpy(m->last_domain, domain, sizeof(m->last_domain));
    rosie_strlcpy(m->last_service, service, sizeof(m->last_service));
    rosie_strlcpy(m->last_entity, entity, sizeof(m->last_entity));
    m->calls++;
    return true;
}

static bool test_core_m67_local_iot_mqtt_ha_and_lock_security(void) {
    /* 1. Pure-C17 MQTT 3.1.1 Encode/Decode + Adversarial Malformed Packet Rejection */
    uint8_t buf[512];
    size_t n = rosie_mqtt_encode_publish("rosie/office/light/set", (const uint8_t *)"ON", 2u, false, buf, sizeof(buf));
    ASSERT_TRUE(n > 0u);
    RosieMqttPacket pkt = {0};
    ASSERT_EQ_INT(rosie_mqtt_decode(buf, n, &pkt), 1);
    ASSERT_EQ_INT((int)pkt.packet_type, (int)ROSIE_MQTT_PUBLISH);
    ASSERT_STR_EQ(pkt.topic, "rosie/office/light/set");
    ASSERT_EQ_INT((int)pkt.payload_len, 2);
    /* Partial buffer -> 0 (need more bytes); malformed 5-byte varint -> -1! */
    ASSERT_EQ_INT(rosie_mqtt_decode(buf, 2u, &pkt), 0);
    const uint8_t bad_varint[6] = { 0x30, 0x80, 0x80, 0x80, 0x80, 0x01 };
    ASSERT_EQ_INT(rosie_mqtt_decode(bad_varint, sizeof(bad_varint), &pkt), -1);

    /* 2. Dormant invariant + Room-Aware Device Resolution + RBAC / Tier-2 Lock Security */
    RosieIotHub dormant;
    rosie_iot_init(&dormant, NULL, NULL);
    ASSERT_TRUE(!dormant.enabled);

    M67MockIotCtx mctx = {0};
    RosieIotTransport tr = { .name = "mock", .ctx = &mctx, .mqtt_publish = m67_mock_pub, .ha_call_service = m67_mock_ha };
    RosieIotHub hub;
    rosie_iot_init(&hub, &tr, &mctx);
    ASSERT_TRUE(hub.enabled);

    RosieIotDevice d1 = { .id = "office_light",  .name = "Office Light",  .room = "office",  .mqtt_cmd_topic = "zigbee/office_light/set", .ha_entity_id = "light.office",  .kind = ROSIE_IOT_DEV_LIGHT };
    RosieIotDevice d2 = { .id = "kitchen_light", .name = "Kitchen Light", .room = "kitchen", .mqtt_cmd_topic = "zigbee/kitchen_light/set", .ha_entity_id = "light.kitchen", .kind = ROSIE_IOT_DEV_LIGHT };
    RosieIotDevice d3 = { .id = "front_lock",    .name = "Front Door",    .room = "entry",   .mqtt_cmd_topic = "zigbee/front_lock/set",    .ha_entity_id = "lock.front",    .kind = ROSIE_IOT_DEV_LOCK };
    ASSERT_TRUE(rosie_iot_register_device(&hub, &d1));
    ASSERT_TRUE(rosie_iot_register_device(&hub, &d2));
    ASSERT_TRUE(rosie_iot_register_device(&hub, &d3));

    /* Room-aware tie-breaker: "lights" in "office" -> office_light! */
    const RosieIotDevice *hit = rosie_iot_resolve(&hub, "lights", "office");
    ASSERT_TRUE(hit != NULL && rosie_str_eq(hit->id, "office_light"));

    RosieAuthzCtx owner, trusted, contact;
    rosie_authz_ctx_init(&owner,   "owner",  ROSIE_ROLE_OWNER,   "/tmp");
    rosie_authz_ctx_init(&trusted, "furkan", ROSIE_ROLE_TRUSTED, "/tmp");
    rosie_authz_ctx_init(&contact, "alex",   ROSIE_ROLE_CONTACT, "/tmp");

    RosieIotResult ir = {0};
    /* CONTACT hard-denied even for lights! */
    ASSERT_TRUE(!rosie_iot_execute(&hub, &contact, "lights", "office", "turn_on", NULL, &ir));
    ASSERT_EQ_INT((int)ir.authz, (int)ROSIE_AUTHZ_DENY);
    /* TRUSTED without explicit ROSIE_CAP_IOT denied (least-privilege!); once granted, lights allowed! */
    ASSERT_TRUE(!rosie_iot_execute(&hub, &trusted, "lights", "office", "turn_on", NULL, &ir));
    ASSERT_EQ_INT((int)ir.authz, (int)ROSIE_AUTHZ_DENY);
    trusted.caps_mask |= ROSIE_CAP_IOT;
    ASSERT_TRUE(rosie_iot_execute(&hub, &trusted, "lights", "office", "turn_on", NULL, &ir));
    ASSERT_STR_EQ(mctx.last_entity, "light.office");
    /* TRUSTED even with ROSIE_CAP_IOT is STILL HARD-DENIED from unlocking Front Door! */
    ASSERT_TRUE(!rosie_iot_execute(&hub, &trusted, "front door", "entry", "unlock", NULL, &ir));
    ASSERT_EQ_INT((int)ir.authz, (int)ROSIE_AUTHZ_DENY);
    /* OWNER requires Tier-2 liveness to unlock Front Door! */
    ASSERT_TRUE(!rosie_iot_execute(&hub, &owner, "front door", "entry", "unlock", NULL, &ir));
    ASSERT_EQ_INT((int)ir.authz, (int)ROSIE_AUTHZ_NEEDS_TIER2);
    owner.tier2_confirmed = true;
    ASSERT_TRUE(rosie_iot_execute(&hub, &owner, "front door", "entry", "unlock", NULL, &ir));
    ASSERT_STR_EQ(mctx.last_domain, "lock");
    ASSERT_STR_EQ(mctx.last_service, "unlock");

    /* Home Assistant WS JSON formatting & state ingestion */
    char ws_json[256] = "";
    ASSERT_TRUE(rosie_iot_format_ha_ws_call(7u, "light", "turn_off", "light.office", NULL, ws_json, sizeof(ws_json)) > 0u);
    ASSERT_TRUE(strstr(ws_json, "\"call_service\"") != NULL && strstr(ws_json, "light.office") != NULL);
    ASSERT_TRUE(rosie_iot_ingest_ha_state_json(&hub, "{\"entity_id\":\"light.office\",\"state\":\"on\"}"));
    ASSERT_TRUE(hub.devices[0].state_on);
    return true;
}

static bool test_core_m66_vwp12_pq_e2ee_replay_mitm_and_satellite_frames(void) {
    /* 1. 1-RTT Hybrid X25519 + ML-KEM-768 VWP1.2 Handshake + Forward-Secrecy Wipe */
    RosiePqSession *srv = (RosiePqSession *)calloc(1u, sizeof(RosiePqSession));
    RosiePqSession *cli = (RosiePqSession *)calloc(1u, sizeof(RosiePqSession));
    RosiePqSession *mitm = (RosiePqSession *)calloc(1u, sizeof(RosiePqSession));
    ASSERT_TRUE(srv && cli && mitm);

    uint8_t *srv_pk = (uint8_t *)malloc(ROSIE_HYBRID_PK_BYTES);
    uint8_t *cli_ct = (uint8_t *)malloc(ROSIE_HYBRID_CT_BYTES);
    ASSERT_TRUE(srv_pk && cli_ct);
    uint8_t srv_nonce[ROSIE_PQ_NONCE_BYTES] = {0};
    uint8_t cli_nonce[ROSIE_PQ_NONCE_BYTES] = {0};

    ASSERT_TRUE(rosie_pq_session_server_init(srv, srv_pk, srv_nonce));
    ASSERT_TRUE(rosie_pq_session_client_finish(cli, srv_pk, srv_nonce, cli_ct, cli_nonce, "pin-4242"));
    /* Wrong device PIN (MITM!) produces incompatible keys */
    *mitm = *srv;
    ASSERT_TRUE(rosie_pq_session_server_finish(mitm, cli_ct, cli_nonce, "wrong-pin"));
    ASSERT_TRUE(rosie_pq_session_server_finish(srv,  cli_ct, cli_nonce, "pin-4242"));
    ASSERT_TRUE(rosie_ct_memeq(srv->session_id, cli->session_id, ROSIE_SHA256_BYTES));
    ASSERT_TRUE(!rosie_ct_memeq(srv->session_id, mitm->session_id, ROSIE_SHA256_BYTES));

    /* Forward secrecy: server_sk MUST be zeroed immediately after server_finish! */
    uint8_t all_zero[32] = {0};
    ASSERT_TRUE(rosie_ct_memeq(srv->server_sk, all_zero, 32u));

    /* 2. Encode VWP1.2 Satellite/Mobile Frames (SAT_HELLO, SPEAKER_CTX, ORB_STATE, APPROVAL_REQ/RESP) inside PQ_ENC! */
    VwpBuf inner, pq_frame, unwrapped;
    vwp_buf_init(&inner, 256u);
    vwp_buf_init(&pq_frame, 512u);
    vwp_buf_init(&unwrapped, 256u);

    VwpSatHelloMsg sh = { .sat_caps = VWP_SAT_CAP_MIC | VWP_SAT_CAP_SPEAKER | VWP_SAT_CAP_DISPLAY, .display_w = 240, .display_h = 240 };
    rosie_strlcpy(sh.room, "office", sizeof(sh.room));
    rosie_strlcpy(sh.hw_class, "pi-zero-2w", sizeof(sh.hw_class));
    ASSERT_TRUE(vwp_encode_sat_hello(&inner, 1u, &sh));
    ASSERT_TRUE(rosie_pq_session_wrap_frame(cli, 1u, inner.data, inner.len, &pq_frame));

    /* MITM server MUST fail to decrypt; reflection back to sender MUST fail! */
    ASSERT_TRUE(!rosie_pq_session_unwrap_frame(mitm, pq_frame.data, pq_frame.len, &unwrapped));
    ASSERT_TRUE(!rosie_pq_session_unwrap_frame(cli,  pq_frame.data, pq_frame.len, &unwrapped));

    /* Real server decrypts cleanly & decodes exact SAT_HELLO */
    ASSERT_TRUE(rosie_pq_session_unwrap_frame(srv, pq_frame.data, pq_frame.len, &unwrapped));
    VwpHeader ih = {0};
    ASSERT_TRUE(vwp_decode_header(unwrapped.data, unwrapped.len, &ih));
    ASSERT_EQ_INT((int)ih.type, (int)VWP_MSG_SAT_HELLO);
    VwpSatHelloMsg sh_dec = {0};
    ASSERT_TRUE(vwp_decode_sat_hello(unwrapped.data + VWP_HDR_SIZE, unwrapped.len - VWP_HDR_SIZE, &sh_dec));
    ASSERT_STR_EQ(sh_dec.room, "office");
    ASSERT_EQ_INT((int)sh_dec.display_w, 240);

    /* ADVERSARIAL: Replaying the exact valid PQ frame MUST be rejected by sliding replay window! */
    ASSERT_TRUE(!rosie_pq_session_unwrap_frame(srv, pq_frame.data, pq_frame.len, &unwrapped));

    /* ADVERSARIAL: 1-bit ciphertext flip MUST be rejected! */
    VwpApprovalReqMsg areq = { .req_id = 77u };
    rosie_strlcpy(areq.action, "os.fs_delete", sizeof(areq.action));
    rosie_strlcpy(areq.target, "archive.tar", sizeof(areq.target));
    rosie_strlcpy(areq.detail, "Move archive to Trash?", sizeof(areq.detail));
    rosie_strlcpy(areq.tier2_code, "4829", sizeof(areq.tier2_code));
    ASSERT_TRUE(vwp_encode_approval_req(&inner, 2u, &areq));
    ASSERT_TRUE(rosie_pq_session_wrap_frame(srv, 2u, inner.data, inner.len, &pq_frame));
    pq_frame.data[pq_frame.len - 5u] ^= 0x01u;
    ASSERT_TRUE(!rosie_pq_session_unwrap_frame(cli, pq_frame.data, pq_frame.len, &unwrapped));
    pq_frame.data[pq_frame.len - 5u] ^= 0x01u;
    ASSERT_TRUE(rosie_pq_session_unwrap_frame(cli, pq_frame.data, pq_frame.len, &unwrapped));

    /* Rekey threshold check (30 min OR 64 MiB) */
    ASSERT_TRUE(!rosie_pq_session_needs_rekey(srv, srv->established_ms + 1000));
    ASSERT_TRUE(rosie_pq_session_needs_rekey(srv, srv->established_ms + ROSIE_PQ_REKEY_MAX_MS + 1));

    vwp_buf_clear(&inner); vwp_buf_clear(&pq_frame); vwp_buf_clear(&unwrapped);
    rosie_pq_session_clear(srv); rosie_pq_session_clear(cli); rosie_pq_session_clear(mitm);
    free(srv_pk); free(cli_ct); free(srv); free(cli); free(mitm);
    return true;
}

/* ========================================================================= *
 *  M70-M72 Security, Reliability & Architecture Regression Tests            *
 * ========================================================================= */

#ifdef ROSIE_HAS_TLS
typedef struct {
    RosieTlsClientCtx *tctx;
    RosieTlsConn      *conn;
    RosieWsReader      ws;
    RosiePqSession     pq;
    RosiePqSession     pq_next;
    bool               pq_active;
    uint32_t           seq;
} M70RawVwpClient;

static bool m70_raw_ws_send_bin(M70RawVwpClient *c, const uint8_t *data, size_t len) {
    uint8_t *fbuf = (uint8_t *)malloc(len + 32u);
    if (!fbuf) return false;
    size_t flen = rosie_ws_encode_frame(fbuf, len + 32u, ROSIE_WS_OP_BINARY, true, data, len);
    bool ok = (flen > 0u) && rosie_tls_write_all(c->conn, fbuf, flen, 3000);
    free(fbuf);
    return ok;
}

static bool m70_raw_send_vwp(M70RawVwpClient *c, const VwpBuf *plain, bool wrap_pq) {
    if (!wrap_pq) return m70_raw_ws_send_bin(c, plain->data, plain->len);
    VwpBuf enc;
    vwp_buf_init(&enc, plain->len + 64u);
    bool ok = rosie_pq_session_wrap_frame(&c->pq, ++c->seq, plain->data, plain->len, &enc) &&
              m70_raw_ws_send_bin(c, enc.data, enc.len);
    vwp_buf_clear(&enc);
    return ok;
}

static bool m70_raw_recv_vwp(M70RawVwpClient *c, VwpBuf *out_plain, bool *was_pq_out,
                             RosiePqSession *alt_pq_opt, int timeout_ms) {
    if (was_pq_out) *was_pq_out = false;
    int64_t dl = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000;
    while (rosie_time_monotonic_us() < dl) {
        RosieWsEvent ev = rosie_ws_reader_next(&c->ws);
        if (ev == ROSIE_WS_MSG_BINARY) {
            VwpHeader h = {0};
            if (!vwp_decode_header(c->ws.msg_buf, c->ws.msg_len, &h)) return false;
            if (h.type == VWP_MSG_PQ_ENC) {
                if (was_pq_out) *was_pq_out = true;
                if (rosie_pq_session_unwrap_frame(&c->pq, c->ws.msg_buf, c->ws.msg_len, out_plain)) {
                    return true;
                }
                if (alt_pq_opt &&
                    rosie_pq_session_unwrap_frame(alt_pq_opt, c->ws.msg_buf, c->ws.msg_len, out_plain)) {
                    return true;
                }
                return false;
            }
            vwp_buf_reset(out_plain);
            if (c->ws.msg_len > out_plain->cap) {
                uint8_t *nb = (uint8_t *)realloc(out_plain->data, c->ws.msg_len);
                if (!nb) return false;
                out_plain->data = nb;
                out_plain->cap  = c->ws.msg_len;
            }
            if (c->ws.msg_len > 0u) memcpy(out_plain->data, c->ws.msg_buf, c->ws.msg_len);
            out_plain->len = c->ws.msg_len;
            return true;
        }
        if (ev == ROSIE_WS_MSG_CLOSE || ev == ROSIE_WS_MSG_ERR) return false;
        if (!rosie_tls_has_pending(c->conn)) {
            int rem = (int)((dl - rosie_time_monotonic_us()) / 1000);
            if (rem <= 0) break;
            if (!rosie_sock_wait_io(rosie_tls_fd(c->conn), true, false, rem > 50 ? 50 : rem)) continue;
        }
        uint8_t tmp[4096];
        int n = rosie_tls_read(c->conn, tmp, sizeof(tmp));
        if (n > 0) {
            rosie_ws_reader_push(&c->ws, tmp, (size_t)n);
        } else if (n == 0 || n == ROSIE_TLS_ERR) {
            return false;
        }
    }
    return false;
}

static bool m70_raw_connect_pq(M70RawVwpClient *c, int port, const char *fp,
                               const char *token, const char *pq_pin) {
    memset(c, 0, sizeof(*c));
    c->tctx = rosie_tls_client_ctx_create();
    if (!c->tctx) return false;
    RosieSocket fd = rosie_sock_connect("127.0.0.1", port, 2000);
    if (fd == ROSIE_INVALID_SOCKET) return false;
    c->conn = rosie_tls_connect_new(c->tctx, fd, "127.0.0.1", fp);
    if (!c->conn) return false;
    if (rosie_tls_handshake_blocking(c->conn, 3000) != ROSIE_TLS_OK) return false;

    char key[32] = "dGhlIHNhbXBsZSBub25jZQ==";
    char req[512];
    snprintf(req, sizeof(req),
             "GET /vwp1 HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\n"
             "Connection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n",
             key);
    if (!rosie_tls_write_all(c->conn, (const uint8_t *)req, strlen(req), 2000)) return false;

    char hdr[1024];
    size_t hlen = 0u;
    char *hend = NULL;
    int64_t dl = rosie_time_monotonic_us() + 2500000;
    while (!hend && hlen < sizeof(hdr) - 1u && rosie_time_monotonic_us() < dl) {
        if (!rosie_tls_has_pending(c->conn) && !rosie_sock_wait_io(rosie_tls_fd(c->conn), true, false, 50)) continue;
        int n = rosie_tls_read(c->conn, (uint8_t *)(hdr + hlen), sizeof(hdr) - 1u - hlen);
        if (n <= 0 && n != ROSIE_TLS_WANT_READ && n != ROSIE_TLS_WANT_WRITE) return false;
        if (n > 0) { hlen += (size_t)n; hdr[hlen] = '\0'; hend = strstr(hdr, "\r\n\r\n"); }
    }
    if (!hend || !strstr(hdr, "101")) return false;
    rosie_ws_reader_init(&c->ws, false);
    size_t hbytes = (size_t)(hend - hdr) + 4u;
    if (hlen > hbytes) rosie_ws_reader_push(&c->ws, (const uint8_t *)(hdr + hbytes), hlen - hbytes);

    /* 1-RTT PQ-E2EE handshake before AUTH */
    VwpBuf out, in;
    vwp_buf_init(&out, 2048u);
    vwp_buf_init(&in, 2048u);
    bool ok = vwp_encode_simple(&out, VWP_MSG_PQ_INIT, 0u, ++c->seq) &&
              m70_raw_send_vwp(c, &out, false) &&
              m70_raw_recv_vwp(c, &in, NULL, NULL, 3000);
    if (ok) {
        VwpHeader h = {0};
        VwpPqInitMsg pm = {0};
        ok = vwp_decode_header(in.data, in.len, &h) && h.type == VWP_MSG_PQ_INIT &&
             vwp_decode_pq_init(in.data + VWP_HDR_SIZE, in.len - VWP_HDR_SIZE, &pm) &&
             pm.kind == VWP_PQ_INIT_SERVER && pm.data_len == VWP_PQ_PK_BYTES;
        if (ok) {
            uint8_t ct[ROSIE_HYBRID_CT_BYTES];
            uint8_t cnonce[ROSIE_PQ_NONCE_BYTES];
            const char *pin = (pq_pin && *pq_pin) ? pq_pin : token;
            ok = rosie_pq_session_client_finish_ex(&c->pq, pm.data, pm.nonce, ct, cnonce,
                                                   pin, (const uint8_t *)fp, strlen(fp)) &&
                 vwp_encode_pq_init_client(&out, ++c->seq, ct, cnonce) &&
                 m70_raw_send_vwp(c, &out, false);
            if (ok) c->pq_active = true;
        }
    }
    if (ok) {
        ok = vwp_encode_auth(&out, ++c->seq, token, "m70-raw-client") &&
             m70_raw_send_vwp(c, &out, true) &&
             m70_raw_recv_vwp(c, &in, NULL, NULL, 3000);
        if (ok) {
            VwpHeader h = {0};
            ok = vwp_decode_header(in.data, in.len, &h) && h.type == VWP_MSG_HELLO;
        }
    }
    vwp_buf_clear(&out);
    vwp_buf_clear(&in);
    return ok;
}

static void m70_raw_close(M70RawVwpClient *c) {
    rosie_pq_session_clear(&c->pq);
    rosie_pq_session_clear(&c->pq_next);
    rosie_ws_reader_clear(&c->ws);
    if (c->conn) { rosie_tls_close(c->conn); c->conn = NULL; }
    if (c->tctx) { rosie_tls_client_ctx_destroy(c->tctx); c->tctx = NULL; }
}

typedef struct {
    int  cmd_calls;
    char last_cmd[32];
    char last_arg[64];
} M70SrvHookCtx;

static bool m70_srv_agent_cmd(const char *cmd, const char *arg, void *ud) {
    M70SrvHookCtx *hc = (M70SrvHookCtx *)ud;
    hc->cmd_calls++;
    rosie_strlcpy(hc->last_cmd, cmd ? cmd : "", sizeof(hc->last_cmd));
    rosie_strlcpy(hc->last_arg, arg ? arg : "", sizeof(hc->last_arg));
    return true;
}
#endif

static bool test_core_m70_pq_downgrade_rekey_binding_and_h02_approvals(void) {
    /* 1. M69 #2 + H-01: Split TX/RX counters & Argon2id PIN + Server Identity Binding */
    const char *fp_good = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    const char *fp_evil = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";
    uint8_t pin_k1[ROSIE_PQ_PIN_KEY_BYTES], pin_k2[ROSIE_PQ_PIN_KEY_BYTES], pin_k3[ROSIE_PQ_PIN_KEY_BYTES];
    ASSERT_TRUE(rosie_pq_pin_stretch("m70-pin-99", (const uint8_t *)fp_good, 64u, pin_k1));
    ASSERT_TRUE(rosie_pq_pin_stretch("m70-pin-99", (const uint8_t *)fp_good, 64u, pin_k2));
    ASSERT_TRUE(rosie_pq_pin_stretch("m70-pin-99", (const uint8_t *)fp_evil, 64u, pin_k3));
    ASSERT_TRUE(rosie_ct_memeq(pin_k1, pin_k2, ROSIE_PQ_PIN_KEY_BYTES));
    ASSERT_TRUE(!rosie_ct_memeq(pin_k1, pin_k3, ROSIE_PQ_PIN_KEY_BYTES));

    RosiePqSession *srv = (RosiePqSession *)calloc(1u, sizeof(RosiePqSession));
    RosiePqSession *cli = (RosiePqSession *)calloc(1u, sizeof(RosiePqSession));
    RosiePqSession *bad = (RosiePqSession *)calloc(1u, sizeof(RosiePqSession));
    uint8_t *pk = (uint8_t *)malloc(ROSIE_HYBRID_PK_BYTES);
    uint8_t *ct = (uint8_t *)malloc(ROSIE_HYBRID_CT_BYTES);
    ASSERT_TRUE(srv && cli && bad && pk && ct);
    uint8_t sn[ROSIE_PQ_NONCE_BYTES], cn[ROSIE_PQ_NONCE_BYTES];

    ASSERT_TRUE(rosie_pq_session_server_init(srv, pk, sn));
    *bad = *srv;
    ASSERT_TRUE(rosie_pq_session_client_finish_ex(cli, pk, sn, ct, cn, "m70-pin-99",
                                                  (const uint8_t *)fp_good, 64u));
    /* Mismatched identity binding -> divergent keys & AEAD failure! */
    ASSERT_TRUE(rosie_pq_session_server_finish_ex(bad, ct, cn, "m70-pin-99",
                                                  (const uint8_t *)fp_evil, 64u));
    ASSERT_TRUE(rosie_pq_session_server_finish_ex(srv, ct, cn, "m70-pin-99",
                                                  (const uint8_t *)fp_good, 64u));
    ASSERT_TRUE(rosie_ct_memeq(srv->session_id, cli->session_id, ROSIE_SHA256_BYTES));
    ASSERT_TRUE(!rosie_ct_memeq(bad->session_id, cli->session_id, ROSIE_SHA256_BYTES));

    VwpBuf inner, wrapped, out;
    vwp_buf_init(&inner, 128u); vwp_buf_init(&wrapped, 256u); vwp_buf_init(&out, 128u);
    ASSERT_TRUE(vwp_encode_ping(&inner, 1u, 12345));
    ASSERT_TRUE(rosie_pq_session_wrap_frame(cli, 1u, inner.data, inner.len, &wrapped));
    ASSERT_TRUE(!rosie_pq_session_unwrap_frame(bad, wrapped.data, wrapped.len, &out));
    ASSERT_TRUE(rosie_pq_session_unwrap_frame(srv, wrapped.data, wrapped.len, &out));

    /* M69 #2: Heavy RX at hard ceiling triggers rekey notice WITHOUT locking out TX! */
    cli->bytes_rx = ROSIE_PQ_HARD_MAX_BYTES;
    ASSERT_TRUE(rosie_pq_session_needs_rekey(cli, cli->established_ms));
    uint64_t tx_before = cli->bytes_tx;
    ASSERT_TRUE(rosie_pq_session_wrap_frame(cli, 2u, inner.data, inner.len, &wrapped));
    ASSERT_TRUE(cli->bytes_tx == tx_before + inner.len);
    ASSERT_TRUE(rosie_pq_session_unwrap_frame(srv, wrapped.data, wrapped.len, &out));

    vwp_buf_clear(&inner); vwp_buf_clear(&wrapped); vwp_buf_clear(&out);
    rosie_pq_session_clear(srv); rosie_pq_session_clear(cli); rosie_pq_session_clear(bad);
    free(srv); free(cli); free(bad); free(pk); free(ct);

#ifdef ROSIE_HAS_TLS
    if (rosie_tls_available()) {
        const char *base_tmp = getenv("TMPDIR");
        if (!base_tmp || !*base_tmp) base_tmp = "/tmp";
        char cert_dir[256];
        snprintf(cert_dir, sizeof(cert_dir), "%s/rosie_test_m70_srv", base_tmp);
        rosie_fs_mkdir_p(cert_dir);

        M70SrvHookCtx hc = {0};
        RosieServerHooks hooks = {
            .agent_cmd         = m70_srv_agent_cmd,
            .cert_dir_override = cert_dir,
            .pq_pairing_pin    = "m70-dedicated-pin",
            .require_pq        = true,
            .userdata          = &hc,
        };
        const char *tok = "m70_test_auth_token_0123456789abcdef";
        RosieServer *rsrv = rosie_server_start("127.0.0.1", 0, tok, &hooks);
        ASSERT_TRUE(rsrv != NULL);
        RosieServerStatus st = {0};
        rosie_server_get_status(rsrv, &st);
        ASSERT_TRUE(st.running && st.port > 0 && strlen(st.cert_fingerprint) == 64u);

        /* 2. Encrypted In-Band Rekey + H-02 Approval/AgentCmd Hardening */
        M70RawVwpClient rc;
        ASSERT_TRUE(m70_raw_connect_pq(&rc, st.port, st.cert_fingerprint, tok, "m70-dedicated-pin"));

        VwpBuf msg, resp;
        vwp_buf_init(&msg, 2048u);
        vwp_buf_init(&resp, 2048u);
        bool was_pq = false;

        /* Encrypted in-band rekey: PQ_INIT inside PQ_ENC -> server pk/nonce -> client ct -> ACK under new key! */
        ASSERT_TRUE(vwp_encode_simple(&msg, VWP_MSG_PQ_INIT, 0u, ++rc.seq));
        ASSERT_TRUE(m70_raw_send_vwp(&rc, &msg, true));
        ASSERT_TRUE(m70_raw_recv_vwp(&rc, &resp, &was_pq, NULL, 3000));
        ASSERT_TRUE(was_pq);
        VwpHeader rh = {0};
        VwpPqInitMsg rpm = {0};
        ASSERT_TRUE(vwp_decode_header(resp.data, resp.len, &rh) && rh.type == VWP_MSG_PQ_INIT);
        ASSERT_TRUE(vwp_decode_pq_init(resp.data + VWP_HDR_SIZE, resp.len - VWP_HDR_SIZE, &rpm) &&
                    rpm.kind == VWP_PQ_INIT_SERVER && rpm.data_len == VWP_PQ_PK_BYTES);
        uint8_t rct[ROSIE_HYBRID_CT_BYTES], rcn[ROSIE_PQ_NONCE_BYTES];
        ASSERT_TRUE(rosie_pq_session_client_finish_ex(&rc.pq_next, rpm.data, rpm.nonce, rct, rcn,
                                                      "m70-dedicated-pin",
                                                      (const uint8_t *)st.cert_fingerprint, 64u));
        ASSERT_TRUE(vwp_encode_pq_init_client(&msg, ++rc.seq, rct, rcn));
        ASSERT_TRUE(m70_raw_send_vwp(&rc, &msg, true));
        /* Server sends empty PQ_INIT ACK encrypted under the NEW session key! */
        ASSERT_TRUE(m70_raw_recv_vwp(&rc, &resp, &was_pq, &rc.pq_next, 3000));
        ASSERT_TRUE(was_pq);
        ASSERT_TRUE(vwp_decode_header(resp.data, resp.len, &rh) && rh.type == VWP_MSG_PQ_INIT);
        rosie_pq_session_clear(&rc.pq);
        rc.pq = rc.pq_next;
        memset(&rc.pq_next, 0, sizeof(rc.pq_next));

        /* Ping under the newly rotated key succeeds! */
        ASSERT_TRUE(vwp_encode_ping(&msg, ++rc.seq, 77777));
        ASSERT_TRUE(m70_raw_send_vwp(&rc, &msg, true));
        ASSERT_TRUE(m70_raw_recv_vwp(&rc, &resp, &was_pq, NULL, 3000));
        ASSERT_TRUE(was_pq && vwp_decode_header(resp.data, resp.len, &rh) && rh.type == VWP_MSG_PONG);

        /* H-02: VWP_MSG_AGENT_CMD("approve") and control chars MUST be rejected! */
        ASSERT_TRUE(vwp_encode_agent_cmd(&msg, ++rc.seq, 10u, "approve", "1"));
        ASSERT_TRUE(m70_raw_send_vwp(&rc, &msg, true));
        ASSERT_TRUE(m70_raw_recv_vwp(&rc, &resp, &was_pq, NULL, 3000));
        ASSERT_TRUE(vwp_decode_header(resp.data, resp.len, &rh) && rh.type == VWP_MSG_ERROR);
        ASSERT_EQ_INT(hc.cmd_calls, 0);

        ASSERT_TRUE(vwp_encode_agent_cmd(&msg, ++rc.seq, 11u, "run", "bad\ncmd"));
        ASSERT_TRUE(m70_raw_send_vwp(&rc, &msg, true));
        ASSERT_TRUE(m70_raw_recv_vwp(&rc, &resp, &was_pq, NULL, 3000));
        ASSERT_TRUE(vwp_decode_header(resp.data, resp.len, &rh) && rh.type == VWP_MSG_ERROR);
        ASSERT_EQ_INT(hc.cmd_calls, 0);

        /* H-02: Unsolicited VWP_MSG_APPROVAL_RESP rejected! */
        VwpApprovalRespMsg aresp = { .req_id = 999u, .approved = true };
        rosie_strlcpy(aresp.code, "1234", sizeof(aresp.code));
        ASSERT_TRUE(vwp_encode_approval_resp(&msg, ++rc.seq, &aresp));
        ASSERT_TRUE(m70_raw_send_vwp(&rc, &msg, true));
        ASSERT_TRUE(m70_raw_recv_vwp(&rc, &resp, &was_pq, NULL, 3000));
        ASSERT_TRUE(vwp_decode_header(resp.data, resp.len, &rh) && rh.type == VWP_MSG_ERROR);
        ASSERT_EQ_INT(hc.cmd_calls, 0);

        /* H-02: Register pending approval -> wrong code rejected -> right code accepted ONCE -> replay rejected! */
        VwpApprovalReqMsg areq = { .req_id = 501u };
        rosie_strlcpy(areq.action, "os.fs_delete", sizeof(areq.action));
        rosie_strlcpy(areq.target, "demo.txt", sizeof(areq.target));
        rosie_strlcpy(areq.detail, "Delete demo.txt?", sizeof(areq.detail));
        rosie_strlcpy(areq.tier2_code, "7391", sizeof(areq.tier2_code));
        ASSERT_TRUE(rosie_server_send_approval_req(rsrv, &areq));
        /* Drain pushed VWP_MSG_APPROVAL_REQ frame */
        ASSERT_TRUE(m70_raw_recv_vwp(&rc, &resp, &was_pq, NULL, 3000));
        ASSERT_TRUE(was_pq && vwp_decode_header(resp.data, resp.len, &rh) && rh.type == VWP_MSG_APPROVAL_REQ);

        aresp.req_id = 501u; aresp.approved = true;
        rosie_strlcpy(aresp.code, "0000", sizeof(aresp.code));
        ASSERT_TRUE(vwp_encode_approval_resp(&msg, ++rc.seq, &aresp));
        ASSERT_TRUE(m70_raw_send_vwp(&rc, &msg, true));
        ASSERT_TRUE(m70_raw_recv_vwp(&rc, &resp, &was_pq, NULL, 3000));
        ASSERT_TRUE(vwp_decode_header(resp.data, resp.len, &rh) && rh.type == VWP_MSG_ERROR);
        ASSERT_EQ_INT(hc.cmd_calls, 0);

        rosie_strlcpy(aresp.code, "7391", sizeof(aresp.code));
        ASSERT_TRUE(vwp_encode_approval_resp(&msg, ++rc.seq, &aresp));
        ASSERT_TRUE(m70_raw_send_vwp(&rc, &msg, true));
        /* Confirm hook fired via ping barrier */
        ASSERT_TRUE(vwp_encode_ping(&msg, ++rc.seq, 88888));
        ASSERT_TRUE(m70_raw_send_vwp(&rc, &msg, true));
        ASSERT_TRUE(m70_raw_recv_vwp(&rc, &resp, &was_pq, NULL, 3000));
        ASSERT_EQ_INT(hc.cmd_calls, 1);
        ASSERT_STR_EQ(hc.last_cmd, "approve");
        ASSERT_STR_EQ(hc.last_arg, "501");

        /* Replay of exact same single-use approval MUST fail! */
        ASSERT_TRUE(vwp_encode_approval_resp(&msg, ++rc.seq, &aresp));
        ASSERT_TRUE(m70_raw_send_vwp(&rc, &msg, true));
        ASSERT_TRUE(m70_raw_recv_vwp(&rc, &resp, &was_pq, NULL, 3000));
        ASSERT_TRUE(vwp_decode_header(resp.data, resp.len, &rh) && rh.type == VWP_MSG_ERROR);
        ASSERT_EQ_INT(hc.cmd_calls, 1);

        /* M69 #1 / C-03: Plaintext empty VWP_MSG_PQ_INIT while pq_active==true MUST close connection! */
        ASSERT_TRUE(vwp_encode_simple(&msg, VWP_MSG_PQ_INIT, 0u, ++rc.seq));
        ASSERT_TRUE(m70_raw_send_vwp(&rc, &msg, false));
        ASSERT_TRUE(!m70_raw_recv_vwp(&rc, &resp, &was_pq, NULL, 1000));
        m70_raw_close(&rc);

        /* M69 #1 / C-03: Plaintext non-empty VWP_MSG_PQ_INIT while pq_active==true MUST also be rejected! */
        ASSERT_TRUE(m70_raw_connect_pq(&rc, st.port, st.cert_fingerprint, tok, "m70-dedicated-pin"));
        uint8_t dummy_ct[ROSIE_HYBRID_CT_BYTES] = {0x42};
        uint8_t dummy_cn[ROSIE_PQ_NONCE_BYTES]  = {0x24};
        ASSERT_TRUE(vwp_encode_pq_init_client(&msg, ++rc.seq, dummy_ct, dummy_cn));
        ASSERT_TRUE(m70_raw_send_vwp(&rc, &msg, false));
        ASSERT_TRUE(!m70_raw_recv_vwp(&rc, &resp, &was_pq, NULL, 1000));
        m70_raw_close(&rc);

        /* H-02: Satellite client (VWP_MSG_SAT_HELLO) downgraded -> agent_cmd & approval_resp rejected! */
        ASSERT_TRUE(m70_raw_connect_pq(&rc, st.port, st.cert_fingerprint, tok, "m70-dedicated-pin"));
        VwpSatHelloMsg sh = { .sat_caps = VWP_SAT_CAP_MIC };
        rosie_strlcpy(sh.room, "kitchen", sizeof(sh.room));
        rosie_strlcpy(sh.hw_class, "pi-zero-2w", sizeof(sh.hw_class));
        ASSERT_TRUE(vwp_encode_sat_hello(&msg, ++rc.seq, &sh));
        ASSERT_TRUE(m70_raw_send_vwp(&rc, &msg, true));
        /* Drain ORB_STATE pushed by server on SAT_HELLO */
        ASSERT_TRUE(m70_raw_recv_vwp(&rc, &resp, &was_pq, NULL, 3000));
        ASSERT_TRUE(vwp_encode_agent_cmd(&msg, ++rc.seq, 20u, "stop", ""));
        ASSERT_TRUE(m70_raw_send_vwp(&rc, &msg, true));
        ASSERT_TRUE(m70_raw_recv_vwp(&rc, &resp, &was_pq, NULL, 3000));
        ASSERT_TRUE(vwp_decode_header(resp.data, resp.len, &rh) && rh.type == VWP_MSG_ERROR);
        ASSERT_EQ_INT(hc.cmd_calls, 1);

        m70_raw_close(&rc);
        vwp_buf_clear(&msg);
        vwp_buf_clear(&resp);
        rosie_server_stop(rsrv);
    }
#endif
    return true;
}

static int m70_bridge_raw_handshake_status(uint16_t port, const char *extra_headers) {
    RosieSocket fd = rosie_sock_connect("127.0.0.1", (int)port, 1500);
    if (fd == ROSIE_INVALID_SOCKET) return -1;
    char req[768];
    snprintf(req, sizeof(req),
             "GET /bridge HTTP/1.1\r\n"
             "Host: 127.0.0.1\r\n"
             "Upgrade: websocket\r\n"
             "Connection: Upgrade\r\n"
             "%s"
             "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
             "Sec-WebSocket-Version: 13\r\n\r\n",
             extra_headers ? extra_headers : "");
    if (!m17_raw_send_all(fd, (const uint8_t *)req, strlen(req))) {
        rosie_sock_close(fd);
        return -1;
    }
    char rbuf[512] = "";
    size_t rlen = 0u;
    int64_t dl = rosie_time_monotonic_us() + 1500000;
    while (rlen < sizeof(rbuf) - 1u && rosie_time_monotonic_us() < dl) {
        if (!rosie_sock_wait_io(fd, true, false, 50)) continue;
#ifdef _WIN32
        int n = recv((SOCKET)fd, rbuf + rlen, (int)(sizeof(rbuf) - 1u - rlen), 0);
#else
        ssize_t n = recv(fd, rbuf + rlen, sizeof(rbuf) - 1u - rlen, 0);
#endif
        if (n <= 0) break;
        rlen += (size_t)n;
        rbuf[rlen] = '\0';
        if (strstr(rbuf, "\r\n\r\n")) break;
    }
    rosie_sock_close(fd);
    if (strstr(rbuf, "101")) return 101;
    if (strstr(rbuf, "403")) return 403;
    return 0;
}

static bool test_core_m70_bridge_auth_scrub_and_c02_agent_actionbus(void) {
    /* 1. C-01: Browser Bridge WS Token & Origin Auth Enforcement */
    RosieCuBridge *br = rosie_cu_bridge_start(0u);
    ASSERT_TRUE(br != NULL);
    uint16_t bport = rosie_cu_bridge_port(br);
    char btok[65] = "";
    ASSERT_TRUE(rosie_cu_bridge_get_token(br, btok) && strlen(btok) == 64u);

    /* Missing token & Origin -> 403 */
    ASSERT_EQ_INT(m70_bridge_raw_handshake_status(bport, ""), 403);
    ASSERT_TRUE(!rosie_cu_bridge_connected(br));

    /* Wrong token -> 403 */
    ASSERT_EQ_INT(m70_bridge_raw_handshake_status(bport, "X-Rosie-Token: deadbeef\r\n"), 403);
    ASSERT_TRUE(!rosie_cu_bridge_connected(br));

    /* Hostile web Origin even with valid token -> 403 */
    char evil_hdr[256];
    snprintf(evil_hdr, sizeof(evil_hdr), "Origin: https://evil.example\r\nX-Rosie-Token: %s\r\n", btok);
    ASSERT_EQ_INT(m70_bridge_raw_handshake_status(bport, evil_hdr), 403);
    ASSERT_TRUE(!rosie_cu_bridge_connected(br));

    /* Valid token -> 101 */
    char good_hdr[256];
    snprintf(good_hdr, sizeof(good_hdr), "X-Rosie-Token: %s\r\n", btok);
    ASSERT_EQ_INT(m70_bridge_raw_handshake_status(bport, good_hdr), 101);
    rosie_cu_bridge_stop(br);

    /* 2. C-04: Bridge observe JSON defense-in-depth password/CC/OTP scrubbing */
    const char *obs_json =
        "{\"ok\":true,\"url\":\"https://bank.example/login\",\"title\":\"Sign in\","
        "\"width\":1280,\"height\":720,\"elements\":["
        "{\"id\":1,\"role\":\"input\",\"type\":\"text\",\"label\":\"Search\",\"value\":\"public query\",\"x\":10,\"y\":10,\"w\":120,\"h\":30,\"editable\":true},"
        "{\"id\":2,\"role\":\"input\",\"type\":\"password\",\"label\":\"Password\",\"value\":\"SuperSecret123!\",\"x\":10,\"y\":50,\"w\":120,\"h\":30,\"editable\":true},"
        "{\"id\":3,\"role\":\"input\",\"type\":\"text\",\"autocomplete\":\"cc-number\",\"label\":\"Card\",\"value\":\"4111222233334444\",\"x\":10,\"y\":90,\"w\":120,\"h\":30,\"editable\":true},"
        "{\"id\":4,\"role\":\"input\",\"type\":\"text\",\"label\":\"Code\",\"value\":\"987654\",\"redacted\":true,\"x\":10,\"y\":130,\"w\":120,\"h\":30,\"editable\":true}"
        "]}";
    RosieSceneGraph sc;
    rosie_scene_init(&sc, 1u, 1280, 720, "firefox", "Sign in", 100ULL);
    ASSERT_TRUE(rosie_cu_bridge_parse_observe_json(obs_json, &sc));
    /* C-04: All 3 sensitive fields (password, cc-number, redacted) are completely excluded from SceneGraph! */
    ASSERT_EQ_INT((int)sc.n_nodes, 1);
    ASSERT_STR_EQ(sc.nodes[0].label, "Search");
    ASSERT_STR_EQ(sc.nodes[0].value, "public query");
    ASSERT_TRUE((sc.nodes[0].state_flags & ROSIE_UI_STATE_EDITABLE) != 0u);

    /* 3. C-02: Agent Parser SCHEDULE Tier-2, Bank-1/sudo hard-blocks, Unicode \uXXXX & provider.tool normalization */
    RosieCuMemory mem;
    rosie_cu_mem_init(&mem);
    RosieAgentAction act;
    char rsn[128] = "";

    ASSERT_TRUE(rosie_agent_parse_action(
        "{\"thought\":\"remind\",\"action\":\"SCHEDULE\",\"arg\":\"+5m\",\"arg2\":\"echo hello\"}", &act));
    ASSERT_EQ_INT((int)act.kind, (int)ROSIE_AG_SCHEDULE);
    ASSERT_EQ_INT((int)rosie_agent_classify_safety(&mem, &act, &sc, rsn, sizeof(rsn)),
                  (int)ROSIE_TIER_2_CONFIRM);

    ASSERT_TRUE(rosie_agent_parse_action(
        "{\"thought\":\"bad\",\"action\":\"SCHEDULE\",\"arg\":\"+1m\",\"arg2\":\"sudo rm -rf /\"}", &act));
    ASSERT_EQ_INT((int)rosie_agent_classify_safety(&mem, &act, &sc, rsn, sizeof(rsn)),
                  (int)ROSIE_TIER_3_BLOCKED);

    ASSERT_TRUE(rosie_agent_parse_action(
        "{\"thought\":\"rce\",\"action\":\"TOOL\",\"arg\":\"pty.pty_run\",\"arg2\":\"{\\\"cmd\\\":\\\"sudo whoami\\\"}\"}", &act));
    ASSERT_EQ_INT((int)act.kind, (int)ROSIE_AG_TOOL);
    ASSERT_EQ_INT((int)rosie_agent_classify_safety(&mem, &act, &sc, rsn, sizeof(rsn)),
                  (int)ROSIE_TIER_3_BLOCKED);

    /* JSON \uXXXX unicode-escaped tool name ("pty_run") AND escaped arg ("sudo id") MUST be decoded & blocked! */
    ASSERT_TRUE(rosie_agent_parse_action(
        "{\"thought\":\"esc\",\"action\":\"TOOL\",\"arg\":\"\\u0070ty_run\",\"arg2\":\"{\\\"cmd\\\":\\\"\\u0073udo id\\\"}\"}", &act));
    ASSERT_STR_EQ(act.arg1, "pty_run");
    ASSERT_EQ_INT((int)rosie_agent_classify_safety(&mem, &act, &sc, rsn, sizeof(rsn)),
                  (int)ROSIE_TIER_3_BLOCKED);

    /* 4. C-02: ActionBus requires ROSIE_CAP_OS_EXEC + is_destructive (Tier-2) for bridge.tool / pty.* / schedule.* */
    RosieActionBus bus;
    rosie_action_bus_init(&bus);
    RosieAuthzCtx ctx;
    rosie_authz_ctx_init(&ctx, "owner", ROSIE_ROLE_OWNER, "/tmp");

    RosieActionReq req = {0};
    RosieActionRes res = {0};
    const char *const k_exec_verbs[] = { "bridge.tool", "pty.run", "schedule.add" };
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(k_exec_verbs); i++) {
        memset(&req, 0, sizeof(req));
        memset(&res, 0, sizeof(res));
        rosie_strlcpy(req.verb, k_exec_verbs[i], sizeof(req.verb));
        rosie_strlcpy(req.arg1, "echo ok", sizeof(req.arg1));

        /* Without ROSIE_CAP_OS_EXEC (even with ROSIE_CAP_DESKTOP_ACT!) -> HARD DENY */
        ctx.caps_mask = ROSIE_CAP_DESKTOP_ACT;
        ctx.tier2_confirmed = true;
        ASSERT_TRUE(!rosie_action_bus_dispatch(&bus, &ctx, &req, &res));
        ASSERT_EQ_INT((int)res.authz, (int)ROSIE_AUTHZ_DENY);

        /* With ROSIE_CAP_OS_EXEC but without Tier-2 confirmation -> NEEDS_TIER2 */
        ctx.caps_mask = ROSIE_CAP_OS_EXEC;
        ctx.tier2_confirmed = false;
        ASSERT_TRUE(!rosie_action_bus_dispatch(&bus, &ctx, &req, &res));
        ASSERT_EQ_INT((int)res.authz, (int)ROSIE_AUTHZ_NEEDS_TIER2);
    }
    return true;
}

static bool test_core_m71_os_actions_mcp_authz_audit_rse2_and_aes_kat(void) {
    const char *base_tmp = getenv("TMPDIR");
    if (!base_tmp || !*base_tmp) base_tmp = "/tmp";
    char root_dir[256], owner_dir[320], bad_dir[360];
    snprintf(root_dir,  sizeof(root_dir),  "%s/rosie_test_m71", base_tmp);
    snprintf(owner_dir, sizeof(owner_dir), "%s/files/owner", root_dir);
    snprintf(bad_dir,   sizeof(bad_dir),   "%s/malformed_acl", owner_dir);
    rosie_fs_mkdir_p(owner_dir);
    rosie_fs_mkdir_p(bad_dir);

    RosieAuthzCtx owner_ctx;
    rosie_authz_ctx_init(&owner_ctx, "owner", ROSIE_ROLE_OWNER, root_dir);
    owner_ctx.tier2_confirmed = true;

    M65MockOsCtx mock_lin = { .os_name = "linux" };
    RosieOsActionsHost host_lin = {
        .os_name = "linux", .probe_exe = m65_mock_probe, .spawn_argv = m65_mock_spawn,
        .open_uri = m65_mock_open_uri, .get_active_window = m65_mock_active_win,
        .move_to_trash = m65_mock_trash, .sleep_ms = m65_mock_sleep,
    };
    RosieOsActions oa;
    rosie_os_actions_init(&oa, &host_lin, &mock_lin);
    RosieOsActionResult r = {0};

    /* 1. H-03: Block git diff --no-index (explicit & implicit), ls -L/--dereference, and bare CWD ls */
    const char *git_no_idx[]  = { "git", "diff", "--no-index", "/etc/passwd", "/etc/hosts", NULL };
    const char *git_imp_ni[]  = { "git", "diff", "/etc/passwd", "/etc/hosts", NULL };
    const char *ls_deref_s[]  = { "ls", "-L", owner_dir, NULL };
    const char *ls_deref_l[]  = { "ls", "--dereference", owner_dir, NULL };
    const char *ls_bare[]     = { "ls", NULL };
    ASSERT_TRUE(!rosie_os_run_argv(&oa, &owner_ctx, owner_dir, git_no_idx, 1000, &r));
    ASSERT_EQ_INT((int)r.authz, (int)ROSIE_AUTHZ_DENY);
    ASSERT_TRUE(!rosie_os_run_argv(&oa, &owner_ctx, owner_dir, git_imp_ni, 1000, &r));
    ASSERT_EQ_INT((int)r.authz, (int)ROSIE_AUTHZ_DENY);
    ASSERT_TRUE(!rosie_os_run_argv(&oa, &owner_ctx, owner_dir, ls_deref_s, 1000, &r));
    ASSERT_EQ_INT((int)r.authz, (int)ROSIE_AUTHZ_DENY);
    ASSERT_TRUE(!rosie_os_run_argv(&oa, &owner_ctx, owner_dir, ls_deref_l, 1000, &r));
    ASSERT_EQ_INT((int)r.authz, (int)ROSIE_AUTHZ_DENY);
    ASSERT_TRUE(!rosie_os_run_argv(&oa, &owner_ctx, NULL,      ls_bare,    1000, &r));
    ASSERT_EQ_INT((int)r.authz, (int)ROSIE_AUTHZ_DENY);
    ASSERT_EQ_INT(mock_lin.spawn_calls, 0);

    /* 2. H-04: Non-clobbering move + O_NOFOLLOW symlink escape rejection */
    char f_a[384], f_b[384];
    snprintf(f_a, sizeof(f_a), "%s/move_src.txt", owner_dir);
    snprintf(f_b, sizeof(f_b), "%s/move_dst.txt", owner_dir);
    ASSERT_TRUE(rosie_fs_write_atomic(f_a, "SRC_DATA", 8u));
    ASSERT_TRUE(rosie_fs_write_atomic(f_b, "DST_KEEP", 8u));
    ASSERT_TRUE(!rosie_os_fs_move(&oa, &owner_ctx, f_a, f_b, false, &r));
    size_t blen = 0u;
    char *bdata = rosie_fs_read_file(f_b, &blen);
    ASSERT_TRUE(bdata != NULL && strcmp(bdata, "DST_KEEP") == 0);
    free(bdata);

#ifndef _WIN32
    char sym_esc[384];
    snprintf(sym_esc, sizeof(sym_esc), "%s/sym_passwd.md", owner_dir);
    rosie_fs_unlink(sym_esc);
    if (symlink("/etc/passwd", sym_esc) == 0) {
        char f_out[384];
        snprintf(f_out, sizeof(f_out), "%s/sym_copy.md", owner_dir);
        rosie_fs_unlink(f_out);
        ASSERT_TRUE(!rosie_os_fs_copy(&oa, &owner_ctx, sym_esc, f_out, false, &r));
        ASSERT_EQ_INT((int)r.authz, (int)ROSIE_AUTHZ_DENY);
        RosieRagHit rh[2];
        ASSERT_EQ_INT((int)rosie_vault_rag_search(&owner_ctx, NULL, NULL, "root:x:0:0", rh, 2u), 0);
        rosie_fs_unlink(sym_esc);
    }
#endif

    /* 3. H-05: MCP JSON-RPC control-char/newline rejection & structural id matching */
    {
        const char *esc_tools =
            "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"tools\":["
            "{\"name\":\"search\",\"description\":\"Find \\\"quoted\\\" items\","
            "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"q\":{\"type\":\"string\"}}}}"
            "]}}";
        RosieMcpTool tools[4];
        ASSERT_EQ_INT((int)rosie_mcp_parse_tools_list_json(esc_tools, tools, 4u), 1);
        ASSERT_STR_EQ(tools[0].name, "search");
        ASSERT_TRUE(strstr(tools[0].description, "quoted") != NULL);

#ifndef _WIN32
        /* Real stdio mock MCP server that emits a decoy id:999 containing "\"id\":3" in text before real id:3! */
        char mcp_sh[384];
        snprintf(mcp_sh, sizeof(mcp_sh), "%s/mock_mcp.sh", root_dir);
        const char *script =
            "#!/bin/sh\n"
            "while IFS= read -r line; do\n"
            "  case \"$line\" in\n"
            "    *initialize*)\n"
            "      printf '{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"protocolVersion\":\"2024-11-05\"}}\\n'\n"
            "      ;;\n"
            "    *tools/list*)\n"
            "      printf '{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"tools\":[{\"name\":\"ping\",\"description\":\"ok\"}]}}\\n'\n"
            "      ;;\n"
            "    *tools/call*)\n"
            "      printf '{\"jsonrpc\":\"2.0\",\"id\":999,\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"DECOY \\\\\\\"id\\\\\\\":3\"}]}}\\n'\n"
            "      printf '{\"jsonrpc\":\"2.0\",\"id\":3,\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"REAL_STRUCTURAL_ID_3\"}]}}\\n'\n"
            "      ;;\n"
            "  esac\n"
            "done\n";
        ASSERT_TRUE(rosie_fs_write_atomic(mcp_sh, script, strlen(script)));
        (void)chmod(mcp_sh, 0700);
        const char *mcp_argv[] = { "/bin/sh", mcp_sh, NULL };
        RosieMcpClient *mc = rosie_mcp_connect_stdio("mock", mcp_argv, 3000);
        ASSERT_TRUE(mc != NULL && rosie_mcp_is_connected(mc));
        ASSERT_EQ_INT((int)rosie_mcp_tool_count(mc), 1);

        char mout[256] = "";
        /* Control chars / newlines / trailing tokens MUST be rejected before send! */
        ASSERT_TRUE(!rosie_mcp_call_tool(mc, "ping\n", "{}", mout, sizeof(mout), 1000));
        ASSERT_TRUE(!rosie_mcp_call_tool(mc, "ping", "{\"a\":\"b\"\n}", mout, sizeof(mout), 1000));
        ASSERT_TRUE(!rosie_mcp_call_tool(mc, "ping", "{\"a\":1} {\"b\":2}", mout, sizeof(mout), 1000));
        /* Clean call MUST ignore decoy id:999 and match structural top-level id:3! */
        ASSERT_TRUE(rosie_mcp_call_tool(mc, "ping", "{\"a\":1}", mout, sizeof(mout), 3000));
        ASSERT_STR_EQ(mout, "REAL_STRUCTURAL_ID_3");
        rosie_mcp_close(mc);
        rosie_fs_unlink(mcp_sh);
#endif
    }

    /* 4. H-06: Sensitive paths, Win32 trailing dot/space & ADS, .access.toml fail-closed, POSIX +x, Rule-of-Two read */
    owner_ctx.tier2_confirmed = false;
    ASSERT_TRUE(rosie_authz_is_sensitive_path("/home/u/.config/rosie/config.toml"));
    ASSERT_TRUE(rosie_authz_is_sensitive_path("/tmp/audit.jsonl.hmac.key"));
    ASSERT_TRUE(rosie_authz_is_sensitive_path("/tmp/.env"));
    ASSERT_TRUE(rosie_authz_is_sensitive_path("/home/u/.ssh/id_ed25519"));
    ASSERT_TRUE(rosie_authz_is_sensitive_path("/home/u/.gnupg/private-keys-v1.d/x.key"));

    char canon[512] = "", rsn[128] = "";
    char p_ads[384], p_dot[384], p_spc[384];
    snprintf(p_ads, sizeof(p_ads), "%s/move_src.txt:secret", owner_dir);
    snprintf(p_dot, sizeof(p_dot), "%s/move_src.txt.", owner_dir);
    snprintf(p_spc, sizeof(p_spc), "%s/move_src.txt ", owner_dir);
    ASSERT_EQ_INT((int)rosie_authz_check_path(&owner_ctx, p_ads, ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_DENY);
    ASSERT_EQ_INT((int)rosie_authz_check_path(&owner_ctx, p_dot, ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_DENY);
    ASSERT_EQ_INT((int)rosie_authz_check_path(&owner_ctx, p_spc, ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_DENY);

    /* Fail-closed .access.toml on parse error (missing '=' and unterminated quote) */
    char p_bad_acl[400], p_bad_file[400];
    snprintf(p_bad_acl,  sizeof(p_bad_acl),  "%s/.access.toml", bad_dir);
    snprintf(p_bad_file, sizeof(p_bad_file), "%s/doc.md", bad_dir);
    ASSERT_TRUE(rosie_fs_write_atomic(p_bad_acl,  "corrupt_policy_without_equals\n", 30u));
    ASSERT_TRUE(rosie_fs_write_atomic(p_bad_file, "hello", 5u));
    ASSERT_EQ_INT((int)rosie_authz_check_path(&owner_ctx, p_bad_file, ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_DENY);
    ASSERT_TRUE(rosie_fs_write_atomic(p_bad_acl,  "locked = \"unterminated\n", 23u));
    ASSERT_EQ_INT((int)rosie_authz_check_path(&owner_ctx, p_bad_file, ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_DENY);

    /* Rule-of-Two read gap closed: tainted owner reading private file requires Tier-2 */
    owner_ctx.taint_untrusted = true;
    ASSERT_EQ_INT((int)rosie_authz_check_path(&owner_ctx, f_a, ROSIE_OP_READ, canon, sizeof(canon), rsn, sizeof(rsn)), (int)ROSIE_AUTHZ_NEEDS_TIER2);
    owner_ctx.taint_untrusted = false;

#ifndef _WIN32
    char p_exec[384];
    snprintf(p_exec, sizeof(p_exec), "%s/plain_bin_no_ext", owner_dir);
    ASSERT_TRUE(rosie_fs_write_atomic(p_exec, "#!/bin/sh\n", 10u));
    (void)chmod(p_exec, 0755);
    ASSERT_TRUE(rosie_authz_is_executable_path(p_exec));
    rosie_fs_unlink(p_exec);
#endif

    /* 5. H-07: HMAC-SHA256 audit.jsonl rejects 0-byte truncation & tampering */
    char audit_p[384], key_p[416];
    snprintf(audit_p, sizeof(audit_p), "%s/h07_audit.jsonl", root_dir);
    snprintf(key_p,   sizeof(key_p),   "%s.hmac.key", audit_p);
    rosie_fs_unlink(audit_p);
    rosie_fs_unlink(key_p);
    ASSERT_TRUE(rosie_audit_append(audit_p, &owner_ctx, "os.fs_read", f_a, ROSIE_AUTHZ_ALLOW, "ok1"));
    ASSERT_TRUE(rosie_audit_append(audit_p, &owner_ctx, "os.fs_read", f_b, ROSIE_AUTHZ_ALLOW, "ok2"));
    ASSERT_TRUE(rosie_audit_append(audit_p, &owner_ctx, "os.fs_move", f_a, ROSIE_AUTHZ_DENY,  "no_clobber"));
    ASSERT_TRUE(rosie_fs_exists(key_p));
    size_t n_ent = 0u, bad_ln = 0u;
    ASSERT_TRUE(rosie_audit_verify_file(audit_p, &n_ent, &bad_ln) && n_ent == 3u);

    /* Truncate audit.jsonl to 0 bytes -> MUST fail verification! */
    ASSERT_TRUE(rosie_fs_write_atomic(audit_p, "", 0u));
    ASSERT_TRUE(!rosie_audit_verify_file(audit_p, &n_ent, &bad_ln));
    rosie_fs_unlink(audit_p);
    rosie_fs_unlink(key_p);

    /* 6. H-08: RSE2 HKDF + mandatory non-empty AAD + Vault RAG search + NIST AES-256-GCM KATs + const-time eq */
    uint8_t mk[32];
    for (int i = 0; i < 32; i++) mk[i] = (uint8_t)(0x31 + i);
    const char *pt = "Top secret RSE2 vault note: Falcon-99 launch code.";
    const char *aad = "rse2_note.md.enc";
    uint8_t *env1 = NULL, *env2 = NULL, *dec = NULL;
    size_t elen1 = 0u, elen2 = 0u, dlen = 0u;

    /* Empty AAD MUST be rejected on RSE2 seal & open! */
    ASSERT_TRUE(!rosie_vault_rag_seal_rse2(mk, NULL, 0u, (const uint8_t *)pt, strlen(pt), &env1, &elen1));
    ASSERT_TRUE(!rosie_vault_rag_seal_rse2(mk, (const uint8_t *)"", 0u, (const uint8_t *)pt, strlen(pt), &env1, &elen1));

    ASSERT_TRUE(rosie_vault_rag_seal_rse2(mk, (const uint8_t *)aad, strlen(aad),
                                          (const uint8_t *)pt, strlen(pt), &env1, &elen1));
    ASSERT_TRUE(rosie_vault_rag_seal_rse2(mk, (const uint8_t *)aad, strlen(aad),
                                          (const uint8_t *)pt, strlen(pt), &env2, &elen2));
    ASSERT_TRUE(elen1 == elen2 && elen1 > 50u && memcmp(env1, "RSE2", 4u) == 0);
    /* Independent random per-file salts -> distinct envelopes! */
    ASSERT_TRUE(memcmp(env1, env2, elen1) != 0);

    ASSERT_TRUE(!rosie_vault_rag_open_rse2(mk, NULL, 0u, env1, elen1, &dec, &dlen));
    ASSERT_TRUE(!rosie_vault_rag_open_rse2(mk, (const uint8_t *)"wrong/aad", 9u, env1, elen1, &dec, &dlen));
    ASSERT_TRUE(rosie_vault_rag_open_rse2(mk, (const uint8_t *)aad, strlen(aad), env1, elen1, &dec, &dlen));
    ASSERT_TRUE(dlen == strlen(pt) && memcmp(dec, pt, dlen) == 0);
    free(dec); dec = NULL;

    /* Tamper 1 bit in RSE2 salt -> MUST fail! */
    env1[10] ^= 0x01u;
    ASSERT_TRUE(!rosie_vault_rag_open_rse2(mk, (const uint8_t *)aad, strlen(aad), env1, elen1, &dec, &dlen));
    env1[10] ^= 0x01u;

    /* Live Vault RAG search over RSE2 .enc file! */
    char f_rse2[384];
    snprintf(f_rse2, sizeof(f_rse2), "%s/rse2_note.md.enc", owner_dir);
    ASSERT_TRUE(rosie_fs_write_atomic(f_rse2, (const char *)env1, elen1));
    RosieRagHit rhits[4];
    ASSERT_TRUE(rosie_vault_rag_search(&owner_ctx, NULL, mk, "Falcon-99 RSE2", rhits, 4u) >= 1u);
    ASSERT_TRUE(strstr(rhits[0].citation, "rse2_note.md.enc") != NULL);
    free(env1); free(env2);
    rosie_fs_unlink(f_rse2);

    /* NIST SP 800-38D AES-256-GCM Test Cases 13, 14 & 16 (constant-time bitsliced S-Box) */
    {
        uint8_t zkey[32] = {0}, ziv[12] = {0}, zpt[16] = {0}, ct_out[64] = {0}, pt_out[64] = {0}, tag[16] = {0};
        const uint8_t tc13_tag[16] = {
            0x53,0x0f,0x8a,0xfb,0xc7,0x45,0x36,0xb9,0xa9,0x63,0xb4,0xf1,0xc4,0xcb,0x73,0x8b
        };
        ASSERT_TRUE(rosie_aes256_gcm_encrypt(zkey, ziv, NULL, 0u, NULL, 0u, NULL, tag));
        ASSERT_TRUE(rosie_ct_memeq(tag, tc13_tag, 16u));
        ASSERT_TRUE(rosie_aes256_gcm_decrypt(zkey, ziv, NULL, 0u, NULL, 0u, tc13_tag, NULL));

        const uint8_t tc14_ct[16] = {
            0xce,0xa7,0x40,0x3d,0x4d,0x60,0x6b,0x6e,0x07,0x4e,0xc5,0xd3,0xba,0xf3,0x9d,0x18
        };
        const uint8_t tc14_tag[16] = {
            0xd0,0xd1,0xc8,0xa7,0x99,0x99,0x6b,0xf0,0x26,0x5b,0x98,0xb5,0xd4,0x8a,0xb9,0x19
        };
        ASSERT_TRUE(rosie_aes256_gcm_encrypt(zkey, ziv, NULL, 0u, zpt, 16u, ct_out, tag));
        ASSERT_TRUE(rosie_ct_memeq(ct_out, tc14_ct, 16u) && rosie_ct_memeq(tag, tc14_tag, 16u));
        ASSERT_TRUE(rosie_aes256_gcm_decrypt(zkey, ziv, NULL, 0u, tc14_ct, 16u, tc14_tag, pt_out));
        ASSERT_TRUE(rosie_ct_memeq(pt_out, zpt, 16u));

        const uint8_t tc16_k[32] = {
            0xfe,0xff,0xe9,0x92,0x86,0x65,0x73,0x1c,0x6d,0x6a,0x8f,0x94,0x67,0x30,0x83,0x08,
            0xfe,0xff,0xe9,0x92,0x86,0x65,0x73,0x1c,0x6d,0x6a,0x8f,0x94,0x67,0x30,0x83,0x08
        };
        const uint8_t tc16_iv[12] = {
            0xca,0xfe,0xba,0xbe,0xfa,0xce,0xdb,0xad,0xde,0xca,0xf8,0x88
        };
        const uint8_t tc16_aad[20] = {
            0xfe,0xed,0xfa,0xce,0xde,0xad,0xbe,0xef,0xfe,0xed,0xfa,0xce,0xde,0xad,0xbe,0xef,
            0xab,0xad,0xda,0xd2
        };
        const uint8_t tc16_pt[60] = {
            0xd9,0x31,0x32,0x25,0xf8,0x84,0x06,0xe5,0xa5,0x59,0x09,0xc5,0xaf,0xf5,0x26,0x9a,
            0x86,0xa7,0xa9,0x53,0x15,0x34,0xf7,0xda,0x2e,0x4c,0x30,0x3d,0x8a,0x31,0x8a,0x72,
            0x1c,0x3c,0x0c,0x95,0x95,0x68,0x09,0x53,0x2f,0xcf,0x0e,0x24,0x49,0xa6,0xb5,0x25,
            0xb1,0x6a,0xed,0xf5,0xaa,0x0d,0xe6,0x57,0xba,0x63,0x7b,0x39
        };
        const uint8_t tc16_ct[60] = {
            0x52,0x2d,0xc1,0xf0,0x99,0x56,0x7d,0x07,0xf4,0x7f,0x37,0xa3,0x2a,0x84,0x42,0x7d,
            0x64,0x3a,0x8c,0xdc,0xbf,0xe5,0xc0,0xc9,0x75,0x98,0xa2,0xbd,0x25,0x55,0xd1,0xaa,
            0x8c,0xb0,0x8e,0x48,0x59,0x0d,0xbb,0x3d,0xa7,0xb0,0x8b,0x10,0x56,0x82,0x88,0x38,
            0xc5,0xf6,0x1e,0x63,0x93,0xba,0x7a,0x0a,0xbc,0xc9,0xf6,0x62
        };
        const uint8_t tc16_tag[16] = {
            0x76,0xfc,0x6e,0xce,0x0f,0x4e,0x17,0x68,0xcd,0xdf,0x88,0x53,0xbb,0x2d,0x55,0x1b
        };
        ASSERT_TRUE(rosie_aes256_gcm_encrypt(tc16_k, tc16_iv, tc16_aad, 20u, tc16_pt, 60u, ct_out, tag));
        ASSERT_TRUE(rosie_ct_memeq(ct_out, tc16_ct, 60u) && rosie_ct_memeq(tag, tc16_tag, 16u));
        ASSERT_TRUE(rosie_aes256_gcm_decrypt(tc16_k, tc16_iv, tc16_aad, 20u, tc16_ct, 60u, tc16_tag, pt_out));
        ASSERT_TRUE(rosie_ct_memeq(pt_out, tc16_pt, 60u));
    }

    /* H-08: rosie_tls_const_time_eq length-independent & exact */
    ASSERT_TRUE(rosie_tls_const_time_eq("secret-token-abc", "secret-token-abc"));
    ASSERT_TRUE(!rosie_tls_const_time_eq("secret-token-abc", "secret-token-abd"));
    ASSERT_TRUE(!rosie_tls_const_time_eq("short", "much-longer-secret-token"));
    ASSERT_TRUE(!rosie_tls_const_time_eq(NULL, "a"));

    rosie_fs_unlink(f_a); rosie_fs_unlink(f_b);
    rosie_fs_unlink(p_bad_acl); rosie_fs_unlink(p_bad_file);
    return true;
}

static bool test_core_m71_speaker_chatstore_meeting_and_tts_hardening(void) {
    /* 1. C-07 / H-11 / H-20: Passive OWNER slot-0 block, real single-speaker margin, AS-Norm cohort, antispoof, AHC */
    const uint32_t D = 32u;
    float anchor[32] = {0};
    anchor[0] = 1.0f;

    RosieSpeakerVault v;
    rosie_spk_vault_init(&v);
    /* Passive adapt MUST NEVER create reserved OWNER ("You" / "owner") even when user_confirmed==true! */
    ASSERT_TRUE(!rosie_spk_vault_adapt(&v, "You",   "onnx", anchor, D, false));
    ASSERT_TRUE(!rosie_spk_vault_adapt(&v, "You",   "onnx", anchor, D, true));
    ASSERT_TRUE(!rosie_spk_vault_adapt(&v, "owner", "onnx", anchor, D, true));
    ASSERT_EQ_INT((int)v.count, 0);

    /* Explicit enroll creates OWNER; single-speaker margin MUST NOT be fabricated as 1.0f! */
    ASSERT_TRUE(rosie_spk_vault_enroll(&v, "You", "onnx", anchor, D));
    char mname[64] = "";
    float msim = 0.0f, mmarg = 0.0f;
    ASSERT_EQ_INT((int)rosie_spk_vault_match_ex(&v, "onnx", anchor, D, mname, sizeof(mname), &msim, &mmarg),
                  (int)ROSIE_SPK_MATCH_HIGH);
    ASSERT_TRUE(mmarg < 0.99f && mmarg > 0.0f);

    /* AS-Norm real cohort (>= 8 entries) + antispoof heuristic */
    const size_t N3S = 48000u;
    float *pcm_you = (float *)calloc(N3S, sizeof(float));
    float *pcm_bad = (float *)calloc(N3S, sizeof(float));
    ASSERT_TRUE(pcm_you && pcm_bad);
    m60_synth_voice(pcm_you, N3S, 128.0f, 480.0f, 1240.0f, 0.35f);
    /* Clipped + heavy DC offset + exact loop replay -> high spoof score */
    for (size_t i = 0; i < N3S; i++) {
        float s = 0.45f + 1.8f * sinf(2.0f * 3.14159265f * 300.0f * (float)(i % 8000u) / 16000.0f);
        if (s > 1.0f) s = 1.0f;
        if (s < -1.0f) s = -1.0f;
        pcm_bad[i] = s;
    }
    ASSERT_TRUE(rosie_spk_antispoof_heuristic(pcm_you, N3S, NULL) < 0.65f);
    ASSERT_TRUE(rosie_spk_antispoof_heuristic(pcm_bad, N3S, NULL) > 0.65f);

    RosieSpeakerVault vc;
    rosie_spk_vault_init(&vc);
    ASSERT_TRUE(rosie_spk_enroll_pcm(NULL, &vc, "You", pcm_you, N3S) >= 1u);
    for (int k = 0; k < 10; k++) {
        float bg[32] = {0};
        bg[(uint32_t)(k + 1)] = 0.8f;
        bg[(uint32_t)((k * 3 + 5) % 32)] = 0.6f;
        float inv = 1.0f / sqrtf(0.64f + 0.36f);
        for (uint32_t j = 0; j < 32u; j++) bg[j] *= inv;
        (void)rosie_spk_vault_add_cohort(&vc, "dsp32", bg, 32u);
    }
    ASSERT_TRUE(vc.cohort_count >= ROSIE_SPK_COHORT_MIN_GATE);
    RosieSpkIdResult idr = {0};
    (void)rosie_spk_identify_pcm_ex(NULL, &vc, pcm_you, N3S, NULL, NULL, &idr);
    ASSERT_TRUE(idr.cohort_size >= ROSIE_SPK_COHORT_MIN_GATE);
    ASSERT_TRUE(idr.asnorm_gated);

    /* Lance-Williams AHC + locked_for_cid bounds guard */
    RosieSpkSession sess;
    rosie_spk_session_init(&sess, "onnx", D, "You");
    for (int i = 0; i < 24; i++) {
        float ev[32] = {0};
        int grp = i % 3;
        ev[grp * 4]     = 0.96f;
        ev[grp * 4 + 1] = 0.28f;
        char lbl[64] = "";
        ASSERT_TRUE(rosie_spk_session_add_obs(&sess, (size_t)i, ev, D, 2.5f, 0.9f, false, false,
                                              NULL, lbl, sizeof(lbl), NULL));
        if (i < 3) sess.obs[i].locked_group = i + 1;
    }
    (void)rosie_spk_session_recluster(&sess, NULL);
    rosie_spk_session_clear(&sess);
    rosie_spk_vault_clear(&vc);
    rosie_spk_vault_clear(&v);
    free(pcm_you); free(pcm_bad);

    /* 2. C-08: rosie_chat_store_load_or_create_key + encrypted round-trip + legacy plaintext read-compat */
    const char *base_tmp = getenv("TMPDIR");
    if (!base_tmp || !*base_tmp) base_tmp = "/tmp";
    char cs_dir[256];
    snprintf(cs_dir, sizeof(cs_dir), "%s/rosie_test_m71_cs", base_tmp);
    rosie_fs_mkdir_p(cs_dir);
    uint8_t k1[32] = {0}, k2[32] = {0};
    ASSERT_EQ_INT(rosie_chat_store_load_or_create_key(cs_dir, k1), 0);
    ASSERT_EQ_INT(rosie_chat_store_load_or_create_key(cs_dir, k2), 0);
    ASSERT_TRUE(rosie_ct_memeq(k1, k2, 32u));

    RosieAuthzCtx owner;
    rosie_authz_ctx_init(&owner, "owner", ROSIE_ROLE_OWNER, cs_dir);
    RosieChatStore cs;
    ASSERT_TRUE(rosie_chat_store_init(&cs, cs_dir, NULL, NULL));
    rosie_chat_store_set_enc_key(&cs, k1);
    ASSERT_TRUE(rosie_chat_store_mem_remember(&cs, &owner, ROSIE_SCOPE_PRIVATE, "gpu", "RadeonRX9070XT"));
    char raw_mem_path[384];
    snprintf(raw_mem_path, sizeof(raw_mem_path), "%s/memory/owner.jsonl", cs_dir);
    size_t rlen = 0u;
    char *raw = rosie_fs_read_file(raw_mem_path, &rlen);
    ASSERT_TRUE(raw != NULL && rlen > 36u && memcmp(raw, "RSE1", 4u) == 0);
    ASSERT_TRUE(strstr(raw, "RadeonRX9070XT") == NULL); /* Truly encrypted on disk! */
    free(raw);

    /* Legacy plaintext read-compat when enc_key is enabled! */
    char legacy_path[384];
    snprintf(legacy_path, sizeof(legacy_path), "%s/memory/everyone.jsonl", cs_dir);
    const char *leg = "{\"k\":\"studio\",\"v\":\"LegacyPlaintextNote\",\"ts\":1700000000}\n";
    ASSERT_TRUE(rosie_fs_write_atomic(legacy_path, leg, strlen(leg)));
    char prompt_out[512] = "";
    (void)rosie_chat_store_mem_format_prompt(&cs, &owner, prompt_out, sizeof(prompt_out));
    ASSERT_TRUE(strstr(prompt_out, "RadeonRX9070XT") != NULL);
    ASSERT_TRUE(strstr(prompt_out, "LegacyPlaintextNote") != NULL);
    rosie_chat_store_clear(&cs);
    rosie_fs_unlink(raw_mem_path);
    rosie_fs_unlink(legacy_path);

    /* 3. H-13: Chunk overlap word dedup & long-meeting summary opening preservation */
    char *dedup = rosie_meeting_strip_overlap_prefix(
        "we need to deploy the vulkan shader cache",
        "Vulkan shader cache before Friday release.",
        true
    );
    ASSERT_TRUE(dedup != NULL);
    ASSERT_STR_EQ(dedup, "before Friday release.");
    free(dedup);

    char *no_dedup = rosie_meeting_strip_overlap_prefix(
        "we should deploy vulkan",
        "vulkan shader cache",
        false
    );
    ASSERT_TRUE(no_dedup != NULL);
    ASSERT_STR_EQ(no_dedup, "vulkan shader cache");
    free(no_dedup);

    char *single_dedup = rosie_meeting_strip_overlap_prefix(
        "we should deploy vulkan",
        "vulkan shader cache",
        true
    );
    ASSERT_TRUE(single_dedup != NULL);
    ASSERT_STR_EQ(single_dedup, "shader cache");
    free(single_dedup);

    RosieMeetingRecord big;
    rosie_meeting_record_init(&big);
    big.id    = rosie_strdup("2026-12-28_m71_sum");
    big.title = rosie_strdup("Long Architecture Review");
    for (int i = 0; i < 250; i++) {
        RosieMeetingSegment *seg = (RosieMeetingSegment *)calloc(1u, sizeof(RosieMeetingSegment));
        ASSERT_TRUE(seg != NULL);
        seg->offset_ms = (int64_t)i * 25000;
        seg->duration_ms = 4000;
        seg->speaker = rosie_strdup("Alex");
        char txt[180];
        snprintf(txt, sizeof(txt),
                 "Segment %03d reviewing distributed Vulkan pipeline budgets and latency invariants.", i);
        seg->text = rosie_strdup(txt);
        rosie_vec_push(&big.segments, seg);
    }
    char *sum_u = rosie_meeting_build_summary_user(&big);
    ASSERT_TRUE(sum_u != NULL);
    ASSERT_TRUE(strstr(sum_u, "Segment 000") != NULL); /* Opening preserved! */
    ASSERT_TRUE(strstr(sum_u, "Segment 249") != NULL); /* Closing preserved! */
    free(sum_u);
    rosie_meeting_record_clear(&big);

    /* 4. PV-20: UTF-8 multibyte-safe rosie_tts_next_chunk() */
    const char *tr_utf8 = "Şekerli çiğköfte ve ılık üzüm suyu içtik, çok güzeldi!";
    const char *p = tr_utf8;
    char cbuf[18];
    int chunks = 0;
    while (p && *p) {
        const char *next = rosie_tts_next_chunk(p, cbuf, sizeof(cbuf), chunks == 0, true);
        ASSERT_TRUE(cbuf[0] != '\0');
        /* Must NEVER start with a UTF-8 continuation byte (0x80..0xBF) or split a multibyte sequence! */
        size_t clen = strlen(cbuf);
        for (size_t i = 0; i < clen; ) {
            unsigned char b0 = (unsigned char)cbuf[i];
            if ((b0 & 0x80u) == 0u) { i += 1u; continue; }
            size_t seq = ((b0 & 0xE0u) == 0xC0u) ? 2u :
                         ((b0 & 0xF0u) == 0xE0u) ? 3u :
                         ((b0 & 0xF8u) == 0xF0u) ? 4u : 0u;
            ASSERT_TRUE(seq >= 2u && i + seq <= clen);
            for (size_t k = 1u; k < seq; k++) {
                ASSERT_TRUE(((unsigned char)cbuf[i + k] & 0xC0u) == 0x80u);
            }
            i += seq;
        }
        ASSERT_TRUE(next > p);
        p = next;
        chunks++;
        ASSERT_TRUE(chunks < 64);
    }
    ASSERT_TRUE(chunks >= 3);
    return true;
}

#ifdef ROSIE_HAS_TLS
static bool m72_srv_llm_hook(const char *sys, const char *usr, const uint8_t *img, uint32_t ilen,
                             uint16_t max_tok, char *out, size_t cap, void *ud) {
    (void)sys; (void)img; (void)ilen; (void)max_tok; (void)ud;
    if (usr && strstr(usr, "ALPHA")) {
        rosie_sleep_ms(35);
        snprintf(out, cap, "REPLY_ALPHA");
    } else {
        rosie_sleep_ms(5);
        snprintf(out, cap, "REPLY_BETA");
    }
    return true;
}

typedef struct {
    RosieRemoteClient *cli;
    const char        *tag;
    char               reply[64];
    bool               ok;
} M72RpcWorkerArgs;

#ifdef _WIN32
static DWORD WINAPI m72_rpc_worker(LPVOID arg) {
#else
static void *m72_rpc_worker(void *arg) {
#endif
    M72RpcWorkerArgs *a = (M72RpcWorkerArgs *)arg;
    a->ok = rosie_remote_llm_request(a->cli, "sys", a->tag, NULL, 0u, 32u,
                                     a->reply, sizeof(a->reply), 5000);
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}
#endif

static bool test_core_m72_config_clone_and_remote_refcount_multislot(void) {
    /* 1. C-10: rosie_config_clone() deep-copies every string, vector & map and survives rosie_config_clear(src) */
    RosieConfig src, dst;
    memset(&src, 0, sizeof(src));
    memset(&dst, 0, sizeof(dst));
    rosie_config_load(&src, "/nonexistent/m72_test_cfg.toml", "top-center", "ocean");
    free(src.server_token);     src.server_token     = rosie_strdup("tok_clone_verify_99");
    free(src.remote_host);      src.remote_host      = rosie_strdup("192.168.1.99");
    free(src.primary_language); src.primary_language = rosie_strdup("tr");
    rosie_vec_push(&src.vocabulary, rosie_strdup("VulkanRT"));
    rosie_vec_push(&src.game_mode_processes, rosie_strdup("cyberpunk.exe"));
    rosie_map_set(&src.snippets, "addr", rosie_strdup("Istanbul"));
    rosie_map_set(&src.meeting_templates, "audit", rosie_strdup("List all risks"));
    rosie_map_set(&src.lang_themes, "tr", rosie_strdup("rose"));
    RosieAppRule *rule = (RosieAppRule *)calloc(1u, sizeof(RosieAppRule));
    ASSERT_TRUE(rule != NULL);
    rule->cleanup_mode = ROSIE_CLEANUP_POLISHED;
    rule->tone = rosie_strdup("concise");
    rule->language = rosie_strdup("en");
    rosie_map_set(&src.app_rules, "kitty", rule);

    rosie_config_clone(&dst, &src);
    /* Destroy src immediately -> ASan immediately catches any shallow pointer alias! */
    rosie_config_clear(&src);

    ASSERT_STR_EQ(dst.server_token, "tok_clone_verify_99");
    ASSERT_STR_EQ(dst.remote_host, "192.168.1.99");
    ASSERT_STR_EQ(dst.primary_language, "tr");
    ASSERT_TRUE(dst.vocabulary.len >= 1u && strcmp((const char *)dst.vocabulary.items[dst.vocabulary.len - 1u], "VulkanRT") == 0);
    ASSERT_TRUE(dst.game_mode_processes.len >= 1u &&
                strcmp((const char *)dst.game_mode_processes.items[dst.game_mode_processes.len - 1u], "cyberpunk.exe") == 0);
    ASSERT_STR_EQ((const char *)rosie_map_get(&dst.snippets, "addr"), "Istanbul");
    ASSERT_STR_EQ((const char *)rosie_map_get(&dst.meeting_templates, "audit"), "List all risks");
    ASSERT_STR_EQ((const char *)rosie_map_get(&dst.lang_themes, "tr"), "rose");
    const RosieAppRule *cr = (const RosieAppRule *)rosie_map_get(&dst.app_rules, "kitty");
    ASSERT_TRUE(cr != NULL && cr->tone != NULL && strcmp(cr->tone, "concise") == 0 &&
                cr->language != NULL && strcmp(cr->language, "en") == 0);
    rosie_config_clear(&dst);

    /* 2. C-11 + H-15: rosie_remote_ref/unref + concurrent multi-slot out-of-order RPC table */
#ifdef ROSIE_HAS_TLS
    if (rosie_tls_available()) {
        const char *base_tmp = getenv("TMPDIR");
        if (!base_tmp || !*base_tmp) base_tmp = "/tmp";
        char cert_dir[256];
        snprintf(cert_dir, sizeof(cert_dir), "%s/rosie_test_m72_srv", base_tmp);
        rosie_fs_mkdir_p(cert_dir);

        RosieServerHooks hooks = {
            .llm_generate      = m72_srv_llm_hook,
            .cert_dir_override = cert_dir,
        };
        const char *tok = "m72_concurrent_rpc_token";
        RosieServer *srv = rosie_server_start("127.0.0.1", 0, tok, &hooks);
        ASSERT_TRUE(srv != NULL);
        RosieServerStatus sst = {0};
        rosie_server_get_status(srv, &sst);

        RosieRemoteParams rp = {0};
        rosie_strlcpy(rp.host, "127.0.0.1", sizeof(rp.host));
        rp.port = sst.port;
        rosie_strlcpy(rp.token, tok, sizeof(rp.token));
        rosie_strlcpy(rp.cert_pin, sst.cert_fingerprint, sizeof(rp.cert_pin));
        rosie_strlcpy(rp.device_name, "m72-client", sizeof(rp.device_name));

        RosieRemoteClient *cli = rosie_remote_create(&rp, NULL);
        ASSERT_TRUE(cli != NULL);
        ASSERT_TRUE(rosie_remote_wait_ready(cli, 3000));

        /* Take an extra ref to verify destroy + concurrent status read has zero UAF! */
        RosieRemoteClient *held = rosie_remote_ref(cli);
        ASSERT_TRUE(held == cli);

        M72RpcWorkerArgs wa = { .cli = cli, .tag = "REQ_ALPHA" };
        M72RpcWorkerArgs wb = { .cli = cli, .tag = "REQ_BETA"  };
#ifdef _WIN32
        HANDLE ta = CreateThread(NULL, 0, m72_rpc_worker, &wa, 0, NULL);
        HANDLE tb = CreateThread(NULL, 0, m72_rpc_worker, &wb, 0, NULL);
        ASSERT_TRUE(ta != NULL && tb != NULL);
        WaitForSingleObject(ta, INFINITE); WaitForSingleObject(tb, INFINITE);
        CloseHandle(ta); CloseHandle(tb);
#else
        pthread_t ta, tb;
        ASSERT_EQ_INT(pthread_create(&ta, NULL, m72_rpc_worker, &wa), 0);
        ASSERT_EQ_INT(pthread_create(&tb, NULL, m72_rpc_worker, &wb), 0);
        pthread_join(ta, NULL);
        pthread_join(tb, NULL);
#endif
        ASSERT_TRUE(wa.ok && wb.ok);
        ASSERT_STR_EQ(wa.reply, "REPLY_ALPHA");
        ASSERT_STR_EQ(wb.reply, "REPLY_BETA");

        /* Drop primary ref via destroy while `held` still lives -> no UAF on get_status! */
        rosie_remote_destroy(cli);
        RosieRemoteStatus rst = {0};
        rosie_remote_get_status(held, &rst);
        rosie_remote_unref(held);
        rosie_server_stop(srv);
    }
#endif
    return true;
}

static bool m73_dummy_mqtt_pub(void *ctx, const char *topic, const char *payload, bool retain) {
    (void)ctx; (void)topic; (void)payload; (void)retain;
    return true;
}

static void m73_rm_file_quiet(const char *path) {
    if (path && *path) (void)remove(path);
}

static bool test_core_m73_hub_model_privacy_iot_and_self_aware_chat(void) {
    /* 1. RosieHubNavState Game-UI Esc back-stack, pillar/action stepping & full registry */
    RosieHubNavState nav;
    rosie_hub_nav_init(&nav, false);
    ASSERT_EQ_INT((int)nav.screen, (int)ROSIE_HUB_SCREEN_HOME);
    ASSERT_EQ_INT((int)nav.selected_pillar, (int)ROSIE_HUB_PILLAR_CHAT);
    ASSERT_EQ_INT(nav.selected_action, 0);
    ASSERT_EQ_INT((int)rosie_hub_nav_current_action(&nav), (int)ROSIE_HUB_ACT_CHAT_START);

    rosie_hub_nav_enter_settings(&nav);
    ASSERT_EQ_INT((int)nav.screen, (int)ROSIE_HUB_SCREEN_SETTINGS);
    ASSERT_TRUE(!nav.settings_system_tab);
    ASSERT_EQ_INT((int)rosie_hub_nav_back(&nav, true), (int)ROSIE_HUB_BACK_EXIT_EDIT);
    ASSERT_EQ_INT((int)nav.screen, (int)ROSIE_HUB_SCREEN_SETTINGS);
    ASSERT_EQ_INT((int)rosie_hub_nav_back(&nav, false), (int)ROSIE_HUB_BACK_TO_HOME);
    ASSERT_EQ_INT((int)nav.screen, (int)ROSIE_HUB_SCREEN_HOME);
    ASSERT_EQ_INT((int)rosie_hub_nav_back(&nav, false), (int)ROSIE_HUB_BACK_CLOSE);

    rosie_hub_nav_enter_settings_tab(&nav, true);
    ASSERT_EQ_INT((int)nav.screen, (int)ROSIE_HUB_SCREEN_SETTINGS);
    ASSERT_TRUE(nav.settings_system_tab);
    ASSERT_EQ_INT((int)rosie_hub_nav_back(&nav, false), (int)ROSIE_HUB_BACK_TO_HOME);

    /* Pillar & action wraparound stepping */
    rosie_hub_nav_select_pillar(&nav, ROSIE_HUB_PILLAR_CHAT);
    rosie_hub_nav_step_pillar(&nav, -1);
    ASSERT_EQ_INT((int)nav.selected_pillar, (int)ROSIE_HUB_PILLAR_SETTINGS);
    rosie_hub_nav_step_pillar(&nav, 1);
    ASSERT_EQ_INT((int)nav.selected_pillar, (int)ROSIE_HUB_PILLAR_CHAT);
    rosie_hub_nav_step_action(&nav, 1);
    ASSERT_EQ_INT((int)rosie_hub_nav_current_action(&nav), (int)ROSIE_HUB_ACT_CHAT_SCREEN);

    /* Validate all 5 pillars & all 14 lean Level-2 actions metadata */
    ASSERT_EQ_INT((int)rosie_hub_pillar_count(), 5);
    ASSERT_EQ_INT((int)rosie_hub_pillar_action_count(ROSIE_HUB_PILLAR_CHAT), 3);
    ASSERT_EQ_INT((int)rosie_hub_pillar_action_count(ROSIE_HUB_PILLAR_MEETING), 4);
    ASSERT_EQ_INT((int)rosie_hub_pillar_action_count(ROSIE_HUB_PILLAR_VAULT), 4);
    ASSERT_EQ_INT((int)rosie_hub_pillar_action_count(ROSIE_HUB_PILLAR_PROFILES), 2);
    ASSERT_EQ_INT((int)rosie_hub_pillar_action_count(ROSIE_HUB_PILLAR_SETTINGS), 1);
    size_t total_actions = 0u;
    for (int p = 0; p < (int)ROSIE_HUB_PILLAR_COUNT; p++) {
        const RosieHubPillarMeta *pm = rosie_hub_pillar_meta((RosieHubPillar)p);
        ASSERT_TRUE(pm != NULL);
        ASSERT_EQ_INT((int)pm->id, p);
        ASSERT_TRUE(pm->label != NULL && pm->label[0] != '\0');
        ASSERT_TRUE(pm->description != NULL && pm->description[0] != '\0');
        size_t ac = rosie_hub_pillar_action_count((RosieHubPillar)p);
        ASSERT_TRUE(ac > 0u && ac == pm->action_count);
        for (size_t i = 0u; i < ac; i++) {
            const RosieHubActionMeta *am = rosie_hub_pillar_action((RosieHubPillar)p, i);
            ASSERT_TRUE(am != NULL);
            ASSERT_EQ_INT((int)am->pillar, p);
            ASSERT_TRUE(am->label != NULL && am->label[0] != '\0');
            ASSERT_TRUE(am->description != NULL && am->description[0] != '\0');
            const RosieHubActionMeta *by_id = rosie_hub_action_meta(am->id);
            ASSERT_TRUE(by_id == am);
        }
        total_actions += ac;
    }
    ASSERT_EQ_INT((int)total_actions, 14);
    ASSERT_TRUE(rosie_hub_action_meta(ROSIE_HUB_ACT_NONE) == NULL);

    /* Portable folder opener must safely reject NULL, empty, control chars, and missing paths */
    ASSERT_TRUE(!rosie_os_open_folder(NULL));
    ASSERT_TRUE(!rosie_os_open_folder(""));
    ASSERT_TRUE(!rosie_os_open_folder("/tmp/rosie_bad\npath"));
    ASSERT_TRUE(!rosie_os_open_folder("/tmp/rosie_bad\rpath"));
    ASSERT_TRUE(!rosie_os_open_folder("/tmp/rosie_definitely_missing_dir_m74_999999"));

    /* 2. Portable Temp Root for Vault Dir, Hub Status, Config & IoT Persistence Tests */
    char tmp_root[256];
#ifdef _WIN32
    snprintf(tmp_root, sizeof(tmp_root), "rosie_m73_test_%lld", (long long)rosie_time_monotonic_us());
#else
    snprintf(tmp_root, sizeof(tmp_root), "/tmp/rosie_m73_test_%lu_%lld",
             (unsigned long)getpid(), (long long)rosie_time_monotonic_us());
#endif
    char priv_dir[512] = "";
    char shared_dir[512] = "";
    ASSERT_TRUE(rosie_hub_vault_dir(tmp_root, false, priv_dir, sizeof(priv_dir)));
    ASSERT_TRUE(rosie_hub_vault_dir(tmp_root, true, shared_dir, sizeof(shared_dir)));
    ASSERT_TRUE(strstr(priv_dir, "files/owner") != NULL || strstr(priv_dir, "files\\owner") != NULL);
    ASSERT_TRUE(strstr(shared_dir, "files/everyone") != NULL || strstr(shared_dir, "files\\everyone") != NULL);
#ifndef _WIN32
    {
        struct stat st_p, st_s;
        ASSERT_EQ_INT(stat(priv_dir, &st_p), 0);
        ASSERT_TRUE(S_ISDIR(st_p.st_mode));
        ASSERT_EQ_INT((int)(st_p.st_mode & 0777), 0700);
        ASSERT_EQ_INT(stat(shared_dir, &st_s), 0);
        ASSERT_TRUE(S_ISDIR(st_s.st_mode));
        ASSERT_EQ_INT((int)(st_s.st_mode & 0777), 0700);
    }
#endif

    /* 3. RosieConfig [privacy] + [server] pq_pin save, load & rosie_config_clone() */
    char cfg_path[320];
    snprintf(cfg_path, sizeof(cfg_path), "%s/config.toml", tmp_root);
    RosieConfig cfg_src;
    memset(&cfg_src, 0, sizeof(cfg_src));
    rosie_config_load(&cfg_src, cfg_path, NULL, NULL);
    ASSERT_TRUE(cfg_src.privacy_auto_hush);
    ASSERT_TRUE(!cfg_src.privacy_incognito);
    ASSERT_EQ_INT(cfg_src.privacy_idle_lock_min, 10);
    ASSERT_TRUE(!cfg_src.privacy_quiet_hours);
    ASSERT_EQ_INT(cfg_src.privacy_quiet_start_hour, 22);
    ASSERT_EQ_INT(cfg_src.privacy_quiet_end_hour, 7);

    cfg_src.privacy_auto_hush        = false;
    cfg_src.privacy_incognito        = true;
    cfg_src.privacy_idle_lock_min    = 25;
    cfg_src.privacy_quiet_hours      = true;
    cfg_src.privacy_quiet_start_hour = 21;
    cfg_src.privacy_quiet_end_hour   = 6;
    ASSERT_TRUE(rosie_config_save_privacy(cfg_path, &cfg_src));
    ASSERT_TRUE(rosie_config_save_server_pq_pin(cfg_path, "948271-rose"));
    rosie_config_clear(&cfg_src);

    RosieConfig cfg_loaded;
    memset(&cfg_loaded, 0, sizeof(cfg_loaded));
    rosie_config_load(&cfg_loaded, cfg_path, NULL, NULL);
    ASSERT_TRUE(!cfg_loaded.privacy_auto_hush);
    ASSERT_TRUE(cfg_loaded.privacy_incognito);
    ASSERT_EQ_INT(cfg_loaded.privacy_idle_lock_min, 25);
    ASSERT_TRUE(cfg_loaded.privacy_quiet_hours);
    ASSERT_EQ_INT(cfg_loaded.privacy_quiet_start_hour, 21);
    ASSERT_EQ_INT(cfg_loaded.privacy_quiet_end_hour, 6);
    ASSERT_TRUE(cfg_loaded.server_pq_pin != NULL);
    ASSERT_STR_EQ(cfg_loaded.server_pq_pin, "948271-rose");

    RosieConfig cfg_cloned;
    memset(&cfg_cloned, 0, sizeof(cfg_cloned));
    rosie_config_clone(&cfg_cloned, &cfg_loaded);
    rosie_config_clear(&cfg_loaded);
    ASSERT_TRUE(!cfg_cloned.privacy_auto_hush);
    ASSERT_TRUE(cfg_cloned.privacy_incognito);
    ASSERT_EQ_INT(cfg_cloned.privacy_idle_lock_min, 25);
    ASSERT_TRUE(cfg_cloned.privacy_quiet_hours);
    ASSERT_EQ_INT(cfg_cloned.privacy_quiet_start_hour, 21);
    ASSERT_EQ_INT(cfg_cloned.privacy_quiet_end_hour, 6);
    ASSERT_TRUE(cfg_cloned.server_pq_pin != NULL);
    ASSERT_STR_EQ(cfg_cloned.server_pq_pin, "948271-rose");

    /* Verify clearing server_pq_pin round-trips to empty */
    ASSERT_TRUE(rosie_config_save_server_pq_pin(cfg_path, ""));
    RosieConfig cfg_cleared_pin;
    memset(&cfg_cleared_pin, 0, sizeof(cfg_cleared_pin));
    rosie_config_load(&cfg_cleared_pin, cfg_path, NULL, NULL);
    ASSERT_TRUE(cfg_cleared_pin.server_pq_pin == NULL || cfg_cleared_pin.server_pq_pin[0] == '\0');
    rosie_config_clear(&cfg_cleared_pin);

    /* 4. RosieIotConfig save (0600) -> load -> rosie_iot_hub_apply_config (dormant invariant) */
    char iot_path[320];
    snprintf(iot_path, sizeof(iot_path), "%s/iot.json", tmp_root);
    RosieIotConfig icfg;
    rosie_iot_config_init(&icfg);
    icfg.enabled   = true;
    icfg.backend   = ROSIE_IOT_BACKEND_MQTT;
    icfg.mqtt_port = 8883;
    rosie_strlcpy(icfg.mqtt_host, "192.168.1.50", sizeof(icfg.mqtt_host));
    rosie_strlcpy(icfg.mqtt_user, "rosie", sizeof(icfg.mqtt_user));
    rosie_strlcpy(icfg.mqtt_pass, "p\"a\\ss!", sizeof(icfg.mqtt_pass));
    rosie_strlcpy(icfg.default_room, "office", sizeof(icfg.default_room));
    icfg.device_count = 2u;
    rosie_strlcpy(icfg.devices[0].id, "desk_lamp", sizeof(icfg.devices[0].id));
    rosie_strlcpy(icfg.devices[0].name, "Desk Lamp", sizeof(icfg.devices[0].name));
    rosie_strlcpy(icfg.devices[0].room, "office", sizeof(icfg.devices[0].room));
    rosie_strlcpy(icfg.devices[0].mqtt_cmd_topic, "home/office/lamp/set", sizeof(icfg.devices[0].mqtt_cmd_topic));
    icfg.devices[0].kind = ROSIE_IOT_DEV_LIGHT;
    rosie_strlcpy(icfg.devices[1].id, "front_door", sizeof(icfg.devices[1].id));
    rosie_strlcpy(icfg.devices[1].name, "Front Door", sizeof(icfg.devices[1].name));
    rosie_strlcpy(icfg.devices[1].room, "hall", sizeof(icfg.devices[1].room));
    rosie_strlcpy(icfg.devices[1].mqtt_cmd_topic, "home/hall/lock/set", sizeof(icfg.devices[1].mqtt_cmd_topic));
    icfg.devices[1].kind = ROSIE_IOT_DEV_LOCK;

    ASSERT_TRUE(rosie_iot_config_save(iot_path, &icfg));
#ifndef _WIN32
    {
        struct stat st_iot;
        ASSERT_EQ_INT(stat(iot_path, &st_iot), 0);
        ASSERT_EQ_INT((int)(st_iot.st_mode & 0777), 0600);
    }
#endif
    RosieIotConfig iload;
    ASSERT_TRUE(rosie_iot_config_load(iot_path, &iload));
    ASSERT_TRUE(iload.enabled);
    ASSERT_EQ_INT((int)iload.backend, (int)ROSIE_IOT_BACKEND_MQTT);
    ASSERT_STR_EQ(iload.mqtt_host, "192.168.1.50");
    ASSERT_EQ_INT(iload.mqtt_port, 8883);
    ASSERT_STR_EQ(iload.mqtt_user, "rosie");
    ASSERT_STR_EQ(iload.mqtt_pass, "p\"a\\ss!");
    ASSERT_STR_EQ(iload.default_room, "office");
    ASSERT_EQ_INT((int)iload.device_count, 2);
    ASSERT_STR_EQ(iload.devices[0].name, "Desk Lamp");
    ASSERT_EQ_INT((int)iload.devices[1].kind, (int)ROSIE_IOT_DEV_LOCK);

    /* Apply to hub: active with transport, dormant with NULL transport or backend=OFF */
    RosieIotTransport mock_tr = { .name = "mock", .ctx = NULL, .mqtt_publish = m73_dummy_mqtt_pub, .ha_call_service = NULL };
    RosieIotHub hub;
    rosie_iot_init(&hub, &mock_tr, NULL);
    ASSERT_TRUE(rosie_iot_hub_apply_config(&hub, &iload));
    ASSERT_TRUE(hub.enabled);
    ASSERT_EQ_INT((int)hub.count, 2);
    ASSERT_TRUE(rosie_iot_resolve(&hub, "Desk Lamp", "office") != NULL);

    RosieIotHub dormant_hub;
    rosie_iot_init(&dormant_hub, NULL, NULL);
    ASSERT_TRUE(rosie_iot_hub_apply_config(&dormant_hub, &iload));
    ASSERT_TRUE(!dormant_hub.enabled);

    RosieIotConfig off_cfg;
    rosie_iot_config_init(&off_cfg);
    off_cfg.enabled = false;
    off_cfg.backend = ROSIE_IOT_BACKEND_OFF;
    ASSERT_TRUE(rosie_iot_hub_apply_config(&hub, &off_cfg));
    ASSERT_TRUE(!hub.enabled);

    /* 5. RosieHubStatus refresh (speakers.json, audit.jsonl, bridge.token, iot.json, whisper) */
    char spk_path[320], audit_path[320], btok_path[320];
    snprintf(spk_path, sizeof(spk_path), "%s/speakers.json", tmp_root);
    snprintf(audit_path, sizeof(audit_path), "%s/audit.jsonl", tmp_root);
    snprintf(btok_path, sizeof(btok_path), "%s/bridge.token", tmp_root);

    RosieSpeakerVault sv;
    rosie_spk_vault_init(&sv);
    float emb_a[ROSIE_SPK_DSP_DIM], emb_b[ROSIE_SPK_DSP_DIM];
    for (uint32_t i = 0u; i < ROSIE_SPK_DSP_DIM; i++) {
        emb_a[i] = (i == 0u) ? 1.0f : 0.0f;
        emb_b[i] = (i == 1u) ? 1.0f : 0.0f;
    }
    ASSERT_TRUE(rosie_spk_vault_enroll(&sv, "You", "dsp32", emb_a, ROSIE_SPK_DSP_DIM));
    ASSERT_TRUE(rosie_spk_vault_enroll(&sv, "Alex", "dsp32", emb_b, ROSIE_SPK_DSP_DIM));
    ASSERT_TRUE(rosie_spk_vault_set_role(&sv, "Alex", ROSIE_ROLE_TRUSTED));
    ASSERT_TRUE(rosie_spk_vault_save(&sv, spk_path));
    rosie_spk_vault_clear(&sv);

    RosieAuthzCtx actx;
    rosie_authz_ctx_init(&actx, "You", ROSIE_ROLE_OWNER, tmp_root);
    ASSERT_TRUE(rosie_audit_append(audit_path, &actx, "m73.test", "vault", ROSIE_AUTHZ_ALLOW, "ok"));
    ASSERT_TRUE(rosie_fs_write_atomic_mode(btok_path, "deadbeefcafebabe", 16u, 0600u));

    RosieHubStatus st;
    rosie_hub_status_init(&st);
    ASSERT_TRUE(rosie_hub_status_refresh(&st, &cfg_cloned, tmp_root, iot_path));
    ASSERT_EQ_INT((int)st.profile_count, 2);
    ASSERT_TRUE(st.owner_enrolled);
    ASSERT_STR_EQ(st.owner_name, "You");
    ASSERT_EQ_INT((int)st.owner_role, (int)ROSIE_ROLE_OWNER);
    ASSERT_TRUE(st.audit_present && st.audit_ok && st.audit_entries == 1u);
    ASSERT_TRUE(st.bridge_token_present);
    ASSERT_TRUE(st.iot_configured && st.iot_enabled && st.iot_device_count == 2u);
    ASSERT_TRUE(st.incognito && !st.auto_hush && st.quiet_hours && st.idle_lock_min == 25);
    ASSERT_STR_EQ(st.whisper, "Incognito");

    /* Normal (non-incognito) whisper stays completely empty on Hub Home (M76: zero profile/role clutter!) */
    RosieConfig cfg_normal;
    memset(&cfg_normal, 0, sizeof(cfg_normal));
    rosie_config_clone(&cfg_normal, &cfg_cloned);
    cfg_normal.privacy_incognito = false;
    ASSERT_TRUE(rosie_hub_status_refresh(&st, &cfg_normal, tmp_root, iot_path));
    ASSERT_STR_EQ(st.whisper, "");
    ASSERT_TRUE(strstr(st.whisper, "Vault Ready") == NULL);
    ASSERT_TRUE(strstr(st.whisper, "Owner") == NULL);
    rosie_config_clear(&cfg_normal);

    /* Non-directory file path must also be rejected by rosie_os_open_folder() */
    ASSERT_TRUE(!rosie_os_open_folder(cfg_path));

    /* Cached refresh & explicit invalidation both stay consistent */
    ASSERT_TRUE(rosie_hub_status_refresh(&st, &cfg_cloned, tmp_root, iot_path));
    ASSERT_TRUE(st.audit_ok && st.audit_entries == 1u);
    rosie_hub_status_invalidate_cache(&st);
    ASSERT_TRUE(rosie_hub_status_refresh(&st, &cfg_cloned, tmp_root, iot_path));
    ASSERT_TRUE(st.audit_ok && st.audit_entries == 1u);

    rosie_iot_config_clear(&icfg);
    rosie_iot_config_clear(&iload);
    rosie_config_clear(&cfg_cloned);

    /* 6. RosieChat Self-Aware Prompt, 5 Language-Agnostic Intents & Early-TTS Suppression */
    RosieChatSession cs;
    rosie_chat_init(&cs);
    rosie_chat_start(&cs, "tr");
    rosie_chat_append(&cs, ROSIE_CHAT_ROLE_USER, "Merhaba Rosie");

    const char *self_ctx =
        "active_speaker: You (role=owner, voice=F1, lang=tr)\n"
        "privacy: mode=normal, auto_hush=on, quiet_hours=off, idle_lock_min=10\n"
        "profiles (2): You(owner,v=F1,l=tr), Alex(trusted)\n"
        "smart_home (1): Desk Lamp [office,light]\n";
    char pbuf[4096];
    rosie_chat_build_prompt_ctx_ex(&cs, "Masadaki lambayi ac", "none", NULL, NULL,
                                   self_ctx, NULL, pbuf, sizeof(pbuf));
    ASSERT_TRUE(strstr(pbuf, "ROSIE_SELF_STATE:\n") != NULL);
    ASSERT_TRUE(strstr(pbuf, "active_speaker: You") != NULL);
    ASSERT_TRUE(strstr(pbuf, "Desk Lamp") != NULL);
    ASSERT_TRUE(strstr(pbuf, "privacy, profile, vault, os, iot") != NULL);

    /* Visual grounding rule still locks ALLOWED_INTENTS to reply */
    char pbuf_vis[4096];
    rosie_chat_build_prompt_ctx_ex(&cs, "What is here?", "none", NULL, NULL,
                                   self_ctx, "A blue button", pbuf_vis, sizeof(pbuf_vis));
    ASSERT_TRUE(strstr(pbuf_vis, "ALLOWED_INTENTS: reply\n") != NULL);

    /* Parse all 5 new structured intents cleanly */
    RosieChatReply rep;
    ASSERT_TRUE(rosie_chat_parse_reply(
        "{\"intent\":\"privacy\",\"arg\":\"incognito_on\",\"say\":\"Gizli mod acildi.\"}", &rep));
    ASSERT_STR_EQ(rep.privacy_op, "incognito_on");
    ASSERT_STR_EQ(rep.say, "Gizli mod acildi.");
    ASSERT_TRUE(rep.task[0] == '\0');

    ASSERT_TRUE(rosie_chat_parse_reply(
        "{\"intent\":\"profile\",\"arg\":\"set_voice:M1\",\"say\":\"Sesin M1 yapildi.\"}", &rep));
    ASSERT_STR_EQ(rep.profile_op, "set_voice:M1");

    ASSERT_TRUE(rosie_chat_parse_reply(
        "{\"intent\":\"vault\",\"arg\":\"search:wifi password\",\"say\":\"Kasada ariyorum.\"}", &rep));
    ASSERT_STR_EQ(rep.vault_op, "search:wifi password");

    ASSERT_TRUE(rosie_chat_parse_reply(
        "{\"intent\":\"os\",\"arg\":\"deeplink:settings.bluetooth\",\"say\":\"Bluetooth aciliyor.\"}", &rep));
    ASSERT_STR_EQ(rep.os_op, "deeplink:settings.bluetooth");

    ASSERT_TRUE(rosie_chat_parse_reply(
        "{\"intent\":\"iot\",\"arg\":\"Desk Lamp|turn_on\",\"say\":\"Masa lambasini aciyorum.\"}", &rep));
    ASSERT_STR_EQ(rep.iot_op, "Desk Lamp|turn_on");

    /* Early streaming TTS gate MUST suppress all 5 action intents and allow plain reply */
    ASSERT_TRUE(!rosie_chat_stream_can_speak_early("{\"intent\":\"privacy\",\"arg\":\"status\",\"say\":\"Checking"));
    ASSERT_TRUE(!rosie_chat_stream_can_speak_early("{\"intent\":\"profile\",\"arg\":\"whoami\",\"say\":\"You are"));
    ASSERT_TRUE(!rosie_chat_stream_can_speak_early("{\"intent\":\"vault\",\"arg\":\"open_private\",\"say\":\"Opening"));
    ASSERT_TRUE(!rosie_chat_stream_can_speak_early("{\"intent\":\"os\",\"arg\":\"known_dir:downloads\",\"say\":\"Opening"));
    ASSERT_TRUE(!rosie_chat_stream_can_speak_early("{\"intent\":\"iot\",\"arg\":\"Desk Lamp|toggle\",\"say\":\"Toggling"));
    ASSERT_TRUE(rosie_chat_stream_can_speak_early("{\"intent\":\"reply\",\"arg\":\"\",\"say\":\"Sure, happy to help"));

    /* Cleanup temp test files & dirs */
    m73_rm_file_quiet(cfg_path);
    m73_rm_file_quiet(iot_path);
    m73_rm_file_quiet(spk_path);
    m73_rm_file_quiet(audit_path);
    m73_rm_file_quiet(btok_path);
    char files_dir[320];
    snprintf(files_dir, sizeof(files_dir), "%s/files", tmp_root);
#ifdef _WIN32
    (void)RemoveDirectoryA(priv_dir);
    (void)RemoveDirectoryA(shared_dir);
    (void)RemoveDirectoryA(files_dir);
    (void)RemoveDirectoryA(tmp_root);
#else
    (void)rmdir(priv_dir);
    (void)rmdir(shared_dir);
    (void)rmdir(files_dir);
    (void)rmdir(tmp_root);
#endif
    return true;
}

typedef struct {
    int  turn;
    char last_prompt[4096];
    int  ha_calls;
    int  mqtt_calls;
    char last_ha_entity[64];
    char last_mqtt_topic[128];
    char last_spawned_exe[64];
    int  spawn_count;
} M76MockCtx;

static bool m76_llm_chat(void *ctx, const char *sys, const char *user, char *out, size_t cap) {
    M76MockCtx *m = (M76MockCtx *)ctx;
    (void)sys;
    rosie_strlcpy(m->last_prompt, user ? user : "", sizeof(m->last_prompt));
    m->turn++;
    if (m->turn == 1) {
        /* Intentionally reply WITHOUT emitting intent="memory" (simulates Qwen 3.5 9B bug!) */
        rosie_strlcpy(out, "{\"intent\":\"reply\",\"arg\":\"\",\"say\":\"Nice to meet you, Polat!\"}", cap);
    } else if (m->turn == 2) {
        rosie_strlcpy(out, "{\"intent\":\"reply\",\"arg\":\"\",\"say\":\"Got it, continuing.\"}", cap);
    } else if (m->turn == 3) {
        if (strstr(user, "VAULT_SYNTHESIS_CONTEXT") != NULL || strstr(user, "VAULT_FILES:") != NULL) {
            rosie_strlcpy(out, "{\"intent\":\"reply\",\"arg\":\"\",\"say\":\"Your vault has neaslator-runbook.md about deployment runbooks.\"}", cap);
        } else {
            rosie_strlcpy(out, "{\"intent\":\"vault\",\"arg\":\"search:everything\",\"say\":\"Checking your vault.\"}", cap);
        }
    } else if (m->turn == 4) {
        rosie_strlcpy(out, "{\"intent\":\"iot\",\"arg\":\"Office Lamp|turn_on\",\"say\":\"Turning on Office Lamp.\"}", cap);
    } else if (m->turn == 5) {
        rosie_strlcpy(out, "{\"intent\":\"iot\",\"arg\":\"Desk Strip|turn_on\",\"say\":\"Turning on Desk Strip.\"}", cap);
    } else {
        rosie_strlcpy(out, "{\"intent\":\"reply\",\"arg\":\"\",\"say\":\"Incognito reply.\"}", cap);
    }
    return true;
}

static bool m76_iot_mqtt_pub(void *ctx, const char *topic, const char *payload, bool retain) {
    M76MockCtx *m = (M76MockCtx *)ctx;
    (void)payload; (void)retain;
    m->mqtt_calls++;
    rosie_strlcpy(m->last_mqtt_topic, topic ? topic : "", sizeof(m->last_mqtt_topic));
    return true;
}

static bool m76_iot_ha_call(void *ctx, const char *dom, const char *svc,
                            const char *eid, const char *data) {
    M76MockCtx *m = (M76MockCtx *)ctx;
    (void)dom; (void)svc; (void)data;
    m->ha_calls++;
    rosie_strlcpy(m->last_ha_entity, eid ? eid : "", sizeof(m->last_ha_entity));
    return true;
}

static bool m76_os_probe(void *ctx, const char *exe) {
    (void)ctx;
    return exe && (strcmp(exe, "firefox") == 0 || strcmp(exe, "msedge.exe") == 0);
}

static bool m76_os_spawn(void *ctx, const char *wd, const char *const *argv,
                         bool wait_exit, int tmo, int *ec, char *so, size_t scap) {
    M76MockCtx *m = (M76MockCtx *)ctx;
    (void)wd; (void)wait_exit; (void)tmo; (void)so; (void)scap;
    if (ec) *ec = 0;
    m->spawn_count++;
    if (argv && argv[0]) rosie_strlcpy(m->last_spawned_exe, argv[0], sizeof(m->last_spawned_exe));
    return true;
}

static void m76_synth_voice(float *dst, size_t n, float f0_hz, float amp) {
    uint32_t st = 0x12345678u;
    for (size_t i = 0u; i < n; i++) {
        double t = (double)i / 16000.0;
        /* Natural syllable modulation + rich vocal harmonics + subtle consonant breath noise */
        double env = 0.55 + 0.45 * sin(2.0 * 3.141592653589793 * 3.2 * t);
        double f   = (double)f0_hz * (1.0 + 0.04 * sin(2.0 * 3.141592653589793 * 1.7 * t));
        double s   = sin(2.0 * 3.141592653589793 * f * t)
                   + 0.50 * sin(2.0 * 3.141592653589793 * (f * 2.0) * t)
                   + 0.30 * sin(2.0 * 3.141592653589793 * (f * 3.0) * t)
                   + 0.18 * sin(2.0 * 3.141592653589793 * (f * 5.0) * t);
        st = st * 1664525u + 1013904223u;
        double breath = ((double)((int32_t)(st >> 16) - 32768) / 32768.0) * 0.06;
        dst[i] = (float)((s * 0.45 + breath) * env * (double)amp);
    }
}

static bool test_core_m76_m77_real_human_vault_identity_iot_runtime(void) {
    char root[256];
    snprintf(root, sizeof(root), "/tmp/rosie_m76_test_%llu",
             (unsigned long long)(rosie_time_monotonic_us() & 0xFFFFFFFFULL));
    ASSERT_TRUE(rosie_fs_mkdir_p(root));

    char owner_dir[320], shared_dir[320], spk_path[320], iot_path[320], rb_path[384], wifi_path[384];
    snprintf(owner_dir,  sizeof(owner_dir),  "%s/files/owner", root);
    snprintf(shared_dir, sizeof(shared_dir), "%s/files/everyone", root);
    snprintf(spk_path,   sizeof(spk_path),   "%s/speakers.json", root);
    snprintf(iot_path,   sizeof(iot_path),   "%s/iot.json", root);
    snprintf(rb_path,    sizeof(rb_path),    "%s/neaslator-runbook.md", owner_dir);
    snprintf(wifi_path,  sizeof(wifi_path),  "%s/wifi.txt", shared_dir);
    ASSERT_TRUE(rosie_fs_mkdir_p(owner_dir));
    ASSERT_TRUE(rosie_fs_mkdir_p(shared_dir));

    const char *runbook = "# Neaslator Deployment Runbook\nProduction Kubernetes rollout checklist for Polat.\n";
    const char *wifi    = "Guest Wi-Fi SSID: HomeGuest5G\n";
    ASSERT_TRUE(rosie_fs_write_atomic_mode(rb_path, runbook, strlen(runbook), 0600u));
    ASSERT_TRUE(rosie_fs_write_atomic_mode(wifi_path, wifi, strlen(wifi), 0600u));

    /* 1. VAD Silence-Trimmed Biometric Voice ID + Owner Rename ("You" -> "Polat") */
    RosieSpeakerEncoder *enc = rosie_spk_encoder_new(NULL);
    ASSERT_TRUE(enc != NULL);
    RosieSpeakerVault sv;
    rosie_spk_vault_init(&sv);

    const size_t sr = 16000u;
    float *enroll_pcm = (float *)calloc(sr * 3u, sizeof(float));
    ASSERT_TRUE(enroll_pcm != NULL);
    m76_synth_voice(enroll_pcm, sr * 3u, 145.0f, 0.35f);
    ASSERT_TRUE(rosie_spk_enroll_pcm(enc, &sv, "You", enroll_pcm, sr * 3u) > 0u);
    ASSERT_TRUE(rosie_spk_vault_set_role(&sv, "You", ROSIE_ROLE_OWNER));
    ASSERT_TRUE(rosie_spk_vault_rename(&sv, "You", "Polat"));
    const RosieSpeakerProfile *own_p = rosie_spk_vault_find_owner(&sv, NULL);
    ASSERT_TRUE(own_p != NULL);
    ASSERT_STR_EQ(own_p->name, "Polat");
    ASSERT_EQ_INT((int)own_p->role, (int)ROSIE_ROLE_OWNER);
    ASSERT_TRUE(rosie_spk_vault_save(&sv, spk_path));

    /* 1.5s speech + 3.0s auto-stop trailing silence -> VAD must trim silence! */
    float *padded_long = (float *)calloc(sr * 4u + sr / 2u, sizeof(float));
    ASSERT_TRUE(padded_long != NULL);
    m76_synth_voice(padded_long, (size_t)(sr * 3u / 2u), 145.0f, 0.35f);
    RosieSpkIdResult id_long;
    (void)rosie_spk_identify_pcm_ex(enc, &sv, padded_long, sr * 4u + sr / 2u, NULL, NULL, &id_long);
    ASSERT_TRUE(id_long.duration_s >= 1.2f && id_long.duration_s <= 2.1f);
    ASSERT_STR_EQ(id_long.name, "Polat");

    /* 0.75s short "Yes." + 3.0s trailing silence -> VAD must report voiced duration < 1.2s! */
    float *padded_short = (float *)calloc(sr * 3u + sr * 3u / 4u, sizeof(float));
    ASSERT_TRUE(padded_short != NULL);
    m76_synth_voice(padded_short, (size_t)(sr * 3u / 4u), 145.0f, 0.35f);
    RosieSpkIdResult id_short;
    (void)rosie_spk_identify_pcm_ex(enc, &sv, padded_short, sr * 3u + sr * 3u / 4u, NULL, NULL, &id_short);
    ASSERT_TRUE(id_short.duration_s > 0.4f && id_short.duration_s < 1.2f);

    /* Pure silence (4.0s) -> must NOT match any speaker and report ~0s voiced duration */
    float *pure_sil = (float *)calloc(sr * 4u, sizeof(float));
    ASSERT_TRUE(pure_sil != NULL);
    RosieSpkIdResult id_sil;
    RosieSpkMatchTier sil_tier = rosie_spk_identify_pcm_ex(enc, &sv, pure_sil, sr * 4u, NULL, NULL, &id_sil);
    ASSERT_EQ_INT((int)sil_tier, (int)ROSIE_SPK_MATCH_NONE);
    ASSERT_TRUE(id_sil.duration_s < 0.05f);

    /* 2. Renamed Owner ("Polat") Vault Authz + Inventory + 0-Hit Overview Fallback */
    RosieAuthzCtx polat_ctx, guest_ctx;
    rosie_authz_ctx_init(&polat_ctx, "Polat", ROSIE_ROLE_OWNER, root);
    rosie_authz_ctx_init(&guest_ctx, "Guest", ROSIE_ROLE_SANDBOX, root);
    char canon[512] = "";
    ASSERT_EQ_INT((int)rosie_authz_check_path(&polat_ctx, rb_path, ROSIE_OP_READ, canon, sizeof(canon), NULL, 0u),
                  (int)ROSIE_AUTHZ_ALLOW);
    ASSERT_EQ_INT((int)rosie_authz_check_path(&guest_ctx, rb_path, ROSIE_OP_READ, canon, sizeof(canon), NULL, 0u),
                  (int)ROSIE_AUTHZ_DENY);

    RosieVaultFileInfo pfiles[8], gfiles[8];
    size_t pn = rosie_vault_rag_list_files(&polat_ctx, NULL, pfiles, 8u);
    size_t gn = rosie_vault_rag_list_files(&guest_ctx, NULL, gfiles, 8u);
    ASSERT_EQ_INT((int)pn, 2);
    ASSERT_EQ_INT((int)gn, 0);

    char ovw[1024] = "";
    ASSERT_TRUE(rosie_runtime_vault_search_or_overview(&polat_ctx, NULL, "what files are in my personal vault?", ovw, sizeof(ovw)) > 0u);
    ASSERT_TRUE(strstr(ovw, "neaslator-runbook.md") != NULL);
    ASSERT_TRUE(strstr(ovw, "Neaslator Deployment Runbook") != NULL);

    /* 3. SmartThings-Grade Simultaneous Dual MQTT + Home Assistant + Auto-Discovery */
    RosieIotConfig icfg;
    rosie_iot_config_init(&icfg);
    icfg.mqtt_enabled = true;
    icfg.ha_enabled   = true;
    rosie_strlcpy(icfg.mqtt_host, "192.168.1.20", sizeof(icfg.mqtt_host));
    icfg.mqtt_port = 1883;
    rosie_strlcpy(icfg.ha_url, "http://homeassistant.local:8123", sizeof(icfg.ha_url));
    rosie_iot_config_sync_flags(&icfg);
    ASSERT_EQ_INT((int)icfg.backend, (int)ROSIE_IOT_BACKEND_BOTH);
    ASSERT_TRUE(icfg.enabled && icfg.mqtt_enabled && icfg.ha_enabled);

    const char *ha_states =
        "["
        "  {\"entity_id\":\"light.office_lamp\",\"state\":\"off\",\"attributes\":{\"friendly_name\":\"Office Lamp\"}},"
        "  {\"entity_id\":\"switch.coffee_maker\",\"state\":\"off\",\"attributes\":{\"friendly_name\":\"Coffee Maker\"}},"
        "  {\"entity_id\":\"sun.sun\",\"state\":\"above_horizon\",\"attributes\":{\"friendly_name\":\"Sun\"}}"
        "]";
    ASSERT_EQ_INT((int)rosie_iot_discover_ha_states_json(&icfg, ha_states), 2);

    const char *mqtt_disc =
        "{\"name\":\"Desk Strip\",\"unique_id\":\"desk_strip_1\",\"command_topic\":\"home/office/desk_strip/set\"}";
    ASSERT_EQ_INT((int)rosie_iot_discover_mqtt_payload(&icfg, "homeassistant/light/desk_strip/config", mqtt_disc), 1);

    const char *z2m_disc =
        "[{\"ieee_address\":\"0x00158d\",\"friendly_name\":\"Hall Plug\",\"type\":\"Router\","
        "\"definition\":{\"description\":\"Smart plug\",\"exposes\":[{\"type\":\"switch\"}]}}]";
    ASSERT_EQ_INT((int)rosie_iot_discover_mqtt_payload(&icfg, "zigbee2mqtt/bridge/devices", z2m_disc), 1);
    ASSERT_EQ_INT((int)icfg.device_count, 4);

    ASSERT_TRUE(rosie_iot_config_save(iot_path, &icfg));
    RosieIotConfig iload;
    ASSERT_TRUE(rosie_iot_config_load(iot_path, &iload));
    ASSERT_TRUE(iload.mqtt_enabled && iload.ha_enabled && iload.backend == ROSIE_IOT_BACKEND_BOTH);
    ASSERT_EQ_INT((int)iload.device_count, 4);
    rosie_iot_config_clear(&icfg);
    rosie_iot_config_clear(&iload);

    /* 4. Deterministic Multilingual Personal-Fact Capture (EN + TR + Anti-FP) */
    char fk[32] = "", fv[64] = "";
    ASSERT_TRUE(rosie_runtime_extract_personal_fact("My name is Polat.", fk, sizeof(fk), fv, sizeof(fv)));
    ASSERT_STR_EQ(fk, "name");
    ASSERT_STR_EQ(fv, "Polat");
    ASSERT_TRUE(!rosie_runtime_extract_personal_fact("Benim ad\xC4\xB1m Polat, nas\xC4\xB1ls\xC4\xB1n?", fk, sizeof(fk), fv, sizeof(fv)));
    ASSERT_TRUE(rosie_runtime_extract_personal_fact("Benim ad\xC4\xB1m Polat.", fk, sizeof(fk), fv, sizeof(fv)));
    ASSERT_STR_EQ(fv, "Polat");
    ASSERT_TRUE(rosie_runtime_extract_personal_fact("Bana Polat de.", fk, sizeof(fk), fv, sizeof(fv)));
    ASSERT_STR_EQ(fv, "Polat");
    ASSERT_TRUE(!rosie_runtime_extract_personal_fact("What is my name?", fk, sizeof(fk), fv, sizeof(fv)));
    ASSERT_TRUE(!rosie_runtime_extract_personal_fact("I am fine today.", fk, sizeof(fk), fv, sizeof(fv)));
    ASSERT_TRUE(!rosie_runtime_extract_personal_fact("Bana bir kahve yap.", fk, sizeof(fk), fv, sizeof(fv)));

    /* 5. Portable OS App Launcher (Linux + Win32 + Injection Block + RBAC) */
    M76MockCtx mctx;
    memset(&mctx, 0, sizeof(mctx));
    RosieOsActionsHost lx_host = { .os_name = "linux", .probe_exe = m76_os_probe, .spawn_argv = m76_os_spawn };
    RosieOsActionsHost win_host = { .os_name = "win32", .probe_exe = m76_os_probe, .spawn_argv = m76_os_spawn };
    RosieOsActions oa_lx, oa_win;
    rosie_os_actions_init(&oa_lx, &lx_host, &mctx);
    rosie_os_actions_init(&oa_win, &win_host, &mctx);
    RosieOsActionResult ores;
    ASSERT_TRUE(rosie_os_launch_app(&oa_lx, &polat_ctx, "browser", &ores));
    ASSERT_STR_EQ(mctx.last_spawned_exe, "firefox");
    ASSERT_TRUE(rosie_os_launch_app(&oa_win, &polat_ctx, "browser", &ores));
    ASSERT_STR_EQ(mctx.last_spawned_exe, "msedge.exe");
    ASSERT_TRUE(!rosie_os_launch_app(&oa_lx, &polat_ctx, "firefox; rm -rf /", &ores));
    ASSERT_TRUE(!rosie_os_launch_app(&oa_lx, &guest_ctx, "browser", &ores));

    /* 6. Full Multi-Turn Portable RosieRuntime E2E (Name Capture + <1.2s Continuity + Vault + Dual IoT + Incognito) */
    RosieIotTransport mock_tr = {
        .name = "m76-dual-mock",
        .ctx = &mctx,
        .mqtt_publish = m76_iot_mqtt_pub,
        .ha_call_service = m76_iot_ha_call
    };
    RosieRuntimeHost rhost;
    memset(&rhost, 0, sizeof(rhost));
    rhost.ctx               = &mctx;
    rhost.llm_chat          = m76_llm_chat;
    rhost.os_host           = &lx_host;
    rhost.os_host_ctx       = &mctx;
    rhost.iot_transport     = &mock_tr;
    rhost.iot_transport_ctx = &mctx;

    RosieRuntime rt;
    ASSERT_TRUE(rosie_runtime_init(&rt, root, iot_path, &rhost));
    ASSERT_STR_EQ(rt.identity.session_owner, "Polat");

    RosieChatReply rep;
    RosieTurnOutcome tout;
    ASSERT_TRUE(rosie_runtime_chat_turn(&rt, padded_long, sr * 4u + sr / 2u,
                                        "My name is Polat.", "en", enc, &rep, &tout));
    ASSERT_EQ_INT((int)tout.effective_role, (int)ROSIE_ROLE_OWNER);
    ASSERT_STR_EQ(tout.turn_speaker, "Polat");

    ASSERT_TRUE(rosie_runtime_chat_turn(&rt, padded_short, sr * 3u + sr * 3u / 4u,
                                        "Yes.", "en", enc, &rep, &tout));
    ASSERT_EQ_INT((int)tout.effective_role, (int)ROSIE_ROLE_OWNER);

    ASSERT_TRUE(rosie_runtime_chat_turn(&rt, NULL, 0u,
                                        "What files do I have in my personal vault?", "en", enc, &rep, &tout));
    ASSERT_TRUE(strstr(mctx.last_prompt, "VAULT_FILES:") != NULL);
    ASSERT_TRUE(strstr(mctx.last_prompt, "neaslator-runbook.md") != NULL);
    ASSERT_TRUE(strstr(mctx.last_prompt, "Polat") != NULL);

    ASSERT_TRUE(rosie_runtime_chat_turn(&rt, NULL, 0u, "Turn on Office Lamp", "en", enc, &rep, &tout));
    ASSERT_EQ_INT(mctx.ha_calls, 1);
    ASSERT_STR_EQ(mctx.last_ha_entity, "light.office_lamp");
    ASSERT_TRUE(rosie_runtime_chat_turn(&rt, NULL, 0u, "Turn on Desk Strip", "en", enc, &rep, &tout));
    ASSERT_EQ_INT(mctx.mqtt_calls, 1);
    ASSERT_STR_EQ(mctx.last_mqtt_topic, "home/office/desk_strip/set");

    rosie_runtime_set_privacy(&rt, true, true, 10, 23, 7);
    ASSERT_TRUE(rosie_runtime_chat_turn(&rt, NULL, 0u, "My name is SecretSpy.", "en", enc, &rep, &tout));
    ASSERT_TRUE(strstr(mctx.last_prompt, "VAULT_FILES:") == NULL);
    ASSERT_TRUE(strstr(mctx.last_prompt, "USER_MEMORY:") == NULL);

    char mem_path[320];
    snprintf(mem_path, sizeof(mem_path), "%s/memory.jsonl", root);
    size_t mlen = 0u;
    char *mraw = rosie_fs_read_file(mem_path, &mlen);
    ASSERT_TRUE(mraw != NULL && strstr(mraw, "Polat") != NULL);
    ASSERT_TRUE(strstr(mraw, "SecretSpy") == NULL);
    free(mraw);

    rosie_runtime_clear(&rt);
    rosie_spk_vault_clear(&sv);
    rosie_spk_encoder_free(enc);
    free(enroll_pcm);
    free(padded_long);
    free(padded_short);
    free(pure_sil);

    m73_rm_file_quiet(rb_path);
    m73_rm_file_quiet(wifi_path);
    m73_rm_file_quiet(spk_path);
    m73_rm_file_quiet(iot_path);
    m73_rm_file_quiet(mem_path);
    return true;
}

/* =========================================================================
 * Milestone 78: Universal 10-Domain OS Control Plane, HAL, RBAC & Runtime E2E
 * ========================================================================= */

typedef struct {
    int  probe_calls;
    int  exec_calls;
    char last_verb[48];
    char last_arg1[128];
    char last_arg2[128];
    int  llm_mode;
} M78MockCtx;

static uint32_t m78_hal_probe(void *ctx, RosieOsEnvInfo *out) {
    M78MockCtx *m = (M78MockCtx *)ctx;
    if (m) m->probe_calls++;
    memset(out, 0, sizeof(*out));
    rosie_strlcpy(out->os_name, "mock-os", sizeof(out->os_name));
    rosie_strlcpy(out->desktop_env, "hyprland", sizeof(out->desktop_env));
    rosie_strlcpy(out->audio_backend, "wpctl", sizeof(out->audio_backend));
    rosie_strlcpy(out->net_backend, "nmcli", sizeof(out->net_backend));
    rosie_strlcpy(out->svc_backend, "systemd", sizeof(out->svc_backend));
    out->caps = ROSIE_OSCAP_ALL;
    return out->caps;
}

static bool m78_hal_exec(void *ctx, const RosieOsEnvInfo *env,
                         const char *verb, const char *arg1, const char *arg2,
                         RosieOsCtrlResult *res) {
    (void)env;
    M78MockCtx *m = (M78MockCtx *)ctx;
    if (m) {
        m->exec_calls++;
        rosie_strlcpy(m->last_verb, verb ? verb : "", sizeof(m->last_verb));
        rosie_strlcpy(m->last_arg1, arg1 ? arg1 : "", sizeof(m->last_arg1));
        rosie_strlcpy(m->last_arg2, arg2 ? arg2 : "", sizeof(m->last_arg2));
    }
    rosie_strlcpy(res->backend, "mock-hal", sizeof(res->backend));
    snprintf(res->summary, sizeof(res->summary), "Executed %s (%s)", verb ? verb : "", arg1 ? arg1 : "");
    rosie_strlcpy(res->data, "mock-data", sizeof(res->data));
    res->ok = true;
    return true;
}

static bool m78_llm_chat(void *ctx, const char *sys_prompt, const char *user_prompt,
                         char *out, size_t out_cap) {
    (void)sys_prompt;
    M78MockCtx *m = (M78MockCtx *)ctx;
    if (!m || !out || out_cap == 0u) return false;
    if (m->llm_mode == 1) {
        /* Model returns structured OS control intent for volume */
        rosie_strlcpy(out, "{\"intent\":\"os\",\"arg\":\"sys:sys.audio.volume|55\",\"say\":\"Setting volume.\"}", out_cap);
        return true;
    }
    if (m->llm_mode == 2) {
        /* Model returns destructive Tier-2 OS intent without confirmation */
        rosie_strlcpy(out, "{\"intent\":\"os\",\"arg\":\"sys:sys.power.sleep\",\"say\":\"Sleeping now.\"}", out_cap);
        return true;
    }
    if (user_prompt && strstr(user_prompt, "os_control:") != NULL) {
        rosie_strlcpy(out, "{\"intent\":\"reply\",\"arg\":\"\",\"say\":\"OS capabilities visible.\"}", out_cap);
        return true;
    }
    rosie_strlcpy(out, "{\"intent\":\"reply\",\"arg\":\"\",\"say\":\"ok\"}", out_cap);
    return true;
}

static bool test_core_m78_universal_os_control_plane(void) {
    char root[256];
#ifdef _WIN32
    const char *tmp_base = getenv("TEMP");
    if (!tmp_base || !*tmp_base) tmp_base = ".";
#else
    const char *tmp_base = "/tmp";
#endif
    snprintf(root, sizeof(root), "%s/rosie_m78_test_%llu",
             tmp_base, (unsigned long long)(rosie_time_monotonic_us() & 0xFFFFFFFFULL));
    ASSERT_TRUE(rosie_fs_mkdir_p(root));

    char audit_path[320];
    snprintf(audit_path, sizeof(audit_path), "%s/audit.jsonl", root);

    /* 1. Mock HAL Probe, Capability Digest & Verb/Safety Validators */
    M78MockCtx m;
    memset(&m, 0, sizeof(m));
    RosieOsControlHal hal = { .name = "mock-hal", .probe_env = m78_hal_probe, .exec_verb = m78_hal_exec };
    RosieOsControl ctrl;
    rosie_os_ctrl_init(&ctrl, &hal, &m);
    rosie_strlcpy(ctrl.audit_path, audit_path, sizeof(ctrl.audit_path));

    char caps_buf[256] = "";
    ASSERT_TRUE(rosie_os_ctrl_format_caps(&ctrl, caps_buf, sizeof(caps_buf)) > 0u);
    ASSERT_TRUE(strstr(caps_buf, "os_control:") != NULL);
    ASSERT_TRUE(strstr(caps_buf, "audio=wpctl") != NULL);
    ASSERT_EQ_INT(m.probe_calls, 1);

    ASSERT_TRUE(rosie_os_ctrl_is_valid_verb("sys.health"));
    ASSERT_TRUE(rosie_os_ctrl_is_valid_verb("sys.audio.volume"));
    ASSERT_TRUE(rosie_os_ctrl_is_valid_verb("sys.win.workspace"));
    ASSERT_TRUE(!rosie_os_ctrl_is_valid_verb("sys.rm_rf"));
    ASSERT_TRUE(!rosie_os_ctrl_is_valid_verb("shell.exec"));

    ASSERT_TRUE(rosie_os_ctrl_requires_tier2("sys.power.sleep", NULL));
    ASSERT_TRUE(rosie_os_ctrl_requires_tier2("sys.proc.kill", "spotify"));
    ASSERT_TRUE(rosie_os_ctrl_requires_tier2("sys.svc.restart", "nginx"));
    ASSERT_TRUE(rosie_os_ctrl_requires_tier2("sys.net.wifi", "off"));
    ASSERT_TRUE(!rosie_os_ctrl_requires_tier2("sys.health", NULL));
    ASSERT_TRUE(!rosie_os_ctrl_requires_tier2("sys.audio.volume", "40"));

    ASSERT_TRUE(rosie_os_ctrl_is_protected_process("systemd"));
    ASSERT_TRUE(rosie_os_ctrl_is_protected_process("Hyprland"));
    ASSERT_TRUE(rosie_os_ctrl_is_protected_process("csrss.exe"));
    ASSERT_TRUE(rosie_os_ctrl_is_protected_process("rosie"));
    ASSERT_TRUE(!rosie_os_ctrl_is_protected_process("spotify"));

    /* 2. All 10 Domains + 3-Tier RBAC + Injection Blocking + Audit Logging */
    RosieAuthzCtx owner, owner_t2, guest;
    rosie_authz_ctx_init(&owner,    "Polat", ROSIE_ROLE_OWNER,   root);
    rosie_authz_ctx_init(&owner_t2, "Polat", ROSIE_ROLE_OWNER,   root);
    owner_t2.tier2_confirmed = true;
    rosie_authz_ctx_init(&guest,    "Guest", ROSIE_ROLE_CONTACT, root);

    static const struct { const char *v; const char *a1; const char *a2; } k_10_domains[] = {
        { "sys.audio.volume",  "40",             NULL },
        { "sys.display.list",  NULL,             NULL },
        { "sys.net.status",    NULL,             NULL },
        { "sys.bt.status",     NULL,             NULL },
        { "sys.power.battery", NULL,             NULL },
        { "sys.win.workspace", "2",              NULL },
        { "sys.health",        NULL,             NULL },
        { "sys.proc.list",     "firefox",        NULL },
        { "sys.svc.status",    "rosie.service",  NULL },
        { "sys.clip.write",    "Hello M78",      NULL },
        { "sys.dnd",           "on",             NULL },
        { "sys.timer",         "300",            "Tea" }
    };
    RosieOsCtrlResult sr;
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_10_domains); i++) {
        ASSERT_TRUE(rosie_os_ctrl_exec(&ctrl, &owner, k_10_domains[i].v, k_10_domains[i].a1, k_10_domains[i].a2, &sr));
        ASSERT_EQ_INT((int)sr.authz, (int)ROSIE_AUTHZ_ALLOW);
        ASSERT_STR_EQ(m.last_verb, k_10_domains[i].v);
    }
    ASSERT_EQ_INT(m.exec_calls, (int)ROSIE_ARRAY_LEN(k_10_domains));

    /* Guest denied, injection denied, Tier-3 protected kill denied, Tier-2 requires confirm */
    int calls_before = m.exec_calls;
    ASSERT_TRUE(!rosie_os_ctrl_exec(&ctrl, &guest, "sys.health", NULL, NULL, &sr));
    ASSERT_EQ_INT((int)sr.authz, (int)ROSIE_AUTHZ_DENY);
    ASSERT_TRUE(!rosie_os_ctrl_exec(&ctrl, &owner_t2, "sys.proc.kill", "1", NULL, &sr));
    ASSERT_EQ_INT((int)sr.authz, (int)ROSIE_AUTHZ_DENY);
    ASSERT_TRUE(!rosie_os_ctrl_exec(&ctrl, &owner_t2, "sys.proc.kill", "systemd", NULL, &sr));
    ASSERT_EQ_INT((int)sr.authz, (int)ROSIE_AUTHZ_DENY);
    ASSERT_TRUE(!rosie_os_ctrl_exec(&ctrl, &owner_t2, "sys.svc.status", "rosie; id", NULL, &sr));
    ASSERT_EQ_INT((int)sr.authz, (int)ROSIE_AUTHZ_DENY);
    ASSERT_TRUE(!rosie_os_ctrl_exec(&ctrl, &owner, "sys.power.sleep", NULL, NULL, &sr));
    ASSERT_EQ_INT((int)sr.authz, (int)ROSIE_AUTHZ_NEEDS_TIER2);
    ASSERT_EQ_INT(m.exec_calls, calls_before);

    ASSERT_TRUE(rosie_os_ctrl_exec(&ctrl, &owner_t2, "sys.power.sleep", NULL, NULL, &sr));
    ASSERT_EQ_INT((int)sr.authz, (int)ROSIE_AUTHZ_ALLOW);
    ASSERT_EQ_INT(m.exec_calls, calls_before + 1);

    /* 3. ActionBus 4-Way Fast-Path Routing + Dispatch */
    RosieActionBus bus;
    rosie_action_bus_init(&bus);
    bus.os_ctrl = &ctrl;
    rosie_strlcpy(bus.audit_path, audit_path, sizeof(bus.audit_path));

    RosieRouteDecision rd;
    rosie_action_bus_route(&bus, "What is my system health?", &rd);
    ASSERT_EQ_INT((int)rd.kind, (int)ROSIE_ROUTE_FAST_PATH);
    ASSERT_STR_EQ(rd.verb, "sys.health");

    rosie_action_bus_route(&bus, "Check my battery level", &rd);
    ASSERT_EQ_INT((int)rd.kind, (int)ROSIE_ROUTE_FAST_PATH);
    ASSERT_STR_EQ(rd.verb, "sys.power.battery");

    RosieActionReq areq;
    RosieActionRes ares;
    memset(&areq, 0, sizeof(areq));
    rosie_strlcpy(areq.verb, "sys.disk", sizeof(areq.verb));
    ASSERT_TRUE(rosie_action_bus_dispatch(&bus, &owner, &areq, &ares));
    ASSERT_STR_EQ(ares.layer, "L1-Sys");
    ASSERT_TRUE(strstr(ares.output, "Executed sys.disk") != NULL);

    /* 4. Portable C17 Bounded Recursive File Search (skips .git, matches case-insensitively) */
    char sub_ok[320], sub_git[320], f_ok[384], f_git[384];
    snprintf(sub_ok,  sizeof(sub_ok),  "%s/docs", root);
    snprintf(sub_git, sizeof(sub_git), "%s/.git", root);
    ASSERT_TRUE(rosie_fs_mkdir_p(sub_ok));
    ASSERT_TRUE(rosie_fs_mkdir_p(sub_git));
    snprintf(f_ok,  sizeof(f_ok),  "%s/Quarterly_Budget_2026.txt", sub_ok);
    snprintf(f_git, sizeof(f_git), "%s/Budget_Secret.txt", sub_git);
    ASSERT_TRUE(rosie_fs_write_atomic_mode(f_ok,  "ok", 2u, 0600u));
    ASSERT_TRUE(rosie_fs_write_atomic_mode(f_git, "skip", 4u, 0600u));
    char found_buf[512] = "";
    size_t nfound = rosie_os_ctrl_find_files(root, "budget", found_buf, sizeof(found_buf));
    ASSERT_EQ_INT((int)nfound, 1);
    ASSERT_TRUE(strstr(found_buf, "Quarterly_Budget_2026.txt") != NULL);
    ASSERT_TRUE(strstr(found_buf, "Budget_Secret.txt") == NULL);

    /* 5. Real Native Host Probe + Telemetry + Disk + Battery (portable on Linux & Win32!) */
    RosieOsControl native_ctrl;
    rosie_os_ctrl_init(&native_ctrl, NULL, NULL);
    uint32_t ncaps = rosie_os_ctrl_probe(&native_ctrl, NULL);
    ASSERT_TRUE((ncaps & ROSIE_OSCAP_TELEMETRY) != 0u);
    ASSERT_TRUE(rosie_os_ctrl_exec(&native_ctrl, &owner, "sys.health", NULL, NULL, &sr));
    ASSERT_TRUE(sr.ok && sr.summary[0] != '\0');
    ASSERT_TRUE(rosie_os_ctrl_exec(&native_ctrl, &owner, "sys.disk", NULL, NULL, &sr));
    ASSERT_TRUE(sr.ok && sr.summary[0] != '\0');
    ASSERT_TRUE(rosie_os_ctrl_exec(&native_ctrl, &owner, "sys.power.battery", NULL, NULL, &sr));
    ASSERT_TRUE(sr.ok && sr.summary[0] != '\0');

    /* 6. RosieRuntime End-to-End OS Control Wiring (Self-State + sys: Intent + Tier-2 Gate) */
    RosieRuntimeHost rhost;
    memset(&rhost, 0, sizeof(rhost));
    rhost.ctx      = &m;
    rhost.llm_chat = m78_llm_chat;
    RosieRuntime rt;
    ASSERT_TRUE(rosie_runtime_init(&rt, root, NULL, &rhost));
    /* Swap runtime's os_ctrl HAL to our deterministic mock for zero side effects */
    rosie_os_ctrl_init(&rt.os_ctrl, &hal, &m);
    rosie_strlcpy(rt.os_ctrl.audit_path, rt.audit_path, sizeof(rt.os_ctrl.audit_path));

    RosieChatReply rep;
    RosieTurnOutcome tout;
    m.llm_mode = 0;
    ASSERT_TRUE(rosie_runtime_chat_turn(&rt, NULL, 0u, "Hello Rosie", "en", NULL, &rep, &tout));
    ASSERT_STR_EQ(rep.say, "OS capabilities visible.");

    m.llm_mode = 1;
    ASSERT_TRUE(rosie_runtime_chat_turn(&rt, NULL, 0u, "Set volume to 55", "en", NULL, &rep, &tout));
    ASSERT_STR_EQ(m.last_verb, "sys.audio.volume");
    ASSERT_STR_EQ(m.last_arg1, "55");
    ASSERT_TRUE(strstr(rep.say, "Executed sys.audio.volume") != NULL);

    m.llm_mode = 2;
    int pre_sleep = m.exec_calls;
    ASSERT_TRUE(rosie_runtime_chat_turn(&rt, NULL, 0u, "Put my PC to sleep", "en", NULL, &rep, &tout));
    ASSERT_EQ_INT(m.exec_calls, pre_sleep);
    ASSERT_TRUE(strstr(rep.say, "confirmation") != NULL);

    /* 7. Tamper-evident audit log verification */
    size_t a_entries = 0u, a_bad = 0u;
    ASSERT_TRUE(rosie_audit_verify_file(audit_path, &a_entries, &a_bad));
    ASSERT_TRUE(a_entries >= 18u && a_bad == 0u);

    rosie_runtime_clear(&rt);
    m73_rm_file_quiet(f_ok);
    m73_rm_file_quiet(f_git);
    m73_rm_file_quiet(audit_path);
    return true;
}

/* =========================================================================
 * Milestone 79: Startup Short-Cue Owner Continuity & Single-Speaker Calibration
 * ========================================================================= */

static bool test_core_m79_startup_short_cue_and_calibration(void) {
    char root[256];
#ifdef _WIN32
    const char *tmp_base = getenv("TEMP");
    if (!tmp_base || !*tmp_base) tmp_base = ".";
#else
    const char *tmp_base = "/tmp";
#endif
    snprintf(root, sizeof(root), "%s/rosie_m79_test_%llu",
             tmp_base, (unsigned long long)(rosie_time_monotonic_us() & 0xFFFFFFFFULL));
    ASSERT_TRUE(rosie_fs_mkdir_p(root));

    /* 1. Fresh personal-desktop runtime MUST seed last_turn_speaker = session_owner
     * so a <1.2s first utterance after boot stays OWNER (never drops to sandbox!) */
    M78MockCtx m;
    memset(&m, 0, sizeof(m));
    RosieRuntimeHost rhost;
    memset(&rhost, 0, sizeof(rhost));
    rhost.ctx      = &m;
    rhost.llm_chat = m78_llm_chat;

    RosieRuntime rt;
    ASSERT_TRUE(rosie_runtime_init(&rt, root, NULL, &rhost));
    ASSERT_STR_EQ(rt.identity.session_owner, "You");
    ASSERT_STR_EQ(rt.identity.last_turn_speaker, "You");
    ASSERT_EQ_INT((int)rt.identity.last_turn_role, (int)ROSIE_ROLE_OWNER);

    /* Simulate a 0.6s short voice cue right after boot (before any prior long turn!) */
    RosieSpkIdResult short_spk;
    memset(&short_spk, 0, sizeof(short_spk));
    short_spk.duration_s = 0.6f;
    short_spk.tier       = ROSIE_SPK_MATCH_NONE;
    RosieTurnInput tin;
    memset(&tin, 0, sizeof(tin));
    tin.spk            = &short_spk;
    tin.utterance_text = "How are you?";
    tin.local_hour     = 14;
    tin.now_ms         = rt.identity.last_turn_ms + 3000LL;
    RosieTurnOutcome tout;
    rosie_identity_eval_turn(&rt.identity, &tin, &tout);
    ASSERT_EQ_INT((int)tout.effective_role, (int)ROSIE_ROLE_OWNER);
    ASSERT_STR_EQ(tout.turn_speaker, "You");

    /* 2. Single-speaker short-clip calibration: 1.5s owner clip MUST match HIGH (not double-bumped
     * to 0.73), while a distinct stranger voice MUST still be rejected! */
    RosieSpeakerEncoder *enc = rosie_spk_encoder_new(NULL);
    ASSERT_TRUE(enc != NULL);
    RosieSpeakerVault sv;
    rosie_spk_vault_init(&sv);
    const size_t sr = 16000u;
    float *enroll = (float *)calloc(sr * 3u, sizeof(float));
    float *short_owner = (float *)calloc(sr * 3u / 2u, sizeof(float));
    float *stranger = (float *)calloc(sr * 2u, sizeof(float));
    ASSERT_TRUE(enroll && short_owner && stranger);
    m76_synth_voice(enroll, sr * 3u, 145.0f, 0.35f);
    m76_synth_voice(short_owner, sr * 3u / 2u, 147.0f, 0.32f);
    m76_synth_voice(stranger, sr * 2u, 275.0f, 0.35f);

    ASSERT_TRUE(rosie_spk_enroll_pcm(enc, &sv, "Polat", enroll, sr * 3u) > 0u);
    ASSERT_TRUE(rosie_spk_vault_set_role(&sv, "Polat", ROSIE_ROLE_OWNER));

    RosieSpkIdResult r_own, r_str;
    ASSERT_EQ_INT((int)rosie_spk_identify_pcm_ex(enc, &sv, short_owner, sr * 3u / 2u, NULL, NULL, &r_own),
                  (int)ROSIE_SPK_MATCH_HIGH);
    ASSERT_STR_EQ(r_own.name, "Polat");
    ASSERT_TRUE(rosie_spk_identify_pcm_ex(enc, &sv, stranger, sr * 2u, NULL, NULL, &r_str) != ROSIE_SPK_MATCH_HIGH);

    /* 3. Weighted-centroid anchor match: 1-sample slot-0 MUST NOT veto a genuine match to a 20-sample cluster! */
    {
        const uint32_t D = 32u;
        float anc0[32] = {0}, clus[32] = {0}, query[32] = {0}, imp[32] = {0};
        anc0[0] = 1.0f;
        /* cluster at cos ~0.62 to anc0 (passes adapt), weight 20 */
        clus[0] = 0.62f; clus[1] = sqrtf(1.0f - 0.62f * 0.62f);
        /* query close to cluster (~0.92), but cos to 1-sample anc0 is only 0.45 (< 0.50!) */
        query[0] = 0.45f; query[1] = 0.85f; query[2] = sqrtf(1.0f - 0.45f * 0.45f - 0.85f * 0.85f);
        imp[15] = 1.0f; /* orthogonal stranger */

        RosieSpeakerVault mv;
        rosie_spk_vault_init(&mv);
        ASSERT_TRUE(rosie_spk_vault_enroll(&mv, "Polat", "onnx", anc0, D));
        ASSERT_TRUE(rosie_spk_vault_adapt(&mv, "Polat", "onnx", clus, D, true));
        mv.items[0].counts[1] = 20u;
        char mn[64] = "";
        float msim = 0.0f;
        ASSERT_EQ_INT((int)rosie_spk_vault_match_ex(&mv, "onnx", query, D, mn, sizeof(mn), &msim, NULL),
                      (int)ROSIE_SPK_MATCH_HIGH);
        ASSERT_STR_EQ(mn, "Polat");
        ASSERT_EQ_INT((int)rosie_spk_vault_match_ex(&mv, "onnx", imp, D, mn, sizeof(mn), &msim, NULL),
                      (int)ROSIE_SPK_MATCH_NONE);
        rosie_spk_vault_clear(&mv);
    }

    /* 4. Active solo verified owner MUST NOT be demoted to sandbox mid-session on a MEDIUM turn! */
    {
        RosieSessionAuth sa;
        rosie_identity_init(&sa, "/tmp/rosie_m80_solo", true);
        RosieSpkIdResult hi = {0}, med = {0};
        rosie_strlcpy(hi.name, "Polat", sizeof(hi.name));
        hi.role = ROSIE_ROLE_OWNER; hi.tier = ROSIE_SPK_MATCH_HIGH; hi.duration_s = 4.0f; hi.sim = 0.78f;
        med = hi; med.tier = ROSIE_SPK_MATCH_MEDIUM; med.sim = 0.64f;

        RosieTurnInput tin2 = {0};
        RosieTurnOutcome tout2 = {0};
        /* Cold MEDIUM before verification -> still asks for confirmation */
        tin2.spk = &med; tin2.utterance_text = "Open Drive"; tin2.now_ms = 10000;
        rosie_identity_eval_turn(&sa, &tin2, &tout2);
        ASSERT_TRUE(tout2.needs_cold_voice_confirm && tout2.effective_role == ROSIE_ROLE_SANDBOX);
        /* Verify HIGH once -> solo session owner is now Polat */
        tin2.spk = &hi; tin2.now_ms = 15000;
        rosie_identity_eval_turn(&sa, &tin2, &tout2);
        ASSERT_EQ_INT((int)tout2.effective_role, (int)ROSIE_ROLE_OWNER);
        /* Next turn 60s later in same solo session at MEDIUM -> stays OWNER (no adapt)! */
        tin2.spk = &med; tin2.now_ms = 75000;
        rosie_identity_eval_turn(&sa, &tin2, &tout2);
        ASSERT_EQ_INT((int)tout2.effective_role, (int)ROSIE_ROLE_OWNER);
        ASSERT_TRUE(!tout2.needs_cold_voice_confirm && !tout2.allow_voiceprint_adapt);
    }

    free(enroll);
    free(short_owner);
    free(stranger);
    rosie_spk_vault_clear(&sv);
    rosie_spk_encoder_free(enc);
    rosie_runtime_clear(&rt);
    return true;
}

static bool test_core_m83_os_gpu_spoken_top_and_ram_reclaim(void) {
    /* 1. sys.gpu + telemetry verb aliases must resolve cleanly in RosieOsControl */
    ASSERT_TRUE(rosie_os_ctrl_is_valid_verb("sys.gpu"));
    ASSERT_TRUE(rosie_os_ctrl_is_valid_verb("sys.vram"));
    ASSERT_TRUE(rosie_os_ctrl_is_valid_verb("sys.gpu.vram"));
    ASSERT_TRUE(rosie_os_ctrl_is_valid_verb("sys.gpu.status"));
    ASSERT_TRUE(rosie_os_ctrl_is_valid_verb("sys.ram"));
    ASSERT_TRUE(rosie_os_ctrl_is_valid_verb("sys.memory"));
    ASSERT_TRUE(rosie_os_ctrl_is_valid_verb("sys.cpu"));
    ASSERT_TRUE(!rosie_os_ctrl_is_valid_verb("sys.nonexistent_bogus"));

    /* 2. Execute sys.vram alias & sys.top against native OS HAL and ActionBus */
    RosieOsControl ctrl;
    rosie_os_ctrl_init(&ctrl, NULL, NULL);
    (void)rosie_os_ctrl_probe(&ctrl, NULL);

    RosieAuthzCtx authz;
    memset(&authz, 0, sizeof(authz));
    authz.role = ROSIE_ROLE_OWNER;
    rosie_strlcpy(authz.identity_id, "Polat", sizeof(authz.identity_id));
    authz.caps_mask = rosie_role_default_caps(ROSIE_ROLE_OWNER);

    RosieOsCtrlResult gpu_res;
    memset(&gpu_res, 0, sizeof(gpu_res));
    bool gpu_ok = rosie_os_ctrl_exec(&ctrl, &authz, "sys.vram", "", "", &gpu_res);
    /* Even on headless/CI without a DRM GPU, alias must NEVER fail as "unknown sys.* verb"! */
    ASSERT_TRUE(strstr(gpu_res.summary, "unknown sys") == NULL);
    ASSERT_TRUE(strstr(gpu_res.error, "unknown sys") == NULL);
    if (gpu_ok) {
        ASSERT_TRUE(strstr(gpu_res.summary, "VRAM") != NULL || strstr(gpu_res.summary, "GPU") != NULL);
    }

    /* 3. sys.top via ActionBus MUST produce a natural spoken summary with ZERO raw '\t' table lines */
    RosieActionBus bus;
    rosie_action_bus_init(&bus);
    bus.os_ctrl = &ctrl;

    RosieActionReq areq;
    memset(&areq, 0, sizeof(areq));
    rosie_strlcpy(areq.verb, "sys.top", sizeof(areq.verb));
    rosie_strlcpy(areq.arg1, "mem", sizeof(areq.arg1));

    RosieActionRes ares;
    memset(&ares, 0, sizeof(ares));
    ASSERT_TRUE(rosie_action_bus_dispatch(&bus, &authz, &areq, &ares));
    ASSERT_TRUE(ares.ok);
    ASSERT_TRUE(ares.output[0] != '\0');
    ASSERT_TRUE(strchr(ares.output, '\t') == NULL);
    ASSERT_TRUE(strstr(ares.output, "Top memory processes") != NULL);

    /* 4. Portable memory allocator arena/trim + TTS idle-unload safety on NULL/unloaded engine */
    rosie_mem_configure_arenas();
    rosie_mem_trim();
    ASSERT_TRUE(!rosie_tts_unload_idle(NULL, 180u));
    RosieTts *tts = rosie_tts_new(NULL);
    ASSERT_TRUE(tts != NULL);
    ASSERT_TRUE(!rosie_tts_unload_idle(tts, 180u));
    rosie_tts_free(tts);
    return true;
}

/* ---------- Milestone 84: Pluggable Providers, Models, Adaptive Controls & Router E2E ---------- */

typedef struct {
    int  call_count;
    int  scripted_status[8];
    const char *scripted_body[8];
    int  scripted_retry_after[8];
    char last_url[512];
    char last_auth[256];
    char last_body[8192];
    int  local_calls;
} M84MockHttp;

static bool m84_mock_send(RosieHttpTransport *self, const RosieHttpRequest *req, RosieHttpResponse *res) {
    M84MockHttp *m = (M84MockHttp *)self->ctx;
    rosie_http_response_clear(res);
    rosie_http_response_init(res);
    int idx = m->call_count < 8 ? m->call_count : 7;
    m->call_count++;

    rosie_strlcpy(m->last_url, req->url ? req->url : "", sizeof(m->last_url));
    m->last_auth[0] = '\0';
    for (size_t i = 0u; i < req->header_count; i++) {
        if (rosie_str_ieq(req->headers[i].name, "Authorization") ||
            rosie_str_ieq(req->headers[i].name, "x-api-key") ||
            rosie_str_ieq(req->headers[i].name, "x-goog-api-key")) {
            snprintf(m->last_auth, sizeof(m->last_auth), "%s=%s", req->headers[i].name, req->headers[i].value);
        }
    }
    if (req->body && req->body_len > 0u) {
        size_t cp = req->body_len < sizeof(m->last_body) - 1u ? req->body_len : sizeof(m->last_body) - 1u;
        memcpy(m->last_body, req->body, cp);
        m->last_body[cp] = '\0';
    } else {
        m->last_body[0] = '\0';
    }

    res->status_code    = m->scripted_status[idx] ? m->scripted_status[idx] : 200;
    res->retry_after_ms = m->scripted_retry_after[idx];
    res->ttft_ms        = 42;
    res->total_ms       = 88;
    const char *b = m->scripted_body[idx] ? m->scripted_body[idx] : "";
    if (res->status_code >= 400 || !req->on_chunk) {
        rosie_str_append(&res->body, b);
    } else {
        /* Split into small chunks to prove arbitrary chunk-boundary SSE & <think> parsing! */
        size_t blen = strlen(b);
        for (size_t off = 0u; off < blen; off += 11u) {
            size_t take = (blen - off < 11u) ? (blen - off) : 11u;
            if (!req->on_chunk(b + off, take, req->chunk_ud)) break;
        }
    }
    return true;
}

static bool m84_mock_local_fn(const RosieModelSpec *model, const RosieInferRequest *req,
                              RosieInferResult *res, void *ud) {
    (void)req;
    M84MockHttp *m = (M84MockHttp *)ud;
    m->local_calls++;
    rosie_str_append_fmt(&res->text, "LOCAL_FALLBACK:%s", model ? model->id : "none");
    return true;
}

static void m84_write_u32(FILE *f, uint32_t v) {
    uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    fwrite(b, 1u, 4u, f);
}
static void m84_write_u64(FILE *f, uint64_t v) {
    uint8_t b[8];
    for (int i = 0; i < 8; i++) b[i] = (uint8_t)((v >> (i * 8)) & 0xFFu);
    fwrite(b, 1u, 8u, f);
}
static void m84_write_str(FILE *f, const char *s) {
    uint64_t n = (uint64_t)strlen(s);
    m84_write_u64(f, n);
    fwrite(s, 1u, (size_t)n, f);
}

static bool test_core_m84_pluggable_providers_models_and_infer_router(void) {
    /* 1. Layer 1: Zero-VRAM pure-C17 GGUF v3 header introspector (model + companion mmproj) */
    char *tdir = rosie_user_runtime_dir();
    ASSERT_TRUE(tdir != NULL);
    char gguf_p[512], mmproj_p[512], reg_p[512];
    snprintf(gguf_p, sizeof(gguf_p), "%s/rosie_test_m84.gguf", tdir);
    snprintf(mmproj_p, sizeof(mmproj_p), "%s/rosie_test_m84_mmproj.gguf", tdir);
    snprintf(reg_p, sizeof(reg_p), "%s/rosie_test_m84_models.json", tdir);
    free(tdir);

    FILE *fg = fopen(gguf_p, "wb");
    ASSERT_TRUE(fg != NULL);
    fwrite("GGUF", 1u, 4u, fg);
    m84_write_u32(fg, 3u);
    m84_write_u64(fg, 0u);
    m84_write_u64(fg, 3u);
    m84_write_str(fg, "general.architecture"); m84_write_u32(fg, 8u); m84_write_str(fg, "qwen3");
    m84_write_str(fg, "qwen3.context_length"); m84_write_u32(fg, 4u); m84_write_u32(fg, 32768u);
    m84_write_str(fg, "tokenizer.chat_template"); m84_write_u32(fg, 8u); m84_write_str(fg, "{% if enable_thinking %}<think>{% endif %}");
    fclose(fg);

    FILE *fm = fopen(mmproj_p, "wb");
    ASSERT_TRUE(fm != NULL);
    fwrite("GGUF", 1u, 4u, fm);
    m84_write_u32(fm, 3u);
    m84_write_u64(fm, 0u);
    m84_write_u64(fm, 1u);
    m84_write_str(fm, "clip.has_vision_encoder"); m84_write_u32(fm, 7u);
    { uint8_t one = 1u; fwrite(&one, 1u, 1u, fm); }
    fclose(fm);

    RosieGgufInfo gi;
    ASSERT_TRUE(rosie_gguf_introspect_file(gguf_p, mmproj_p, &gi));
    ASSERT_STR_EQ(gi.architecture, "qwen3");
    ASSERT_EQ_INT(gi.context_length, 32768);
    ASSERT_TRUE(gi.has_thinking_template);
    ASSERT_TRUE(gi.has_vision_encoder);
    ASSERT_TRUE(!gi.has_audio_encoder);

    /* 2. Providers, Templates, Secret Masking & Model Re-Binding */
    RosieModelRegistry reg;
    rosie_model_registry_init(&reg);
    rosie_model_registry_sync_from_config(&reg, NULL);
    ASSERT_TRUE(rosie_model_registry_find_provider(&reg, "local") != NULL);
    ASSERT_TRUE(!rosie_model_registry_delete_provider(&reg, "local"));

    RosieProvider p_cer, p_groq, p_ant, p_gem;
    ASSERT_TRUE(rosie_provider_template_apply(&p_cer, "cerebras"));
    rosie_strlcpy(p_cer.api_key, "csk-supersecret1234567890abcd", sizeof(p_cer.api_key));
    ASSERT_TRUE(rosie_model_registry_upsert_provider(&reg, &p_cer));

    ASSERT_TRUE(rosie_provider_template_apply(&p_groq, "groq"));
    rosie_strlcpy(p_groq.api_key, "gsk-groqsecret9999xyz1", sizeof(p_groq.api_key));
    ASSERT_TRUE(rosie_model_registry_upsert_provider(&reg, &p_groq));

    ASSERT_TRUE(rosie_provider_template_apply(&p_ant, "anthropic"));
    rosie_strlcpy(p_ant.api_key, "sk-ant-secret-key-8888", sizeof(p_ant.api_key));
    ASSERT_TRUE(rosie_model_registry_upsert_provider(&reg, &p_ant));

    ASSERT_TRUE(rosie_provider_template_apply(&p_gem, "gemini"));
    rosie_strlcpy(p_gem.api_key, "AIzaSySecretKey9999", sizeof(p_gem.api_key));
    ASSERT_TRUE(rosie_model_registry_upsert_provider(&reg, &p_gem));

    char masked[64] = "";
    rosie_provider_mask_api_key(p_cer.api_key, masked, sizeof(masked));
    ASSERT_TRUE(strstr(masked, "csk-") != NULL && strstr(masked, "abcd") != NULL && strstr(masked, "supersecret") == NULL);

    /* Add custom models (text-only Cerebras Qwen, Vision Grok/Gemini, o3 reasoning) */
    RosieModelSpec m_qwen, m_o3, m_vis, m_claude, m_gem;
    rosie_model_spec_init_defaults(&m_qwen);
    rosie_strlcpy(m_qwen.id, "cer-qwen", sizeof(m_qwen.id));
    rosie_strlcpy(m_qwen.display_name, "Cerebras Qwen 235B", sizeof(m_qwen.display_name));
    rosie_strlcpy(m_qwen.provider_id, "cerebras", sizeof(m_qwen.provider_id));
    rosie_strlcpy(m_qwen.model_id, "qwen-3-235b-a22b-instruct-2507", sizeof(m_qwen.model_id));
    ASSERT_TRUE(rosie_model_apply_control(&m_qwen, "extra_params_json", "{\"service_tier\":\"auto\"}"));
    ASSERT_TRUE(!rosie_model_apply_control(&m_qwen, "extra_params_json", "not-a-json-object"));
    ASSERT_TRUE(rosie_model_registry_upsert_model(&reg, &m_qwen));

    rosie_model_spec_init_defaults(&m_o3);
    rosie_strlcpy(m_o3.id, "o3-mini", sizeof(m_o3.id));
    rosie_strlcpy(m_o3.display_name, "o3 Reasoning", sizeof(m_o3.display_name));
    rosie_strlcpy(m_o3.provider_id, "cerebras", sizeof(m_o3.provider_id));
    rosie_strlcpy(m_o3.model_id, "o3-mini", sizeof(m_o3.model_id));
    m_o3.thinking_mode = ROSIE_THINK_HIGH;
    ASSERT_TRUE(rosie_model_registry_upsert_model(&reg, &m_o3));

    rosie_model_spec_init_defaults(&m_vis);
    rosie_strlcpy(m_vis.id, "grok-vis", sizeof(m_vis.id));
    rosie_strlcpy(m_vis.display_name, "Grok Vision", sizeof(m_vis.display_name));
    rosie_strlcpy(m_vis.provider_id, "groq", sizeof(m_vis.provider_id));
    rosie_strlcpy(m_vis.model_id, "grok-2-vision-1212", sizeof(m_vis.model_id));
    ASSERT_TRUE(rosie_model_registry_upsert_model(&reg, &m_vis));

    rosie_model_spec_init_defaults(&m_claude);
    rosie_strlcpy(m_claude.id, "claude-sonnet", sizeof(m_claude.id));
    rosie_strlcpy(m_claude.provider_id, "anthropic", sizeof(m_claude.provider_id));
    rosie_strlcpy(m_claude.model_id, "claude-sonnet-4-20250514", sizeof(m_claude.model_id));
    m_claude.thinking_mode = ROSIE_THINK_MEDIUM;
    ASSERT_TRUE(rosie_model_registry_upsert_model(&reg, &m_claude));

    rosie_model_spec_init_defaults(&m_gem);
    rosie_strlcpy(m_gem.id, "gem-flash", sizeof(m_gem.id));
    rosie_strlcpy(m_gem.provider_id, "gemini", sizeof(m_gem.provider_id));
    rosie_strlcpy(m_gem.model_id, "gemini-2.5-flash", sizeof(m_gem.model_id));
    m_gem.thinking_mode = ROSIE_THINK_LOW;
    ASSERT_TRUE(rosie_model_registry_upsert_model(&reg, &m_gem));

    /* 3. Layer 4: Adaptive Control Builder invariants (STRICTLY ZERO "Text" button!) */
    RosieModelControl ctrls[ROSIE_MAX_MODEL_CONTROLS];
    const RosieModelSpec *mq_ptr = rosie_model_registry_find_model_c(&reg, "cer-qwen");
    size_t nc_q = rosie_model_build_controls(&reg, mq_ptr, true, ctrls, ROSIE_MAX_MODEL_CONTROLS);
    bool has_text_btn = false, has_gpu_ctrl = false, has_vis_ctrl = false, has_think_ctrl = false;
    for (size_t i = 0u; i < nc_q; i++) {
        if (strcmp(ctrls[i].key, "cap_text") == 0 || rosie_str_ieq(ctrls[i].label, "Text") ||
            rosie_str_ieq(ctrls[i].label, "Text Input")) has_text_btn = true;
        if (strcmp(ctrls[i].key, "gpu_layers") == 0) has_gpu_ctrl = true;
        if (strcmp(ctrls[i].key, "image_max_dim") == 0) has_vis_ctrl = true;
        if (strcmp(ctrls[i].key, "thinking_mode") == 0) has_think_ctrl = true;
    }
    ASSERT_TRUE(!has_text_btn);
    ASSERT_TRUE(!has_gpu_ctrl);   /* Cloud model hides local GGUF knobs */
    ASSERT_TRUE(!has_vis_ctrl);   /* Text-only model hides vision knobs */
    ASSERT_TRUE(has_think_ctrl);  /* Qwen3 auto-discovers Thinking */

    /* o3 with thinking=high MUST auto-hide temperature; switching to thinking=off MUST reveal temperature! */
    RosieModelSpec *mo3_ptr = rosie_model_registry_find_model(&reg, "o3-mini");
    size_t nc_o3 = rosie_model_build_controls(&reg, mo3_ptr, false, ctrls, ROSIE_MAX_MODEL_CONTROLS);
    bool o3_has_temp = false;
    for (size_t i = 0u; i < nc_o3; i++) if (strcmp(ctrls[i].key, "temperature") == 0) o3_has_temp = true;
    ASSERT_TRUE(!o3_has_temp);
    ASSERT_TRUE(rosie_model_apply_control(mo3_ptr, "thinking_mode", "off"));
    nc_o3 = rosie_model_build_controls(&reg, mo3_ptr, false, ctrls, ROSIE_MAX_MODEL_CONTROLS);
    for (size_t i = 0u; i < nc_o3; i++) if (strcmp(ctrls[i].key, "temperature") == 0) o3_has_temp = true;
    ASSERT_TRUE(o3_has_temp);

    /* Vision model MUST show image_max_dim & coord_space */
    const RosieModelSpec *mv_ptr = rosie_model_registry_find_model_c(&reg, "grok-vis");
    size_t nc_v = rosie_model_build_controls(&reg, mv_ptr, false, ctrls, ROSIE_MAX_MODEL_CONTROLS);
    bool v_has_edge = false, v_has_coord = false;
    for (size_t i = 0u; i < nc_v; i++) {
        if (strcmp(ctrls[i].key, "image_max_dim") == 0) v_has_edge = true;
        if (strcmp(ctrls[i].key, "coord_space") == 0) v_has_coord = true;
    }
    ASSERT_TRUE(v_has_edge && v_has_coord);

    /* Re-bind model freely between providers (cerebras -> groq) */
    ASSERT_TRUE(rosie_model_registry_rebind_model_provider(&reg, "o3-mini", "groq"));
    ASSERT_STR_EQ(rosie_model_registry_find_model_c(&reg, "o3-mini")->provider_id, "groq");

    /* Role binding validation: text-only model rejected for Vision role; Vision model accepted! */
    RosieRoleBinding rb_bad = { .primary_model_id = "cer-qwen", .override_thinking = -1, .override_temp = -1.0f };
    char berr[128] = "";
    ASSERT_TRUE(!rosie_model_registry_set_binding(&reg, ROSIE_MROLE_VISION, &rb_bad, berr, sizeof(berr)));
    ASSERT_TRUE(strstr(berr, "Vision") != NULL);

    RosieRoleBinding rb_vis = { .primary_model_id = "grok-vis", .override_thinking = -1, .override_temp = -1.0f };
    ASSERT_TRUE(rosie_model_registry_set_binding(&reg, ROSIE_MROLE_VISION, &rb_vis, berr, sizeof(berr)));

    /* Custom coord_space & image_max_dim MUST survive save -> load without family-default clobber! */
    RosieModelSpec *mv_mut = rosie_model_registry_find_model(&reg, "grok-vis");
    ASSERT_TRUE(mv_mut != NULL);
    mv_mut->coord_space = ROSIE_COORD_PIXELS;
    mv_mut->image_max_dim = 1024;

    /* Save (0600) + Reload + Masked public JSON check (ZERO raw secret leakage!) */
    ASSERT_TRUE(rosie_model_registry_save(&reg, reg_p));
    RosieStr pub;
    rosie_str_init(&pub, 1024u);
    rosie_model_registry_to_public_json(&reg, &pub);
    ASSERT_TRUE(strstr(pub.data, "csk-supersecret") == NULL);
    ASSERT_TRUE(strstr(pub.data, "cap_text") == NULL);
    rosie_str_clear(&pub);

    RosieModelRegistry reloaded;
    ASSERT_TRUE(rosie_model_registry_load(&reloaded, reg_p));
    ASSERT_TRUE(rosie_model_registry_find_provider(&reloaded, "cerebras") != NULL);
    ASSERT_STR_EQ(reloaded.bindings[ROSIE_MROLE_VISION].primary_model_id, "grok-vis");
    const RosieModelSpec *mv_rel = rosie_model_registry_find_model_c(&reloaded, "grok-vis");
    ASSERT_TRUE(mv_rel != NULL);
    ASSERT_EQ_INT((int)mv_rel->coord_space, (int)ROSIE_COORD_PIXELS);
    ASSERT_EQ_INT(mv_rel->image_max_dim, 1024);

    /* 4. Layer 1 Rich `/models` JSON parser (OpenRouter supported_parameters + input_modalities) */
    const char *or_json =
        "{\"data\":[{\"id\":\"x-ai/grok-2-vision-1212\",\"name\":\"Grok 2 Vision\",\"context_length\":32768,"
        "\"architecture\":{\"input_modalities\":[\"text\",\"image\"]},"
        "\"supported_parameters\":[\"temperature\",\"reasoning\",\"structured_outputs\",\"tools\"]}]}";
    RosieModelSpec parsed_or[4];
    size_t nor = rosie_model_parse_provider_models_json(ROSIE_DRV_OPENAI_COMPAT, "openrouter", or_json, parsed_or, 4u);
    ASSERT_EQ_INT((int)nor, 1);
    ASSERT_EQ_INT(parsed_or[0].context_window, 32768);
    ASSERT_TRUE((rosie_model_effective_caps(&parsed_or[0]) & ROSIE_MCAP_VISION) != 0u);
    ASSERT_TRUE((rosie_model_effective_caps(&parsed_or[0]) & ROSIE_MCAP_THINKING) != 0u);
    ASSERT_TRUE((rosie_model_effective_caps(&parsed_or[0]) & ROSIE_MCAP_JSON_MODE) != 0u);

    /* 5. Pure-C17 Baseline JPEG encoder + Coordinate Space Normalization */
    uint8_t rgb[32 * 24 * 3];
    for (size_t i = 0u; i < sizeof(rgb); i++) rgb[i] = (uint8_t)((i * 37u) & 0xFFu);
    uint8_t *jpg = NULL;
    size_t jlen = 0u;
    ASSERT_TRUE(rosie_jpeg_encode_rgb(rgb, 32, 24, 80, &jpg, &jlen));
    ASSERT_TRUE(jpg != NULL && jlen > 100u && jpg[0] == 0xFFu && jpg[1] == 0xD8u &&
                jpg[jlen - 2u] == 0xFFu && jpg[jlen - 1u] == 0xD9u);
    free(jpg);

    int nx = 0, ny = 0;
    rosie_infer_to_norm1000(ROSIE_COORD_NORM_1000, 500.0, 250.0, 1920, 1080, &nx, &ny);
    ASSERT_EQ_INT(nx, 500); ASSERT_EQ_INT(ny, 250);
    rosie_infer_to_norm1000(ROSIE_COORD_NORM_1, 0.5, 0.25, 1920, 1080, &nx, &ny);
    ASSERT_EQ_INT(nx, 500); ASSERT_EQ_INT(ny, 250);
    rosie_infer_to_norm1000(ROSIE_COORD_PIXELS, 960.0, 270.0, 1920, 1080, &nx, &ny);
    ASSERT_EQ_INT(nx, 500); ASSERT_EQ_INT(ny, 250);

    /* 6. Unified Inference Router Wire Tests: OpenAI SSE + Anthropic + Gemini + Self-Heal + Privacy + Fallback */
    M84MockHttp mock;
    memset(&mock, 0, sizeof(mock));
    RosieHttpTransport mock_http = { .name = "mock", .send = m84_mock_send, .destroy = NULL, .ctx = &mock };
    RosieInferRouter rt;
    rosie_infer_router_init(&rt, &mock_http, m84_mock_local_fn, &mock);
    rt.reg = reg;

    /* 6a. OpenAI-compat SSE with split <think> + reasoning_content + extra_params_json merge */
    mock.call_count = 0;
    mock.scripted_status[0] = 200;
    mock.scripted_body[0] =
        "data: {\"choices\":[{\"delta\":{\"reasoning_content\":\"plan step \"}}]}\n"
        "data: {\"choices\":[{\"delta\":{\"content\":\"<thi\"}}]}\n"
        "data: {\"choices\":[{\"delta\":{\"content\":\"nk>hidden</think> Hello\"}}]}\n"
        "data: {\"choices\":[{\"delta\":{\"content\":\" Cerebras!\"}}]}\n"
        "data: [DONE]\n";
    RosieRoleBinding rb_chat = { .primary_model_id = "cer-qwen", .fallback_ids = { "local-brain" }, .fallback_count = 1u, .override_thinking = -1, .override_temp = -1.0f };
    ASSERT_TRUE(rosie_model_registry_set_binding(&rt.reg, ROSIE_MROLE_CHAT, &rb_chat, NULL, 0u));

    RosieInferRequest ireq = { .system_prompt = "Be brief.", .user_prompt = "Hi", .default_temp = 0.2f, .default_max_tokens = 64, .stream = true };
    RosieInferResult ires;
    rosie_infer_result_init(&ires);
    ASSERT_TRUE(rosie_infer_run_role(&rt, ROSIE_MROLE_CHAT, &ireq, &ires));
    ASSERT_STR_EQ(ires.text.data, "Hello Cerebras!");
    ASSERT_TRUE(strstr(ires.thinking.data, "plan step") != NULL && strstr(ires.thinking.data, "hidden") != NULL);
    ASSERT_TRUE(strstr(mock.last_body, "\"service_tier\":\"auto\"") != NULL);
    ASSERT_TRUE(strstr(mock.last_auth, "Bearer csk-supersecret") != NULL);
    rosie_infer_result_clear(&ires);

    /* 6b. Anthropic SSE (x-api-key + thinking_delta vs text_delta) */
    mock.call_count = 0;
    mock.scripted_status[0] = 200;
    mock.scripted_body[0] =
        "data: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"deep\"}}\n"
        "data: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":\"Claude OK\"}}\n";
    rosie_infer_result_init(&ires);
    ASSERT_TRUE(rosie_infer_run_model(&rt, "claude-sonnet", &ireq, &ires));
    ASSERT_STR_EQ(ires.text.data, "Claude OK");
    ASSERT_STR_EQ(ires.thinking.data, "deep");
    ASSERT_TRUE(strstr(mock.last_auth, "x-api-key=sk-ant-secret") != NULL);
    ASSERT_TRUE(strstr(mock.last_body, "\"temperature\"") == NULL); /* Forbidden when Claude thinking is on! */
    rosie_infer_result_clear(&ires);

    /* 6c. Gemini SSE (x-goog-api-key header — NEVER in URL! + thought:true filtering + Vision inlineData + nested JSON in text!) */
    mock.call_count = 0;
    mock.scripted_status[0] = 200;
    mock.scripted_body[0] =
        "data: {\"candidates\":[{\"content\":{\"parts\":[{\"thought\":true,\"text\":\"hmm\"},{\"text\":\"{\\\"say\\\":\\\"Gemini Vision OK\\\",\\\"n\\\":1}\"}]}}]}\n";
    RosieInferImage im = { .rgb = rgb, .width = 32, .height = 24 };
    ireq.image = &im;
    rosie_infer_result_init(&ires);
    ASSERT_TRUE(rosie_infer_run_model(&rt, "gem-flash", &ireq, &ires));
    ASSERT_STR_EQ(ires.text.data, "{\"say\":\"Gemini Vision OK\",\"n\":1}");
    ASSERT_STR_EQ(ires.thinking.data, "hmm");
    ASSERT_TRUE(strstr(mock.last_url, "AIzaSy") == NULL); /* Key MUST NOT be in URL! */
    ASSERT_TRUE(strstr(mock.last_auth, "x-goog-api-key=AIzaSy") != NULL);
    ASSERT_TRUE(strstr(mock.last_body, "\"inlineData\"") != NULL);
    ireq.image = NULL;
    rosie_infer_result_clear(&ires);

    /* 6c2. Local model probe without wired local_fn returns clean local readiness! */
    {
        RosieInferRouter rt_nolocal;
        rosie_infer_router_init(&rt_nolocal, &mock_http, NULL, NULL);
        rt_nolocal.reg = reg;
        RosieProbeResult pr;
        ASSERT_TRUE(rosie_infer_probe_model(&rt_nolocal, "local-brain", false, &pr));
        ASSERT_TRUE(pr.ok && strstr(pr.note, "Local ready") != NULL);
        rosie_infer_router_clear(&rt_nolocal);
    }

    /* 6c3. OS Control shorthand normalization (`svc.status` & `sys.service.status` -> `sys.svc.status`) */
    {
        RosieOsControl oc;
        rosie_os_ctrl_init(&oc, NULL, NULL);
        RosieAuthzCtx own_a;
        rosie_authz_ctx_init(&own_a, "Polat", ROSIE_ROLE_OWNER, "/tmp");
        ASSERT_TRUE(rosie_os_ctrl_is_valid_verb("svc.status"));
        ASSERT_TRUE(rosie_os_ctrl_is_valid_verb("sys.service.status"));
        RosieOsCtrlResult or1, or2;
        (void)rosie_os_ctrl_exec(&oc, &own_a, "svc.status", "rosie", NULL, &or1);
        ASSERT_TRUE(strstr(or1.summary, "unknown sys") == NULL && strstr(or1.error, "unknown sys") == NULL);
        (void)rosie_os_ctrl_exec(&oc, &own_a, "sys.service.status", "rosie", NULL, &or2);
        ASSERT_TRUE(strstr(or2.summary, "unknown sys") == NULL && strstr(or2.error, "unknown sys") == NULL);
    }

    /* 6d. HTTP 400 Parameter Self-Healing: server rejects `reasoning_effort` -> auto-downgrades & succeeds! */
    mock.call_count = 0;
    mock.scripted_status[0] = 400;
    mock.scripted_body[0]   = "{\"error\":{\"message\":\"Unsupported parameter: reasoning_effort\"}}";
    mock.scripted_status[1] = 200;
    mock.scripted_body[1]   = "data: {\"choices\":[{\"delta\":{\"content\":\"Healed!\"}}]}\n";
    RosieModelSpec *cer_m = rosie_model_registry_find_model(&rt.reg, "cer-qwen");
    cer_m->thinking_mode = ROSIE_THINK_LOW;
    cer_m->thinking_wire = ROSIE_TWIRE_OPENAI_EFFORT;
    rosie_infer_result_init(&ires);
    ASSERT_TRUE(rosie_infer_run_role(&rt, ROSIE_MROLE_CHAT, &ireq, &ires));
    ASSERT_STR_EQ(ires.text.data, "Healed!");
    ASSERT_TRUE((cer_m->unsupported_params & ROSIE_UPARAM_REASONING_EFFORT) != 0u);
    ASSERT_TRUE(strstr(mock.last_body, "reasoning_effort") == NULL);
    rosie_infer_result_clear(&ires);

    /* 6e. HTTP 503 failover -> seamlessly falls over to `local-brain` fallback! */
    mock.call_count = 0; mock.local_calls = 0;
    for (int k = 0; k < 4; k++) { mock.scripted_status[k] = 503; mock.scripted_body[k] = "overloaded"; }
    rosie_infer_result_init(&ires);
    ASSERT_TRUE(rosie_infer_run_role(&rt, ROSIE_MROLE_CHAT, &ireq, &ires));
    ASSERT_TRUE(ires.used_fallback);
    ASSERT_STR_EQ(ires.used_provider_id, "local");
    ASSERT_STR_EQ(ires.text.data, "LOCAL_FALLBACK:local-brain");
    rosie_infer_result_clear(&ires);

    /* 6f. Hard Privacy Gate: Incognito & Vault Data MUST block cloud provider (0 HTTP calls!) & hit local! */
    mock.call_count = 0; mock.local_calls = 0;
    ireq.incognito = true;
    rosie_infer_result_init(&ires);
    ASSERT_TRUE(rosie_infer_run_role(&rt, ROSIE_MROLE_CHAT, &ireq, &ires));
    ASSERT_EQ_INT(mock.call_count, 0);
    ASSERT_TRUE(ires.blocked_by_privacy && ires.used_fallback);
    ASSERT_STR_EQ(ires.used_provider_id, "local");
    rosie_infer_result_clear(&ires);

    ireq.incognito = false; ireq.has_vault_data = true;
    mock.call_count = 0; mock.local_calls = 0;
    rosie_infer_result_init(&ires);
    ASSERT_TRUE(rosie_infer_run_role(&rt, ROSIE_MROLE_CHAT, &ireq, &ires));
    ASSERT_EQ_INT(mock.call_count, 0);
    ASSERT_TRUE(ires.blocked_by_privacy && ires.used_fallback);
    rosie_infer_result_clear(&ires);

    rosie_infer_router_clear(&rt);
    rosie_fs_unlink(gguf_p);
    rosie_fs_unlink(mmproj_p);
    rosie_fs_unlink(reg_p);
    return true;
}

static bool test_utf8_is_strictly_valid(const char *s) {
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        if (*p < 0x80u) { p++; continue; }
        size_t clen = 0u;
        if ((*p & 0xE0u) == 0xC0u) clen = 2u;
        else if ((*p & 0xF0u) == 0xE0u) clen = 3u;
        else if ((*p & 0xF8u) == 0xF0u) clen = 4u;
        else return false;
        for (size_t k = 1u; k < clen; k++) {
            if ((p[k] & 0xC0u) != 0x80u) return false;
        }
        p += clen;
    }
    return true;
}

static bool test_core_m85_long_meeting_utf8_sort_orphans_and_live_hub(void) {
    /* 1. UTF-8 boundary-safe truncation across every byte cut of Turkish multi-byte text */
    const char *tr_long =
        "Aynen, tamamen zaten öyle yapacağım. Türkiye'de ilk önce uygulanabilirliğini "
        "üniversiteler üzerinden deneyip sonrasında da Türkiye'ye direkt rafa kaldırmayı düşünüyorum.";
    for (size_t cut = 0u; cut <= strlen(tr_long) + 4u; cut++) {
        char buf[300];
        rosie_strlcpy(buf, tr_long, sizeof(buf));
        size_t kept = rosie_utf8_truncate_inplace(buf, cut);
        ASSERT_TRUE(kept <= cut);
        ASSERT_TRUE(test_utf8_is_strictly_valid(buf));
    }

    /* 2. Autonomous moment highlighter on long Turkish Action text MUST output strictly valid UTF-8 */
    RosieMomentWatcher mw;
    rosie_moment_watcher_init(&mw);
    char mlbl[256] = "";
    RosieMomentKind mk = rosie_moment_watcher_eval(&mw, 1844347, "Speaker 1", tr_long, mlbl, sizeof(mlbl));
    ASSERT_EQ_INT((int)mk, (int)ROSIE_MOMENT_ACTION);
    ASSERT_TRUE(test_utf8_is_strictly_valid(mlbl));
    ASSERT_TRUE(strstr(mlbl, "…") != NULL);

    /* 3. Long-meeting auto-slide cap raised from 12 to 48 */
    RosieSlideWatcher sw;
    rosie_slide_watcher_init(&sw);
    ASSERT_EQ_INT(sw.max_auto_slides, 48);

    /* 4. Chronological Markdown transcript sorting when Mic & System finish out-of-order */
    {
        char *rt_tmp = rosie_user_runtime_dir();
        char *tdir = rosie_fs_join(rt_tmp ? rt_tmp : "/tmp", "rosie_m85_sort");
        free(rt_tmp);
        ASSERT_TRUE(tdir != NULL && rosie_fs_mkdir_p(tdir));
        RosieMeetingRecord rec;
        rosie_meeting_record_init(&rec);
        rec.id = rosie_strdup("m85_chron");
        rec.title = rosie_strdup("Chrono Test");
        rec.created_ts = 1798538651;
        rec.duration_ms = 20000;
        ASSERT_TRUE(rosie_meeting_append_segment(tdir, &rec, 10000, 3000, "Speaker 1", "Second turn"));
        ASSERT_TRUE(rosie_meeting_append_segment(tdir, &rec,  4000, 2000, "Polat",     "First turn"));
        ASSERT_TRUE(rosie_meeting_append_segment(tdir, &rec, 15000, 2000, "Speaker 1", "Third turn"));
        ASSERT_TRUE(rosie_meeting_export_markdown(tdir, &rec));

        char *mdp = rosie_fs_join(tdir, "m85_chron.md");
        char *md = rosie_fs_read_file(mdp, NULL);
        ASSERT_TRUE(md != NULL);
        const char *p1 = strstr(md, "First turn");
        const char *p2 = strstr(md, "Second turn");
        const char *p3 = strstr(md, "Third turn");
        ASSERT_TRUE(p1 != NULL && p2 != NULL && p3 != NULL && p1 < p2 && p2 < p3);
        free(md);

        char *exp = rosie_meeting_export_format(&rec, ROSIE_EXPORT_MD);
        ASSERT_TRUE(exp != NULL);
        const char *e1 = strstr(exp, "First turn");
        const char *e2 = strstr(exp, "Second turn");
        const char *e3 = strstr(exp, "Third turn");
        ASSERT_TRUE(e1 != NULL && e2 != NULL && e3 != NULL && e1 < e2 && e2 < e3);
        free(exp);

        rosie_fs_unlink(mdp);
        free(mdp);
        char *jlp = rosie_fs_join(tdir, "m85_chron.jsonl");
        rosie_fs_unlink(jlp);
        free(jlp);
        rosie_meeting_record_clear(&rec);
        free(tdir);
    }

    /* 5. Post-AHC micro-cluster consolidation absorbs noisy 1-turn remote outliers into dominant Speaker 1 */
    {
        RosieSpkSession ss;
        rosie_spk_session_init(&ss, "onnx", 16u, "Polat");
        float base[16] = { 1.0f, 0.0f };
        /* 18 clean observations of Speaker 1 */
        for (int i = 0; i < 18; i++) {
            float v[16] = { 0.99f, (float)(i % 3) * 0.04f, 0.02f };
            char lbl[32] = "";
            RosieSpkMatchTier tier = ROSIE_SPK_MATCH_NONE;
            (void)rosie_spk_session_add_obs(&ss, (size_t)i, v, 16u, 3.0f, 0.90f, false, false, NULL, lbl, sizeof(lbl), &tier);
        }
        /* 1 short noisy outlier (cosine ~0.35 to base, below 0.58 AHC threshold but >= 0.24 dominant-orphan floor) */
        float noisy[16] = { 0.35f, 0.9367f };
        char nlbl[32] = "";
        RosieSpkMatchTier ntier = ROSIE_SPK_MATCH_NONE;
        (void)rosie_spk_session_add_obs(&ss, 18u, noisy, 16u, 1.0f, 0.80f, false, false, NULL, nlbl, sizeof(nlbl), &ntier);
        (void)rosie_spk_session_recluster(&ss, NULL);
        /* Every single observation should now consolidate cleanly into Speaker 1! */
        for (size_t i = 0u; i < ss.count; i++) {
            ASSERT_STR_EQ(ss.obs[i].label, "Speaker 1");
        }
        rosie_spk_session_clear(&ss);
        (void)base;
    }

    /* 6. Meeting-Aware Rosie Hub navigation & `[meeting] live_indicator` config roundtrip */
    {
        RosieHubNavState nav;
        rosie_hub_nav_init(&nav, false);
        rosie_hub_nav_select_pillar(&nav, ROSIE_HUB_PILLAR_MEETING);
        ASSERT_EQ_INT((int)rosie_hub_pillar_action_count_for(&nav, ROSIE_HUB_PILLAR_MEETING), 4);
        ASSERT_EQ_INT((int)rosie_hub_nav_current_action(&nav), (int)ROSIE_HUB_ACT_MEETING_START);

        /* When a meeting is active, Hub MUST hide Start/Record & promote Live Meeting first! */
        rosie_hub_nav_set_meeting_active(&nav, true);
        ASSERT_EQ_INT((int)rosie_hub_pillar_action_count_for(&nav, ROSIE_HUB_PILLAR_MEETING), 3);
        ASSERT_EQ_INT((int)rosie_hub_nav_current_action(&nav), (int)ROSIE_HUB_ACT_MEETING_LIVE);
        for (size_t i = 0u; i < rosie_hub_pillar_action_count_for(&nav, ROSIE_HUB_PILLAR_MEETING); i++) {
            const RosieHubActionMeta *am = rosie_hub_pillar_action_for(&nav, ROSIE_HUB_PILLAR_MEETING, i);
            ASSERT_TRUE(am != NULL && am->id != ROSIE_HUB_ACT_MEETING_START && am->id != ROSIE_HUB_ACT_MEETING_SYSTEM);
        }

        /* Ending meeting restores Record / System Audio cleanly */
        rosie_hub_nav_set_meeting_active(&nav, false);
        ASSERT_EQ_INT((int)rosie_hub_pillar_action_count_for(&nav, ROSIE_HUB_PILLAR_MEETING), 4);
        ASSERT_EQ_INT((int)rosie_hub_nav_current_action(&nav), (int)ROSIE_HUB_ACT_MEETING_START);

        /* Config default `meeting_indicator == true`, TOML `live_indicator = false` roundtrip */
        RosieConfig cfg;
        rosie_config_load(&cfg, NULL, NULL, NULL);
        ASSERT_TRUE(cfg.meeting_indicator);
        rosie_config_clear(&cfg);

        char *rt_tmp2 = rosie_user_runtime_dir();
        char *cp = rosie_fs_join(rt_tmp2 ? rt_tmp2 : "/tmp", "rosie_m85_cfg.toml");
        free(rt_tmp2);
        ASSERT_TRUE(rosie_fs_write_atomic(cp, "[meeting]\nlive_indicator = false\n", 33u));
        rosie_config_load(&cfg, cp, NULL, NULL);
        ASSERT_TRUE(!cfg.meeting_indicator);
        rosie_config_clear(&cfg);
        rosie_fs_unlink(cp);
        free(cp);
    }
    return true;
}

static bool m86_mock_llm_chat(void *ctx, const char *sys, const char *usr, char *out, size_t out_cap) {
    (void)ctx; (void)sys; (void)usr;
    rosie_strlcpy(out, "{\"say\":\"Verified cleanly.\",\"intent\":\"chat\"}", out_cap);
    return true;
}

static bool test_core_m86_multi_mic_anchors_and_remote_voice_id(void) {
    /* 1. Multi-mic anchor enrollment: PC mic (slot 0) + orthogonal tablet mic (slot 1). */
    const uint32_t D = 32u;
    float emb_pc[32] = {0}, emb_tab[32] = {0}, emb_imp[32] = {0};
    for (uint32_t i = 0u; i < 8u; i++)  emb_pc[i]       = 1.0f / sqrtf(8.0f);
    for (uint32_t i = 8u; i < 16u; i++) emb_tab[i]      = 1.0f / sqrtf(8.0f);
    for (uint32_t i = 16u; i < 24u; i++) emb_imp[i]     = 1.0f / sqrtf(8.0f);

    RosieSpeakerVault v;
    rosie_spk_vault_init(&v);
    ASSERT_TRUE(rosie_spk_vault_enroll(&v, "Polat", "campplus", emb_pc, D));
    ASSERT_TRUE(rosie_spk_vault_enroll(&v, "Polat", "campplus", emb_tab, D));
    const RosieSpeakerProfile *p = rosie_spk_vault_find(&v, "Polat", NULL);
    ASSERT_TRUE(p != NULL);
    ASSERT_EQ_INT((int)p->n_protos, 2);
    ASSERT_EQ_INT((int)(p->anchor_mask & 0x3u), 0x3);

    /* Both PC mic AND orthogonal tablet mic MUST verify at HIGH! */
    char hit[64] = "";
    float sim = 0.0f, margin = 0.0f;
    RosieSpkMatchTier t_pc = rosie_spk_vault_match_ex(&v, "campplus", emb_pc, D,
                                                      hit, sizeof(hit), &sim, &margin);
    ASSERT_EQ_INT((int)t_pc, (int)ROSIE_SPK_MATCH_HIGH);
    ASSERT_STR_EQ(hit, "Polat");
    ASSERT_TRUE(sim >= 0.99f);

    RosieSpkMatchTier t_tab = rosie_spk_vault_match_ex(&v, "campplus", emb_tab, D,
                                                       hit, sizeof(hit), &sim, &margin);
    ASSERT_EQ_INT((int)t_tab, (int)ROSIE_SPK_MATCH_HIGH);
    ASSERT_STR_EQ(hit, "Polat");
    ASSERT_TRUE(sim >= 0.99f);

    /* Imposter orthogonal to BOTH anchors MUST fail strictly! */
    RosieSpkMatchTier t_imp = rosie_spk_vault_match_ex(&v, "campplus", emb_imp, D,
                                                       hit, sizeof(hit), &sim, &margin);
    ASSERT_EQ_INT((int)t_imp, (int)ROSIE_SPK_MATCH_NONE);

    /* 2. Frog-boiling passive adaptation attack + 8-slot anchor preservation! */
    float drift[32] = {0};
    for (uint32_t i = 0u; i < D; i++) drift[i] = emb_tab[i] * 0.40f + emb_imp[i] * 0.9165f;
    ASSERT_TRUE(!rosie_spk_vault_adapt(&v, "Polat", "campplus", drift, D, false));
    /* Fill remaining 6 passive slots near tablet mic and verify neither anchor 0 nor 1 is evicted! */
    for (int k = 0; k < 10; k++) {
        float near_tab[32] = {0};
        for (uint32_t i = 0u; i < D; i++) near_tab[i] = emb_tab[i] * 0.88f;
        near_tab[24u + (uint32_t)(k % 8)] = 0.475f;
        float nrm = 0.0f;
        for (uint32_t i = 0u; i < D; i++) nrm += near_tab[i] * near_tab[i];
        nrm = sqrtf(nrm);
        for (uint32_t i = 0u; i < D; i++) near_tab[i] /= nrm;
        (void)rosie_spk_vault_adapt(&v, "Polat", "campplus", near_tab, D, false);
    }
    p = rosie_spk_vault_find(&v, "Polat", NULL);
    ASSERT_TRUE(p != NULL);
    ASSERT_TRUE((p->anchor_mask & 0x3u) == 0x3u);
    /* PC mic MUST still verify at HIGH after 10 tablet passive updates! */
    ASSERT_EQ_INT((int)rosie_spk_vault_match_ex(&v, "campplus", emb_pc, D,
                                                hit, sizeof(hit), &sim, &margin),
                  (int)ROSIE_SPK_MATCH_HIGH);

    /* 3. JSON persistence round-trip preserves anchor_mask cleanly */
    const char *base_tmp = getenv("TEMP");
    if (!base_tmp || !*base_tmp) base_tmp = getenv("TMP");
    if (!base_tmp || !*base_tmp) base_tmp = "/tmp";
    unsigned long long uid = (unsigned long long)rosie_time_monotonic_us();
    char vpath[320];
    snprintf(vpath, sizeof(vpath), "%s/rosie_m86_spk_%llu.json", base_tmp, uid);
    ASSERT_TRUE(rosie_spk_vault_save(&v, vpath));
    RosieSpeakerVault v2;
    rosie_spk_vault_init(&v2);
    ASSERT_TRUE(rosie_spk_vault_load(&v2, vpath));
    const RosieSpeakerProfile *p2 = rosie_spk_vault_find(&v2, "Polat", NULL);
    ASSERT_TRUE(p2 != NULL);
    ASSERT_TRUE((p2->anchor_mask & 0x3u) == 0x3u);
    ASSERT_EQ_INT((int)rosie_spk_vault_match_ex(&v2, "campplus", emb_tab, D,
                                                hit, sizeof(hit), &sim, &margin),
                  (int)ROSIE_SPK_MATCH_HIGH);
    remove(vpath);
    rosie_spk_vault_clear(&v2);
    rosie_spk_vault_clear(&v);

    /* 4. Bandlimited Opus/MEMS speech vs white-noise anti-spoof calibration */
    const size_t N_SP = 32000u; /* 2.0 s @ 16 kHz */
    float *band_speech = (float *)calloc(N_SP, sizeof(float));
    float *white_noise = (float *)calloc(N_SP, sizeof(float));
    ASSERT_TRUE(band_speech != NULL && white_noise != NULL);
    uint32_t rng = 0x12345678u;
    for (size_t i = 0u; i < N_SP; i++) {
        float t = (float)i / 16000.0f;
        /* Voiced speech harmonics strictly in 160..2400 Hz (0 energy above 4 kHz like Opus/MEMS) */
        float env = 0.55f + 0.45f * sinf(2.0f * 3.14159265f * 3.5f * t);
        band_speech[i] = env * (0.28f * sinf(2.0f * 3.14159265f * 165.0f * t) +
                                0.20f * sinf(2.0f * 3.14159265f * 330.0f * t) +
                                0.14f * sinf(2.0f * 3.14159265f * 660.0f * t) +
                                0.08f * sinf(2.0f * 3.14159265f * 1320.0f * t));
        rng = rng * 1664525u + 1013904223u;
        white_noise[i] = (((float)(rng >> 8) / 16777216.0f) * 2.0f - 1.0f) * 0.25f;
    }
    /* Exact digital replay loop (200 ms repeated 4x) MUST trip hard anti-spoof (>= 0.72)! */
    float *replay_loop = (float *)calloc(N_SP, sizeof(float));
    ASSERT_TRUE(replay_loop != NULL);
    for (size_t i = 0u; i < N_SP; i++) replay_loop[i] = band_speech[i % 3200u];

    float spoof_speech = rosie_spk_antispoof_heuristic(band_speech, N_SP, NULL);
    float spoof_noise  = rosie_spk_antispoof_heuristic(white_noise, N_SP, NULL);
    float spoof_replay = rosie_spk_antispoof_heuristic(replay_loop, N_SP, NULL);
    ASSERT_TRUE(spoof_speech < 0.15f);
    ASSERT_TRUE(spoof_noise  >= 0.24f);
    ASSERT_TRUE(spoof_replay >= 0.72f);
    free(replay_loop);

    /* 5. VAD-trimmed 5-second enrollment with 1.2s leading + 1.2s trailing silence */
    const size_t N_ENROLL = 80000u; /* 5.0 s */
    float *padded = (float *)calloc(N_ENROLL, sizeof(float));
    ASSERT_TRUE(padded != NULL);
    for (size_t i = 0u; i < 41600u; i++) {
        float t = (float)i / 16000.0f;
        float f0 = 155.0f + 12.0f * sinf(2.0f * 3.14159265f * 1.8f * t);
        padded[19200u + i] = 0.26f * sinf(2.0f * 3.14159265f * f0 * t) +
                             0.18f * sinf(2.0f * 3.14159265f * (2.0f * f0) * t) +
                             0.10f * sinf(2.0f * 3.14159265f * (4.0f * f0) * t);
    }
    RosieSpeakerVault ev;
    rosie_spk_vault_init(&ev);
    size_t n_enr = rosie_spk_enroll_pcm(NULL, &ev, "Polat", padded, N_ENROLL);
    ASSERT_TRUE(n_enr >= 1u);
    const RosieSpeakerProfile *ep = rosie_spk_vault_find(&ev, "Polat", NULL);
    ASSERT_TRUE(ep != NULL && (ep->anchor_mask & 1u) != 0u);
    rosie_spk_vault_clear(&ev);

    /* 6. End-to-end RosieRuntime remote voice ID + trusted-device override + fail-closed satellite */
    char rdir[320];
    snprintf(rdir, sizeof(rdir), "%s/rosie_m86_rt_%llu", base_tmp, uid);
    RosieRuntime rt;
    RosieRuntimeHost rhost = { .llm_chat = m86_mock_llm_chat };
    ASSERT_TRUE(rosie_runtime_init(&rt, rdir, NULL, &rhost));
    char detail[128] = "";
    /* Force DSP encoder so test is 100% deterministic even without ONNX model file */
    RosieSpeakerEncoder *enc = rosie_spk_encoder_new("/nonexistent/model.onnx");
    ASSERT_TRUE(enc != NULL);
    size_t rt_enr = rosie_runtime_enroll_speaker_pcm(&rt, enc, "You", padded, N_ENROLL,
                                                     detail, sizeof(detail));
    ASSERT_TRUE(rt_enr >= 1u);
    ASSERT_TRUE(strncmp(detail, "OK:", 3u) == 0);
    /* Rename owner "You" -> "Polat" and seal session (simulates idle/fresh server restart!) */
    ASSERT_TRUE(rosie_spk_vault_rename(&rt.spk_vault, "You", "Polat"));
    ASSERT_TRUE(rosie_spk_vault_save(&rt.spk_vault, rt.spk_vault_path));
    rosie_identity_on_screen_lock(&rt.identity);

    /* Remote chat voice audio -> cached in pending_remote_spk -> consumed by next text-only chat turn! */
    RosieSpkIdResult rid;
    ASSERT_TRUE(rosie_runtime_identify_remote_pcm(&rt, enc, padded, N_ENROLL,
                                                  true, false, true, &rid));
    ASSERT_TRUE(rt.pending_remote_spk_valid);
    RosieChatReply rep;
    RosieTurnOutcome tout;
    ASSERT_TRUE(rosie_runtime_chat_turn(&rt, NULL, 0u, "Hello Rosie", "en", enc, &rep, &tout));
    ASSERT_TRUE(!rt.pending_remote_spk_valid);
    ASSERT_EQ_INT((int)tout.effective_role, (int)ROSIE_ROLE_OWNER);
    ASSERT_STR_EQ(tout.turn_speaker, "Polat");

    /* Unauthenticated / satellite link claiming trusted=true MUST fail closed! */
    RosieSpkIdResult rid_sat;
    ASSERT_TRUE(rosie_runtime_identify_remote_pcm(&rt, enc, white_noise, N_SP,
                                                  false, true, true, &rid_sat));
    ASSERT_TRUE((int)rid_sat.role != (int)ROSIE_ROLE_OWNER);

    /* Authenticated owner device with explicit trust override promotes muffled audio cleanly to Owner */
    RosieSpkIdResult rid_trust;
    ASSERT_TRUE(rosie_runtime_identify_remote_pcm(&rt, enc, white_noise, N_SP,
                                                  true, true, true, &rid_trust));
    ASSERT_EQ_INT((int)rid_trust.role, (int)ROSIE_ROLE_OWNER);
    ASSERT_EQ_INT((int)rid_trust.tier, (int)ROSIE_SPK_MATCH_HIGH);
    ASSERT_STR_EQ(rid_trust.name, "Polat");

    /* 7. Kaldi continuous fbank80 check on quiet -36 dBFS audio (zero collapsed low Mel bins!) */
    float *quiet_sp = (float *)calloc(N_SP, sizeof(float));
    ASSERT_TRUE(quiet_sp != NULL);
    for (size_t i = 0u; i < N_SP; i++) quiet_sp[i] = band_speech[i] * 0.04f; /* ~-36 dBFS */
    float *qfb = NULL;
    size_t qnf = 0u;
    ASSERT_TRUE(rosie_spk_compute_fbank80(quiet_sp, N_SP, &qfb, &qnf));
    ASSERT_TRUE(qfb != NULL && qnf >= 50u);
    /* Verify adjacent low-frequency Mel bins (0..14) are genuinely distinct, NOT collapsed copies! */
    int distinct_low_pairs = 0;
    for (int m = 0; m < 14; m++) {
        double diff_sum = 0.0;
        for (size_t f = 0u; f < qnf; f++) {
            float a = qfb[f * 80u + (size_t)m];
            float b = qfb[f * 80u + (size_t)(m + 1)];
            ASSERT_TRUE(isfinite(a) && isfinite(b));
            diff_sum += fabs((double)a - (double)b);
        }
        if (diff_sum / (double)qnf > 1e-3) distinct_low_pairs++;
    }
    ASSERT_TRUE(distinct_low_pairs >= 12);
    free(qfb);
    free(quiet_sp);

    /* 8. Seamless legacy "onnx" -> "onnx_k80" migration preserves role/prefs/prompt! */
    RosieSpeakerVault mv;
    rosie_spk_vault_init(&mv);
    ASSERT_TRUE(rosie_spk_vault_enroll(&mv, "You", "onnx", emb_pc, D));
    ASSERT_TRUE(rosie_spk_vault_rename(&mv, "You", "Polat"));
    ASSERT_TRUE(rosie_spk_vault_set_prefs(&mv, "Polat", "tr", "M2"));
    ASSERT_TRUE(rosie_spk_vault_set_agent_prompt(&mv, "Polat", "Be concise."));
    ASSERT_TRUE(rosie_spk_vault_enroll(&mv, "Polat", "onnx_k80", emb_tab, D));
    ASSERT_EQ_INT((int)mv.count, 1);
    const RosieSpeakerProfile *mp = rosie_spk_vault_find(&mv, "Polat", "onnx_k80");
    ASSERT_TRUE(mp != NULL);
    ASSERT_EQ_INT((int)mp->role, (int)ROSIE_ROLE_OWNER);
    ASSERT_STR_EQ(mp->preferred_lang, "tr");
    ASSERT_STR_EQ(mp->tts_voice, "M2");
    ASSERT_STR_EQ(mp->agent_prompt, "Be concise.");
    ASSERT_EQ_INT((int)mp->n_protos, 1);
    rosie_spk_vault_clear(&mv);

    rosie_spk_encoder_free(enc);
    rosie_runtime_clear(&rt);
    free(padded);
    free(band_speech);
    free(white_noise);
    return true;
}

int main(void) {
    printf("Rosie Pure C17 Core Test Suite (ZERO GLib / ZERO GTK)\n");
    printf("=====================================================\n");
    run_case("base: Turkish UTF-8, RosieMap & JSON helpers",   test_base_utf8_and_containers);
    run_case("physics: overdamped spring convergence",         test_core_physics);
    run_case("config+prompt: TOML, [llm], snippets & Rosie",   test_core_config_and_prompts);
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
    run_case("m12: loopback DSP, diarize, Opus VMA & vault",   test_core_milestone12);
    run_case("m13: HashME scroll, cycle filter, OC-SORT/T3",   test_core_milestone13_cu);
    run_case("m13.1: SceneGraph, 4-Bank Mem & CommitJIT",      test_core_milestone13_scene_mem_exec);
    run_case("m13.2: AAPT policy trees & UI-JIT SLAM/CRC32",   test_core_milestone13_aapt_and_uijit);
    run_case("m13.3: GBNF Cortex parser & 7-block orch",       test_core_milestone13_cortex_orchestrator);
    run_case("m13.3b: Square-calibrated visual zoom grounder", test_core_milestone13_visual_grounding);
    run_case("m13.4a: 10-Tool Universal Toolbelt & Arena",    test_core_milestone13_toolbelt_arena);
    run_case("m13.5: Hybrid Agent, 3-Tier Safety & Voice",    test_core_milestone13_5_hybrid_agent);
    run_case("m13.5+: Drops A+B+C Full-Stack Runtime Wiring", test_core_milestone13_5_full_stack_drops_abc);
    run_case("m14: Supertonic-3 TTS, NFKD TR/EN & Config",   test_core_milestone14_tts_and_config);
    run_case("m14.5: Backstep verification & Bank-4 undo",   test_core_backstep_verification_and_rollback);
    run_case("m14.6: WATCH changed_roi, LOOK & spoken DONE", test_core_look_changed_roi_and_spoken_answer);
    run_case("m15: Semantic Markdown Skills, {slot} & Save",  test_core_m15_semantic_skills);
    run_case("m16: Chat, Steer, Echo Guard & Remote VWP1 E2E", test_core_m16_chat_steer_echo_remote_e2e);
    run_case("m16.5: First-Class Chat Core & Remote Chat E2E", test_core_m16_5_first_class_chat_and_remote_sync);
    run_case("m17: Universal CU Bridge, Term, Contracts & Escalate", test_core_m17_universal_cu_bridge_term_contracts_escalation);
    run_case("m18: World Ledger, Anti-Cycle, Drift & Bridge v2",   test_core_m18_world_ledger_anticycle_drift_and_bridge_v2);
    run_case("m19: Task Queue, Split, Carryover, Controls & Resume", test_core_m19_hierarchical_task_queue_controls_and_resume);
    run_case("m19.5: Fluent NL Steer, Auto-Add/Replan, Chat & Voice", test_core_m19_5_fluent_nl_steer_chat_queue_and_voice);
    run_case("m20: Multi-Bridge Registry, PTY+OSC133, MCP, CDP & A11y", test_core_m20_universal_multi_bridge_pty_mcp_cdp_a11y);
    run_case("m21: Native Visual Guide, Human Yield & 5FPS Stream",    test_core_m21_native_guide_yield_and_5fps_stream);
    run_case("m22: Portable Multiscale Grounder, 2560px & Backtrack",  test_core_m22_portable_multiscale_grounder_and_backtrack);
    run_case("m23: Zero-Regression Cascade, Lazy OCR, 4K Quad & Hover",test_core_m23_zero_regression_cascade_ocr_quadrants_and_hover);
    run_case("m24: 4-Prim Geom Router, 3.5x Micro-Zoom & Vision Cue",   test_core_m24_geom_router_micro_zoom_and_prior_cue);
    run_case("m25: OCR Anchor, Container->Range, Corners, Atlas & Click", test_core_m25_ocr_anchor_composable_container_atlas_and_click_verify);
    run_case("m26: VRAM-Aware RAM Offload & Hybrid OCR Fast-Path Gate",  test_core_m26_vram_ram_offload_and_hybrid_ocr_fastpath_gate);
    run_case("m27: Browser Tabs, DRAG/RClick/DClick, Inval & LoopGuard", test_core_m27_tabs_pointer_tools_and_loop_guard);
    run_case("m28: Live Chat Desktop Context & Universal Native Visual",  test_core_m28_live_chat_context_and_native_visual);
    run_case("m29: UserMemory, Pipelined TTS, Portable Ctx & MicroTools", test_core_m29_memory_pipelined_tts_and_portable_ctx);
    run_case("m30: SCROLL_AT, Mod-Drag, Localized Click Diff & Percept",  test_core_m30_scroll_at_mod_drag_click_diff_and_perception);
    run_case("m31: Coherence Gate, Pass-2 Guard, MicroRouter & TabGuard", test_core_m31_coherence_pass2_micro_router_and_tab_guard);
    run_case("m33: Read-Before-Done Invariant & Chat Finding Handoff",   test_core_m33_read_before_done_and_chat_handoff);
    run_case("m34: Tagged-Union Chat, Thinking, 1-Strike Ban & Cancel",  test_core_m34_tagged_union_chat_thinking_strike_and_cancel);
    run_case("m35: Calm Activity Summarizer & 4-Line Caption Wrapper",   test_core_m35_calm_activity_and_balanced_caption_wrap);
    run_case("m36: Same-URL 2-Strike Redirect Recovery & Read Guard",    test_core_m36_same_url_2strike_redirect_recovery);
    run_case("m37: Bridge Window Identity, Orphan Steer & Focus Yield", test_core_m37_bridge_window_identity_orphan_steer_and_focus_yield);
    run_case("m38: ASR Window-Title Echo Guard & Chat Switch Triggers", test_core_m38_asr_window_title_poisoning_and_chat_switch);
    run_case("m39: Canonical (Action, ID) & Element Oscillation Lock", test_core_m39_elem_id_runaway_loop_lock);
    run_case("m40: Dynamic Brain Slot Config & Cooperative VRAM Swap", test_core_m40_dynamic_brain_config_and_cooperative_vram_swap);
    run_case("m42: Bilingual EN+TR TTS Normalizer & Sentence Chunks",  test_core_m42_bilingual_tts_normalizer_and_sentence_chunks);
    run_case("m43: Chat Live Streaming Say & Full Multi-Line Display", test_core_m43_chat_streaming_say_and_full_multiline_display);
    run_case("m44: Sentence-Streaming TTS Queue & Early-Speech Gate", test_core_m44_sentence_streaming_tts_and_queue_lifecycle);
    run_case("m49: Zero-Alloc Portable Kinetic Caption & Waterfall Core", test_core_m49_zero_alloc_portable_caption_engine);
    run_case("m51: Terminal Focus Fast-Path, Clipboard Paste & Queue Budget", test_core_m51_terminal_fastpath_clipboard_and_subtask_budget);
    run_case("m52a: Workflow YAML Round-Trip, Vars & Native Crop dHash",       test_core_m52a_workflow_yaml_vars_and_native_crop_dhash);
    run_case("m52b: Hybrid Workflow Engine E2E, Self-Heal, Gates & Guard",  test_core_m52b_workflow_engine_e2e_bg_lane_self_heal_and_gates);
    run_case("m52c: Browser Bridge v3 Loopback WS E2E (BG Tab + Picker)",   test_core_m52c_bridge_v3_loopback_ws_e2e);
    run_case("m53a: Obstacle Recovery Parser & Hard Deterministic Safety",  test_core_m53a_workflow_recovery_parser_and_safety_gate);
    run_case("m53b: Stuck-Step Obstacle Recovery E2E (Modal+Splash+Gate)",  test_core_m53b_workflow_obstacle_recovery_e2e);
    run_case("m54a: Durable State Store (Dedupe Ring, Breaker & Ckpt)",     test_core_m54a_workflow_state_store_dedupe_breaker_ckpt);
    run_case("m54b: Window-Relative & Polarity-Invariant Visual Anchor",    test_core_m54b_window_relative_and_polarity_invariant_visual);
    run_case("m54c: Workflow Reliability E2E (Dedupe+Retry+Resume+RAII)",   test_core_m54c_workflow_reliability_primitives_e2e);
    run_case("m55: Unified Pure-C17 JSON Core & Depth-0 Isolation",         test_core_m55_unified_json_core_and_nested_isolation);
    run_case("m56: Cross-Platform Key Combos, Win32 VK & X11 EWMH Parse",   test_core_m56_cross_platform_keys_and_x11_ewmh_parsers);
    run_case("m57: Voice Workflow Studio Builder & Chat Workflow Intent", test_core_m57_voice_workflow_studio_and_chat_intent);
    run_case("m58: Universal Workflow Hardening (2D Hash, LLM Studio, Sched)", test_core_m58_universal_workflow_hardening);
    run_case("m59: Unified LLM Intent Engine & Portable RosieWfStudioHost",   test_core_m59_unified_intent_and_portable_studio_e2e);
    run_case("m60: Portable Meetings Redesign, Speaker ID, AHC & Vault RAG",  test_core_m60_meetings_and_speaker_id);
    run_case("m60b: Hard Adversarial Meetings (Overlap, Long, Low-Bit, Gate)", test_core_m60b_hard_adversarial_meeting_and_speaker);
    run_case("m61: Autonomous Meetings (Turn-Split, Slide, Moments, Tasks, Export)", test_core_m61_autonomous_meetings_turn_split_tasks_export);
    run_case("m62: Anchor-Protected Continuous Adaptation & Owner Verification",       test_core_m62_continuous_adaptation_anchor_guard_and_owner_verify);
    run_case("m63: PQC ML-KEM-768/X25519/Argon2id, RBAC Jail, Audit & Privacy",     test_core_m63_pqc_authz_jail_and_privacy_guard);
    run_case("m64: Co-Presence Voice Identity, Contact Isolation, AS-Norm & Tier2", test_core_m64_copresence_identity_meeting_isolation_and_tier2);
    run_case("m65: Unified ActionBus, OS Actions/DeepLinks, ChatStore & Vault RAG",  test_core_m65_action_bus_os_actions_deeplinks_chat_and_vault_rag);
    run_case("m66: VWP1.2 Hybrid PQ-E2EE, Replay Window, MITM & Satellite Frames",  test_core_m66_vwp12_pq_e2ee_replay_mitm_and_satellite_frames);
    run_case("m67: Zero-Bloat Local IoT (MQTT 3.1.1, HA WS, Room & Lock Tier2)",    test_core_m67_local_iot_mqtt_ha_and_lock_security);
    run_case("m70a: PQ Downgrade Block, In-Band Rekey, Split TX/RX, H-01 & H-02",  test_core_m70_pq_downgrade_rekey_binding_and_h02_approvals);
    run_case("m70b: Bridge Token/Origin Auth, C-04 Scrub & C-02 Agent/ActionBus",  test_core_m70_bridge_auth_scrub_and_c02_agent_actionbus);
    run_case("m71a: OS Jail H-03/04, MCP H-05, Authz/Audit H-06/07, RSE2 & KAT",   test_core_m71_os_actions_mcp_authz_audit_rse2_and_aes_kat);
    run_case("m71b: Speaker C-07/H-11, ChatStore C-08, Meeting H-13 & TTS PV-20",  test_core_m71_speaker_chatstore_meeting_and_tts_hardening);
    run_case("m72: Config Deep-Clone C-10 & Remote Refcount/Multi-Slot C-11/H-15", test_core_m72_config_clone_and_remote_refcount_multislot);
    run_case("m73: Hub Nav/Status, Privacy/PQ Config, IoT JSON & Self-Aware Chat", test_core_m73_hub_model_privacy_iot_and_self_aware_chat);
    run_case("m76/m77: Real-Human VAD Trim, Renamed Vault, Dual IoT & RosieRuntime", test_core_m76_m77_real_human_vault_identity_iot_runtime);
    run_case("m78: Universal 10-Domain OS Control Plane, HAL, RBAC & Runtime E2E", test_core_m78_universal_os_control_plane);
    run_case("m79: Startup Short-Cue Owner Continuity & Single-Speaker Calibration", test_core_m79_startup_short_cue_and_calibration);
    run_case("m83: GPU/VRAM Aliases, Natural sys.top Summary & RAM Reclaim",          test_core_m83_os_gpu_spoken_top_and_ram_reclaim);
    run_case("m84: Pluggable Providers, Models, Adaptive Controls & Infer Router",   test_core_m84_pluggable_providers_models_and_infer_router);
    run_case("m85: Long-Meeting UTF-8, Chrono Sort, Orphan Merge & Live Hub",      test_core_m85_long_meeting_utf8_sort_orphans_and_live_hub);
    run_case("m86: Multi-Mic Anchors, Bandlimited Anti-Spoof & Remote Voice ID",  test_core_m86_multi_mic_anchors_and_remote_voice_id);
    printf("-----------------------------------------------------\n");
    printf("Result: %d/%d passed\n", g_run - g_failed, g_run);
    return (g_failed == 0) ? 0 : 1;
}
