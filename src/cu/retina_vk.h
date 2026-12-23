/* Vulkan Compute Tile Hasher for Rosie Retina (Block 2a GPU Accelerator).
 *
 * Dispatches `shaders/cu_tile_hash.comp` over a 32x32 tile grid and reads back a
 * tiny std430 SSBO of `RosieCuTileHash` (32 bytes/tile -> ~115 KB at 1440p).
 */
#ifndef ROSIE_CU_RETINA_VK_H
#define ROSIE_CU_RETINA_VK_H

#include "core/rosie_cu_retina.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RosieCuVk RosieCuVk;

RosieCuVk *rosie_cu_vk_create(void);
void       rosie_cu_vk_destroy(RosieCuVk *vk);

/* Hash an RGBA8 (or BGRA8 if `is_bgra == true`) frame on the Vulkan compute queue.
 * Returns true on success and populates `tiles_out` + optional `elapsed_us`. */
bool rosie_cu_vk_hash_frame(RosieCuVk *vk,
                            const uint8_t *pixels, int32_t width, int32_t height,
                            int32_t stride, bool is_bgra,
                            RosieCuTileHash *tiles_out, size_t max_tiles,
                            double *elapsed_us);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CU_RETINA_VK_H */
