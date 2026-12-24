/* Pure C17 Universal Terminal ANSI/Delta/Prompt-Idle Engine (`RosieCuTermTracker`).
 *
 * Terminal-agnostic (works identically on output from kitty, tmux, wezterm, PTY streams,
 * Windows ConPTY, SSH sessions — zero terminal-specific adapters in core):
 *   1. Full ANSI/CSI/OSC escape sequence + carriage-return progress-bar stripper
 *   2. Deterministic braille/ASCII spinner & progress-noise line rejection
 *   3. Exact scrolling only-new-lines delta extraction via suffix-prefix line-hash alignment
 *   4. Deterministic interactive prompt-ready & settled-output detection
 *
 * ZERO GLib / GTK / Wayland / Win32 dependencies.
 */
#ifndef ROSIE_CORE_CU_TERM_H
#define ROSIE_CORE_CU_TERM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_TERM_MAX_LINES 64
#define ROSIE_TERM_LINE_CAP  256

typedef struct {
    bool     has_delta;     /* true when >= 1 meaningful (non-spinner) new line appeared */
    uint32_t new_lines;     /* count of newly appeared non-spinner lines in this update */
    bool     prompt_ready;  /* true when the terminal tail shows an idle shell/REPL prompt */
    bool     settled;       /* true when output is stable (prompt+quiet OR >=3 quiet reads) */
    uint32_t quiet_reads;   /* consecutive updates with 0 meaningful new lines */
} RosieCuTermUpdate;

typedef struct {
    uint64_t line_hashes[ROSIE_TERM_MAX_LINES];
    char     lines[ROSIE_TERM_MAX_LINES][ROSIE_TERM_LINE_CAP];
    uint32_t n_lines;
    uint32_t quiet_reads;
    bool     seeded;
} RosieCuTermTracker;

/* Initialize or reset tracker state (e.g. when switching windows or starting a mission). */
void rosie_cu_term_init(RosieCuTermTracker *t);
void rosie_cu_term_reset(RosieCuTermTracker *t);

/* Strip ANSI CSI/OSC/2-byte escapes, resolve `\r` line overwrites, and normalize whitespace.
 * Returns written length (excluding NUL).
 */
size_t rosie_cu_term_strip_ansi(const char *raw, char *out, size_t out_cap);

/* Returns true if a single cleaned line is pure spinner / progress-bar noise (e.g. braille
 * spinner, `[====>  ] 42%`, single rotating bar `|`, `/`, `-`, `\`).
 */
bool rosie_cu_term_line_is_spinner(const char *line);

/* Returns true when the last non-empty cleaned line is a ready shell / CLI / REPL prompt
 * (e.g. `user@host:~$ `, `❯ `, `>>> `, `agy> `, `In [3]: `) and NOT a spinner or active output.
 */
bool rosie_cu_term_is_prompt_ready(const char *clean_text);

/* Feed a fresh terminal snapshot (`raw_screen`), update internal rolling line buffer, and
 * write ONLY the newly appeared meaningful lines since the previous call into `delta_out`.
 * On the very first seeded snapshot, returns `has_delta = false` while populating `prompt_ready`,
 * OR if `delta_out` is requested on first read after reset, caller may read cleaned tail via
 * `rosie_cu_term_tail()`.
 */
RosieCuTermUpdate rosie_cu_term_update(
    RosieCuTermTracker *t,
    const char         *raw_screen,
    char               *delta_out,
    size_t              delta_cap
);

/* Format the last `max_lines` clean non-spinner lines currently tracked into `out`. */
size_t rosie_cu_term_tail(const RosieCuTermTracker *t, uint32_t max_lines, char *out, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_TERM_H */
