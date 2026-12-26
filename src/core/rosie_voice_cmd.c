/* Pure C17 implementation of Rosie's opt-in bilingual voice commands. */
#include "rosie_voice_cmd.h"

#include "rosie_base.h"

#include <stdlib.h>
#include <string.h>

const char *rosie_language_display_name(const char *code) {
    if (!code || !*code) return "Auto";
    if (rosie_str_ieq(code, "en")) return "English";
    if (rosie_str_ieq(code, "tr")) return "Türkçe";
    if (rosie_str_ieq(code, "de")) return "Deutsch";
    if (rosie_str_ieq(code, "fr")) return "Français";
    if (rosie_str_ieq(code, "es")) return "Español";
    if (rosie_str_ieq(code, "it")) return "Italiano";
    if (rosie_str_ieq(code, "pt")) return "Português";
    if (rosie_str_ieq(code, "ru")) return "Русский";
    if (rosie_str_ieq(code, "ja")) return "日本語";
    if (rosie_str_ieq(code, "ko")) return "한국어";
    if (rosie_str_ieq(code, "zh")) return "中文";
    if (rosie_str_ieq(code, "nl")) return "Nederlands";
    if (rosie_str_ieq(code, "pl")) return "Polski";
    if (rosie_str_ieq(code, "ar")) return "العربية";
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

static bool matches_lang_target(const char *folded, const char *code) {
    if (!folded || !*folded || !code || !*code) return false;
    char *c_low = rosie_utf8_tolower(code);
    char *d_low = rosie_utf8_tolower(rosie_language_display_name(code));

    bool matched = (rosie_str_eq(folded, c_low) || rosie_str_eq(folded, d_low));
    if (!matched) {
        char *p1 = rosie_asprintf("switch to %s", d_low);
        char *p2 = rosie_asprintf("speak %s", d_low);
        matched = (rosie_str_eq(folded, p1) || rosie_str_eq(folded, p2));
        free(p1);
        free(p2);
    }

    if (!matched && rosie_str_eq(c_low, "en")) {
        matched = rosie_str_eq(folded, "ingilizce") ||
                  rosie_str_eq(folded, "ingilizceye geç") ||
                  rosie_str_eq(folded, "ingilizce konuş");
    }
    if (!matched && rosie_str_eq(c_low, "tr")) {
        matched = rosie_str_eq(folded, "turkish") ||
                  rosie_str_eq(folded, "switch to turkish") ||
                  rosie_str_eq(folded, "speak turkish") ||
                  rosie_str_eq(folded, "türkçe") ||
                  rosie_str_eq(folded, "türkçeye geç") ||
                  rosie_str_eq(folded, "türkçe konuş");
    }

    free(c_low);
    free(d_low);
    return matched;
}

/* Check if the final 1-2 words in `spans[0..n_words)` are a Whisper silence phantom ("thank you" / "thanks" / "teşekkürler"). */
static size_t trim_trailing_whisper_phantom_words(const char *text, const CmdSpan *spans, size_t n_words) {
    if (n_words >= 2) {
        char *w1 = rosie_strndup(text + spans[n_words - 2].start, spans[n_words - 2].end - spans[n_words - 2].start);
        char *w2 = rosie_strndup(text + spans[n_words - 1].start, spans[n_words - 1].end - spans[n_words - 1].start);
        char *l1 = rosie_utf8_tolower(w1);
        char *l2 = rosie_utf8_tolower(w2);
        free(w1);
        free(w2);
        bool is_ty = (rosie_str_eq(l1, "thank") && rosie_str_eq(l2, "you")) ||
                     (rosie_str_eq(l1, "teşekkür") && rosie_str_eq(l2, "ederim"));
        free(l1);
        free(l2);
        if (is_ty) return n_words - 2;
    }
    if (n_words >= 1) {
        char *w = rosie_strndup(text + spans[n_words - 1].start, spans[n_words - 1].end - spans[n_words - 1].start);
        char *l = rosie_utf8_tolower(w);
        free(w);
        bool is_thx = rosie_str_eq(l, "thanks") || rosie_str_eq(l, "teşekkürler");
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
            char *slice = rosie_strndup(
                text + spans[first_idx + i].start,
                spans[first_idx + i].end - spans[first_idx + i].start
            );
            char *low = rosie_utf8_tolower(slice);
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
            before = rosie_strndup(text, cut);
            rosie_str_trim_inplace(before);
            size_t blen = strlen(before);
            while (blen > 0 && (before[blen - 1] == ',' || before[blen - 1] == '-' || before[blen - 1] == ':')) {
                before[--blen] = '\0';
                rosie_str_trim_inplace(before);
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

RosieVoiceCmdResult rosie_voice_cmd_match(const RosieConfig *cfg, const char *text) {
    RosieVoiceCmdResult res = { .kind = ROSIE_VCMD_NONE, .stripped_text = NULL };
    if (!cfg || !cfg->commands_enabled || !text || !*text) return res;

    char *folded_raw = fold_cmd_text(text);
    if (!folded_raw || !*folded_raw) {
        free(folded_raw);
        return res;
    }

    /* Strip leading fillers ("um", "uh", "hey rosie", "okay") & trailing Whisper phantoms ("thank you")
     * from standalone command checks so "Uh, send it. Thank you." still fires cleanly at 0 ms!
     */
    const char *f = folded_raw;
    static const char *const kLeadFillers[] = {
        "hey rosie ", "hey rosy ", "hey rozi ", "hey rosey ",
        "rosie ", "rosy ", "rozi ",
        "okay ", "ok ", "um ", "uh ", "uhh ", "er ", "please ",
    };
    bool stripped_lead = true;
    while (stripped_lead) {
        stripped_lead = false;
        for (size_t i = 0; i < ROSIE_ARRAY_LEN(kLeadFillers); i++) {
            size_t len = strlen(kLeadFillers[i]);
            if (rosie_str_starts_with(f, kLeadFillers[i])) {
                f += len;
                stripped_lead = true;
                break;
            }
        }
    }
    char *folded = rosie_strdup(f);
    free(folded_raw);
    static const char *const kTrailPhantoms[] = {
        " thank you", " thanks", " teşekkürler", " teşekkür ederim",
    };
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(kTrailPhantoms); i++) {
        size_t tlen = strlen(kTrailPhantoms[i]);
        size_t flen = strlen(folded);
        if (flen > tlen && rosie_str_ends_with(folded, kTrailPhantoms[i])) {
            folded[flen - tlen] = '\0';
            break;
        }
    }

    /* 1. Exact standalone toggle-language commands */
    static const char *const kToggleCmds[] = {
        "switch language", "change language", "toggle language",
        "dil değiştir", "dili değiştir", "rosie switch language",
    };
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(kToggleCmds); i++) {
        if (rosie_str_eq(folded, kToggleCmds[i])) {
            res.kind = ROSIE_VCMD_LANG_TOGGLE;
            free(folded);
            return res;
        }
    }

    /* 2. Exact standalone primary/secondary language selection */
    if (matches_lang_target(folded, cfg->primary_language)) {
        res.kind = ROSIE_VCMD_LANG_PRIMARY;
        free(folded);
        return res;
    }
    if (matches_lang_target(folded, cfg->secondary_language)) {
        res.kind = ROSIE_VCMD_LANG_SECONDARY;
        free(folded);
        return res;
    }

    /* 3. Exact standalone cancel commands */
    static const char *const kCancelCmds[] = {
        "cancel dictation", "cancel recording", "never mind", "nevermind",
        "iptal et", "kaydı iptal et", "vazgeç",
    };
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(kCancelCmds); i++) {
        if (rosie_str_eq(folded, kCancelCmds[i])) {
            res.kind = ROSIE_VCMD_CANCEL;
            free(folded);
            return res;
        }
    }

    /* 3b. Instant vocabulary teaching ("remember word <X>", "add word <X>", "kelime ekle <X>") */
    static const char *const kRememberPrefixes[] = {
        "remember word ", "remember term ", "add word ", "add to vocabulary ",
        "kelime ekle ", "kelimeyi kaydet ", "sözlüğe ekle ",
    };
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(kRememberPrefixes); i++) {
        size_t plen = strlen(kRememberPrefixes[i]);
        if (rosie_str_starts_with(folded, kRememberPrefixes[i]) && strlen(folded) > plen) {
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
                if (s1 > s0) word_val = rosie_strndup(text + s0, s1 - s0);
            }
            free(sp);
            if (word_val && *word_val) {
                res.kind = ROSIE_VCMD_REMEMBER_WORD;
                res.stripped_text = word_val;
                free(folded);
                return res;
            }
            free(word_val);
        }
    }

    /* 4. Exact standalone send commands ("Hey Rosie -> Send it" / "Send it. Send it." / "Gönder") */
    static const char *const kStandaloneSend[] = {
        "send it", "sented", "sent it", "sandit", "sand it", "sendit", "sendet", "sended",
        "send that", "send message", "rosie send",
        "gönder", "gönder bunu", "mesajı gönder",
    };
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(kStandaloneSend); i++) {
        const char *cue = kStandaloneSend[i];
        size_t clen = strlen(cue);
        if (rosie_str_eq(folded, cue)) {
            res.kind = ROSIE_VCMD_SEND_ONLY;
            free(folded);
            return res;
        }
        /* Also accept accidental double-sayings like "send it send it" or "gönder gönder". */
        const char *rem = folded;
        int reps = 0;
        while (*rem) {
            if (!rosie_str_starts_with(rem, cue)) { reps = 0; break; }
            rem += clen;
            reps++;
            if (*rem == ' ') rem++;
            else if (*rem != '\0') { reps = 0; break; }
        }
        if (reps >= 2) {
            res.kind = ROSIE_VCMD_SEND_ONLY;
            free(folded);
            return res;
        }
    }

    free(folded);

    /* 5. Optional trailing send cues ("... send it" / "... send it. send it." / "... gönder bunu") */
    if (cfg->commands_trailing_send) {
        static const char *const kTrailingSend[] = {
            "rosie send", "send it", "sented", "sent it", "sandit", "sand it", "sendit", "sendet", "sended",
            "send that", "gönder bunu", "mesajı gönder",
        };
        char *cur = NULL;
        bool matched_any = false;
        for (int pass = 0; pass < 3; pass++) {
            const char *src = cur ? cur : text;
            char *trimmed = NULL;
            for (size_t i = 0; i < ROSIE_ARRAY_LEN(kTrailingSend); i++) {
                trimmed = strip_trailing_cue(src, kTrailingSend[i]);
                if (trimmed) break;
            }
            if (!trimmed) break;
            free(cur);
            cur = trimmed;
            matched_any = true;
        }
        if (matched_any && cur) {
            res.kind = ROSIE_VCMD_SEND_TRAILING;
            res.stripped_text = cur;
            return res;
        }
        free(cur);
    }

    return res;
}

