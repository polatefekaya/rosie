/* Live Visual Tracker Debug Overlay ("CU Radar · Dev").
 *
 * Click-through GTK4 Layer-Shell overlay (`rosie-hud` namespace) displaying real-time
 * Retina Tile Classifications (CYCLIC_ANIM, MEDIA_STREAM, SCROLL_SHIFT, SEMANTIC_EVENT),
 * 4-Tier Moving-Object Tracks (OC-SORT + velocity vectors + Tier-3 Occlusion/Re-ID status),
 * Chronotope retarget vectors, and sub-millisecond GPU/CPU timing telemetry.
 *
 * Accessible ONLY via:
 *   - Secret `Ctrl+Shift+D` Dev Menu -> HUD -> "CU Radar · Dev"
 *   - Direct CLI `rosie cu-radar`
 */
#ifndef ROSIE_CU_RADAR_H
#define ROSIE_CU_RADAR_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RosieCuRadar RosieCuRadar;

/* Daemon-embedded lifecycle (non-blocking; runs inside active GtkApplication). */
RosieCuRadar *rosie_cu_radar_create(void *gtk_app);
void          rosie_cu_radar_set_enabled(RosieCuRadar *radar, bool enabled);
void          rosie_cu_radar_destroy(RosieCuRadar *radar);

/* Standalone CLI runner (`rosie cu-radar`, Ctrl+C or Escape to exit). */
int           rosie_cu_radar_run_standalone(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CU_RADAR_H */
