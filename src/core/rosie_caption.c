/* Pure C17 Zero-Allocation Kinetic Word-Spring & Waterfall Caption Engine.
 * ZERO malloc/free on the 144 Hz animation & streaming path — 100% portable across OSes.
 */
#include "core/rosie_caption.h"

#include "core/rosie_base.h"

#include <ctype.h>
#include <math.h>
#include <string.h>

static float cap_clampf(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static double cap_clampd(double v, double lo, double hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static uint32_t next_word_gen(RosieCaptionEngine *eng) {
    eng->next_gen++;
    if (eng->next_gen == 0u) eng->next_gen = 1u;
    return eng->next_gen;
}

/* Zero-alloc ASCII/UTF-8 alphanumeric normalization into a fixed caller buffer (for LCP matching). */
static void norm_key_buf(const char *src, size_t src_len, char *dst, size_t dst_cap) {
    if (!dst || dst_cap == 0u) return;
    size_t w = 0u;
    for (size_t i = 0u; i < src_len && w + 1u < dst_cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c < 0x80u) {
            if (isalnum(c)) {
                dst[w++] = (char)tolower(c);
            }
        } else {
            /* Keep non-ASCII UTF-8 bytes verbatim (Turkish çğışöü etc.) for exact zero-alloc match */
            dst[w++] = (char)c;
        }
    }
    dst[w] = '\0';
}

/* Copy up to `len` UTF-8 bytes into `dst` without splitting a multi-byte UTF-8 sequence. */
static void copy_utf8_span(char *dst, size_t dst_cap, const char *src, size_t len) {
    if (!dst || dst_cap == 0u) return;
    if (!src || len == 0u) {
        dst[0] = '\0';
        return;
    }
    size_t copy = (len < dst_cap - 1u) ? len : (dst_cap - 1u);
    while (copy > 0u && ((unsigned char)src[copy] & 0xC0u) == 0x80u) copy--;
    memcpy(dst, src, copy);
    dst[copy] = '\0';
}

static void init_word_slot(RosieCaptionEngine *eng,
                           RosieCapWord       *w,
                           const char         *text,
                           size_t              text_len,
                           float               u_start,
                           float               u_peak,
                           float               u_end) {
    memset(w, 0, sizeof(*w));
    copy_utf8_span(w->text, sizeof(w->text), text, text_len);
    norm_key_buf(w->text, strlen(w->text), w->norm, sizeof(w->norm));
    w->u_start = cap_clampf(u_start, 0.0f, 1.0f);
    w->u_peak  = cap_clampf(u_peak,  0.0f, 1.0f);
    w->u_end   = cap_clampf(u_end,   0.0f, 1.0f);

    /* Overdamped / critically damped springs: smooth 144 Hz glide with ZERO bounce or jitter! */
    rosie_spring_init(&w->alpha, 0.0,  260.0, 34.0);
    rosie_spring_init(&w->y_off, 8.0,  260.0, 34.0);
    rosie_spring_init(&w->pop,   0.86, 300.0, 36.0);
    rosie_spring_init(&w->x_pos, 0.0,  240.0, 33.0);
    rosie_spring_init(&w->y_pos, 0.0,  240.0, 33.0);
    w->pos_init    = false;
    w->dirty       = true;
    w->content_gen = next_word_gen(eng);
}

void rosie_caption_init(RosieCaptionEngine *eng) {
    if (!eng) return;
    memset(eng, 0, sizeof(*eng));
    eng->max_words = 28u;
    eng->max_lines = 3u;
    eng->mode      = ROSIE_CAP_HIDDEN;
    eng->last_dt   = 0.016;
    eng->next_gen  = 1u;
    rosie_spring_init(&eng->mode_alpha, 0.0, 210.0, 24.0);
    rosie_spring_init(&eng->mist_cx,    0.0, 200.0, 24.0);
    rosie_spring_init(&eng->mist_cy,    0.0, 200.0, 24.0);
    rosie_spring_init(&eng->mist_w,     0.0, 200.0, 24.0);
    rosie_spring_init(&eng->mist_h,     0.0, 200.0, 24.0);
}

void rosie_caption_clear(RosieCaptionEngine *eng) {
    if (!eng) return;
    eng->word_count     = 0u;
    eng->line_count     = 0u;
    eng->first_line     = 0u;
    eng->mode           = ROSIE_CAP_HIDDEN;
    eng->mist_init      = false;
    eng->has_bounds     = false;
    eng->wf_target[0]   = '\0';
    eng->wf_shown_len   = 0u;
    eng->wf_word_budget = 0.0;
    eng->wf_streaming   = false;
    rosie_spring_reset(&eng->mode_alpha, 0.0);
}

void rosie_caption_set_limits(RosieCaptionEngine *eng, size_t max_words, size_t max_lines) {
    if (!eng) return;
    if (max_words > 0u) {
        eng->max_words = (max_words <= ROSIE_CAP_POOL_WORDS) ? max_words : ROSIE_CAP_POOL_WORDS;
    }
    if (max_lines > 0u) {
        eng->max_lines = (max_lines <= ROSIE_CAP_MAX_LINES) ? max_lines : ROSIE_CAP_MAX_LINES;
    }
}

void rosie_caption_mark_all_dirty(RosieCaptionEngine *eng) {
    if (!eng) return;
    for (size_t i = 0u; i < eng->word_count; i++) {
        eng->words[i].dirty       = true;
        eng->words[i].content_gen = next_word_gen(eng);
    }
}

void rosie_caption_set_mode(RosieCaptionEngine *eng, RosieCaptionMode mode) {
    if (!eng) return;
    bool changed = (eng->mode != mode);
    eng->mode = mode;
    if (changed) rosie_caption_mark_all_dirty(eng);
}

bool rosie_caption_has_text(const RosieCaptionEngine *eng) {
    return eng && eng->word_count > 0u && eng->mode != ROSIE_CAP_HIDDEN;
}

void rosie_caption_set_kinetic(RosieCaptionEngine       *eng,
                               const RosieCaptionWordIn *words,
                               size_t                    count,
                               bool                      style_changed) {
    if (!eng) return;
    if (eng->mode != ROSIE_CAP_KINETIC) style_changed = true;
    eng->mode = ROSIE_CAP_KINETIC;
    if (!words || count == 0u) return;

    size_t max_w  = (eng->max_words > 0u) ? eng->max_words : 28u;
    size_t offset = (count > max_w) ? (count - max_w) : 0u;
    const RosieCaptionWordIn *in = words + offset;
    size_t in_len = count - offset;
    if (in_len > ROSIE_CAP_POOL_WORDS) in_len = ROSIE_CAP_POOL_WORDS;

    /* Preserve surviving word springs when leading words scroll off the sliding window. */
    if (eng->word_count > 0u && in_len > 0u && in[0].text) {
        char first_norm[ROSIE_CAP_WORD_BYTES];
        norm_key_buf(in[0].text, strlen(in[0].text), first_norm, sizeof(first_norm));
        size_t shift = 0u;
        for (size_t s = 0u; s < eng->word_count; s++) {
            if (strcmp(eng->words[s].norm, first_norm) == 0) {
                shift = s;
                break;
            }
        }
        if (shift > 0u && shift < eng->word_count) {
            memmove(&eng->words[0], &eng->words[shift],
                    (eng->word_count - shift) * sizeof(RosieCapWord));
            eng->word_count -= shift;
        }
    }

    size_t lcp = 0u;
    size_t limit = (eng->word_count < in_len) ? eng->word_count : in_len;
    while (lcp < limit) {
        const char *nt = in[lcp].text ? in[lcp].text : "";
        char nk[ROSIE_CAP_WORD_BYTES];
        norm_key_buf(nt, strlen(nt), nk, sizeof(nk));
        if (strcmp(eng->words[lcp].norm, nk) != 0) break;

        if (strcmp(eng->words[lcp].text, nt) != 0) {
            copy_utf8_span(eng->words[lcp].text, sizeof(eng->words[lcp].text), nt, strlen(nt));
            eng->words[lcp].dirty       = true;
            eng->words[lcp].content_gen = next_word_gen(eng);
        } else if (style_changed) {
            eng->words[lcp].dirty       = true;
            eng->words[lcp].content_gen = next_word_gen(eng);
        }
        lcp++;
    }

    eng->word_count = lcp;
    for (size_t i = lcp; i < in_len && eng->word_count < ROSIE_CAP_POOL_WORDS; i++) {
        const char *nt = in[i].text ? in[i].text : "";
        init_word_slot(eng, &eng->words[eng->word_count++], nt, strlen(nt),
                       in[i].u_start, in[i].u_peak, in[i].u_end);
    }
}

typedef struct {
    const char *ptr;
    size_t      len;
} WordSpan;

static bool span_eq_str(WordSpan sp, const char *s) {
    if (!s) return sp.len == 0u;
    size_t sl = strlen(s);
    return sl == sp.len && (sl == 0u || memcmp(sp.ptr, s, sl) == 0);
}

void rosie_caption_set_plain(RosieCaptionEngine *eng,
                             const char         *utf8_text,
                             RosieCaptionMode    mode) {
    if (!eng || !utf8_text || !*utf8_text) return;

    /* Zero-alloc stack tokenizer: collects word spans in-place without a single malloc! */
    WordSpan spans[ROSIE_CAP_POOL_WORDS * 2u];
    size_t n_spans = 0u;
    const char *p = utf8_text;
    while (*p) {
        while (*p && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        size_t slen = (size_t)(p - start);
        if (slen > 0u) {
            if (n_spans < ROSIE_ARRAY_LEN(spans)) {
                spans[n_spans].ptr = start;
                spans[n_spans].len = slen;
                n_spans++;
            } else {
                /* Keep sliding tail if input exceeds 384 words */
                memmove(&spans[0], &spans[1], (ROSIE_ARRAY_LEN(spans) - 1u) * sizeof(WordSpan));
                spans[ROSIE_ARRAY_LEN(spans) - 1u].ptr = start;
                spans[ROSIE_ARRAY_LEN(spans) - 1u].len = slen;
            }
        }
    }
    if (n_spans == 0u) return;

    bool style_changed = (eng->mode != mode);
    eng->mode = mode;

    size_t max_w  = (eng->max_words > 0u) ? eng->max_words : 28u;
    size_t offset = (n_spans > max_w) ? (n_spans - max_w) : 0u;
    const WordSpan *in = spans + offset;
    size_t in_len = n_spans - offset;
    if (in_len > ROSIE_CAP_POOL_WORDS) in_len = ROSIE_CAP_POOL_WORDS;

    /* Preserve surviving word springs when leading words scroll off a long stream. */
    if (offset > 0u && eng->word_count > 0u && in_len > 0u) {
        size_t shift = 0u;
        for (size_t s = 0u; s < eng->word_count; s++) {
            if (span_eq_str(in[0], eng->words[s].text)) {
                shift = s;
                break;
            }
        }
        if (shift > 0u && shift < eng->word_count) {
            memmove(&eng->words[0], &eng->words[shift],
                    (eng->word_count - shift) * sizeof(RosieCapWord));
            eng->word_count -= shift;
        }
    }

    size_t lcp = 0u;
    size_t limit = (eng->word_count < in_len) ? eng->word_count : in_len;
    while (lcp < limit) {
        RosieCapWord *ow = &eng->words[lcp];
        if (!span_eq_str(in[lcp], ow->text)) {
            /* Trailing word growing in-place (e.g. "coffee" -> "coffee,"): update in-place
             * preserving active alpha/y_off/pop/x_pos springs instead of destroying & bouncing! */
            size_t old_l = strlen(ow->text);
            size_t new_l = in[lcp].len;
            size_t cmp_l = (old_l < new_l) ? old_l : new_l;
            if (lcp + 1u == eng->word_count && cmp_l >= 1u &&
                memcmp(ow->text, in[lcp].ptr, cmp_l) == 0) {
                copy_utf8_span(ow->text, sizeof(ow->text), in[lcp].ptr, in[lcp].len);
                norm_key_buf(ow->text, strlen(ow->text), ow->norm, sizeof(ow->norm));
                ow->dirty       = true;
                ow->content_gen = next_word_gen(eng);
                lcp++;
            }
            break;
        }
        if (style_changed) {
            ow->dirty       = true;
            ow->content_gen = next_word_gen(eng);
        }
        lcp++;
    }

    eng->word_count = lcp;
    for (size_t i = lcp; i < in_len && eng->word_count < ROSIE_CAP_POOL_WORDS; i++) {
        init_word_slot(eng, &eng->words[eng->word_count++], in[i].ptr, in[i].len,
                       0.45f, 0.45f, 0.45f);
    }
}

static bool wf_same_stream_prefix(const char *prev, const char *next) {
    if (!prev || !*prev || !next || !*next) return false;
    size_t p_len = strlen(prev);
    size_t n_len = strlen(next);
    size_t min_l = (p_len < n_len) ? p_len : n_len;
    if (min_l == 0u) return false;
    if (strncmp(prev, next, min_l) == 0) return true;

    const char *p_sp = strchr(prev, ' ');
    const char *n_sp = strchr(next, ' ');
    if (p_sp && n_sp) {
        size_t pw = (size_t)(p_sp - prev);
        size_t nw = (size_t)(n_sp - next);
        if (pw == nw && pw >= 2u) {
            bool match = true;
            for (size_t i = 0u; i < pw; i++) {
                if (tolower((unsigned char)prev[i]) != tolower((unsigned char)next[i])) {
                    match = false;
                    break;
                }
            }
            if (match) return true;
        }
    }
    return false;
}

void rosie_caption_waterfall_set(RosieCaptionEngine *eng,
                                 const char         *utf8_text,
                                 bool                streaming) {
    if (!eng) return;

    char next_buf[ROSIE_CAP_TEXT_CAP];
    rosie_strlcpy(next_buf, utf8_text ? utf8_text : "", sizeof(next_buf));
    if (streaming && next_buf[0]) {
        /* Whole-word hold-back while actively streaming: hold back only an unfinished trailing
         * subword (~20 ms until whitespace arrives) so every word pops in whole & crisp ONCE! */
        size_t nlen = strlen(next_buf);
        if (nlen > 0u && !isspace((unsigned char)next_buf[nlen - 1u])) {
            char *last_sp = strrchr(next_buf, ' ');
            if (last_sp && last_sp > next_buf) {
                *last_sp = '\0';
            }
        }
    }

    if (strcmp(next_buf, eng->wf_target) == 0) {
        eng->wf_streaming = streaming;
        return;
    }

    bool is_grow = (streaming || eng->wf_streaming) &&
                   wf_same_stream_prefix(eng->wf_target, next_buf);

    rosie_strlcpy(eng->wf_target, next_buf, sizeof(eng->wf_target));
    size_t new_len = strlen(eng->wf_target);

    if (new_len == 0u) {
        rosie_caption_clear(eng);
        return;
    }

    if (is_grow) {
        if (eng->wf_shown_len > new_len) eng->wf_shown_len = new_len;
    } else if (!streaming && new_len <= 32u) {
        eng->word_count     = 0u;
        eng->mist_init      = false;
        rosie_spring_reset(&eng->mode_alpha, 0.0);
        rosie_caption_set_plain(eng, eng->wf_target, ROSIE_CAP_STREAMING);
        eng->wf_shown_len   = new_len;
        eng->wf_word_budget = 0.0;
    } else {
        eng->word_count     = 0u;
        eng->mist_init      = false;
        rosie_spring_reset(&eng->mode_alpha, 0.0);
        eng->wf_shown_len   = 0u;
        eng->wf_word_budget = 1.0; /* reveal first word immediately on next VSync tick */
    }
    eng->wf_streaming = streaming;
}

bool rosie_caption_waterfall_step(RosieCaptionEngine *eng, double dt) {
    if (!eng || !eng->wf_target[0]) return false;
    size_t target_len = strlen(eng->wf_target);
    if (eng->wf_shown_len >= target_len) return false;

    size_t rem_words = 0u;
    bool in_w = false;
    for (size_t i = eng->wf_shown_len; i < target_len; i++) {
        bool sp = isspace((unsigned char)eng->wf_target[i]) != 0;
        if (!sp && !in_w) { rem_words++; in_w = true; }
        else if (sp) { in_w = false; }
    }

    double rate_wps = 22.0;
    if (rem_words > 24u)      rate_wps = 52.0;
    else if (rem_words > 12u) rate_wps = 36.0;
    else if (rem_words > 5u)  rate_wps = 28.0;
    if (!eng->wf_streaming && rem_words > 3u) rate_wps += 12.0;

    eng->wf_word_budget += rate_wps * cap_clampd(dt, 0.001, 0.05);
    int step_words = (int)floor(eng->wf_word_budget);
    if (step_words <= 0) return false;
    if (step_words > 2) step_words = 2; /* hard DSP cap <= 2 word rasterizations/frame! */
    eng->wf_word_budget -= (double)step_words;
    if (eng->wf_word_budget > 2.0) eng->wf_word_budget = 2.0;

    size_t pos = eng->wf_shown_len;
    for (int w = 0; w < step_words && pos < target_len; w++) {
        while (pos < target_len && isspace((unsigned char)eng->wf_target[pos])) pos++;
        while (pos < target_len && !isspace((unsigned char)eng->wf_target[pos])) pos++;
    }
    if (pos == eng->wf_shown_len) return false;
    eng->wf_shown_len = pos;

    char slice[ROSIE_CAP_TEXT_CAP];
    size_t copy = (pos < sizeof(slice) - 1u) ? pos : (sizeof(slice) - 1u);
    memcpy(slice, eng->wf_target, copy);
    slice[copy] = '\0';
    rosie_caption_set_plain(eng, slice, ROSIE_CAP_STREAMING);
    return true;
}

void rosie_caption_step(RosieCaptionEngine *eng, double dt) {
    if (!eng) return;
    eng->last_dt = cap_clampd(dt, 0.001, 0.05);

    double target_a = 0.0;
    if (eng->word_count > 0u) {
        if      (eng->mode == ROSIE_CAP_KINETIC)   target_a = 0.96;
        else if (eng->mode == ROSIE_CAP_SETTLING)  target_a = 0.68;
        else if (eng->mode == ROSIE_CAP_STREAMING) target_a = 1.00;
    }
    rosie_spring_step(&eng->mode_alpha, target_a, eng->last_dt);

    for (size_t i = 0u; i < eng->word_count; i++) {
        RosieCapWord *w = &eng->words[i];
        rosie_spring_step(&w->alpha, 1.0, eng->last_dt);
        if (fabs(1.0 - w->alpha.value) < 0.004 && fabs(w->alpha.velocity) < 0.05) {
            rosie_spring_reset(&w->alpha, 1.0);
        }
        rosie_spring_step(&w->y_off, 0.0, eng->last_dt);
        if (fabs(w->y_off.value) < 0.15 && fabs(w->y_off.velocity) < 1.5) {
            rosie_spring_reset(&w->y_off, 0.0);
        }
        rosie_spring_step(&w->pop, 1.0, eng->last_dt);
        if (fabs(1.0 - w->pop.value) < 0.002 && fabs(w->pop.velocity) < 0.05) {
            rosie_spring_reset(&w->pop, 1.0);
        }
    }
}

void rosie_caption_layout(RosieCaptionEngine *eng,
                          double              anchor_x,
                          double              anchor_y,
                          double              max_width,
                          double              word_space,
                          double              line_gap,
                          double              anchor_gap,
                          bool                place_above,
                          RosieCaptionAlign   align) {
    if (!eng || eng->word_count == 0u) {
        if (eng) {
            eng->line_count = 0u;
            eng->first_line = 0u;
        }
        return;
    }

    /* Greedy word wrap into the fixed inline `lines[]` array (ZERO heap allocation!). */
    eng->line_count = 0u;
    size_t i = 0u;
    while (i < eng->word_count && eng->line_count < ROSIE_CAP_MAX_LINES) {
        RosieCapLine ln = { .start = i, .end = i, .width = 0.0, .ascent = 0.0, .descent = 0.0 };
        while (i < eng->word_count) {
            const RosieCapWord *w = &eng->words[i];
            double add = (ln.end > ln.start) ? (word_space + w->width) : w->width;
            if (ln.end > ln.start && ln.width + add > max_width) {
                break;
            }
            ln.width += add;
            if (w->baseline > ln.ascent) ln.ascent = w->baseline;
            double desc = fmax(0.0, w->height - w->baseline);
            if (desc > ln.descent) ln.descent = desc;
            ln.end = ++i;
        }
        eng->lines[eng->line_count++] = ln;
    }

    size_t max_l = (eng->max_lines > 0u) ? eng->max_lines : 3u;
    eng->first_line = (eng->line_count > max_l) ? (eng->line_count - max_l) : 0u;
    if (eng->line_count == eng->first_line) return;

    double total_h    = 0.0;
    double max_line_w = 0.0;
    for (size_t li = eng->first_line; li < eng->line_count; li++) {
        const RosieCapLine *ln = &eng->lines[li];
        total_h += (ln->ascent + ln->descent);
        if (li > eng->first_line) total_h += line_gap;
        if (ln->width > max_line_w) max_line_w = ln->width;
    }

    double top_y = place_above
        ? (anchor_y - anchor_gap - total_h)
        : (anchor_y + anchor_gap);
    if (top_y < 14.0) top_y = 14.0;
    eng->last_top_y   = top_y;
    eng->last_total_h = total_h;
    eng->has_bounds   = true;

    double dt = eng->last_dt;
    double target_mcx = anchor_x;
    if (align == ROSIE_CAP_ALIGN_LEFT)       target_mcx = anchor_x + max_line_w * 0.5;
    else if (align == ROSIE_CAP_ALIGN_RIGHT) target_mcx = anchor_x - max_line_w * 0.5;
    double target_mcy = top_y + total_h * 0.5;
    if (!eng->mist_init) {
        rosie_spring_reset(&eng->mist_cx, target_mcx);
        rosie_spring_reset(&eng->mist_cy, target_mcy);
        rosie_spring_reset(&eng->mist_w,  max_line_w);
        rosie_spring_reset(&eng->mist_h,  total_h);
        eng->mist_init = true;
    } else {
        rosie_spring_step(&eng->mist_cx, target_mcx, dt);
        rosie_spring_step(&eng->mist_cy, target_mcy, dt);
        rosie_spring_step(&eng->mist_w,  max_line_w, dt);
        rosie_spring_step(&eng->mist_h,  total_h,    dt);
    }

    double cursor_y = top_y;
    for (size_t li = eng->first_line; li < eng->line_count; li++) {
        const RosieCapLine *ln = &eng->lines[li];
        double base_y = cursor_y + ln->ascent;
        double cur_x  = anchor_x - ln->width * 0.5;
        if (align == ROSIE_CAP_ALIGN_LEFT)       cur_x = anchor_x;
        else if (align == ROSIE_CAP_ALIGN_RIGHT) cur_x = anchor_x - ln->width;

        for (size_t wi = ln->start; wi < ln->end; wi++) {
            RosieCapWord *w = &eng->words[wi];
            double target_x = round(cur_x);
            double target_y = round(base_y - w->baseline);

            if (!w->pos_init) {
                rosie_spring_reset(&w->x_pos, target_x);
                rosie_spring_reset(&w->y_pos, target_y);
                w->pos_init = true;
            } else {
                rosie_spring_step(&w->x_pos, target_x, dt);
                rosie_spring_step(&w->y_pos, target_y, dt);
                if (fabs(target_x - w->x_pos.value) < 0.35 && fabs(w->x_pos.velocity) < 2.0) {
                    rosie_spring_reset(&w->x_pos, target_x);
                }
                if (fabs(target_y - w->y_pos.value) < 0.35 && fabs(w->y_pos.velocity) < 2.0) {
                    rosie_spring_reset(&w->y_pos, target_y);
                }
            }
            cur_x += w->width + word_space;
        }
        cursor_y += ln->ascent + ln->descent + line_gap;
    }
}

bool rosie_caption_get_bounds(const RosieCaptionEngine *eng,
                              double                   *top_y_out,
                              double                   *height_out) {
    if (!eng || !eng->has_bounds) return false;
    if (top_y_out)  *top_y_out  = eng->last_top_y;
    if (height_out) *height_out = eng->last_total_h;
    return true;
}
