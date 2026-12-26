/* Pure C17 implementation of Rosie's multilingual Whisper hallucination guard. */
#include "rosie_hallucination.h"

#include "rosie_base.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    size_t start;
    size_t end;
} WordSpan;

/* Collect byte start/end spans of every alphanumeric word in a UTF-8 string. */
static WordSpan *collect_word_spans(const char *text, size_t *out_count) {
    *out_count = 0;
    if (!text || !*text) return NULL;
    size_t cap = 32;
    WordSpan *spans = (WordSpan *)malloc(cap * sizeof(WordSpan));
    if (!spans) return NULL;

    const char *p = text;
    while (*p) {
        const char *cur = p;
        uint32_t cp = rosie_utf8_next(&p);
        if (rosie_unichar_is_alnum(cp)) {
            size_t st = (size_t)(cur - text);
            size_t en = (size_t)(p - text);
            while (*p) {
                const char *peek = p;
                uint32_t ncp = rosie_utf8_next(&peek);
                if (!rosie_unichar_is_alnum(ncp)) break;
                p  = peek;
                en = (size_t)(p - text);
            }
            if (*out_count >= cap) {
                cap *= 2;
                WordSpan *nb = (WordSpan *)realloc(spans, cap * sizeof(WordSpan));
                if (!nb) {
                    free(spans);
                    *out_count = 0;
                    return NULL;
                }
                spans = nb;
            }
            spans[*out_count].start = st;
            spans[*out_count].end   = en;
            (*out_count)++;
        }
    }
    return spans;
}

/* Fold text into lowercase single-spaced alphanumeric words (Unicode-safe). */
static char *fold_phrase(const char *s) {
    if (!s || !*s) return rosie_strdup("");
    char *low = rosie_utf8_tolower(s);
    RosieStr out;
    rosie_str_init(&out, strlen(low) + 8);
    bool need_space = false;

    const char *p = low;
    uint32_t cp = 0;
    while ((cp = rosie_utf8_next(&p)) != 0) {
        if (rosie_unichar_is_alnum(cp)) {
            if (need_space && out.len > 0) rosie_str_append_char(&out, ' ');
            rosie_str_append_utf8(&out, cp);
            need_space = false;
        } else {
            need_space = true;
        }
    }
    free(low);
    return rosie_str_take(&out);
}

/* Match a folded space-separated pattern at the word-boundary tail of `work`. */
static const char *find_tail_phrase_start(const char *work, const char *folded_pattern) {
    if (!work || !*work || !folded_pattern || !*folded_pattern) return NULL;

    /* Split folded_pattern on single spaces (up to 16 words). */
    const char *pat_starts[16];
    size_t      pat_lens[16];
    size_t      pat_n = 0;
    const char *q = folded_pattern;
    while (*q && pat_n < ROSIE_ARRAY_LEN(pat_starts)) {
        while (*q == ' ') q++;
        if (!*q) break;
        const char *st = q;
        while (*q && *q != ' ') q++;
        pat_starts[pat_n] = st;
        pat_lens[pat_n]   = (size_t)(q - st);
        pat_n++;
    }
    if (pat_n == 0) return NULL;

    size_t n_words = 0;
    WordSpan *spans = collect_word_spans(work, &n_words);
    if (!spans) return NULL;

    const char *match_ptr = NULL;
    if (n_words >= pat_n) {
        size_t first_idx = n_words - pat_n;
        bool ok = true;
        for (size_t i = 0; i < pat_n; i++) {
            size_t st = spans[first_idx + i].start;
            size_t en = spans[first_idx + i].end;
            char *slice = rosie_strndup(work + st, en - st);
            char *low   = rosie_utf8_tolower(slice);
            free(slice);
            bool eq = (low && strlen(low) == pat_lens[i] &&
                       memcmp(low, pat_starts[i], pat_lens[i]) == 0);
            free(low);
            if (!eq) {
                ok = false;
                break;
            }
        }
        if (ok) {
            match_ptr = work + spans[first_idx].start;
        }
    }

    free(spans);
    return match_ptr;
}

/* Strip trailing credit-tag patterns like "Altyazı M.K.", "Subtitles by X". */
static bool strip_credit_tag_tail(char *work) {
    static const char *const kCreditHeads[] = {
        "altyazı", "altyazi", "subtitles", "captioned", "transcribed",
        "untertitel", "sous", "subtítulos", "субтитры",
    };

    size_t n_words = 0;
    WordSpan *spans = collect_word_spans(work, &n_words);
    if (!spans) return false;

    bool stripped = false;
    if (n_words >= 2) {
        size_t scan_from = (n_words > 5) ? (n_words - 5) : 0;
        for (size_t idx = scan_from; idx < n_words; idx++) {
            char *slice = rosie_strndup(work + spans[idx].start, spans[idx].end - spans[idx].start);
            char *low   = rosie_utf8_tolower(slice);
            free(slice);

            bool is_head = false;
            for (size_t k = 0; k < ROSIE_ARRAY_LEN(kCreditHeads); k++) {
                if (rosie_str_eq(low, kCreditHeads[k])) {
                    is_head = true;
                    break;
                }
            }
            if (!is_head) {
                free(low);
                continue;
            }

            size_t rem_words = n_words - idx - 1;
            if (rem_words >= 1 && rem_words <= 4) {
                char *next_w = rosie_strndup(
                    work + spans[idx + 1].start,
                    spans[idx + 1].end - spans[idx + 1].start
                );
                char *next_l = rosie_utf8_tolower(next_w);
                free(next_w);
                size_t next_chars = rosie_utf8_strlen(next_l);

                bool looks_like_credit =
                    rosie_str_eq(next_l, "by") ||
                    rosie_str_eq(next_l, "von") ||
                    rosie_str_eq(next_l, "der") ||
                    rosie_str_eq(next_l, "titres") ||
                    rosie_str_eq(next_l, "realizados") ||
                    rosie_str_eq(next_l, "mk") ||
                    rosie_str_eq(next_l, "amara") ||
                    ((rosie_str_eq(low, "altyazı") || rosie_str_eq(low, "altyazi")) &&
                     next_chars <= 2 && rem_words <= 3);

                free(next_l);
                if (looks_like_credit) {
                    work[spans[idx].start] = '\0';
                    rosie_str_trim_inplace(work);
                    free(low);
                    stripped = true;
                    break;
                }
            }
            free(low);
        }
    }

    free(spans);
    return stripped;
}

