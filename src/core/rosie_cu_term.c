/* Pure C17 Universal Terminal ANSI/Delta/Prompt-Idle Engine Implementation. */
#include "core/rosie_cu_term.h"
#include "core/rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void rosie_cu_term_init(RosieCuTermTracker *t) {
    if (!t) return;
    memset(t, 0, sizeof(*t));
}

void rosie_cu_term_reset(RosieCuTermTracker *t) {
    rosie_cu_term_init(t);
}

static uint64_t hash_line_fnv1a(const char *s) {
    uint64_t h = 14695981039346656037ULL;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= (uint64_t)(*p);
        h *= 1099511628211ULL;
    }
    return h;
}

/* Strip ANSI CSI (`\x1b[...<0x40-0x7E>`), OSC (`\x1b]...BEL|ST`), DCS/APC, and resolve `\r`. */
size_t rosie_cu_term_strip_ansi(const char *raw, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!raw || !*raw) return 0u;

    size_t o = 0u;
    size_t line_start = 0u;
    const unsigned char *p = (const unsigned char *)raw;

    while (*p && o + 1u < out_cap) {
        if (*p == 0x1Bu) {
            p++;
            if (*p == '[') {
                /* CSI sequence: parameter bytes 0x30-0x3F, intermediate 0x20-0x2F, final 0x40-0x7E */
                p++;
                while (*p && (*p < 0x40u || *p > 0x7Eu)) p++;
                if (*p) p++;
            } else if (*p == ']') {
                /* OSC sequence: ends with BEL (0x07) or ST (`\x1b\\`) */
                p++;
                while (*p) {
                    if (*p == 0x07u) { p++; break; }
                    if (*p == 0x1Bu && p[1] == '\\') { p += 2; break; }
                    p++;
                }
            } else if (*p == 'P' || *p == '_' || *p == '^') {
                /* DCS / APC / PM string terminated by ST (`\x1b\\`) */
                p++;
                while (*p) {
                    if (*p == 0x1Bu && p[1] == '\\') { p += 2; break; }
                    p++;
                }
            } else if (*p == '(' || *p == ')' || *p == '*' || *p == '+') {
                /* G0..G3 charset designation */
                p++;
                if (*p) p++;
            } else if (*p) {
                /* 2-byte ESC sequence */
                p++;
            }
            continue;
        }

        if (*p == '\r') {
            if (p[1] == '\n') {
                p++;
                continue; /* CRLF -> normal LF below */
            }
            /* Standalone CR overwrites the current line (progress bar / spinner rewrite!) */
            o = line_start;
            p++;
            continue;
        }

        if (*p == '\b') {
            if (o > line_start) o--;
            p++;
            continue;
        }

        if (*p == '\n') {
            /* Trim trailing spaces on completed line */
            while (o > line_start && (out[o - 1u] == ' ' || out[o - 1u] == '\t')) o--;
            if (o + 1u < out_cap) out[o++] = '\n';
            line_start = o;
            p++;
            continue;
        }

        if (*p == '\t') {
            out[o++] = ' ';
            p++;
            continue;
        }

        if (*p < 0x20u || *p == 0x7Fu) {
            p++;
            continue;
        }

        out[o++] = (char)*p++;
    }

    while (o > line_start && (out[o - 1u] == ' ' || out[o - 1u] == '\t')) o--;
    out[o] = '\0';
    return o;
}

static bool is_braille_utf8(const unsigned char *p) {
    /* Unicode Braille Patterns U+2800..U+28FF: UTF-8 E2 A0 80 .. E2 A3 BF */
    return p[0] == 0xE2u && p[1] >= 0xA0u && p[1] <= 0xA3u && p[2] >= 0x80u && p[2] <= 0xBFu;
}

static bool is_block_bar_utf8(const unsigned char *p) {
    /* Unicode Block Elements U+2580..U+259F (E2 96 80..9F) & Box/Shade bars */
    return p[0] == 0xE2u && p[1] == 0x96u && p[2] >= 0x80u && p[2] <= 0x9Fu;
}

