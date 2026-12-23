/* Live Visual Tracker & Scene Graph Debug Overlay ("CU Radar · Dev").
 *
 * Click-through GTK4 Layer-Shell overlay (`rosie-cu-radar` namespace) displaying real-time:
 *   - Retina Tile Classifications (CYCLIC_ANIM, MEDIA_STREAM, SCROLL_SHIFT, SEMANTIC_EVENT)
 *   - 4-Tier Moving-Object Tracks (OC-SORT + velocity vectors + Tier-3 Occlusion/Re-ID status)
 *   - Chronotope EODA live pending-click retargeting vector (orig -> predicted)
 *   - Universal Scene Graph Set-of-Mark IDs (`[1]..[N]`) + Highlight-Bar `*SEL` tags
 *   - Sub-millisecond GPU/CPU timing telemetry pill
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

/* Standalone CLI runner (`rosie cu-radar`, or `rosie cu-radar snapshot <out.png>` / `demo <out.png>`). */
int           rosie_cu_radar_run_cli(const char *mode, const char *out_path);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CU_RADAR_H */