void rosie_voice_cmd_clear(RosieVoiceCmdResult *res) {
    if (!res) return;
    free(res->stripped_text);
    res->stripped_text = NULL;
    res->kind = ROSIE_VCMD_NONE;
}

/* Strip a matching prefix from the ORIGINAL text (preserving casing/URLs/punctuation in the argument!). */
static bool strip_orig_prefix_words(const char *orig, const char *folded_prefix,
                                    char *arg_out, size_t arg_cap) {
    size_t n_words = 0;
    CmdSpan *spans = collect_cmd_spans(orig, &n_words);
    if (!spans || n_words == 0) { free(spans); return false; }

    /* Skip leading wake fillers ("hey rosie", "rosie", "ok", "um", "uh") on orig spans */
    size_t start_i = 0;
    while (start_i < n_words) {
        char *w = rosie_strndup(orig + spans[start_i].start, spans[start_i].end - spans[start_i].start);
        char *wl = rosie_utf8_tolower(w);
        free(w);
        bool skip = (wl && (rosie_str_eq(wl, "hey") || rosie_str_eq(wl, "ok") || rosie_str_eq(wl, "okay") ||
                            rosie_str_eq(wl, "um") || rosie_str_eq(wl, "uh") || rosie_str_eq(wl, "please")));
        free(wl);
        if (!skip) break;
        start_i++;
    }

    const char *pwords[4];
    size_t plens[4];
    size_t pn = 0;
    const char *q = folded_prefix;
    while (*q && pn < 4) {
        while (*q == ' ') q++;
        if (!*q) break;
        const char *st = q;
        while (*q && *q != ' ') q++;
        pwords[pn] = st;
        plens[pn] = (size_t)(q - st);
        pn++;
    }

    if (pn == 0 || start_i + pn >= n_words) {
        free(spans);
        return false;
    }

    bool ok = true;
    for (size_t i = 0; i < pn; i++) {
        char *w = rosie_strndup(orig + spans[start_i + i].start,
                                spans[start_i + i].end - spans[start_i + i].start);
        char *wl = rosie_utf8_tolower(w);
        free(w);
        if (!wl || strlen(wl) != plens[i] || memcmp(wl, pwords[i], plens[i]) != 0) {
            ok = false;
        }
        free(wl);
        if (!ok) break;
    }

    if (ok && arg_out && arg_cap > 0) {
        size_t rest_pos = spans[start_i + pn].start;
        rosie_strlcpy(arg_out, orig + rest_pos, arg_cap);
        rosie_str_trim_inplace(arg_out);
    }
    free(spans);
    return ok && (!arg_out || arg_out[0] != '\0');
}

