/* Pure C17 Portable Hardware Probe & Auto-Tiering (Linux sysfs/proc + Windows DXGI, zero GLib). */
#ifndef VOLLY_CORE_HW_H
#define VOLLY_CORE_HW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VOLLY_TIER_HIGH = 0,      /* >= 10 GiB VRAM -> Gemma 4 E4B (full GPU, best quality) */
    VOLLY_TIER_BALANCED,      /* 6–9.9 GiB VRAM -> Gemma 4 E2B (full GPU, fast 8 GB GPUs) */
    VOLLY_TIER_LIGHT,         /* < 6 GiB VRAM / iGPU -> Gemma 4 E2B hybrid/CPU safe mode */
} VollyHwTier;

typedef struct {
    char        gpu_name[96];
    uint64_t    vram_total_mb;
    uint64_t    vram_free_mb;
    uint64_t    ram_total_mb;
    int         cpu_threads;
    bool        has_discrete_gpu;
    VollyHwTier recommended_tier;
} VollyHwInfo;

typedef struct {
    const char *tier_name;
    const char *model_tag;
    bool        use_gpu;
    int         gpu_layers;
    int         n_ctx;
    const char *summary;
} VollyTierSpec;

/* Probe local GPU VRAM, system RAM, CPU threads, and compute recommended Volly tier. */
void volly_hw_probe(VollyHwInfo *out);

/* Resolve concrete Gemma 4 parameters for a given hardware tier. */
VollyTierSpec volly_hw_tier_spec(VollyHwTier tier);

/* Human-readable tier name ("high", "balanced", "light"). */
const char *volly_hw_tier_name(VollyHwTier tier);

/* Portable local model cache management (~/.local/share/volly/models | %LOCALAPPDATA%\Volly\models). */
char    *volly_hw_models_dir(void);
uint64_t volly_hw_models_disk_bytes(int *file_count_out);
int      volly_hw_models_remove_local(uint64_t *freed_bytes_out);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_HW_H */
