/* Pure C17 Bidirectional Virtual PC Microphone Bridge Core (`src/core/rosie_mic_bridge.{h,c}`).
 *
 * ZERO OS / PipeWire / WASAPI headers — compiles identically across Linux, Windows, macOS,
 * and ASan/UBSan tests.
 *
 * Responsibilities:
 *   - Narrow SOLID `RosieVirtualMicBackend` vtable (Linux PipeWire Audio/Source/Virtual,
 *     Windows WASAPI virtual cable render, macOS CoreAudio virtual source, or mock test spy).
 *   - Wire packet parser for `ROSIE_UDP_PKT_MIC_AUDIO` (16):
 *       [seq:u32 LE][codec:u8 (1=Opus, 2=PCM16 LE)][flags:u8 (bit0=muted)][sample_rate:u16 LE][payload]
 *   - Adaptive 10–20 ms jitter buffer (8-slot reordering window) with duplicate rejection
 *   - Packet Loss Concealment (Opus native PLC or smooth exponential fade) + anti-click mute ramp
 *   - Automatic idle close after 2 s silence -> 0.00% idle CPU & zero orphan virtual mic devices!
 */
#ifndef ROSIE_CORE_MIC_BRIDGE_H
#define ROSIE_CORE_MIC_BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_VMIC_SAMPLE_RATE    48000
#define ROSIE_VMIC_CHANNELS       1
#define ROSIE_VMIC_FRAME_SAMPLES  480u  /* 10 ms @ 48 kHz mono */
#define ROSIE_VMIC_JITTER_SLOTS   8u    /* 80 ms reordering window */
#define ROSIE_VMIC_WIRE_HDR_BYTES 8u
#define ROSIE_VMIC_MAX_PAYLOAD    1024u /* Fits 480x2B PCM16 (960 B) or any Opus frame cleanly */
#define ROSIE_VMIC_IDLE_CLOSE_US  2000000LL /* Auto-close virtual mic after 2 s idle */

#define ROSIE_VMIC_CODEC_OPUS     1u
#define ROSIE_VMIC_CODEC_PCM16    2u
#define ROSIE_VMIC_FLAG_MUTED     (1u << 0)

/* Narrow Open/Closed Virtual Microphone OS Backend Vtable. */
typedef struct RosieVirtualMicBackend {
    const char *name;
    bool (*open)(void *ctx, int sample_rate, int channels, const char *device_label);
    bool (*write_pcm_f32)(void *ctx, const float *samples, size_t n_frames);
    void (*close)(void *ctx);
    void *ctx;
} RosieVirtualMicBackend;

/* Selected at compile time via `src/audio/vmic_pipewire.c`, `src/win32/win_vmic.cpp`, or `vmic_none.c`. */
const RosieVirtualMicBackend *rosie_virtual_mic_backend(void);

typedef struct {
    bool     occupied;
    uint32_t seq;
    bool     muted;
    float    pcm[ROSIE_VMIC_FRAME_SAMPLES];
} RosieMicJitterSlot;

typedef struct {
    uint64_t packets_rx;
    uint64_t packets_dup_or_late;
    uint64_t packets_corrupt;
    uint64_t frames_emitted;
    uint64_t frames_plc;
} RosieMicBridgeStats;

typedef struct {
    const RosieVirtualMicBackend *backend;
    bool                          is_open;
    bool                          has_seq;
    uint32_t                      next_play_seq;
    uint32_t                      max_rx_seq;
    int64_t                       last_rx_us;
    float                         mute_gain; /* Smooth 0..1 anti-click gain ramp */
    float                         last_pcm[ROSIE_VMIC_FRAME_SAMPLES];
    RosieMicJitterSlot            jitter[ROSIE_VMIC_JITTER_SLOTS];
    void                         *opus_dec; /* Opaque OpusDecoder* when ROSIE_HAS_OPUS */
    RosieMicBridgeStats           stats;
} RosieMicBridge;

void rosie_mic_bridge_init(RosieMicBridge *b, const RosieVirtualMicBackend *backend);
void rosie_mic_bridge_clear(RosieMicBridge *b);

/* Pack a `ROSIE_UDP_PKT_MIC_AUDIO` plaintext payload (returns bytes written, 0 on error). */
size_t rosie_mic_packet_pack(uint32_t       seq,
                             uint8_t        codec,
                             uint8_t        flags,
                             uint16_t       sample_rate,
                             const uint8_t *payload,
                             size_t         payload_len,
                             uint8_t       *out,
                             size_t         out_cap);

/* Ingest one decrypted `ROSIE_UDP_PKT_MIC_AUDIO` packet into the jitter buffer.
 * Automatically opens the OS virtual mic on first valid packet and emits ready in-order frames.
 * Returns true if packet was valid (false if malformed/corrupt/duplicate/late). */
bool rosie_mic_bridge_on_packet(RosieMicBridge *b,
                                const uint8_t  *pkt,
                                size_t          pkt_len,
                                int64_t         now_us);

/* Emit one 10 ms frame (either in-order buffered audio or PLC if missing). Returns true if emitted. */
bool rosie_mic_bridge_step_emit(RosieMicBridge *b);

/* Auto-close virtual mic backend after `ROSIE_VMIC_IDLE_CLOSE_US` of silence (0% idle CPU). */
void rosie_mic_bridge_poll_idle(RosieMicBridge *b, int64_t now_us);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_MIC_BRIDGE_H */