static void trim_trailing_orphan_punct(char *s) {
    rosie_str_trim_inplace(s);
    size_t len = strlen(s);
    while (len > 0) {
        char c = s[len - 1];
        if (c == ',' || c == ';' || c == ':' || c == '-') {
            s[--len] = '\0';
            rosie_str_trim_inplace(s);
            len = strlen(s);
        } else {
            break;
        }
    }
}

char *rosie_strip_whisper_hallucinations(const char *text, bool short_clip) {
    if (!text || !*text) return NULL;
    char *work = rosie_strdup(text);
    if (!work) return NULL;
    rosie_str_trim_inplace(work);
    if (*work == '\0') {
        free(work);
        return NULL;
    }

    static const char *const kTailHallucinations[] = {
        /* Turkish */
        "altyazı m k",
        "altyazı mk",
        "altyazi m k",
        "altyazi mk",
        "izlediğiniz için teşekkür ederim",
        "izlediğiniz için teşekkürler",
        "dinlediğiniz için teşekkür ederim",
        "dinlediğiniz için teşekkürler",
        "abone olmayı unutmayın",
        "beğenmeyi ve abone olmayı unutmayın",
        "kanalıma abone olun",
        "kanala abone olun",
        "bir sonraki videoda görüşürüz",
        "bir sonraki videoda görüşmek üzere",
        "bismillahirrahmanirrahim",
        "bismillahir rahmanir rahim",
        "bismillah",
        /* English */
        "thank you for watching",
        "thanks for watching",
        "please subscribe",
        "like and subscribe",
        "subtitles by the amara org community",
        "amara org",
        "mbc news",
        /* German */
        "vielen dank fürs zuschauen",
        "danke fürs zuschauen",
        "untertitel der amara org community",
        /* French */
        "merci d avoir regardé",
        "sous titres réalisés para la communauté d amara org",
        /* Spanish */
        "gracias por ver el video",
        "gracias por ver",
        "subtítulos realizados por la comunidad de amara org",
        /* Russian */
        "спасибо за просмотр",
        "подписывайтесь на канал",
    };

    bool changed = true;
    while (changed && *work) {
        changed = false;
        for (size_t i = 0; i < ROSIE_ARRAY_LEN(kTailHallucinations); i++) {
            const char *cut = find_tail_phrase_start(work, kTailHallucinations[i]);
            if (cut) {
                work[cut - work] = '\0';
                trim_trailing_orphan_punct(work);
                changed = true;
                break;
            }
        }
        if (!changed && strip_credit_tag_tail(work)) {
            trim_trailing_orphan_punct(work);
            changed = true;
        }
    }

    if (*work == '\0') {
        free(work);
        return NULL;
    }

    if (short_clip) {
        char *folded = fold_phrase(work);
        static const char *const kShortPhantoms[] = {
            "thank you", "thanks", "you", "bye", "bye bye", "i am", "i m", "mbc",
            "teşekkürler", "teşekkür ederim", "altyazı", "altyazi",
            "danke", "merci", "gracias", "спасибо",
        };
        for (size_t i = 0; i < ROSIE_ARRAY_LEN(kShortPhantoms); i++) {
            if (rosie_str_eq(folded, kShortPhantoms[i])) {
                free(folded);
                free(work);
                return NULL;
            }
        }
        free(folded);
    }

    return work;
}

bool rosie_is_window_title_echo(const char *transcript, const char *window_title) {
    if (!transcript || !*transcript || !window_title || !*window_title) return false;
    char *ft = fold_phrase(transcript);
    char *fw = fold_phrase(window_title);
    bool echo = false;
    if (ft && fw && *ft && *fw) {
        size_t tlen = strlen(ft);
        size_t wlen = strlen(fw);
        size_t t_words = 1u;
        for (size_t i = 0; i < tlen; i++) {
            if (ft[i] == ' ') t_words++;
        }
        /* Require >= 4 words so short legitimate commands ("chat", "open firefox") never false-match */
        if (t_words >= 4u) {
            if (rosie_str_eq(ft, fw)) {
                echo = true;
            } else if (tlen >= 20u && wlen >= tlen && strstr(fw, ft) != NULL) {
                echo = true;
            } else if (wlen >= 20u && tlen >= wlen && strstr(ft, fw) != NULL && (tlen - wlen) <= 16u) {
                echo = true;
            }
        }
    }
    free(ft);
    free(fw);
    return echo;
}
