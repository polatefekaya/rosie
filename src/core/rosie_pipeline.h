/* Pure C17 Unified Dictation Pipeline Core (ZERO GLib, ZERO GTK, ZERO Win32).
 *
 * Single source of truth shared identically by:
 *  - Linux Wayland daemon (`src/asr/asr_gemma4.c`, `src/deliver.c`)
 *  - Windows 10/11 daemon (`src/win32/win_main.c`)
 *  - Future real-time WebSocket Server & Mobile IME (`src/core/rosie_ws.c`)
 *
 * Owns the canonical, tested pipeline:
 *   PCM level/VAD -> Audio DSP + Gemma 4 Audio -> Hallucination Guard -> Pause Stitch ->
 *   Voice Commands (pre + post LLM) -> Voice Edit / Snippets / 2-Pass Gemma 4 Polish ->
 *   Deterministic Filler & Crutch Scrubber -> Smart Trailing Space Formatting.
 */
#ifndef ROSIE_CORE_PIPELINE_H
#define ROSIE_CORE_PIPELINE_H

#include "rosie_config.h"
#include "rosie_screen.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*RosiePipelineStreamCb)(const char *partial_text, void *userdata);

/* Injectable LLM callbacks so Linux, Windows, WebSocket, and unit tests all run the EXACT same pipeline! */
typedef struct {
    char *(*cleanup)(
        const RosieConfig    *cfg,
        const char           *raw_text,
        const char           *app_profile,
        RosiePipelineStreamCb on_partial,
        void                 *userdata
    );
    char *(*transform)(
        const RosieConfig    *cfg,
        const char           *selection,
        const char           *instruction,
        const char           *app_profile,
        RosiePipelineStreamCb on_partial,
        void                 *userdata
    );
} RosiePipelineLlmOps;

typedef enum {
    ROSIE_PIPE_EMPTY = 0,     /* nothing to deliver (silence or pure hallucination) */
    ROSIE_PIPE_BUFFERED,      /* paused segment stitched into `new_pause_buffer` */
    ROSIE_PIPE_CANCEL,        /* spoken cancel command */
    ROSIE_PIPE_LANG_SWITCH,   /* spoken language switch -> `next_lang` */
    ROSIE_PIPE_SEND_ONLY,     /* standalone "send it" -> press Enter without pasting */
    ROSIE_PIPE_DELIVER,       /* deliver `paste_text` (and record clean `final_text` in history) */
    ROSIE_PIPE_REMEMBER_WORD, /* spoken "remember word <X>": final_text holds <X> to persist to vocab */
} RosiePipelineAction;

typedef struct {
    const RosieConfig    *cfg;
    const char           *raw_transcript;   /* freshly transcribed text (may be NULL if only pause_buffer) */
    const char           *pause_buffer;     /* optional previously buffered pause text */
    const char           *edit_selection;   /* non-NULL when in Voice Edit mode */
    const char           *app_profile;      /* "code" | "terminal" | "chat" | "prose" */
    const char           *app_id;           /* optional active app class/exe for [apps.<class>] rules */
    const char           *window_title;     /* optional active window title for [apps.<class>] rules */
    const char           *active_lang;      /* current ISO-639-1 language code ("en", "tr", ...) */
    bool                  is_paused;        /* true when double-tap pause is active */
    bool                  is_translate;     /* true when one-pass speech-to-translate ran (skips re-polish) */
    bool                  submit_armed;     /* true when Enter/submit hotkey armed auto-submit */
    bool                  skip_llm_cleanup; /* force skip text LLM cleanup (normally false) */
    const RosiePipelineLlmOps *llm;         /* optional LLM ops (NULL skips LLM calls) */
    RosiePipelineStreamCb on_partial;       /* optional streaming callback */
    void                 *userdata;
} RosiePipelineInput;

typedef struct {
    RosiePipelineAction action;
    char               *final_text;       /* trimmed clean text for History & last_text */
    char               *paste_text;       /* final_text + optional smart trailing space */
    char               *new_pause_buffer; /* set when action == ROSIE_PIPE_BUFFERED */
    char                history_tag[32];  /* "code" | "terminal" | "chat" | "prose" | "edit" | "snippet" */
    char                next_lang[16];    /* set when action == ROSIE_PIPE_LANG_SWITCH */
    bool                auto_submit;      /* true when caller should press Enter after pasting */
} RosiePipelineResult;

