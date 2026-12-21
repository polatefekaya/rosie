/* Implementation of Volly's multilingual Whisper hallucination guard. */
#include "hallucination.h"

#include <glib.h>
#include <string.h>

/* Locale-independent UTF-8 lowercase (strips U+0307 combining dot emitted by g_utf8_strdown("İ")). */
static char *utf8_lower_clean(const char *s) {
    if (!s || !*s) return g_strdup("");
    g_autofree char *low = g_utf8_strdown(s, -1);
    g_autoptr(GString) out = g_string_new(NULL);
    for (const char *p = low; *p; p = g_utf8_next_char(p)) {
        gunichar ch = g_utf8_get_char(p);
        if (ch == 0x0307) continue;
        g_string_append_unichar(out, ch);
    }
    return g_string_free(g_steal_pointer(&out), FALSE);
}

/* Fold text into lowercase, single-spaced words with punctuation stripped (Unicode-safe). */
static char *fold_phrase(const char *s) {
    if (!s || !*s) return g_strdup("");
    g_autofree char *low = utf8_lower_clean(s);
    g_autoptr(GString) out = g_string_new(NULL);
    bool need_space = false;

    for (const char *p = low; *p; p = g_utf8_next_char(p)) {
        gunichar ch = g_utf8_get_char(p);
        if (g_unichar_isalnum(ch)) {
            if (need_space && out->len > 0) g_string_append_c(out, ' ');
            g_string_append_unichar(out, ch);
            need_space = false;
        } else {
            need_space = true;
        }
    }
    return g_string_free(g_steal_pointer(&out), FALSE);
}

/* Match a folded hallucination suffix at a word boundary in `work`, returning the byte offset
 * in `work` where the hallucination begins (or NULL if not found at the end).
 */
static const char *find_tail_phrase_start(const char *work, const char *folded_pattern) {
    if (!work || !*work || !folded_pattern || !*folded_pattern) return NULL;

    /* Count words in pattern */
    g_auto(GStrv) pat_words = g_strsplit(folded_pattern, " ", -1);
    size_t pat_n = 0;
    while (pat_words && pat_words[pat_n]) pat_n++;
    if (pat_n == 0) return NULL;

    /* Collect byte start/end of every alphanumeric word in `work`. */
    GArray *wstarts = g_array_new(FALSE, FALSE, sizeof(size_t));
    GArray *wends   = g_array_new(FALSE, FALSE, sizeof(size_t));
    const char *p = work;
    while (*p) {
        gunichar ch = g_utf8_get_char(p);
        if (g_unichar_isalnum(ch)) {
            size_t st = (size_t)(p - work);
            while (*p && g_unichar_isalnum(g_utf8_get_char(p))) {
                p = g_utf8_next_char(p);
            }
            size_t en = (size_t)(p - work);
            g_array_append_val(wstarts, st);
            g_array_append_val(wends, en);
        } else {
            p = g_utf8_next_char(p);
        }
    }

    const char *match_ptr = NULL;
    if (wstarts->len >= pat_n) {
        size_t first_idx = wstarts->len - pat_n;
        bool ok = true;
        for (size_t i = 0; i < pat_n; i++) {
            size_t st = g_array_index(wstarts, size_t, first_idx + i);
            size_t en = g_array_index(wends, size_t, first_idx + i);
            g_autofree char *slice = g_strndup(work + st, en - st);
            g_autofree char *low   = utf8_lower_clean(slice);
            if (g_strcmp0(low, pat_words[i]) != 0) {
                ok = false;
                break;
            }
        }
        if (ok) {
            size_t cut = g_array_index(wstarts, size_t, first_idx);
            match_ptr = work + cut;
        }
    }

    g_array_unref(wstarts);
    g_array_unref(wends);
    return match_ptr;
}

