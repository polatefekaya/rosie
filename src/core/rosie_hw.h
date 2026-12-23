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

/* Probe local GPU VRAM, system RAM, CPU threads, and compute recommended Rosie tier. */
void rosie_hw_probe(RosieHwInfo *out);

/* Resolve concrete Gemma 4 parameters for a given hardware tier. */
RosieTierSpec rosie_hw_tier_spec(RosieHwTier tier);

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
