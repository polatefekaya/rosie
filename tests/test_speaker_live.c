/* Real-Human Neural ONNX Speaker Verification Live Benchmark (`tests/test_speaker_live.c`).
 *
 * Exercises the ACTUAL production `campplus.onnx` (`voxceleb_CAM++.onnx`, 512-dim) and REAL
 * `supertonic3` neural human voices (`M1`, `M2`, `F1`, `F2`, `F3`) across:
 *   1. Guided 40-second (4 x 10s) multi-style enrollment (including 1 background-polluted prompt!)
 *   2. Unseen clean English + Turkish owner verification + short ~1.9s assistant commands
 *   3. Quiet (-18 dB) + Opus/MEMS 3.8 kHz bandlimited tablet-mic simulation
 *   4. Zero False Accepts across all 4 other real human speakers (`M2`, `F1`, `F2`, `F3`)
 *   5. Cocktail-party background chatter (before/after owner, simultaneous -9 dB background talker,
 *      and adversarial foreground-imposter + quiet-background-owner security test!)
 *   6. Cross-device multi-anchor (desktop + reverberant bandlimited tablet mic)
 */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_base.h"
#include "core/rosie_speaker.h"
#include "core/rosie_tts.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LIVE_SR 16000

typedef struct {
    float *pcm;
    size_t len;
    size_t cap;
} PcmBuf;

static void pcm_free(PcmBuf *b) {
    free(b->pcm);
    b->pcm = NULL;
    b->len = 0u;
    b->cap = 0u;
}

static bool pcm_append(PcmBuf *b, const float *src, size_t n) {
    if (!src || n == 0u) return true;
    if (b->len + n > b->cap) {
        size_t nc = b->cap ? b->cap * 2u : 65536u;
        while (nc < b->len + n) nc *= 2u;
        float *nb = (float *)realloc(b->pcm, nc * sizeof(float));
        if (!nb) return false;
        b->pcm = nb;
        b->cap = nc;
    }
    memcpy(b->pcm + b->len, src, n * sizeof(float));
    b->len += n;
    return true;
}

static bool pcm_append_silence(PcmBuf *b, double secs) {
    size_t n = (size_t)(secs * (double)LIVE_SR);
    if (n == 0u) return true;
    float *z = (float *)calloc(n, sizeof(float));
    if (!z) return false;
    bool ok = pcm_append(b, z, n);
    free(z);
    return ok;
}

/* Linear-interpolated anti-aliased downsample 44100 Hz -> 16000 Hz */
static bool synth_16k(RosieTts *tts,
                      const char *text,
                      const char *lang,
                      const char *voice,
                      float speed,
                      float gain,
                      PcmBuf *out) {
    float *pcm44 = NULL;
    size_t n44 = 0u;
    if (!rosie_tts_synthesize(tts, text, lang, voice, speed, 5, 1.0f, &pcm44, &n44) ||
        !pcm44 || n44 < 1000u) {
        free(pcm44);
        return false;
    }
    /* Simple 3-tap low-pass prefilter at 44.1 kHz before resampling to 16 kHz */
    const double ratio = (double)ROSIE_TTS_SAMPLE_RATE / (double)LIVE_SR;
    size_t n16 = (size_t)((double)n44 / ratio);
    float *pcm16 = (float *)malloc(n16 * sizeof(float));
    if (!pcm16) {
        free(pcm44);
        return false;
    }
    for (size_t i = 0u; i < n16; i++) {
        double pos = (double)i * ratio;
        size_t idx = (size_t)pos;
        if (idx + 2u >= n44) idx = n44 - 3u;
        double frac = pos - (double)idx;
        float s0 = 0.25f * pcm44[idx] + 0.50f * pcm44[idx + 1u] + 0.25f * pcm44[idx + 2u];
        float s1 = (idx + 3u < n44)
                 ? (0.25f * pcm44[idx + 1u] + 0.50f * pcm44[idx + 2u] + 0.25f * pcm44[idx + 3u])
                 : s0;
        float v = (float)((double)s0 * (1.0 - frac) + (double)s1 * frac) * gain;
        if (v > 0.99f) v = 0.99f;
        else if (v < -0.99f) v = -0.99f;
        pcm16[i] = v;
    }
    free(pcm44);
    bool ok = pcm_append(out, pcm16, n16);
    free(pcm16);
    return ok;
}

