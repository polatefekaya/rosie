/* Pure C17 implementation of Volly's opt-in bilingual voice commands. */
#include "volly_voice_cmd.h"

#include "volly_base.h"

#include <stdlib.h>
#include <string.h>

const char *volly_language_display_name(const char *code) {
    if (!code || !*code) return "Auto";
    if (volly_str_ieq(code, "en")) return "English";
    if (volly_str_ieq(code, "tr")) return "Türkçe";
    if (volly_str_ieq(code, "de")) return "Deutsch";
    if (volly_str_ieq(code, "fr")) return "Français";
    if (volly_str_ieq(code, "es")) return "Español";
    if (volly_str_ieq(code, "it")) return "Italiano";
    if (volly_str_ieq(code, "pt")) return "Português";
    if (volly_str_ieq(code, "ru")) return "Русский";
    if (volly_str_ieq(code, "ja")) return "日本語";
    if (volly_str_ieq(code, "ko")) return "한국어";
    if (volly_str_ieq(code, "zh")) return "中文";
    if (volly_str_ieq(code, "nl")) return "Nederlands";
    if (volly_str_ieq(code, "pl")) return "Polski";
    if (volly_str_ieq(code, "ar")) return "العربية";
    return code;
}

typedef struct {
    size_t start;
    size_t end;
} CmdSpan;