RosieAgentVoiceCmd rosie_voice_cmd_match_agent(const char *text,
                                               const char *agent_state,
                                               char *arg_out, size_t arg_cap) {
    if (arg_out && arg_cap > 0) arg_out[0] = '\0';
    if (!text || !*text) return ROSIE_AVCMD_NONE;

    char *folded_raw = fold_cmd_text(text);
    if (!folded_raw || !*folded_raw) {
        free(folded_raw);
        return ROSIE_AVCMD_NONE;
    }

    const char *f = folded_raw;
    static const char *const kWakeLead[] = {
        "hey rosie ", "hey rosy ", "hey rozi ", "hey rosey ",
        "rosie ", "rosy ", "rozi ", "rosey ",
    };
    static const char *const kFillerLead[] = {
        "ok ", "okay ", "um ", "uh ", "please ",
    };
    bool addressed_rosie = false;
    bool chg = true;
    while (chg) {
        chg = false;
        for (size_t i = 0; i < ROSIE_ARRAY_LEN(kWakeLead); i++) {
            if (rosie_str_starts_with(f, kWakeLead[i])) {
                f += strlen(kWakeLead[i]);
                addressed_rosie = true;
                chg = true;
                break;
            }
        }
        if (chg) continue;
        for (size_t i = 0; i < ROSIE_ARRAY_LEN(kFillerLead); i++) {
            if (rosie_str_starts_with(f, kFillerLead[i])) {
                f += strlen(kFillerLead[i]);
                chg = true;
                break;
            }
        }
    }

    bool is_confirming = agent_state && rosie_str_eq(agent_state, "confirming");
    bool is_asking     = agent_state && rosie_str_eq(agent_state, "asking");
    bool is_running    = agent_state && (rosie_str_eq(agent_state, "running") ||
                                         rosie_str_eq(agent_state, "watching") ||
                                         rosie_str_eq(agent_state, "paused"));

    /* 1) Always-on explicit stop / pause / resume / hub controls */
    if (rosie_str_eq(f, "stop agent") || rosie_str_eq(f, "cancel agent") ||
        rosie_str_eq(f, "abort agent") || rosie_str_eq(f, "ajanı durdur") ||
        rosie_str_eq(f, "ajanı iptal et") || rosie_str_eq(f, "ajan durdur")) {
        free(folded_raw);
        return ROSIE_AVCMD_STOP;
    }
    if (rosie_str_eq(f, "pause agent") || rosie_str_eq(f, "ajanı duraklat")) {
        free(folded_raw);
        return ROSIE_AVCMD_PAUSE;
    }
    if (rosie_str_eq(f, "resume agent") || rosie_str_eq(f, "continue agent") ||
        rosie_str_eq(f, "ajanı devam ettir")) {
        free(folded_raw);
        return ROSIE_AVCMD_RESUME;
    }
    if (rosie_str_eq(f, "agent hub") || rosie_str_eq(f, "open agent") ||
        rosie_str_eq(f, "show agent") || rosie_str_eq(f, "ajanı aç")) {
        free(folded_raw);
        return ROSIE_AVCMD_HUB;
    }
    if (rosie_str_eq(f, "skip phase") || rosie_str_eq(f, "skip step") ||
        rosie_str_eq(f, "next phase") || rosie_str_eq(f, "sonraki aşama") ||
        rosie_str_eq(f, "aşamayı geç")) {
        free(folded_raw);
        return ROSIE_AVCMD_SKIP_PHASE;
    }
    if (rosie_str_eq(f, "retry phase") || rosie_str_eq(f, "retry step") ||
        rosie_str_eq(f, "aşamayı tekrarla") || rosie_str_eq(f, "tekrar dene")) {
        free(folded_raw);
        return ROSIE_AVCMD_RETRY_PHASE;
    }
    if (rosie_str_eq(f, "resume queue") || rosie_str_eq(f, "resume tasks") ||
        rosie_str_eq(f, "continue mission") || rosie_str_eq(f, "kuyruğa devam et")) {
        free(folded_raw);
        return ROSIE_AVCMD_RESUME_QUEUE;
    }

    /* 1b) Continuous voice chat triggers (bilingual EN + TR) */
    if (rosie_str_eq(f, "chat") || rosie_str_eq(f, "rosie chat") ||
        rosie_str_eq(f, "start chat") || rosie_str_eq(f, "open chat") ||
        rosie_str_eq(f, "enter chat") || rosie_str_eq(f, "chat mode") ||
        rosie_str_eq(f, "switch to chat") || rosie_str_eq(f, "switch to chat mode") ||
        rosie_str_eq(f, "go to chat") || rosie_str_eq(f, "lets chat") ||
        rosie_str_eq(f, "let s chat") || rosie_str_eq(f, "chat with me") ||
        rosie_str_eq(f, "talk to me") || rosie_str_eq(f, "sohbet edelim") ||
        rosie_str_eq(f, "sohbet başlat") || rosie_str_eq(f, "sohbete geç") ||
        rosie_str_eq(f, "sohbet aç") || rosie_str_eq(f, "sohbeti aç") ||
        rosie_str_eq(f, "sohbet modu") || rosie_str_eq(f, "konuşalım")) {
        free(folded_raw);
        return ROSIE_AVCMD_CHAT_START;
    }
    if (rosie_str_eq(f, "stop chat") || rosie_str_eq(f, "end chat") ||
        rosie_str_eq(f, "exit chat") || rosie_str_eq(f, "bye rosie") ||
        rosie_str_eq(f, "goodbye rosie") || rosie_str_eq(f, "sohbeti bitir") ||
        rosie_str_eq(f, "sohbeti kapat") || rosie_str_eq(f, "görüşürüz rosie")) {
        free(folded_raw);
        return ROSIE_AVCMD_CHAT_END;
    }

    /* 1c) Pointer-aware vision co-pilot triggers ("what is this?" / "bu ne?") */
    if (!is_confirming && !is_asking) {
        if (rosie_str_eq(f, "what is this") || rosie_str_eq(f, "what s this") ||
            rosie_str_eq(f, "whats this") || rosie_str_eq(f, "what is under my mouse") ||
            rosie_str_eq(f, "what is under my cursor") || rosie_str_eq(f, "explain this") ||
            rosie_str_eq(f, "bu ne") || rosie_str_eq(f, "bunu açıkla") ||
            rosie_str_eq(f, "ekranda ne var") || rosie_str_eq(f, "faremin altında ne var")) {
            if (arg_out && arg_cap > 0) {
                rosie_strlcpy(arg_out, text, arg_cap);
                rosie_str_trim_inplace(arg_out);
            }
            free(folded_raw);
            return ROSIE_AVCMD_LOOK_CURSOR;
        }
    }

    /* 2) Context-sensitive Confirmation (ONLY when agent is waiting on Tier-2 Approve/Deny) */
    if (is_confirming) {
        if (rosie_str_eq(f, "approve") || rosie_str_eq(f, "yes") || rosie_str_eq(f, "confirm") ||
            rosie_str_eq(f, "go ahead") || rosie_str_eq(f, "do it") ||
            rosie_str_eq(f, "onayla") || rosie_str_eq(f, "evet") || rosie_str_eq(f, "tamam")) {
            free(folded_raw);
            return ROSIE_AVCMD_APPROVE;
        }
        if (rosie_str_eq(f, "deny") || rosie_str_eq(f, "no") || rosie_str_eq(f, "reject") ||
            rosie_str_eq(f, "reddet") || rosie_str_eq(f, "hayır")) {
            free(folded_raw);
            return ROSIE_AVCMD_DENY;
        }
        if (rosie_str_eq(f, "stop") || rosie_str_eq(f, "cancel") || rosie_str_eq(f, "durdur")) {
            free(folded_raw);
            return ROSIE_AVCMD_STOP;
        }
    }

    /* 3) Context-sensitive ASK Reply (ONLY when agent explicitly paused to ask you a question!)
     * Detect negative/abort intent cleanly so "I didn't say you should check!" cancels the task
     * instead of waking the agent back up to keep running! */
    if (is_asking) {
        if (rosie_str_eq(f, "stop") || rosie_str_eq(f, "cancel") || rosie_str_eq(f, "abort") ||
            rosie_str_eq(f, "durdur") || rosie_str_eq(f, "dur") ||
            strstr(f, "never mind") != NULL || strstr(f, "nevermind") != NULL ||
            strstr(f, "forget it") != NULL || strstr(f, "no thanks") != NULL ||
            strstr(f, "stop it") != NULL || strstr(f, "iptal") != NULL ||
            strstr(f, "vazgeç") != NULL ||
            strstr(f, "didn t say") != NULL || strstr(f, "didnt say") != NULL ||
            strstr(f, "didn t ask") != NULL || strstr(f, "didnt ask") != NULL ||
            strstr(f, "don t do") != NULL || strstr(f, "dont do") != NULL ||
            strstr(f, "stop the") != NULL || strstr(f, "cancel the") != NULL ||
            strstr(f, "istemedim") != NULL || strstr(f, "söylemedim") != NULL ||
            strstr(f, "yapma") != NULL) {
            free(folded_raw);
            return ROSIE_AVCMD_STOP;
        }
        if (arg_out && arg_cap > 0) {
            rosie_strlcpy(arg_out, text, arg_cap);
            rosie_str_trim_inplace(arg_out);
        }
        free(folded_raw);
        return ROSIE_AVCMD_REPLY;
    }

    /* 4) Explicit Skill Save / Create / Refine voice commands (bilingual EN + TR) */
    if (!is_running && !is_confirming && !is_asking) {
        if (rosie_str_eq(f, "save that as a skill") || rosie_str_eq(f, "save this as a skill") ||
            rosie_str_eq(f, "save as a skill") || rosie_str_eq(f, "save skill") ||
            rosie_str_eq(f, "create a skill") || rosie_str_eq(f, "create skill") ||
            rosie_str_eq(f, "new skill") ||
            rosie_str_eq(f, "bunu beceri olarak kaydet") || rosie_str_eq(f, "beceri olarak kaydet") ||
            rosie_str_eq(f, "skill olarak kaydet") || rosie_str_eq(f, "yeni beceri oluştur")) {
            free(folded_raw);
            return ROSIE_AVCMD_SKILL_SAVE;
        }
        static const char *const kSkillSavePfx[] = {
            "save that as a skill", "save this as a skill", "create a skill", "new skill",
            "beceri olarak kaydet", "skill olarak kaydet",
        };
        for (size_t i = 0; i < ROSIE_ARRAY_LEN(kSkillSavePfx); i++) {
            if (rosie_str_starts_with(f, kSkillSavePfx[i]) && f[strlen(kSkillSavePfx[i])] == ' ') {
                if (arg_out && arg_cap > 0) {
                    rosie_strlcpy(arg_out, f + strlen(kSkillSavePfx[i]) + 1, arg_cap);
                    rosie_str_trim_inplace(arg_out);
                }
                free(folded_raw);
                return ROSIE_AVCMD_SKILL_SAVE;
            }
        }
        static const char *const kSkillRefPfx[] = {
            "refine skill", "refine my", "update skill", "update my", "edit skill", "edit my",
            "beceriyi güncelle", "beceriyi düzenle", "skilli güncelle", "skilli düzenle",
        };
        for (size_t i = 0; i < ROSIE_ARRAY_LEN(kSkillRefPfx); i++) {
            if (rosie_str_starts_with(f, kSkillRefPfx[i]) && f[strlen(kSkillRefPfx[i])] == ' ') {
                const char *rest = f + strlen(kSkillRefPfx[i]) + 1;
                /* Require "skill" / "beceri" somewhere in the utterance so "update my calendar" never hijacks! */
                if (strstr(f, "skill") || strstr(f, "beceri")) {
                    if (arg_out && arg_cap > 0) {
                        rosie_strlcpy(arg_out, rest, arg_cap);
                        char *skw = strstr(arg_out, " skill");
                        if (skw) *skw = '\0';
                        char *bkw = strstr(arg_out, " beceri");
                        if (bkw) *bkw = '\0';
                        rosie_str_trim_inplace(arg_out);
                    }
                    free(folded_raw);
                    return ROSIE_AVCMD_SKILL_REFINE;
                }
            }
        }
    }

    free(folded_raw);

    /* 5) Explicit mid-flight steering ("tell agent ..." / "steer agent ..." / "ajana söyle ...") */
    if (is_running || is_confirming) {
        static const char *const kSteerPfx[] = {
            "tell agent", "steer agent", "steer rosie", "tell rosie", "ajana söyle",
        };
        for (size_t i = 0; i < ROSIE_ARRAY_LEN(kSteerPfx); i++) {
            if (strip_orig_prefix_words(text, kSteerPfx[i], arg_out, arg_cap)) {
                return ROSIE_AVCMD_STEER;
            }
        }
    }

    /* 5b) Start chat with an immediate opening prompt ("rosie chat <msg>" / "sohbet <msg>") */
    {
        static const char *const kChatPfx[] = {
            "rosie chat", "chat with me", "start chat", "switch to chat",
            "open chat", "sohbet edelim", "sohbete geç",
        };
        for (size_t i = 0; i < ROSIE_ARRAY_LEN(kChatPfx); i++) {
            if (strip_orig_prefix_words(text, kChatPfx[i], arg_out, arg_cap)) {
                return ROSIE_AVCMD_CHAT_START;
            }
        }
    }

    /* 5c) Fluent natural mid-flight voice steering: when a task is active and the user addresses
     * Rosie directly ("Hey Rosie, actually skip this and check the logs instead" / "Rosie sonra
     * testleri de çalıştır"), route straight into the LLM steering controller instead of pasting!
     */
    if ((is_running || is_confirming) && addressed_rosie) {
        static const char *const kWakeStrip[] = {
            "rosie", "rosy", "rozi", "rosey",
        };
        for (size_t i = 0; i < ROSIE_ARRAY_LEN(kWakeStrip); i++) {
            if (strip_orig_prefix_words(text, kWakeStrip[i], arg_out, arg_cap)) {
                return ROSIE_AVCMD_STEER;
            }
        }
    }

    /* 5) Explicit bilingual Agent Launch prefixes (never hijacks normal dictation!) */
    static const char *const kRunPfx[] = {
        "run agent", "rosie agent", "rosie do", "rosy do", "agent",
        "ajan çalıştır", "rosie yap", "ajan",
    };
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(kRunPfx); i++) {
        if (strip_orig_prefix_words(text, kRunPfx[i], arg_out, arg_cap)) {
            return ROSIE_AVCMD_RUN;
        }
    }

    return ROSIE_AVCMD_NONE;
}

