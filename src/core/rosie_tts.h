/* Pure C17 Local Neural Text-to-Speech Engine (`Supertone/supertonic-3` ONNX — Milestone 14).
 *
 * ZERO GLib / ZERO GTK / ZERO espeak-ng / ZERO GPU VRAM (runs pure CPU ONNX in ~80-180 ms!):
 *   - 31 native languages including crisp English (`en`) and Turkish (`tr`) via NFKD Unicode
 *   - 5 bundled studio speaker styles (`F1`, `F2`, `F3`, `M1`, `M2`)
 *   - 44.1 kHz studio PCM output dispatched cleanly through `rosie_sound_backend()`
 *   - Dedicated async speech worker with <20 ms barge-in cancellation (`rosie_tts_stop()`)
 *     and exact end-of-speech `on_done` callback for hands-free conversational auto-listen!
 */
#ifndef ROSIE_CORE_TTS_H
#define ROSIE_CORE_TTS_H

#include "core/rosie_config.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_TTS_SAMPLE_RATE 44100

typedef struct RosieTts RosieTts;

typedef void (*RosieTtsDoneCb)(bool completed, void *userdata);

/* Create a lazy TTS runtime (0 MB RAM/VRAM until first speech synthesis!).
 * `model_dir` may be NULL to auto-discover `~/.local/share/rosie/models/tts/supertonic3`. */
RosieTts *rosie_tts_new(const char *model_dir);
void      rosie_tts_free(RosieTts *tts);

/* True if the active TTS engine models are installed on disk. */
bool rosie_tts_models_installed(const char *model_dir);

/* Resolve the root directory containing pluggable TTS engine folders (`~/.local/share/rosie/models/tts`).
 * Caller owns returned string and frees with free().
 */
char *rosie_tts_models_root_dir(void);

typedef struct {
    char id[64];
    char name[64];
    char device[32];      /* e.g. "GPU · ROCm", "CPU · ~90ms", "HTTP" */
    char languages[32];   /* e.g. "EN/TR", "EN" */
    char description[160];
    char http_url[256];   /* optional OpenAI /v1/audio/speech endpoint */
    char http_model[64];  /* optional model field for HTTP endpoint */
    bool ready;           /* true if verified runnable on this machine */
} RosieTtsEngineInfo;

/* Probe a pluggable TTS engine folder (`engine.json` + runner/ONNX/HTTP readiness). */
bool rosie_tts_engine_probe(const char *engine_name, RosieTtsEngineInfo *out);

/* Resolve a specific pluggable TTS engine folder (`<root>/<engine_name>`). Returns true if valid. */
bool rosie_tts_engine_dir(const char *engine_name, char *out, size_t cap);

/* Select active pluggable TTS engine (`"supertonic3"`, `"chatterbox"`, `"qwen3-tts"`, or any folder). */
void rosie_tts_set_engine(RosieTts *tts, const char *engine_name);

/* True if TTS is currently synthesizing or playing audio aloud. */
bool rosie_tts_is_speaking(const RosieTts *tts);

/* True while TTS is speaking OR within `cooldown_ms` after playback ended (blocks speaker-bleed false wakes!). */
bool rosie_tts_in_echo_guard(const RosieTts *tts, int cooldown_ms);

/* Optional remote TTS synthesis hook (for VWP1 thin-client offloading, 0 MB local VRAM!). */
typedef bool (*RosieTtsRemoteFn)(const char *text, const char *lang, const char *voice,
                                 float speed, float volume, float **pcm_out, size_t *n_out,
                                 void *userdata);
typedef void *(*RosieTtsRefFn)(void *userdata);
typedef void (*RosieTtsUnrefFn)(void *userdata);

void rosie_tts_set_remote_fn(RosieTts *tts, RosieTtsRemoteFn fn, void *userdata);
/* Refcount-safe variant (C-11): acquires `ref_fn(userdata)` under `tts->mu` before invoking
 * blocking remote synthesis and releases `unref_fn(userdata)` afterward so hot-reload can never
 * free a `RosieRemoteClient` while an RPC is in flight. */