/* Strip trailing credit-tag patterns like "Altyazı M.K.", "Altyazı: D.A.", "Subtitles by X". */
static bool strip_credit_tag_tail(char *work) {
    static const char *const kCreditHeads[] = {
        "altyazı", "altyazi", "subtitles", "captioned", "transcribed",
        "untertitel", "sous", "subtítulos", "субтитры",
    };

    /* Walk words and check if a credit head appears within the last 5 words of the utterance. */
    GArray *wstarts = g_array_new(FALSE, FALSE, sizeof(size_t));
    GArray *wends   = g_array_new(FALSE, FALSE, sizeof(size_t));
    const char *p = work;
    while (*p) {
        gunichar ch = g_utf8_get_char(p);
        if (g_unichar_isalnum(ch)) {
            size_t st = (size_t)(p - work);
            while (*p && g_unichar_isalnum(g_utf8_get_char(p))) {
                p = g_utf8_next_char(p);
            }
            size_t en = (size_t)(p - work);
            g_array_append_val(wstarts, st);
            g_array_append_val(wends, en);
        } else {
            p = g_utf8_next_char(p);
        }
    }

    bool stripped = false;
    if (wstarts->len >= 2) {
        size_t scan_from = (wstarts->len > 5) ? (wstarts->len - 5) : 0;
        for (size_t idx = scan_from; idx < wstarts->len; idx++) {
            size_t st = g_array_index(wstarts, size_t, idx);
            size_t en = g_array_index(wends, size_t, idx);
            g_autofree char *slice = g_strndup(work + st, en - st);
            g_autofree char *low   = utf8_lower_clean(slice);

            bool is_head = false;
            for (size_t k = 0; k < G_N_ELEMENTS(kCreditHeads); k++) {
                if (g_strcmp0(low, kCreditHeads[k]) == 0) {
                    is_head = true;
                    break;
                }
            }
            if (!is_head) continue;

            /* Only strip if the credit head is followed by 1..3 short tag tokens (e.g. "M K", "by Amara"). */
            size_t rem_words = wstarts->len - idx - 1;
            if (rem_words >= 1 && rem_words <= 4) {
                /* Require either a credit keyword ("by", "von", "tarafından") or short <= 3-char initials
                 * after "altyazı" so a normal sentence like "altyazı ekledim" is NOT stripped!
                 */
                size_t n_st = g_array_index(wstarts, size_t, idx + 1);
                size_t n_en = g_array_index(wends, size_t, idx + 1);
                g_autofree char *next_w = g_strndup(work + n_st, n_en - n_st);
                g_autofree char *next_l = utf8_lower_clean(next_w);
                glong next_chars = g_utf8_strlen(next_l, -1);

                bool looks_like_credit =
                    (g_strcmp0(next_l, "by") == 0) ||
                    (g_strcmp0(next_l, "von") == 0) ||
                    (g_strcmp0(next_l, "der") == 0) ||
                    (g_strcmp0(next_l, "titres") == 0) ||
                    (g_strcmp0(next_l, "realizados") == 0) ||
                    (g_strcmp0(next_l, "mk") == 0) ||
                    (g_strcmp0(next_l, "amara") == 0) ||
                    ((g_strcmp0(low, "altyazı") == 0 || g_strcmp0(low, "altyazi") == 0) &&
                     next_chars <= 2 && rem_words <= 3);

                if (looks_like_credit) {
                    work[st] = '\0';
                    g_strstrip(work);
                    stripped = true;
                    break;
                }
            }
        }
    }

    g_array_unref(wstarts);
    g_array_unref(wends);
    return stripped;
}

static void trim_trailing_orphan_punct(char *s) {
    g_strstrip(s);
    size_t len = strlen(s);
    while (len > 0) {
        char c = s[len - 1];
        if (c == ',' || c == ';' || c == ':' || c == '-') {
            s[--len] = '\0';
            g_strstrip(s);
            len = strlen(s);
        } else {
            break;
        }
    }
}

char *vox_strip_whisper_hallucinations(const char *text, bool short_clip) {
    if (!text || !*text) return NULL;
    char *work = g_strdup(text);
    g_strstrip(work);
    if (*work == '\0') {
        g_free(work);
        return NULL;
    }

    /* Known multilingual Whisper YouTube/subtitle outro hallucinations (folded lowercase). */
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

    /* Iteratively strip hallucination tails (handles stacked outros like "Thanks for watching. Altyazı M.K."). */
    bool changed = true;
    while (changed && *work) {
        changed = false;
        for (size_t i = 0; i < G_N_ELEMENTS(kTailHallucinations); i++) {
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
        g_free(work);
        return NULL;
    }

    /* Short-clip silence phantoms (only rejected when total speech is tiny). */
    if (short_clip) {
        g_autofree char *folded = fold_phrase(work);
        static const char *const kShortPhantoms[] = {
            "thank you", "thanks", "you", "bye", "bye bye", "i am", "i m", "mbc",
            "teşekkürler", "teşekkür ederim", "altyazı", "altyazi",
            "danke", "merci", "gracias", "спасибо",
        };
        for (size_t i = 0; i < G_N_ELEMENTS(kShortPhantoms); i++) {
            if (g_strcmp0(folded, kShortPhantoms[i]) == 0) {
                g_free(work);
                return NULL;
            }
        }
    }

    return work;
}
