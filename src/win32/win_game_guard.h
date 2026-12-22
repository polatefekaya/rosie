/* 3-layer anti-cheat-safe Windows Game Guard (fullscreen + windowed/half-screen + DXGI VRAM pressure).
 *
 * Detects games even when played in borderless windowed or half-screen mode without ever
 * hooking processes or touching game memory:
 *   1. Fullscreen D3D/Vulkan check (SHQueryUserNotificationState)
 *   2. Game library path scan (Steam, Epic, Riot, Xbox, Battle.net, GOG, EA, Ubisoft) + user process list
 *   3. Live DXGI local VRAM pressure check (evicts Volly's model before ANY GPU app starves)
 */
#ifndef VOLLY_WIN_GAME_GUARD_H
#define VOLLY_WIN_GAME_GUARD_H

#include "core/volly_config.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool active;
    char reason[128];
} VollyGameGuardStatus;

/* Evaluate all 3 game/VRAM-pressure layers (safe to call every ~2-3 seconds while idle). */
VollyGameGuardStatus volly_win_game_guard_check(const VollyConfig *cfg);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_WIN_GAME_GUARD_H */