/* Execute the full canonical post-transcription pipeline. Caller frees via rosie_pipeline_result_clear(). */
void rosie_pipeline_process_transcript(const RosiePipelineInput *in, RosiePipelineResult *out);
void rosie_pipeline_result_clear(RosiePipelineResult *res);

/* Incremental per-chunk polish helper for background pause-chunking and final short tails:
 * strips silence hallucinations, detects and strips trailing/standalone "send it" BEFORE LLM
 * cleanup (setting *send_triggered_out = true when non-NULL so Polished mode never eats it!),
 * runs Faithful/Polished text cleanup on JUST this chunk, and applies the 0 ms filler scrubber.
 * Caller frees the returned string with free().
 */
char *rosie_pipeline_polish_chunk(
    const RosieConfig         *cfg,
    const char                *raw_chunk,
    const char                *app_profile,
    const RosiePipelineLlmOps *llm,
    RosiePipelineStreamCb      on_partial,
    void                      *userdata,
    bool                      *send_triggered_out
);

/* Unified RMS + Peak visual level meter [0..1] (identical feel across Linux, Windows, and WS). */
double rosie_pipeline_measure_level(const float *pcm, size_t n, const RosieConfig *cfg);

/* Gain-aware, short-cue-safe speech detector (25 ms frames, >= 75 ms active speech):
 * catches brief trailing cues like "send it" (~200 ms) while still rejecting steady room noise!
 */
bool rosie_pipeline_has_speech(const float *pcm, size_t n, int sample_rate, const RosieConfig *cfg);

/* Extensible options for single-pass audio transcription, one-pass translation, tone & vision spelling. */
typedef struct {
    const char             *lang;
    const char             *app_profile;
    const char             *window_title;
    const char             *prev_context;
    const char             *tone_hint;        /* optional [apps.<class>] tone ("casual", "formal", "technical") */
    const char             *translate_target; /* non-NULL -> one-pass speech-to-translated-text into this language */
    const RosieScreenImage *screen_img;       /* optional compact RGB active-window snapshot (0 extra VRAM) */
    bool                    is_voice_edit;
    int                     max_tokens;
} RosieAudioTranscribeOpts;

char *rosie_pipeline_transcribe_audio_opts(
    const RosieConfig              *cfg,
    const float                    *pcm_16k,
    size_t                          n_samples,
    const RosieAudioTranscribeOpts *opts,
    const atomic_bool              *cancel,
    RosiePipelineStreamCb           on_partial,
    void                           *userdata,
    double                         *encode_ms_out,
    double                         *total_ms_out
);

/* Unified Audio DSP + Gemma 4 Audio transcription step (usable by Linux, Windows, and WS). */
char *rosie_pipeline_transcribe_audio_ex(
    const RosieConfig    *cfg,
    const float          *pcm_16k,
    size_t                n_samples,
    const char           *lang,
    const char           *app_profile,
    const char           *prev_context,
    bool                  is_voice_edit,
    int                   max_tokens,
    const atomic_bool    *cancel,
    RosiePipelineStreamCb on_partial,
    void                 *userdata,
    double               *encode_ms_out,
    double               *total_ms_out
);

char *rosie_pipeline_transcribe_audio(
    const RosieConfig    *cfg,
    const float          *pcm_16k,
    size_t                n_samples,
    const char           *lang,
    const char           *app_profile,
    bool                  is_voice_edit,
    int                   max_tokens,
    const atomic_bool    *cancel,
    RosiePipelineStreamCb on_partial,
    void                 *userdata,
    double               *encode_ms_out,
    double               *total_ms_out
);

/* Fast rolling live-preview transcription (Gemma 4 `is_preview=true` with < 8 ms stop preemption,
 * tight speech trimming, live punctuation, and refusal/hallucination filtering).
 * Returns heap-allocated preview phrase (caller frees with free()), or NULL on silence / cancel.
 */
char *rosie_pipeline_transcribe_preview(
    const RosieConfig *cfg,
    const float       *pcm_16k,
    size_t             n_samples,
    const char        *lang,
    const atomic_bool *cancel,
    double            *total_ms_out
);

/* Default Gemma 4 text LLM ops backed by the shared resident `rosie_gemma_ctx` (when compiled with llama.cpp). */
const RosiePipelineLlmOps *rosie_pipeline_gemma_llm_ops(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_PIPELINE_H */