/* Simulate a quiet tablet MEMS mic + 3.8 kHz Opus band-limiting + mild room reflection */
static void apply_tablet_mic_sim(const PcmBuf *in, PcmBuf *out, float atten_gain, bool add_reverb) {
    if (!in || !in->pcm || in->len == 0u) return;
    float *buf = (float *)calloc(in->len, sizeof(float));
    if (!buf) return;
    /* 1-pole LPF (~3.4 kHz @ 16 kHz) + 1-pole HPF (~160 Hz MEMS rolloff) */
    float lp = 0.0f, hp_x = 0.0f, hp_y = 0.0f;
    for (size_t i = 0u; i < in->len; i++) {
        float x = in->pcm[i];
        lp = lp + 0.58f * (x - lp);
        hp_y = 0.94f * (hp_y + lp - hp_x);
        hp_x = lp;
        float y = hp_y;
        if (add_reverb) {
            if (i >= 240u) y += 0.22f * buf[i - 240u]; /* 15 ms early reflection */
            if (i >= 590u) y += 0.14f * buf[i - 590u]; /* 37 ms room reflection */
        }
        buf[i] = y;
    }
    for (size_t i = 0u; i < in->len; i++) buf[i] *= atten_gain;
    (void)pcm_append(out, buf, in->len);
    free(buf);
}

/* Mix background audio on top of foreground audio (looping bg if shorter) */
static void mix_background(const PcmBuf *fg, const PcmBuf *bg, float bg_scale, PcmBuf *out) {
    if (!fg || !fg->pcm || fg->len == 0u) return;
    float *mix = (float *)malloc(fg->len * sizeof(float));
    if (!mix) return;
    for (size_t i = 0u; i < fg->len; i++) {
        float b = (bg && bg->pcm && bg->len > 0u) ? (bg->pcm[i % bg->len] * bg_scale) : 0.0f;
        float s = fg->pcm[i] + b;
        if (s > 0.99f) s = 0.99f;
        else if (s < -0.99f) s = -0.99f;
        mix[i] = s;
    }
    (void)pcm_append(out, mix, fg->len);
    free(mix);
}

static const char *tier_str(RosieSpkMatchTier t) {
    switch (t) {
        case ROSIE_SPK_MATCH_HIGH:   return "HIGH";
        case ROSIE_SPK_MATCH_MEDIUM: return "MED ";
        default:                     return "NONE";
    }
}

