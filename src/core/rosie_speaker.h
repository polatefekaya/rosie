/* Pure C17 Portable Speaker Identity, Retroactive AHC Diarization & Multi-Prototype Voiceprint Vault.
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO Win32 dependencies — 100% portable C17 across
 * Linux, Windows, and macOS.
 *
 * Architecture:
 *   1. Neural ONNX Speaker Encoder (0 MB VRAM, CPU via shared `rosie_onnx.h`, Kaldi 80-bin fbank
 *      for CAM++ / WeSpeaker ResNet34 / ECAPA-TDNN / ERes2NetV2) with automatic pure-C17 32-dim
 *      FFT-mel + pitch acoustic fallback when no `.onnx` file is installed yet.
 *   2. Per-Segment Embedding Observations + Retroactive Average-Linkage AHC Re-Clustering with
 *      Quality Weighting (`duration * snr`), Overlap Exclusion, and Must-Link/Cannot-Link rules.
 *   3. Persistent Multi-Prototype Voiceprint Vault (`~/.local/share/rosie/speakers.json`) with
 *      margin-gated calibrated confidence tiers (`HIGH` -> "Alex", `MEDIUM` -> "Alex?", `NONE`).
 */
#ifndef ROSIE_CORE_SPEAKER_H
#define ROSIE_CORE_SPEAKER_H

#include "core/rosie_authz.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_SPK_MAX_DIM      512
#define ROSIE_SPK_DSP_DIM      32
#define ROSIE_SPK_MAX_PROTOS   16
#define ROSIE_SPK_MAX_PROFILES 64
#define ROSIE_SPK_MAX_CLUSTERS 12

typedef enum {
    ROSIE_SPK_MATCH_NONE = 0,   /* Low confidence -> stay anonymous ("Speaker N") */
    ROSIE_SPK_MATCH_MEDIUM,     /* Moderate confidence -> suggest ("Alex?") */
    ROSIE_SPK_MATCH_HIGH        /* High confidence + margin -> auto-tag ("Alex") */
} RosieSpkMatchTier;

typedef struct {
    char      name[64];
    char      backend[16]; /* "onnx" or "dsp32" — prevents cross-backend cosine collisions */
    uint32_t  dim;
    uint32_t  n_protos;
    float     protos[ROSIE_SPK_MAX_PROTOS][ROSIE_SPK_MAX_DIM];
    uint32_t  counts[ROSIE_SPK_MAX_PROTOS];
    bool      anchor_locked; /* True when >=1 confirmed anchor slot exists (prevents centroid drift) */
    uint32_t  anchor_mask;   /* Bitmask of user-enrolled device anchor slots (bit k = protos[k] is confirmed anchor) */
    uint32_t  total_samples; /* Cumulative clean observations learned into this profile */
    int64_t   created_ts;
    int64_t   updated_ts;
    RosieRole role;               /* Default: OWNER for "You"/"owner", CONTACT for everyone else */
    char      preferred_lang[16]; /* Optional ISO/BCP-47 language hint (e.g. "en", "tr") */
    char      tts_voice[48];      /* Optional preferred TTS voice ID */
    char      agent_prompt[1024]; /* Optional per-profile custom instructions for Chat/Agent */
} RosieSpeakerProfile;

typedef struct {
    char      backend[16]; /* Must match querying encoder backend ("onnx" / "dsp32") */
    uint32_t  dim;
    float     emb[ROSIE_SPK_MAX_DIM];
} RosieSpkCohortEntry;

#define ROSIE_SPK_MAX_COHORT     128 /* Real observed background/imposter embeddings kept for AS-Norm */
#define ROSIE_SPK_COHORT_MIN_GATE 8  /* Minimum cohort size before `asnorm_z` gates HIGH matches */

typedef struct {
    RosieSpeakerProfile *items;
    size_t               count;
    size_t               cap;
    /* Real negative/background cohort (non-enrolled meeting speakers) persisted as optional
     * `"cohort"` array in speakers.json (fully backward compatible with v1/v2/v3 files). */
    RosieSpkCohortEntry *cohort;
    size_t               cohort_count;
    size_t               cohort_cap;
    size_t               cohort_next; /* Ring-buffer replacement cursor once full */
} RosieSpeakerVault;

typedef struct {
    size_t   seg_idx;       /* Index into RosieMeetingRecord.segments */
    uint32_t dim;
    float    emb[ROSIE_SPK_MAX_DIM];
    float    weight;        /* duration_s * snr_quality */
    bool     is_you;        /* Hard hardware mic track (Cannot-Link vs remote clusters) */
    bool     is_overlap;    /* Crosstalk/multi-voice segment (excluded from centroid drift) */
    int      cluster_id;    /* 0 = You, 1..N = remote speaker cluster */
    int      locked_group;  /* >0 when user explicitly assigned/merged this segment */
    char     label[64];     /* Current assigned label ("You", "Alex", "Alex?", "Speaker 2") */
} RosieSpkObs;