static CmdSpan *collect_cmd_spans(const char *text, size_t *out_count) {
    *out_count = 0;
    if (!text || !*text) return NULL;
    size_t cap = 32;
    CmdSpan *spans = (CmdSpan *)malloc(cap * sizeof(CmdSpan));
    if (!spans) return NULL;

    const char *p = text;
    while (*p) {
        const char *cur = p;
        uint32_t cp = volly_utf8_next(&p);
        if (volly_unichar_is_alnum(cp)) {
            size_t st = (size_t)(cur - text);
            size_t en = (size_t)(p - text);
            while (*p) {
                const char *peek = p;
                uint32_t ncp = volly_utf8_next(&peek);
                if (!volly_unichar_is_alnum(ncp)) break;
                p  = peek;
                en = (size_t)(p - text);
            }
            if (*out_count >= cap) {
                cap *= 2;
                CmdSpan *nb = (CmdSpan *)realloc(spans, cap * sizeof(CmdSpan));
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

static char *fold_cmd_text(const char *s) {
    if (!s || !*s) return volly_strdup("");
    char *low = volly_utf8_tolower(s);
    VollyStr out;
    volly_str_init(&out, strlen(low) + 8);
    bool need_space = false;

    const char *p = low;
    uint32_t cp = 0;
    while ((cp = volly_utf8_next(&p)) != 0) {
        if (volly_unichar_is_alnum(cp)) {
            if (need_space && out.len > 0) volly_str_append_char(&out, ' ');
            volly_str_append_utf8(&out, cp);
            need_space = false;
        } else {
            need_space = true;
        }
    }
    free(low);
    return volly_str_take(&out);
}

static bool matches_lang_target(const char *folded, const char *code) {
    if (!folded || !*folded || !code || !*code) return false;
    char *c_low = volly_utf8_tolower(code);
    char *d_low = volly_utf8_tolower(volly_language_display_name(code));

    bool matched = (volly_str_eq(folded, c_low) || volly_str_eq(folded, d_low));
    if (!matched) {
        char *p1 = volly_asprintf("switch to %s", d_low);
        char *p2 = volly_asprintf("speak %s", d_low);
        matched = (volly_str_eq(folded, p1) || volly_str_eq(folded, p2));
        free(p1);
        free(p2);
    }

    if (!matched && volly_str_eq(c_low, "en")) {
        matched = volly_str_eq(folded, "ingilizce") ||
                  volly_str_eq(folded, "ingilizceye geç") ||
                  volly_str_eq(folded, "ingilizce konuş");
    }
    if (!matched && volly_str_eq(c_low, "tr")) {
        matched = volly_str_eq(folded, "turkish") ||
                  volly_str_eq(folded, "switch to turkish") ||
                  volly_str_eq(folded, "speak turkish") ||
                  volly_str_eq(folded, "türkçe") ||
                  volly_str_eq(folded, "türkçeye geç") ||
                  volly_str_eq(folded, "türkçe konuş");
    }

    free(c_low);
    free(d_low);
    return matched;
}

/* Check if the final 1-2 words in `spans[0..n_words)` are a Whisper silence phantom ("thank you" / "thanks" / "teşekkürler"). */
static size_t trim_trailing_whisper_phantom_words(const char *text, const CmdSpan *spans, size_t n_words) {
    if (n_words >= 2) {
        char *w1 = volly_strndup(text + spans[n_words - 2].start, spans[n_words - 2].end - spans[n_words - 2].start);
        char *w2 = volly_strndup(text + spans[n_words - 1].start, spans[n_words - 1].end - spans[n_words - 1].start);
        char *l1 = volly_utf8_tolower(w1);
        char *l2 = volly_utf8_tolower(w2);
        free(w1);
        free(w2);
        bool is_ty = (volly_str_eq(l1, "thank") && volly_str_eq(l2, "you")) ||
                     (volly_str_eq(l1, "teşekkür") && volly_str_eq(l2, "ederim"));
        free(l1);
        free(l2);
        if (is_ty) return n_words - 2;
    }
    if (n_words >= 1) {
        char *w = volly_strndup(text + spans[n_words - 1].start, spans[n_words - 1].end - spans[n_words - 1].start);
        char *l = volly_utf8_tolower(w);
        free(w);
        bool is_thx = volly_str_eq(l, "thanks") || volly_str_eq(l, "teşekkürler");
        free(l);
        if (is_thx) return n_words - 1;
    }
    return n_words;
}

/* Strip a trailing multi-word send cue at a word boundary, returning text before it (or NULL).
 * Also tolerates a Whisper silence phantom ("Thank you.") appended after the send cue!
 */
static char *strip_trailing_cue(const char *text, const char *folded_cue) {
    const char *pat_starts[8];
    size_t      pat_lens[8];
    size_t      pat_n = 0;
    const char *q = folded_cue;
    while (*q && pat_n < VOLLY_ARRAY_LEN(pat_starts)) {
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
    CmdSpan *spans = collect_cmd_spans(text, &n_words);
    if (!spans) return NULL;

    /* Try matching against the real end first, then with any trailing Whisper "Thank you." ignored. */
    size_t candidate_ends[2] = { n_words, trim_trailing_whisper_phantom_words(text, spans, n_words) };
    size_t n_tries = (candidate_ends[1] != candidate_ends[0]) ? 2 : 1;

    char *before = NULL;
    for (size_t t = 0; t < n_tries && !before; t++) {
        size_t end_n = candidate_ends[t];
        /* Must have at least 1 real content word BEFORE the trailing send cue. */
        if (end_n <= pat_n) continue;
        size_t first_idx = end_n - pat_n;
        bool ok = true;
        for (size_t i = 0; i < pat_n; i++) {
            char *slice = volly_strndup(
                text + spans[first_idx + i].start,
                spans[first_idx + i].end - spans[first_idx + i].start
            );
            char *low = volly_utf8_tolower(slice);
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
            size_t cut = spans[first_idx].start;
            before = volly_strndup(text, cut);
            volly_str_trim_inplace(before);
            size_t blen = strlen(before);
            while (blen > 0 && (before[blen - 1] == ',' || before[blen - 1] == '-' || before[blen - 1] == ':')) {
                before[--blen] = '\0';
                volly_str_trim_inplace(before);
                blen = strlen(before);
            }
            if (*before == '\0') {
                free(before);
                before = NULL;
            }
        }
    }

    free(spans);
    return before;
}

VollyVoiceCmdResult volly_voice_cmd_match(const VollyConfig *cfg, const char *text) {
    VollyVoiceCmdResult res = { .kind = VOLLY_VCMD_NONE, .stripped_text = NULL };
    if (!cfg || !cfg->commands_enabled || !text || !*text) return res;

    char *folded_raw = fold_cmd_text(text);
    if (!folded_raw || !*folded_raw) {
        free(folded_raw);
        return res;
    }

    /* Strip leading fillers ("um", "uh", "hey volly", "okay") & trailing Whisper phantoms ("thank you")
     * from standalone command checks so "Uh, send it. Thank you." still fires cleanly at 0 ms!
     */
    const char *f = folded_raw;
    static const char *const kLeadFillers[] = {
        "hey volly ", "hey volley ", "volly ", "volley ",
        "okay ", "ok ", "um ", "uh ", "uhh ", "er ", "please ",
    };
    bool stripped_lead = true;
    while (stripped_lead) {
        stripped_lead = false;
        for (size_t i = 0; i < VOLLY_ARRAY_LEN(kLeadFillers); i++) {
            size_t len = strlen(kLeadFillers[i]);
            if (volly_str_starts_with(f, kLeadFillers[i])) {
                f += len;
                stripped_lead = true;
                break;
            }
        }
    }
    char *folded = volly_strdup(f);
    free(folded_raw);
    static const char *const kTrailPhantoms[] = {
        " thank you", " thanks", " teşekkürler", " teşekkür ederim",
    };
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(kTrailPhantoms); i++) {
        size_t tlen = strlen(kTrailPhantoms[i]);
        size_t flen = strlen(folded);
        if (flen > tlen && volly_str_ends_with(folded, kTrailPhantoms[i])) {
            folded[flen - tlen] = '\0';
            break;
        }
    }

    /* 1. Exact standalone toggle-language commands */
    static const char *const kToggleCmds[] = {
        "switch language", "change language", "toggle language",
        "dil değiştir", "dili değiştir", "volly switch language",
    };
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(kToggleCmds); i++) {
        if (volly_str_eq(folded, kToggleCmds[i])) {
            res.kind = VOLLY_VCMD_LANG_TOGGLE;
            free(folded);
            return res;
        }
    }

    /* 2. Exact standalone primary/secondary language selection */
    if (matches_lang_target(folded, cfg->primary_language)) {
        res.kind = VOLLY_VCMD_LANG_PRIMARY;
        free(folded);
        return res;
    }
    if (matches_lang_target(folded, cfg->secondary_language)) {
        res.kind = VOLLY_VCMD_LANG_SECONDARY;
        free(folded);
        return res;
    }

    /* 3. Exact standalone cancel commands */
    static const char *const kCancelCmds[] = {
        "cancel dictation", "cancel recording", "never mind", "nevermind",
        "iptal et", "kaydı iptal et", "vazgeç",
    };
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(kCancelCmds); i++) {
        if (volly_str_eq(folded, kCancelCmds[i])) {
            res.kind = VOLLY_VCMD_CANCEL;
            free(folded);
            return res;
        }
    }

    /* 3b. Instant vocabulary teaching ("remember word <X>", "add word <X>", "kelime ekle <X>") */
    static const char *const kRememberPrefixes[] = {
        "remember word ", "remember term ", "add word ", "add to vocabulary ",
        "kelime ekle ", "kelimeyi kaydet ", "sözlüğe ekle ",
    };
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(kRememberPrefixes); i++) {
        size_t plen = strlen(kRememberPrefixes[i]);
        if (volly_str_starts_with(folded, kRememberPrefixes[i]) && strlen(folded) > plen) {
            /* Extract original-cased word/phrase from `text` after the prefix word count */
            size_t pref_words = 0;
            for (const char *q = kRememberPrefixes[i]; *q; q++) {
                if (*q == ' ') pref_words++;
            }
            size_t n_sp = 0;
            CmdSpan *sp = collect_cmd_spans(text, &n_sp);
            char *word_val = NULL;
            if (sp && n_sp > pref_words && n_sp <= pref_words + 4) {
                size_t s0 = sp[pref_words].start;
                size_t s1 = sp[n_sp - 1].end;
                if (s1 > s0) word_val = volly_strndup(text + s0, s1 - s0);
            }
            free(sp);
            if (word_val && *word_val) {
                res.kind = VOLLY_VCMD_REMEMBER_WORD;
                res.stripped_text = word_val;
                free(folded);
                return res;
            }
            free(word_val);
        }
    }

    /* 4. Exact standalone send commands ("Hey Volly -> Send it" / "Send it. Send it." / "Gönder") */
    static const char *const kStandaloneSend[] = {
        "send it", "sented", "sent it", "sandit", "sand it", "sendit", "sendet", "sended",
        "send that", "send message", "volly send",
        "gönder", "gönder bunu", "mesajı gönder",
    };
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(kStandaloneSend); i++) {
        const char *cue = kStandaloneSend[i];
        size_t clen = strlen(cue);
        if (volly_str_eq(folded, cue)) {
            res.kind = VOLLY_VCMD_SEND_ONLY;
            free(folded);
            return res;
        }
        /* Also accept accidental double-sayings like "send it send it" or "gönder gönder". */
        const char *rem = folded;
        int reps = 0;
        while (*rem) {
            if (!volly_str_starts_with(rem, cue)) { reps = 0; break; }
            rem += clen;
            reps++;
            if (*rem == ' ') rem++;
            else if (*rem != '\0') { reps = 0; break; }
        }
        if (reps >= 2) {
            res.kind = VOLLY_VCMD_SEND_ONLY;
            free(folded);
            return res;
        }
    }

    free(folded);

    /* 5. Optional trailing send cues ("... send it" / "... send it. send it." / "... gönder bunu") */
    if (cfg->commands_trailing_send) {
        static const char *const kTrailingSend[] = {
            "volly send", "send it", "sented", "sent it", "sandit", "sand it", "sendit", "sendet", "sended",
            "send that", "gönder bunu", "mesajı gönder",
        };
        char *cur = NULL;
        bool matched_any = false;
        for (int pass = 0; pass < 3; pass++) {
            const char *src = cur ? cur : text;
            char *trimmed = NULL;
            for (size_t i = 0; i < VOLLY_ARRAY_LEN(kTrailingSend); i++) {
                trimmed = strip_trailing_cue(src, kTrailingSend[i]);
                if (trimmed) break;
            }
            if (!trimmed) break;
            free(cur);
            cur = trimmed;
            matched_any = true;
        }
        if (matched_any && cur) {
            res.kind = VOLLY_VCMD_SEND_TRAILING;
            res.stripped_text = cur;
            return res;
        }
        free(cur);
    }

    return res;
}

void volly_voice_cmd_clear(VollyVoiceCmdResult *res) {
    if (!res) return;
    free(res->stripped_text);
    res->stripped_text = NULL;
    res->kind = VOLLY_VCMD_NONE;
}
