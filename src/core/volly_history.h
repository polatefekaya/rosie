/* Pure C17 Dictation History Ring Buffers (RAM + optional persistent disk JSONL, zero GLib). */
#ifndef VOLLY_CORE_HISTORY_H
#define VOLLY_CORE_HISTORY_H

#include "volly_base.h"
#include "volly_config.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int64_t ts;
    char   *profile;
    char   *text;
} VollyHistoryEntry;

void volly_history_entry_free(void *ptr);

/* Append one dictation entry to the RAM ring and (if enabled) the persistent disk ring. */
void volly_history_append(
    const char        *ram_path,
    const char        *disk_path,
    const VollyConfig *cfg,
    const char        *text,
    const char        *app_profile
);

/* Load deduplicated newest-first VollyHistoryEntry* items into out_vec (initialized with volly_history_entry_free). */
void volly_history_load(
    const char        *ram_path,
    const char        *disk_path,
    const VollyConfig *cfg,
    VollyVec          *out_vec
);

/* Clear RAM history and optionally persistent disk history. */
void volly_history_clear(const char *ram_path, const char *disk_path, bool include_disk);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_HISTORY_H */
