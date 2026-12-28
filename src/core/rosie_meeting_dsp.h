/* Pure C17 Meeting Audio DSP, Acoustic Echo/Bleed Gate, Speaker Diarizer & Seekable Opus Archive.
 *
 * ZERO GLib, ZERO GTK, ZERO OS-specific headers — shared across Linux, Windows, and macOS!
 *
 * Provides:
 *   1. RosieEchoGate      : cross-stream acoustic bleed suppression (prevents speakers bleeding into "You")
 *   2. RosieTrackChunker  : crash-safe dual-track rolling VAD chunker (12-22 s speech segments)
 *   3. RosieSpeakerCluster: pure-C17 real-time voiceprint diarizer (Speaker 1..6 on System track)
 *   4. RosieOpusArchive   : compact ~10.8 MB/hr seekable Opus container (.vma) with <1 ms timestamp seek
 *   5. Audio file decoder : native pure-C17 WAV reader + optional ffmpeg fallback for MP3/MP4/MKV/M4A
 */
#ifndef ROSIE_CORE_MEETING_DSP_H
#define ROSIE_CORE_MEETING_DSP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_MEETING_SR          16000
#define ROSIE_MEETING_FRAME_N     320   /* 20 ms @ 16 kHz */
#define ROSIE_MEETING_MAX_SPEAKERS 6
#define ROSIE_VOICEPRINT_DIM      16

typedef enum {
    ROSIE_TRACK_YOU = 0,   /* Local microphone */
    ROSIE_TRACK_OTHER = 1, /* System audio loopback */
} RosieTrackId;

/* ---------- 1. Acoustic Echo / Speaker-Bleed Gate ---------- */
typedef struct {
    float sys_env;          /* Smoothed system audio RMS envelope */
    float mic_env;          /* Smoothed mic RMS envelope */
    float bleed_ratio;      /* Estimated speaker->mic acoustic coupling [0.05..0.85] */
    float sys_ring[1600];   /* 100 ms recent system PCM for zero-lag/delayed correlation */
    size_t sys_ring_pos;
    bool   sys_ring_filled;
} RosieEchoGate;

void rosie_echo_gate_init(RosieEchoGate *g);

/* Update system envelope with a 16 kHz mono system-audio block. Returns smoothed system RMS. */
float rosie_echo_gate_feed_sys(RosieEchoGate *g, const float *sys_pcm, size_t n);

/* Inspect a mic block against current system audio.
 * Returns true if the mic block is predominantly speaker bleed/echo (should be suppressed from "You").
 * Writes smoothed mic RMS to `*mic_rms_out` if non-NULL.
 */
bool rosie_echo_gate_is_bleed(RosieEchoGate *g, const float *mic_pcm, size_t n, float *mic_rms_out);

/* ---------- 2. Crash-Safe Rolling VAD Track Chunker ---------- */
typedef struct {
    float   *pcm;          /* Dynamic speech buffer */
    size_t   len;
    size_t   cap;
    int64_t  chunk_start_ms;
    float    noise_floor;
    int      speech_frames;
    int      silence_frames;
    bool     in_speech;
    int      min_chunk_ms;    /* Min speech before pause flush (default 2400 ms) */
    int      pause_flush_ms;  /* Silence tail to flush cleanly (default 900 ms) */
    int      max_chunk_ms;    /* Hard upper cap (default 22000 ms) */
    int      overlap_ms;      /* Pre-roll overlap retained on max_chunk_ms slice (default 1200 ms) */
    float    speech_thresh;   /* RMS floor (default 0.012) */
    bool     last_chunk_overlapped; /* True when the chunk JUST emitted begins with `overlap_ms` pre-roll
                                     * duplicated from the previous chunk's tail (caller should strip
                                     * duplicated boundary words, see `rosie_meeting_strip_overlap_prefix`). */
    bool     pending_overlap;       /* Internal: buffered chunk currently starts with retained pre-roll */
} RosieTrackChunker;

void rosie_track_chunker_init(RosieTrackChunker *c);
void rosie_track_chunker_clear(RosieTrackChunker *c);

/* Feed 16 kHz mono samples (`is_gated` = true treats block as silence, e.g. echo-bleed/paused).
 * If a complete chunk is ready to transcribe, transfers heap PCM to `*out_pcm` (caller frees!),
 * sets `*out_len` and `*out_start_ms`, and returns true.
 */
