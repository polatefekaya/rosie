/* Pure C17 Dictation History Ring Buffers (RAM + optional persistent disk JSONL, zero GLib). */
#ifndef ROSIE_CORE_HISTORY_H
#define ROSIE_CORE_HISTORY_H

#include "rosie_base.h"
#include "rosie_config.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int64_t ts;
    char   *profile;
    char   *text;
} RosieHistoryEntry;

void rosie_history_entry_free(void *ptr);

/* Append one dictation entry to the RAM ring and (if enabled) the persistent disk ring. */
void rosie_history_append(
    const char        *ram_path,
    const char        *disk_path,
    const RosieConfig *cfg,
    const char        *text,
    const char        *app_profile
);

/* Load deduplicated newest-first RosieHistoryEntry* items into out_vec (initialized with rosie_history_entry_free). */
void rosie_history_load(
    const char        *ram_path,
    const char        *disk_path,
    const RosieConfig *cfg,
    RosieVec          *out_vec
);

/* Clear RAM history and optionally persistent disk history. */
void rosie_history_clear(const char *ram_path, const char *disk_path, bool include_disk);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_HISTORY_H */