bool rosie_cu_term_line_is_spinner(const char *line) {
    if (!line) return true;
    const unsigned char *p = (const unsigned char *)line;
    while (*p && isspace(*p)) p++;
    if (!*p) return true;

    /* Single rotating ASCII spinner char (`|`, `/`, `-`, `\`, `.`) */
    size_t rem_len = strlen((const char *)p);
    while (rem_len > 0u && isspace(p[rem_len - 1u])) rem_len--;
    if (rem_len == 1u && (p[0] == '|' || p[0] == '/' || p[0] == '-' || p[0] == '\\' || p[0] == '.')) {
        return true;
    }

    /* Leading braille spinner (e.g. `⠋ Working...`, `⠙ 12s`) */
    if (rem_len >= 3u && is_braille_utf8(p)) {
        /* If line is short (< 48 bytes) or has no substantive error/result colon, treat as spinner */
        if (rem_len <= 48u) return true;
    }

    /* Count bar/spinner glyphs vs alphanumeric content */
    uint32_t bar_glyphs = 0u;
    uint32_t pct_seen   = 0u;
    uint32_t alpha_cnt  = 0u;
    for (size_t i = 0u; i < rem_len; ) {
        if (i + 2u < rem_len && (is_braille_utf8(p + i) || is_block_bar_utf8(p + i))) {
            bar_glyphs++;
            i += 3u;
            continue;
        }
        unsigned char c = p[i++];
        if (c == '%') pct_seen++;
        else if (c == '=' || c == '#' || c == '-' || c == '>' || c == '|') bar_glyphs++;
        else if (isalpha(c)) alpha_cnt++;
    }

    /* Progress bar lines like `[=========>   ] 63%` or `██████░░░░ 50%` */
    if (bar_glyphs >= 6u && (pct_seen > 0u || alpha_cnt <= 8u)) return true;

    /* Pure transient status words ("Thinking...", "Working...", "Loading...") */
    char low[64];
    size_t cl = rem_len < sizeof(low) - 1u ? rem_len : sizeof(low) - 1u;
    for (size_t i = 0u; i < cl; i++) low[i] = (char)tolower(p[i]);
    low[cl] = '\0';
    if (strcmp(low, "thinking...") == 0 || strcmp(low, "working...") == 0 ||
        strcmp(low, "loading...") == 0 || strcmp(low, "waiting...") == 0 ||
        strcmp(low, "generating...") == 0) {
        return true;
    }
    return false;
}

bool rosie_cu_term_is_prompt_ready(const char *clean_text) {
    if (!clean_text || !*clean_text) return false;

    /* Find the last non-empty line */
    const char *end = clean_text + strlen(clean_text);
    while (end > clean_text && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' ' || end[-1] == '\t')) {
        end--;
    }
    if (end == clean_text) return false;
    const char *start = end;
    while (start > clean_text && start[-1] != '\n') start--;

    size_t len = (size_t)(end - start);
    if (len == 0u || len > 160u) return false;

    char tail[168];
    memcpy(tail, start, len);
    tail[len] = '\0';
    rosie_str_trim_inplace(tail);
    if (!tail[0] || rosie_cu_term_line_is_spinner(tail)) return false;

    size_t tlen = strlen(tail);

    /* Explicit REPL / CLI prompts */
    if (strcmp(tail, "$") == 0 || strcmp(tail, "#") == 0 || strcmp(tail, "%") == 0 ||
        strcmp(tail, ">") == 0 || strcmp(tail, ">>>") == 0 || strcmp(tail, "...") == 0 ||
        strcmp(tail, "❯") == 0 || strcmp(tail, "λ") == 0 || strcmp(tail, "➜") == 0) {
        return true;
    }

    /* Ends with common prompt sigil (`$`, `#`, `%`, `>`, `❯`, `λ`, `➜`) */
    bool ends_sigil = false;
    char last = tail[tlen - 1u];
    if (last == '$' || last == '#' || last == '%' || last == '>') {
        /* Reject `=>` or `->` or HTML/XML closing tags like `</div>` */
        if (last == '>' && tlen >= 2u &&
            (tail[tlen - 2u] == '=' || tail[tlen - 2u] == '-' || strchr(tail, '<') != NULL)) {
            ends_sigil = false;
        } else if (last == '$' && tlen >= 2u && isdigit((unsigned char)tail[tlen - 2u])) {
            ends_sigil = false; /* e.g. currency `100$` */
        } else {
            ends_sigil = true;
        }
    }
    /* UTF-8 powerline / Starship / Oh-My-Zsh prompt endings: `❯` (E2 9D AF), `λ` (CE BB), `➜` (E2 9E 9C) */
    if (!ends_sigil && tlen >= 3u) {
        const unsigned char *u = (const unsigned char *)(tail + tlen - 3u);
        if ((u[0] == 0xE2u && u[1] == 0x9Du && u[2] == 0xAFu) ||
            (u[0] == 0xE2u && u[1] == 0x9Eu && u[2] == 0x9Cu)) {
            ends_sigil = true;
        }
    }
    if (!ends_sigil && tlen >= 2u) {
        const unsigned char *u = (const unsigned char *)(tail + tlen - 2u);
        if (u[0] == 0xCEu && u[1] == 0xBBu) ends_sigil = true;
    }

    /* IPython / gdb / python prompts (`In [12]:`, `(gdb)`) */
    if (!ends_sigil) {
        if (strncmp(tail, "In [", 4) == 0 && last == ':') ends_sigil = true;
        else if (strncmp(tail, "(gdb)", 5) == 0) ends_sigil = true;
    }

    if (!ends_sigil) return false;

    /* Guard against long prose sentences that happen to end with `>` or `#` */
    uint32_t spaces = 0u;
    for (size_t i = 0u; i < tlen; i++) {
        if (tail[i] == ' ') spaces++;
    }
    return spaces <= 6u;
}

