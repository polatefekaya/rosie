/* Pure C17 Portable Hardware Probe & Auto-Tiering (Linux sysfs/proc + Windows DXGI, zero GLib). */
#ifndef ROSIE_CORE_HW_H
#define ROSIE_CORE_HW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ROSIE_TIER_HIGH = 0,      /* >= 10 GiB VRAM -> Gemma 4 E4B (full GPU, best quality) */
    ROSIE_TIER_BALANCED,      /* 6–9.9 GiB VRAM -> Gemma 4 E2B (full GPU, fast 8 GB GPUs) */
    ROSIE_TIER_LIGHT,         /* < 6 GiB VRAM / iGPU -> Gemma 4 E2B hybrid/CPU safe mode */
} RosieHwTier;

typedef struct {
    char        gpu_name[96];
    uint64_t    vram_total_mb;
    uint64_t    vram_free_mb;
    uint64_t    ram_total_mb;
    int         cpu_threads;
    int         cpu_physical_cores;
    bool        has_discrete_gpu;
    RosieHwTier recommended_tier;
} RosieHwInfo;

typedef struct {
    const char *tier_name;
    const char *model_tag;
    bool        use_gpu;
    int         gpu_layers;
    int         n_ctx;
    const char *summary;
} RosieTierSpec;

/* Probe local GPU VRAM, system RAM, CPU threads/physical cores, and compute recommended Rosie tier. */
void rosie_hw_probe(RosieHwInfo *out);

/* Detect true physical CPU core count dynamically (Linux sysfs topology, macOS sysctl,
 * Windows GetLogicalProcessorInformationEx) — never hardcodes core counts or guesses SMT! */
int rosie_hw_physical_cores(void);

/* Choose optimal CPU ONNX intra-op thread count from detected physical core count.
 * Uses physical cores up to `max_cap` (clamped [1, max_cap]) to avoid SMT contention. */
int rosie_hw_choose_onnx_threads(int physical_cores, int max_cap);

/* Resolve concrete Gemma 4 parameters for a given hardware tier. */
RosieTierSpec rosie_hw_tier_spec(RosieHwTier tier);

/* Configurable GPU layer offloading sentinels (shared by config.toml, llama.cpp & vision worker). */
#define ROSIE_GPU_LAYERS_AUTO (-2) /* Auto-size GPU layers from live free VRAM; overflow excess layers cleanly to RAM */
#define ROSIE_GPU_LAYERS_ALL  (-1) /* Force full GPU offload (999 layers, no RAM overflow cap) */

typedef struct {
    uint64_t model_file_bytes;   /* GGUF weight file size on disk */
    uint64_t mmproj_file_bytes;  /* Optional vision/audio mmproj GGUF size (0 if none) */
    uint32_t n_ctx;              /* Context window (F16 KV budget estimated conservatively — no KV quant!) */
    uint32_t total_layers;       /* Model transformer layer count (0 = auto-estimate from GGUF size) */
    uint64_t vram_free_mb;       /* Live free GPU VRAM in MiB (from rosie_hw_probe()) */
    uint64_t ram_total_mb;       /* Total system RAM in MiB */
    uint32_t vram_reserve_mb;    /* Safety headroom kept free for compositor/Vulkan/compute graph (default 1024) */
    int      requested_layers;   /* ROSIE_GPU_LAYERS_AUTO (-2), ROSIE_GPU_LAYERS_ALL (-1), 0 (CPU), or 1..999 */
    bool     allow_ram_offload;  /* false -> AUTO falls back to full GPU (999) when GPU is enabled */
    bool     keep_mmproj_on_gpu; /* true -> reserve mmproj VRAM first so ViT stays fast on GPU */
} RosieVramPlanInput;

typedef struct {
    int      gpu_layers;         /* Concrete n_gpu_layers passed to llama.cpp (0..999) */
    int      ram_layers;         /* Number of layers cleanly overflowed to system RAM */
    int      total_layers;       /* Effective transformer layer count used in planning */
    bool     mmproj_on_gpu;      /* Whether mmproj fits cleanly on GPU */
    bool     offloaded_to_ram;   /* True when model exceeded free VRAM and split GPU + RAM */
    uint64_t est_vram_used_mb;   /* Estimated GPU VRAM usage in MiB */
    uint64_t est_ram_used_mb;    /* Estimated system RAM usage for overflow layers in MiB */
} RosieVramPlan;

/* Pure-C17 deterministic VRAM-aware GPU/RAM layer splitter (zero OS/GPU API calls — 100% testable). */
RosieVramPlan rosie_hw_plan_vram_offload(const RosieVramPlanInput *in);

/* Cooperative dynamic VRAM slot eviction check: returns true if a peer worker slot (e.g. Brain
 * <-> Vision Specialist) should be unloaded first so the incoming model (`incoming_mb`) fits
 * cleanly on GPU with `reserve_mb` safety headroom (always returns true when `free_vram_mb == 0`). */
bool rosie_hw_vram_should_evict_peer(uint64_t free_vram_mb,
                                     uint64_t incoming_mb,
                                     uint64_t reserve_mb);

/* Human-readable tier name ("high", "balanced", "light"). */
const char *rosie_hw_tier_name(RosieHwTier tier);

/* Portable local model cache management (~/.local/share/rosie/models | %LOCALAPPDATA%\Rosie\models). */
char    *rosie_hw_models_dir(void);
uint64_t rosie_hw_models_disk_bytes(int *file_count_out);
int      rosie_hw_models_remove_local(uint64_t *freed_bytes_out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_HW_H */