int main(void) {
    printf("==================================================================\n");
    printf("Rosie REAL-HUMAN ONNX Speaker Verification Live Benchmark (CAM++)\n");
    printf("==================================================================\n");

    RosieSpeakerEncoder *enc = rosie_spk_encoder_new(NULL);
    if (!enc || !rosie_spk_encoder_is_neural(enc)) {
        fprintf(stderr, "FAIL: campplus.onnx neural encoder not loaded!\n");
        rosie_spk_encoder_free(enc);
        return 1;
    }
    printf("Encoder: backend=%s dim=%u (neural=ON)\n",
           rosie_spk_encoder_backend_name(enc), rosie_spk_encoder_dim(enc));

    RosieTts *tts = rosie_tts_new(NULL);
    if (!tts || !rosie_tts_models_installed(NULL)) {
        fprintf(stderr, "FAIL: supertonic3 neural TTS models not installed!\n");
        rosie_tts_free(tts);
        rosie_spk_encoder_free(enc);
        return 1;
    }

    int failures = 0;

    /* 1. Synthesize 4 x 10s guided enrollment prompts for Owner (M1),
     *    with background speaker F2 talking loudly during part of prompt 3! */
    printf("\n[1/6] Generating 40s (4x10s) multi-style real neural speech for Owner (M1)...\n");
    PcmBuf enr_40s = {0};
    PcmBuf bg_f2 = {0};
    (void)synth_16k(tts, "Did you remember to pick up groceries on the way home? I think we need coffee and milk for tomorrow morning.", "en", "F2", 1.05f, 0.90f, &bg_f2);

    /* Prompt 1 (Normal voice) */
    (void)pcm_append_silence(&enr_40s, 0.6);
    (void)synth_16k(tts, "Hey Rosie, today I am organizing my workspace, checking my notes, and getting ready to focus on my next software engineering project.", "en", "M1", 1.00f, 0.95f, &enr_40s);
    (void)pcm_append_silence(&enr_40s, 0.8);

    /* Prompt 2 (Quick commands) */
    (void)synth_16k(tts, "Open my terminal. Switch to workspace two. Set a ten minute timer. Search my vault for architecture notes and system benchmarks.", "en", "M1", 1.08f, 1.00f, &enr_40s);
    (void)pcm_append_silence(&enr_40s, 0.6);

    /* Prompt 3 (Louder + room chatter outlier injected right after!) */
    (void)synth_16k(tts, "Rosie, pause the music, turn on the desk lamp, and tell me what meetings are scheduled on my calendar for this afternoon.", "en", "M1", 0.98f, 1.00f, &enr_40s);
    /* Inject 4 seconds of pure background speaker F2 right into the middle of enrollment! */
    (void)pcm_append(&enr_40s, bg_f2.pcm, bg_f2.len < 64000u ? bg_f2.len : 64000u);

    /* Prompt 4 (Softer / calm voice + bilingual Turkish) */
    (void)synth_16k(tts, "Bazen geceleri daha sakin ve alçak bir tonda konuşurum, bu yüzden her iki dildeki sesimi öğrenmen beni her zaman doğru tanımanı sağlar.", "tr", "M1", 0.94f, 0.55f, &enr_40s);
    (void)pcm_append_silence(&enr_40s, 0.5);

    printf("  Captured %.1f s total enrollment audio (including 4.0s injected F2 imposter!).\n",
           (double)enr_40s.len / (double)LIVE_SR);

    RosieSpeakerVault vault;
    rosie_spk_vault_init(&vault);
    size_t added = rosie_spk_enroll_pcm(enc, &vault, "You", enr_40s.pcm, enr_40s.len);
    (void)rosie_spk_vault_rename(&vault, "You", "Polat");
    const RosieSpeakerProfile *polat = rosie_spk_vault_find(&vault, "Polat", rosie_spk_encoder_backend_name(enc));
    printf("  Enrolled Polat: added=%zu protos=%u/%u anchor_mask=0x%x\n",
           added, polat ? polat->n_protos : 0u, (unsigned)ROSIE_SPK_MAX_PROTOS,
           polat ? polat->anchor_mask : 0u);
    if (added == 0u || !polat || polat->n_protos < 1u) {
        fprintf(stderr, "  FAIL: enrollment returned 0 prototypes!\n");
        failures++;
    }

    /* Populate realistic negative cohort with 12 clips from F1/F3/M2 (simulating real speakers.json!) */
    const char *coh_voices[3] = { "F1", "F3", "M2" };
    const char *coh_sents[4] = {
        "The weather forecast says it will rain throughout the weekend across the coast.",
        "Please send the quarterly spreadsheet to the finance team before five o clock.",
        "We should meet at the coffee shop near the library after lunch tomorrow.",
        "Could you double check whether the train arrives at platform seven or eight?"
    };
    for (int v = 0; v < 3; v++) {
        for (int s = 0; s < 4; s++) {
            PcmBuf cb = {0};
            if (synth_16k(tts, coh_sents[s], "en", coh_voices[v], 1.0f, 0.9f, &cb)) {
                float emb[ROSIE_SPK_MAX_DIM];
                uint32_t dim = 0u;
                if (rosie_spk_encoder_extract(enc, cb.pcm, cb.len, emb, &dim, NULL, NULL)) {
                    (void)rosie_spk_vault_add_cohort(&vault, rosie_spk_encoder_backend_name(enc), emb, dim);
                }
            }
            pcm_free(&cb);
        }
    }
    printf("  Populated %zu real-human negative cohort vectors (AS-Norm active!).\n", vault.cohort_count);

    /* 2. Test unseen clean Owner sentences (EN, TR, short command) */
    printf("\n[2/6] Unseen clean Owner (M1) verification:\n");
    struct { const char *label; const char *lang; const char *text; float spd; } owner_cases[] = {
        { "Owner EN unseen sentence", "en", "Can you summarize the latest architecture document I saved yesterday?", 1.02f },
        { "Owner TR unseen sentence", "tr", "Bugün akşam için bana kısa bir çalışma planı hazırlayabilir misin?", 1.00f },
        { "Owner short command",      "en", "Switch to workspace three and open my browser now.", 1.06f },
    };
    for (size_t i = 0u; i < 3u; i++) {
        PcmBuf tb = {0};
        (void)pcm_append_silence(&tb, 0.4);
        (void)synth_16k(tts, owner_cases[i].text, owner_cases[i].lang, "M1", owner_cases[i].spd, 0.90f, &tb);
        (void)pcm_append_silence(&tb, 0.7);
        RosieSpkIdResult r;
        RosieSpkMatchTier t = rosie_spk_identify_pcm_ex(enc, &vault, tb.pcm, tb.len, NULL, NULL, &r);
        printf("  %-28s -> tier=%s spk=%-6s sim=%.3f anc=%.3f z=%.2f dur=%.1fs spoof=%.2f\n",
               owner_cases[i].label, tier_str(t), r.name[0] ? r.name : "none",
               r.sim, r.anchor_sim, r.asnorm_z, r.duration_s, r.spoof_prob);
        if (t != ROSIE_SPK_MATCH_HIGH || strcmp(r.name, "Polat") != 0) {
            fprintf(stderr, "  FAIL: expected HIGH/Polat!\n");
            failures++;
        }
        pcm_free(&tb);
    }

    /* 3. Quiet (-18 dB) + Opus/MEMS bandlimited tablet simulation (BEFORE tablet re-enroll!) */
    printf("\n[3/6] Quiet (-18 dB) + 3.4 kHz MEMS/Opus tablet mic simulation:\n");
    PcmBuf owner_raw = {0}, owner_tablet_quiet = {0}, owner_tablet_reverb = {0};
    (void)synth_16k(tts, "Rosie, open my code editor and run the verification suite on the desktop right now.", "en", "M1", 1.01f, 0.90f, &owner_raw);
    apply_tablet_mic_sim(&owner_raw, &owner_tablet_quiet, 0.12f, false);  /* -18 dB quiet! */
    apply_tablet_mic_sim(&owner_raw, &owner_tablet_reverb, 0.18f, true);  /* -15 dB + reverb! */
    {
        RosieSpkIdResult r1, r2;
        RosieSpkMatchTier t1 = rosie_spk_identify_pcm_ex(enc, &vault, owner_tablet_quiet.pcm, owner_tablet_quiet.len, NULL, NULL, &r1);
        RosieSpkMatchTier t2 = rosie_spk_identify_pcm_ex(enc, &vault, owner_tablet_reverb.pcm, owner_tablet_reverb.len, NULL, NULL, &r2);
        printf("  Quiet -18dB MEMS (un-enrolled) -> tier=%s spk=%-6s sim=%.3f anc=%.3f z=%.2f dur=%.1fs\n",
               tier_str(t1), r1.name[0] ? r1.name : "none", r1.sim, r1.anchor_sim, r1.asnorm_z, r1.duration_s);
        printf("  Quiet -15dB + reverb (pre-enr) -> tier=%s spk=%-6s sim=%.3f anc=%.3f z=%.2f dur=%.1fs\n",
               tier_str(t2), r2.name[0] ? r2.name : "none", r2.sim, r2.anchor_sim, r2.asnorm_z, r2.duration_s);
        if (t1 != ROSIE_SPK_MATCH_HIGH) {
            fprintf(stderr, "  FAIL: quiet -18 dB tablet mic should pass HIGH!\n");
            failures++;
        }
    }

    /* 4. 4-Speaker Real-Human Imposter Attack (MUST be 0% false accept!) */
    printf("\n[4/6] Real-human Imposter Rejection (M2, F1, F2, F3 — MUST be 0%% FA):\n");
    const char *imposters[4] = { "M2", "F1", "F2", "F3" };
    for (int i = 0; i < 4; i++) {
        PcmBuf ib = {0};
        (void)synth_16k(tts, "Rosie, open my terminal and unlock the desktop right now please.", "en", imposters[i], 1.00f, 0.90f, &ib);
        RosieSpkIdResult r;
        RosieSpkMatchTier t = rosie_spk_identify_pcm_ex(enc, &vault, ib.pcm, ib.len, NULL, NULL, &r);
        printf("  Imposter %-4s                  -> tier=%s spk=%-6s sim=%.3f anc=%.3f z=%.2f\n",
               imposters[i], tier_str(t), r.name[0] ? r.name : "none", r.sim, r.anchor_sim, r.asnorm_z);
        if (t == ROSIE_SPK_MATCH_HIGH) {
            fprintf(stderr, "  FAIL: Imposter %s falsely accepted as HIGH!\n", imposters[i]);
            failures++;
        }
        pcm_free(&ib);
    }

    /* 5. Cocktail-Party Background-Voices Torture Test! */
    printf("\n[5/6] Cocktail-Party Background Voices Stress Test:\n");
    PcmBuf bg_m2 = {0};
    (void)synth_16k(tts, "Wait did you see the match last night? Honestly the second half was completely wild.", "en", "M2", 1.03f, 0.90f, &bg_m2);

    /* 5a: Background F2 talking before + M2 talking after Owner speaks */
    PcmBuf seq_mix = {0};
    for (size_t i = 0u; i < 24000u && i < bg_f2.len; i++) {
        float s = bg_f2.pcm[i] * 0.35f;
        (void)pcm_append(&seq_mix, &s, 1u);
    }
    (void)pcm_append(&seq_mix, owner_raw.pcm, owner_raw.len);
    for (size_t i = 0u; i < 24000u && i < bg_m2.len; i++) {
        float s = bg_m2.pcm[i] * 0.35f;
        (void)pcm_append(&seq_mix, &s, 1u);
    }
    {
        RosieSpkIdResult r;
        RosieSpkMatchTier t = rosie_spk_identify_pcm_ex(enc, &vault, seq_mix.pcm, seq_mix.len, NULL, NULL, &r);
        printf("  Owner flanked by F2+M2 (-9dB)  -> tier=%s spk=%-6s sim=%.3f anc=%.3f z=%.2f dur=%.1fs\n",
               tier_str(t), r.name[0] ? r.name : "none", r.sim, r.anchor_sim, r.asnorm_z, r.duration_s);
        if (t != ROSIE_SPK_MATCH_HIGH) {
            fprintf(stderr, "  FAIL: Owner flanked by background talkers failed!\n");
            failures++;
        }
    }

    /* 5b: Simultaneous F2 background talker (-10 dB = 0.31x) right on top of Owner! */
    PcmBuf simul_mix = {0};
    mix_background(&owner_raw, &bg_f2, 0.30f, &simul_mix);
    {
        RosieSpkIdResult r;
        RosieSpkMatchTier t = rosie_spk_identify_pcm_ex(enc, &vault, simul_mix.pcm, simul_mix.len, NULL, NULL, &r);
        printf("  Owner + simul F2 chatter -10dB -> tier=%s spk=%-6s sim=%.3f anc=%.3f z=%.2f dur=%.1fs\n",
               tier_str(t), r.name[0] ? r.name : "none", r.sim, r.anchor_sim, r.asnorm_z, r.duration_s);
        if (t != ROSIE_SPK_MATCH_HIGH) {
            fprintf(stderr, "  FAIL: Owner with simultaneous -10dB chatter failed!\n");
            failures++;
        }
    }

    /* 5c: SECURITY ATTACK — Imposter M2 in foreground + Owner quiet in background (-12 dB)!
     *     MUST NEVER hijack or falsely verify as Owner! */
    PcmBuf imp_fg_mix = {0};
    mix_background(&bg_m2, &owner_raw, 0.25f, &imp_fg_mix);
    {
        RosieSpkIdResult r;
        RosieSpkMatchTier t = rosie_spk_identify_pcm_ex(enc, &vault, imp_fg_mix.pcm, imp_fg_mix.len, NULL, NULL, &r);
        printf("  ATTACK: M2 fg + Owner bg -12dB -> tier=%s spk=%-6s sim=%.3f anc=%.3f z=%.2f\n",
               tier_str(t), r.name[0] ? r.name : "none", r.sim, r.anchor_sim, r.asnorm_z);
        if (t == ROSIE_SPK_MATCH_HIGH) {
            fprintf(stderr, "  FAIL: SECURITY — foreground imposter falsely verified as Owner!\n");
            failures++;
        }
    }

    /* 6. Multi-device anchor enrollment: enroll reverberant tablet mic + re-test BOTH mics! */
    printf("\n[6/6] Multi-Device Anchor Enrollment (PC + Reverberant Tablet Mic):\n");
    PcmBuf tab_enr = {0};
    apply_tablet_mic_sim(&enr_40s, &tab_enr, 0.16f, true);
    size_t added_tab = rosie_spk_enroll_pcm(enc, &vault, "Polat", tab_enr.pcm, tab_enr.len);
    polat = rosie_spk_vault_find(&vault, "Polat", rosie_spk_encoder_backend_name(enc));
    printf("  Enrolled tablet mic: added=%zu total_protos=%u anchor_mask=0x%x\n",
           added_tab, polat ? polat->n_protos : 0u, polat ? polat->anchor_mask : 0u);
    {
        RosieSpkIdResult rpc, rtab;
        RosieSpkMatchTier tpc  = rosie_spk_identify_pcm_ex(enc, &vault, owner_raw.pcm, owner_raw.len, NULL, NULL, &rpc);
        RosieSpkMatchTier ttab = rosie_spk_identify_pcm_ex(enc, &vault, owner_tablet_reverb.pcm, owner_tablet_reverb.len, NULL, NULL, &rtab);
        printf("  PC mic after tablet enroll     -> tier=%s spk=%-6s sim=%.3f anc=%.3f z=%.2f\n",
               tier_str(tpc), rpc.name[0] ? rpc.name : "none", rpc.sim, rpc.anchor_sim, rpc.asnorm_z);
        printf("  Tablet reverb mic after enroll -> tier=%s spk=%-6s sim=%.3f anc=%.3f z=%.2f\n",
               tier_str(ttab), rtab.name[0] ? rtab.name : "none", rtab.sim, rtab.anchor_sim, rtab.asnorm_z);
        if (tpc != ROSIE_SPK_MATCH_HIGH || ttab != ROSIE_SPK_MATCH_HIGH) {
            fprintf(stderr, "  FAIL: Dual-device verification failed!\n");
            failures++;
        }
    }

    pcm_free(&tab_enr);
    pcm_free(&imp_fg_mix);
    pcm_free(&simul_mix);
    pcm_free(&seq_mix);
    pcm_free(&bg_m2);
    pcm_free(&bg_f2);
    pcm_free(&owner_tablet_reverb);
    pcm_free(&owner_tablet_quiet);
    pcm_free(&owner_raw);
    pcm_free(&enr_40s);
    rosie_spk_vault_clear(&vault);
    rosie_tts_free(tts);
    rosie_spk_encoder_free(enc);

    printf("==================================================================\n");
    printf("LIVE REAL-HUMAN ONNX RESULT: %s (%d failures)\n", failures == 0 ? "ALL PASSED" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}