typedef struct {
    RosieSpkObs *obs;
    size_t       count;
    size_t       cap;
    char         backend[16];
    uint32_t     dim;
    char         self_name[64];
    /* Optional user-assigned cluster overrides: locked_group -> name */
    char         locked_names[ROSIE_SPK_MAX_CLUSTERS][64];
    int          next_locked_group;
} RosieSpkSession;

typedef struct RosieSpeakerEncoder RosieSpeakerEncoder;

/* ---------- 1. Neural ONNX + Pure-C17 Fallback Speaker Encoder ---------- */

/* Create encoder. Auto-discovers `.onnx` speaker model in `model_dir_opt` (or default
 * `~/.local/share/rosie/models/speaker/`). Always succeeds (falls back cleanly to pure-C17
 * 32-dim FFT acoustic voiceprint when no ONNX model is present). */
RosieSpeakerEncoder *rosie_spk_encoder_new(const char *model_dir_opt);
void                 rosie_spk_encoder_free(RosieSpeakerEncoder *enc);
bool                 rosie_spk_encoder_is_neural(const RosieSpeakerEncoder *enc);
const char          *rosie_spk_encoder_backend_name(const RosieSpeakerEncoder *enc);
uint32_t             rosie_spk_encoder_dim(const RosieSpeakerEncoder *enc);

/* Extract an L2-normalized embedding from 16 kHz mono F32 PCM (`n >= 4800` / 0.3 s).
 * Writes estimated acoustic quality [0.1..1.0] to `*quality_out` and overlap flag to `*overlap_out`.
 * Works even when `enc == NULL` (uses pure-C17 32-dim FFT fallback). */
bool rosie_spk_encoder_extract(RosieSpeakerEncoder *enc,
                               const float         *pcm,
                               size_t               n,
                               float               *emb_out,
                               uint32_t            *dim_out,
                               float               *quality_out,
                               bool                *overlap_out);

/* Pure-C17 80-bin Kaldi log-Mel filterbank extractor (16 kHz, 25 ms window, 10 ms hop, CMVN).
 * Exposed for unit testing and shared neural audio models. Caller frees `*out_fbank`. */
bool rosie_spk_compute_fbank80(const float *pcm, size_t n, float **out_fbank, size_t *out_frames);

/* ---------- 2. Persistent Multi-Prototype Voiceprint Vault ---------- */

char *rosie_spk_vault_default_path(void);
void  rosie_spk_vault_init(RosieSpeakerVault *v);
void  rosie_spk_vault_clear(RosieSpeakerVault *v);
bool  rosie_spk_vault_copy(RosieSpeakerVault *dst, const RosieSpeakerVault *src);
bool  rosie_spk_vault_load(RosieSpeakerVault *v, const char *path);
bool  rosie_spk_vault_save(const RosieSpeakerVault *v, const char *path);

/* Anchor-protected continuous voiceprint adaptation:
 * - Slot 0 is the immutable confirmed anchor (never overwritten by unsupervised adaptation).
 * - Unsupervised updates (`user_confirmed == false`) require strict anchor consistency to prevent
 *   centroid drift across sessions.
 * - NEVER creates a reserved OWNER profile ("You"/"owner") — passive audio can never lock the owner
 *   slot-0 anchor, even with `user_confirmed == true`. Use `rosie_spk_vault_enroll()` /
 *   `rosie_spk_enroll_pcm()` from an explicit user-driven enrollment flow instead.
 * - Diverse conditions fill up to `ROSIE_SPK_MAX_PROTOS` (16) slots; when full, the two most
 *   redundant non-anchor slots merge together so rare acoustic conditions are preserved! */
bool rosie_spk_vault_adapt(RosieSpeakerVault *v,
                           const char        *name,
                           const char        *backend,
                           const float       *emb,
                           uint32_t           dim,
                           bool               user_confirmed);

/* Explicit user-confirmed enrollment (CLI `rosie meeting speakers enroll` / UI confirmation).
 * The ONLY path allowed to create a reserved OWNER ("You") profile. */
bool rosie_spk_vault_enroll(RosieSpeakerVault *v,
                            const char        *name,
                            const char        *backend,
                            const float       *emb,
                            uint32_t           dim);

/* Add a real background/imposter embedding (e.g. an unmatched remote meeting speaker centroid)
 * to the AS-Norm cohort. Rejects embeddings that match an enrolled profile or duplicate an existing
 * cohort entry. Returns true if added. */
bool rosie_spk_vault_add_cohort(RosieSpeakerVault *v,
                                const char        *backend,
                                const float       *emb,
                                uint32_t           dim);