bool rosie_voice_cmd_is_chat_exit(const char *text) {
    if (!text || !*text) return false;
    if (strlen(text) > 40u) return false;
    char *folded_raw = fold_cmd_text(text);
    if (!folded_raw || !*folded_raw) {
        free(folded_raw);
        return false;
    }
    const char *f = folded_raw;
    static const char *const kLead[] = {
        "hey rosie ", "hey rosy ", "hey rozi ", "hey rosey ",
        "rosie ", "rosy ", "rozi ", "rosey ",
        "ok ", "okay ", "please ",
    };
    bool chg = true;
    while (chg) {
        chg = false;
        for (size_t i = 0; i < ROSIE_ARRAY_LEN(kLead); i++) {
            if (rosie_str_starts_with(f, kLead[i])) {
                f += strlen(kLead[i]);
                chg = true;
                break;
            }
        }
    }
    bool ex = (rosie_str_eq(f, "bye") || rosie_str_eq(f, "goodbye") ||
               rosie_str_eq(f, "see ya") || rosie_str_eq(f, "see you") ||
               rosie_str_eq(f, "exit") || rosie_str_eq(f, "quit") ||
               rosie_str_eq(f, "stop") || rosie_str_eq(f, "stop it") ||
               rosie_str_eq(f, "cancel") || rosie_str_eq(f, "shut up") ||
               rosie_str_eq(f, "never mind") || rosie_str_eq(f, "nevermind") ||
               rosie_str_eq(f, "that s all") || rosie_str_eq(f, "thats all") ||
               rosie_str_eq(f, "close chat") || rosie_str_eq(f, "done") ||
               rosie_str_eq(f, "kapat") || rosie_str_eq(f, "çık") ||
               rosie_str_eq(f, "dur") || rosie_str_eq(f, "yeter") ||
               rosie_str_eq(f, "görüşürüz") || rosie_str_eq(f, "hoşça kal") ||
               rosie_str_eq(f, "vazgeç"));
    free(folded_raw);
    return ex;
}
