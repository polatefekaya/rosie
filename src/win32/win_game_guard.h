/* 3-layer anti-cheat-safe Windows Game Guard (fullscreen + windowed/half-screen + DXGI VRAM pressure).
 *
 * Detects games even when played in borderless windowed or half-screen mode without ever
 * hooking processes or touching game memory:
 *   1. Fullscreen D3D/Vulkan check (SHQueryUserNotificationState)
 *   2. Game library path scan (Steam, Epic, Riot, Xbox, Battle.net, GOG, EA, Ubisoft) + user process list
 *   3. Live DXGI local VRAM pressure check (evicts Rosie's model before ANY GPU app starves)
 */
#ifndef ROSIE_WIN_GAME_GUARD_H
#define ROSIE_WIN_GAME_GUARD_H

#include "core/rosie_config.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool active;
    char reason[128];
} RosieGameGuardStatus;

/* Evaluate all 3 game/VRAM-pressure layers (safe to call every ~2-3 seconds while idle). */
RosieGameGuardStatus rosie_win_game_guard_check(const RosieConfig *cfg);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_WIN_GAME_GUARD_H */