static uint32_t split_clean_lines(
    const char *clean,
    char        lines_out[ROSIE_TERM_MAX_LINES][ROSIE_TERM_LINE_CAP],
    uint64_t    hashes_out[ROSIE_TERM_MAX_LINES]
) {
    /* Collect all non-empty non-spinner lines, keeping the final ROSIE_TERM_MAX_LINES lines! */
    uint32_t total = 0u;
    const char *p = clean;
    while (p && *p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char tmp[ROSIE_TERM_LINE_CAP];
        if (len >= sizeof(tmp)) len = sizeof(tmp) - 1u;
        memcpy(tmp, p, len);
        tmp[len] = '\0';
        rosie_str_trim_inplace(tmp);

        if (tmp[0] && !rosie_cu_term_line_is_spinner(tmp)) {
            if (total < ROSIE_TERM_MAX_LINES) {
                rosie_strlcpy(lines_out[total], tmp, ROSIE_TERM_LINE_CAP);
                hashes_out[total] = hash_line_fnv1a(tmp);
                total++;
            } else {
                memmove(&lines_out[0], &lines_out[1],
                        (ROSIE_TERM_MAX_LINES - 1u) * ROSIE_TERM_LINE_CAP);
                memmove(&hashes_out[0], &hashes_out[1],
                        (ROSIE_TERM_MAX_LINES - 1u) * sizeof(uint64_t));
                rosie_strlcpy(lines_out[ROSIE_TERM_MAX_LINES - 1u], tmp, ROSIE_TERM_LINE_CAP);
                hashes_out[ROSIE_TERM_MAX_LINES - 1u] = hash_line_fnv1a(tmp);
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    return total;
}

RosieCuTermUpdate rosie_cu_term_update(
    RosieCuTermTracker *t,
    const char         *raw_screen,
    char               *delta_out,
    size_t              delta_cap
) {
    RosieCuTermUpdate upd;
    memset(&upd, 0, sizeof(upd));
    if (delta_out && delta_cap > 0u) delta_out[0] = '\0';
    if (!t || !raw_screen) return upd;

    size_t raw_len = strlen(raw_screen);
    size_t clean_cap = raw_len + 64u;
    if (clean_cap > 65536u) clean_cap = 65536u;
    char *clean = (char *)malloc(clean_cap);
    if (!clean) return upd;

    (void)rosie_cu_term_strip_ansi(raw_screen, clean, clean_cap);
    upd.prompt_ready = rosie_cu_term_is_prompt_ready(clean);

    char     cur_lines[ROSIE_TERM_MAX_LINES][ROSIE_TERM_LINE_CAP];
    uint64_t cur_hashes[ROSIE_TERM_MAX_LINES];
    uint32_t cur_n = split_clean_lines(clean, cur_lines, cur_hashes);
    free(clean);

    if (!t->seeded) {
        for (uint32_t i = 0u; i < cur_n; i++) {
            rosie_strlcpy(t->lines[i], cur_lines[i], ROSIE_TERM_LINE_CAP);
            t->line_hashes[i] = cur_hashes[i];
        }
        t->n_lines     = cur_n;
        t->seeded      = true;
        t->quiet_reads = 0u;
        upd.has_delta   = false;
        upd.new_lines   = 0u;
        upd.quiet_reads = 0u;
        upd.settled     = false;
        return upd;
    }

    /* Check exact equality first (0-cost fast path for quiet frames) */
    bool identical = (cur_n == t->n_lines);
    if (identical) {
        for (uint32_t i = 0u; i < cur_n; i++) {
            if (cur_hashes[i] != t->line_hashes[i] || strcmp(cur_lines[i], t->lines[i]) != 0) {
                identical = false;
                break;
            }
        }
    }

    if (identical) {
        t->quiet_reads++;
        upd.has_delta   = false;
        upd.new_lines   = 0u;
        upd.quiet_reads = t->quiet_reads;
        upd.settled     = (upd.prompt_ready && t->quiet_reads >= 1u) || (t->quiet_reads >= 3u);
        return upd;
    }

    /* Compute longest suffix of previous lines matching a prefix of current lines (scrolling terminal!) */
    uint32_t overlap = 0u;
    uint32_t max_k = (t->n_lines < cur_n) ? t->n_lines : cur_n;
    for (uint32_t k = max_k; k > 0u; k--) {
        bool match = true;
        uint32_t prev_off = t->n_lines - k;
        for (uint32_t j = 0u; j < k; j++) {
            if (t->line_hashes[prev_off + j] != cur_hashes[j] ||
                strcmp(t->lines[prev_off + j], cur_lines[j]) != 0) {
                match = false;
                break;
            }
        }
        if (match) {
            overlap = k;
            break;
        }
    }

    /* Fallback: if top lines stayed identical and only bottom lines changed/appended (in-place TUI) */
    if (overlap == 0u) {
        uint32_t pref = 0u;
        while (pref < max_k && t->line_hashes[pref] == cur_hashes[pref] &&
               strcmp(t->lines[pref], cur_lines[pref]) == 0) {
            pref++;
        }
        overlap = pref;
    }

    /* Emit only new lines `[overlap .. cur_n)` */
    uint32_t emitted = 0u;
    if (delta_out && delta_cap > 1u && overlap < cur_n) {
        size_t pos = 0u;
        for (uint32_t i = overlap; i < cur_n; i++) {
            if (pos > 0u && pos + 1u < delta_cap) delta_out[pos++] = '\n';
            size_t ll = strlen(cur_lines[i]);
            if (pos + ll >= delta_cap) ll = delta_cap - pos - 1u;
            if (ll > 0u) {
                memcpy(delta_out + pos, cur_lines[i], ll);
                pos += ll;
            }
            emitted++;
            if (pos + 1u >= delta_cap) break;
        }
        delta_out[pos] = '\0';
    } else if (overlap < cur_n) {
        emitted = cur_n - overlap;
    }

    /* Save updated snapshot */
    for (uint32_t i = 0u; i < cur_n; i++) {
        rosie_strlcpy(t->lines[i], cur_lines[i], ROSIE_TERM_LINE_CAP);
        t->line_hashes[i] = cur_hashes[i];
    }
    t->n_lines = cur_n;

    if (emitted > 0u) {
        t->quiet_reads = 0u;
        upd.has_delta = true;
        upd.new_lines = emitted;
    } else {
        t->quiet_reads++;
        upd.has_delta = false;
        upd.new_lines = 0u;
    }
    upd.quiet_reads = t->quiet_reads;
    upd.settled = (upd.prompt_ready && t->quiet_reads >= 1u) || (t->quiet_reads >= 3u);
    return upd;
}

size_t rosie_cu_term_tail(const RosieCuTermTracker *t, uint32_t max_lines, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!t || t->n_lines == 0u) return 0u;

    uint32_t start = 0u;
    if (max_lines > 0u && t->n_lines > max_lines) start = t->n_lines - max_lines;

    size_t pos = 0u;
    for (uint32_t i = start; i < t->n_lines && pos + 1u < out_cap; i++) {
        if (pos > 0u) out[pos++] = '\n';
        size_t ll = strlen(t->lines[i]);
        if (pos + ll >= out_cap) ll = out_cap - pos - 1u;
        if (ll > 0u) {
            memcpy(out + pos, t->lines[i], ll);
            pos += ll;
        }
    }
    out[pos] = '\0';
    return pos;
}