/* Count enrolled profiles with prototypes for `backend` (all backends when NULL). */
size_t rosie_spk_vault_backend_count(const RosieSpeakerVault *v, const char *backend_opt);

/* Lookup a profile by name (and optional backend filter). */
const RosieSpeakerProfile *rosie_spk_vault_find(const RosieSpeakerVault *v,
                                                const char              *name,
                                                const char              *backend_opt);

/* Lookup the primary OWNER profile (by ROSIE_ROLE_OWNER regardless of custom display name,
 * falling back to legacy "You"/"owner" if needed). */
const RosieSpeakerProfile *rosie_spk_vault_find_owner(const RosieSpeakerVault *v,
                                                      const char              *backend_opt);

/* Delete or rename a profile in the vault. */
bool rosie_spk_vault_delete(RosieSpeakerVault *v, const char *name);
bool rosie_spk_vault_rename(RosieSpeakerVault *v, const char *old_name, const char *new_name);

/* Vault admin helpers: explicitly assign RBAC role or language/TTS preferences by speaker name. */
bool rosie_spk_vault_set_role(RosieSpeakerVault *v, const char *name, RosieRole role);
bool rosie_spk_vault_set_prefs(RosieSpeakerVault *v,
                               const char        *name,
                               const char        *lang_opt,
                               const char        *voice_opt);
bool rosie_spk_vault_set_agent_prompt(RosieSpeakerVault *v,
                                      const char        *name,
                                      const char        *agent_prompt);

/* Match a query embedding against all same-backend profiles with Top-2 + anchor-corroborated
 * margin-gated confidence. Exposes both cosine similarity and runner-up margin. */
RosieSpkMatchTier rosie_spk_vault_match_ex(const RosieSpeakerVault *v,
                                           const char              *backend,
                                           const float             *emb,
                                           uint32_t                 dim,
                                           char                    *name_out,
                                           size_t                   name_cap,
                                           float                   *sim_out,
                                           float                   *margin_out);

RosieSpkMatchTier rosie_spk_vault_match(const RosieSpeakerVault *v,
                                        const char              *backend,
                                        const float             *emb,
                                        uint32_t                 dim,
                                        char                    *name_out,
                                        size_t                   name_cap,
                                        float                   *sim_out);

/* ---------- 3. Per-Meeting Two-Phase Diarization Session (Online + Retroactive AHC) ---------- */

void rosie_spk_session_init(RosieSpkSession *s, const char *backend, uint32_t dim, const char *self_name_opt);
void rosie_spk_session_clear(RosieSpkSession *s);

/* Phase 1 (Live Online): record segment observation and assign an immediate best speaker label. */
bool rosie_spk_session_add_obs(RosieSpkSession         *s,
                               size_t                   seg_idx,
                               const float             *emb,
                               uint32_t                 dim,
                               float                    duration_s,
                               float                    quality,
                               bool                     is_you,
                               bool                     is_overlap,
                               const RosieSpeakerVault *vault_opt,
                               char                    *label_out,
                               size_t                   label_cap,
                               RosieSpkMatchTier       *tier_out);

/* Phase 2 (Retroactive Global AHC): re-cluster ALL non-overlap remote observations using
 * Average-Linkage Agglomerative Hierarchical Clustering + 1-to-1 margin-gated vault matching.
 * Returns count of observations whose label changed (caller syncs `RosieMeetingRecord`!). */
size_t rosie_spk_session_recluster(RosieSpkSession *s, const RosieSpeakerVault *vault_opt);

/* Retroactively rename a speaker label in the session, lock Must-Link for all its segments,
 * and enroll its cleanest exemplars into `vault_opt` (and persist if `vault_path_opt != NULL`). */
size_t rosie_spk_session_rename_and_enroll(RosieSpkSession   *s,
                                           const char        *old_label,
                                           const char        *new_name,
                                           RosieSpeakerVault *vault_opt,
                                           const char        *vault_path_opt);

/* Post-meeting continuous adaptation: automatically strengthens enrolled profiles (and "You")
 * from high-confidence, high-margin, non-overlap clusters while rejecting drifted/uncertain audio.
 * Saves atomically to `vault_path_opt` if any profile changed. Returns count of adapted prototypes. */
size_t rosie_spk_session_adapt_vault(const RosieSpkSession *s,
                                     RosieSpeakerVault     *vault,
                                     const char            *vault_path_opt);

/* Cosine similarity helper for unit-normalized vectors. */
float rosie_spk_cosine(const float *a, const float *b, uint32_t dim);

/* ---------- 4. Sub-Segment Turn-Change Diarization & Direct PCM Enrollment ---------- */
#define ROSIE_SPK_MAX_SPLITS 4