void rosie_tts_set_remote_fn_ex(RosieTts *tts,
                                RosieTtsRemoteFn fn,
                                void *userdata,
                                RosieTtsRefFn ref_fn,
                                RosieTtsUnrefFn unref_fn);

/* Instant <20 ms barge-in stop (cancels active PipeWire playback & clears pending queue). */
void rosie_tts_stop(RosieTts *tts);

/* Fire-and-forget asynchronous pre-warm for pluggable GPU TTS workers (e.g. Chatterbox ROCm).
 * Rate-limited internally so rapid wake/chat opens never spawn duplicate warm-up probes. */
void rosie_tts_prewarm_async(RosieTts *tts, const RosieConfig *cfg);

/* Cooperatively unload resident CPU ONNX TTS sessions after `idle_secs` of inactivity
 * (frees ~400+ MiB RSS; reloads transparently in ~150 ms on the next spoken reply).
 * Returns true if sessions were unloaded. */
bool rosie_tts_unload_idle(RosieTts *tts, uint32_t idle_secs);

/* Cooperatively ask any persistent external GPU TTS worker to unload and free VRAM
 * (e.g. before loading a heavy co-resident 8B Vision Specialist on <=16 GiB GPUs). Safe no-op on CPU/Win32. */
void rosie_tts_release_gpu_memory(const RosieConfig *cfg);

/* Speak `text` asynchronously on the TTS worker thread (non-blocking, interrupts prior speech).
 * `lang` may be "auto", "en", "tr", or NULL (uses `cfg->primary_language` + Turkish detection).
 * `on_done(completed, userdata)` fires once speech finishes (`completed=true`) or is interrupted. */
bool rosie_tts_speak_async(RosieTts *tts,
                           const RosieConfig *cfg,
                           const char *text,
                           const char *lang,
                           RosieTtsDoneCb on_done,
                           void *userdata);

/* Append a streamed sentence to the TTS FIFO queue WITHOUT interrupting ongoing speech.
 * Used for real-time sentence-streaming TTS while the LLM is still generating later sentences. */
bool rosie_tts_enqueue_async(RosieTts *tts,
                             const RosieConfig *cfg,
                             const char *text,
                             const char *lang);

/* Mark the end of a streamed TTS turn and attach `on_done` to fire as soon as the final queued
 * sentence finishes speaking (or immediately on the worker thread if already drained). */
void rosie_tts_finish_stream(RosieTts *tts,
                             RosieTtsDoneCb on_done,
                             void *userdata);

/* Synchronous synthesis into caller-freed float32 mono PCM (`*pcm_out` at 44100 Hz).
 * Used by unit tests and `rosie speak`. Returns false if models are missing or synthesis fails. */
bool rosie_tts_synthesize(RosieTts *tts,
                          const char *text,
                          const char *lang,
                          const char *voice,
                          float speed,
                          int steps,
                          float volume,
                          float **pcm_out,
                          size_t *n_samples_out);

/* Explicit engine-selected synchronous synthesis (falls back to built-in Supertonic-3 if engine missing). */
bool rosie_tts_synthesize_with_engine(RosieTts *tts,
                                      const char *engine_name,
                                      const char *text,
                                      const char *lang,
                                      const char *voice,
                                      float speed,
                                      int steps,
                                      float volume,
                                      float **pcm_out,
                                      size_t *n_samples_out);

/* Pure deterministic helpers (unit-tested directly in `tests/test_core.c`!). */
const char *rosie_tts_detect_lang(const char *text, const char *fallback_lang);
/* Expand numeric units/ranges/percentages/symbols ("400mg", "3-4", "50%", "25°C", "&")
 * into natural spoken words for EN and TR before character-level TTS synthesis. */
void        rosie_tts_normalize_spoken(const char *utf8_in, const char *lang,
                                       char *out, size_t out_cap);
size_t      rosie_tts_preprocess_nfkd(const char *utf8_in, const char *lang,
                                      uint16_t *codepoints_out, size_t max_cp);
const char *rosie_tts_next_chunk(const char *p, char *out, size_t cap,
                                 bool first_chunk, bool fast_split);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_TTS_H */