bool rosie_track_chunker_feed(
    RosieTrackChunker *c,
    const float       *pcm,
    size_t             n,
    int64_t            now_ms,
    bool               is_gated,
    float            **out_pcm,
    size_t            *out_len,
    int64_t           *out_start_ms
);

/* Force-flush any buffered speech >= 0.35 s (called on meeting stop/pause). */
bool rosie_track_chunker_flush(
    RosieTrackChunker *c,
    float            **out_pcm,
    size_t            *out_len,
    int64_t           *out_start_ms
);

/* ---------- 3. Pure-C17 Lightweight Speaker Diarizer (Phase 12.3) ---------- */
typedef struct {
    float centroids[ROSIE_MEETING_MAX_SPEAKERS][ROSIE_VOICEPRINT_DIM];
    int   counts[ROSIE_MEETING_MAX_SPEAKERS];
    int   num_speakers;
    float merge_threshold; /* Cosine similarity threshold (default 0.86) */
} RosieSpeakerCluster;

void rosie_speaker_cluster_init(RosieSpeakerCluster *sc);

/* Extract a unit-normalized 16-dim acoustic voiceprint (log-mel bands + spectral shape + F0)
 * from 16 kHz mono PCM. Returns false if segment is too quiet/short (< 0.4 s voiced).
 */
bool rosie_voiceprint_extract(const float *pcm, size_t n, float out_vec[ROSIE_VOICEPRINT_DIM]);

/* Assign chunk to an existing or new speaker (returns 1..ROSIE_MEETING_MAX_SPEAKERS, or 0 if unvoiced). */
int rosie_speaker_cluster_assign(RosieSpeakerCluster *sc, const float *pcm, size_t n);

/* ---------- 4. Compact Seekable Opus Archive (.vma — ~10.8 MB/hr) ---------- */
typedef struct RosieOpusArchive RosieOpusArchive;

/* Create/open a new seekable .vma archive for writing 16 kHz mono audio. */
RosieOpusArchive *rosie_opus_archive_create(const char *path);

/* Append 16 kHz mono F32 PCM (buffered internally into 20 ms Opus frames). */
bool rosie_opus_archive_write(RosieOpusArchive *ar, const float *pcm, size_t n);

/* Flush tail, write header frame count, and close archive. */
void rosie_opus_archive_close(RosieOpusArchive *ar);

/* Read and decode `[start_ms, start_ms + duration_ms)` from a `.vma` file into 16 kHz mono F32 PCM.
 * Caller frees `*out_pcm` with `free()`. Returns true if >= 1 sample decoded.
 */
bool rosie_opus_archive_read_range(
    const char *path,
    int64_t     start_ms,
    int64_t     duration_ms,
    float     **out_pcm,
    size_t     *out_len
);

/* Return total archived duration in milliseconds (or 0 on error). */
int64_t rosie_opus_archive_duration_ms(const char *path);

/* ---------- 5. Audio / Video File Decoder (`rosie meeting transcribe <file>`) ---------- */
/* Decode a local WAV file natively in pure C17 (or MP3/M4A/OGG/MP4/MKV/WEBM via ffmpeg when
 * available) to 16 kHz mono F32 PCM. Caller frees `*out_pcm` with `free()`.
 */
bool rosie_meeting_decode_audio_file(const char *path, float **out_pcm, size_t *out_len);

/* ---------- 6. Sample-Aligned Dual-Track Soft-Clip Mixer (You + Other -> Mono) ---------- */
/* Fixes Dual-Call half-mute .vma archives & scrambled bookmark rings: buffers recent mic samples
 * and mixes them sample-for-sample with incoming system audio via `tanhf()` soft-clipping. */
#define ROSIE_DUAL_MIX_RING 16000 /* 1 second @ 16 kHz */

typedef struct {
    float  mic_ring[ROSIE_DUAL_MIX_RING];
    size_t mic_read;
    size_t mic_write;
    size_t mic_avail;
} RosieDualTrackMixer;

void   rosie_dual_mixer_init(RosieDualTrackMixer *m);
void   rosie_dual_mixer_push_mic(RosieDualTrackMixer *m, const float *mic_pcm, size_t n);
/* Mix `sys_pcm[0..n)` with available mic samples (or pass through cleanly in system-only mode)
 * into `mixed_out[0..n)`. Always writes `n` soft-clipped samples. */
void   rosie_dual_mixer_mix_sys(RosieDualTrackMixer *m, const float *sys_pcm, size_t n, float *mixed_out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_MEETING_DSP_H */
