/* Pure C17 Persistent Cross-Session User Memory (`RosieUserMemory`).
 *
 * ZERO GLib / ZERO GTK / ZERO OS-specific deps — compiles identically on Linux, Windows, macOS.
 * Stores durable user facts & preferences (workspace habits, preferred browser/editor, project
 * paths, personal preferences) in human-readable JSONL (`~/.local/share/rosie/memory.jsonl`),
 * injected compactly into both Voice Chat and Desktop Agent prompts across restarts.
 */
#ifndef ROSIE_CORE_MEMORY_H
#define ROSIE_CORE_MEMORY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_USERMEM_MAX_ENTRIES  64
#define ROSIE_USERMEM_KEY_CAP      64
#define ROSIE_USERMEM_VAL_CAP      192
#define ROSIE_USERMEM_CAT_CAP      24

typedef struct {
    char    key[ROSIE_USERMEM_KEY_CAP];
    char    value[ROSIE_USERMEM_VAL_CAP];
    char    category[ROSIE_USERMEM_CAT_CAP]; /* e.g. "preference", "app", "path", "fact" */
    int64_t updated_s;
} RosieUserMemEntry;

typedef struct {
    RosieUserMemEntry entries[ROSIE_USERMEM_MAX_ENTRIES];
    uint32_t          count;
    char              path[512];
} RosieUserMemory;

void     rosie_usermem_init(RosieUserMemory *m, const char *path);
bool     rosie_usermem_load(RosieUserMemory *m);
bool     rosie_usermem_save(const RosieUserMemory *m);

/* Insert or update a durable fact by normalized key (case-insensitive). Returns true if stored. */
bool     rosie_usermem_upsert(RosieUserMemory *m, const char *key, const char *value,
                              const char *category);

/* Convenience helper: parses `"key=value"` or freeform `"I use Firefox on workspace 2"`
 * (auto-derives a compact normalized key when no `=` is present). */
bool     rosie_usermem_remember_note(RosieUserMemory *m, const char *note);

/* Remove any fact whose key or value matches `query` (case-insensitive substring). Returns removed count. */
uint32_t rosie_usermem_forget(RosieUserMemory *m, const char *query);

/* Format a token-budgeted `USER_MEMORY:\n  - ...` digest (`<= out_cap` chars). Returns bytes written. */
size_t   rosie_usermem_format_prompt(const RosieUserMemory *m, char *out, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_MEMORY_H */