typedef struct {
    size_t start_sample;
    size_t end_sample;
} RosieSpkSpan;

/* Detect sharp mid-chunk speaker turn changes inside a long (`>= 4.4 s`) 16 kHz mono chunk
 * via sliding-window speaker embeddings + local-minimum RMS micro-pause snapping.
 * Always writes 1..ROSIE_SPK_MAX_SPLITS contiguous spans covering `[0, n)` and returns span count. */
size_t rosie_spk_detect_turn_splits(RosieSpeakerEncoder *enc,
                                    const float         *pcm,
                                    size_t               n,
                                    RosieSpkSpan        *spans_out,
                                    size_t               max_spans);

/* Enroll clean voiced windows from arbitrary 16 kHz mono PCM under `name` into `vault`.
 * Returns number of prototypes enrolled (0 if audio was too quiet/short). */
size_t rosie_spk_enroll_pcm(RosieSpeakerEncoder *enc,
                            RosieSpeakerVault   *vault,
                            const char          *name,
                            const float         *pcm,
                            size_t               n);

/* Optional pluggable anti-spoof / replay / deepfake detector hook (OCP).
 * Returns spoof probability in [0..1]; values > 0.65f flag `spoof_suspected` and force NONE. */
typedef float (*RosieSpkAntispoofFn)(const float *pcm, size_t n, void *userdata);

/* Built-in lightweight pure-C17 acoustic liveness / replay heuristic (`RosieSpkAntispoofFn`):
 * scores hard clipping, digital-silence gating, DC offset, band-limited (telephone/loudspeaker
 * replay) spectra and unnaturally flat spectral envelopes. Conservative by design (single weak
 * cues never exceed the 0.65 threshold). Pass as `antispoof_opt` to `rosie_spk_identify_pcm_ex()`. */
float rosie_spk_antispoof_heuristic(const float *pcm, size_t n, void *userdata);

typedef struct {
    RosieSpkMatchTier tier;
    char              name[64];
    RosieRole         role;
    char              preferred_lang[16];
    char              tts_voice[48];
    char              agent_prompt[1024];
    float             sim;
    float             asnorm_z;
    bool              asnorm_gated;   /* true when a real cohort (>= ROSIE_SPK_COHORT_MIN_GATE) gated HIGH */
    uint32_t          cohort_size;
    float             margin;
    float             anchor_sim;
    float             quality;
    bool              overlap;
    bool              spoof_suspected;
    float             spoof_prob;
    float             duration_s;
    uint32_t          emb_dim;
    float             emb[ROSIE_SPK_MAX_DIM];
} RosieSpkIdResult;

/* Duration-aware biometric identification with deterministic AS-Norm calibration and optional
 * anti-spoof hook:
 *   - n < 19200 (< 1.2 s)       : NEVER returns HIGH/MEDIUM (sets duration_s, returns NONE).
 *   - 19200 <= n < 35200 (1.2-2.2 s): stricter HIGH bar (high_t + 0.05, margin_t + 0.08).
 *   - n >= 35200 (>= 2.2 s)     : full calibrated M62 bar.
 * Populates role, preferences, AS-Norm z-score, and embedding for safe downstream adaptation. */
RosieSpkMatchTier rosie_spk_identify_pcm_ex(RosieSpeakerEncoder     *enc,
                                            const RosieSpeakerVault *vault,
                                            const float             *pcm,
                                            size_t                   n,
                                            RosieSpkAntispoofFn      antispoof_opt,
                                            void                    *antispoof_ud,
                                            RosieSpkIdResult        *out);

/* Fast one-call speaker identification from 16 kHz mono PCM (`n >= 16000` / 1.0 s).
 * Averages up to 3 clean voiced windows for longer clips, rejects silence/overlap, and
 * matches against `vault` with Top-2 + anchor-corroborated margin gating. */
RosieSpkMatchTier rosie_spk_identify_pcm(RosieSpeakerEncoder     *enc,
                                         const RosieSpeakerVault *vault,
                                         const float             *pcm,
                                         size_t                   n,
                                         char                    *name_out,
                                         size_t                   name_cap,
                                         float                   *sim_out,
                                         float                   *margin_out);

/* Strict 1:N + 1:1 speaker verification (e.g. verify `"You"` / owner voice anywhere in Rosie!).
 * Returns true ONLY when `expected_name` exists in `vault`, clears `high_t`, corroborates its
 * immutable anchor, AND beats every other enrolled speaker by at least `margin_t`. */
bool rosie_spk_verify_speaker(RosieSpeakerEncoder     *enc,
                              const RosieSpeakerVault *vault,
                              const char              *expected_name,
                              const float             *pcm,
                              size_t                   n,
                              float                   *sim_out,
                              float                   *margin_out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_SPEAKER_H */
