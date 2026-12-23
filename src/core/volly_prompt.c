/* Pure C17 implementation of shared LLM prompts & output sanitization. */
#include "volly_prompt.h"

#include "volly_base.h"

#include <stdlib.h>
#include <string.h>

static void append_tone_hint(VollyStr *s, const char *tone_hint) {
    if (!tone_hint || !*tone_hint) return;
    if (volly_str_ieq(tone_hint, "casual")) {
        volly_str_append(s, "Style: casual, friendly chat tone. ");
    } else if (volly_str_ieq(tone_hint, "formal")) {
        volly_str_append(s, "Style: crisp, professional formal prose. ");
    } else if (volly_str_ieq(tone_hint, "technical")) {
        volly_str_append(s, "Style: precise technical prose preserving all code symbols, filenames, and CLI flags verbatim. ");
    } else if (volly_str_ieq(tone_hint, "concise")) {
        volly_str_append(s, "Style: concise and direct without filler padding. ");
    } else {
        volly_str_append(s, "Style: ");
        volly_str_append(s, tone_hint);
        volly_str_append(s, ". ");
    }
}

char *volly_llm_build_cleanup_prompt_ex(const VollyConfig *cfg, const char *app_profile, const char *tone_hint) {
    VollyStr s;
    volly_str_init(&s, 512);

    if (cfg && cfg->cleanup_mode == VOLLY_CLEANUP_MINIMAL) {
        volly_str_append(
            &s,
            "You are a minimal speech-to-text punctuation and casing corrector. "
            "Fix punctuation (including proper terminal punctuation), capitalization (including proper nouns and OS/tech names like Windows, Linux, macOS, GitHub), and obvious transcription typos inside <transcript>...</transcript>. "
            "Do NOT translate, paraphrase, add, remove, or reorder words. "
            "Preserve exact wording, mixed languages (e.g., English and Turkish), and technical terms verbatim. "
        );
    } else if (cfg && cfg->cleanup_mode == VOLLY_CLEANUP_POLISHED) {
        volly_str_append(
            &s,
            "You are a sharp, high-bar editor turning raw voice dictation inside <transcript>...</transcript> into crisp, natural, publication-ready prose while keeping the speaker's exact intent, facts, and language. "
            "Rules: "
            "1. Strictly delete ALL verbal fillers, stutters, repeated words/phrases, false starts, and empty conversational crutches (um, uh, er, hmm, like, you know, I mean, kind of thing, sort of thing, the thing is, basically, literally, so yeah, and yeah, yani, şey, işte, hımm). "
            "2. Fix awkward spoken grammar, missing/extra articles, prepositions, subject-verb agreement, and broken restarts into smooth, idiomatic written sentences (e.g., 'in the windows' -> 'on Windows', 'on the Linux' -> 'on Linux', 'the projects that finished' -> 'the project that is finished'). "
            "3. Fix ALL punctuation (always end complete sentences with '.', '?', or '!'), spacing, mid-sentence chunk-boundary capitalization, and proper-noun/OS/brand casing (Windows, Linux, macOS, GitHub, etc.). "
            "4. Keep the speaker's natural voice and conciseness — do NOT pad, over-formalize, translate between languages, answer questions, or invent facts. "
            "5. Preserve every technical term, filename, command, and identifier verbatim. "
        );
    } else {
        volly_str_append(
            &s,
            "You are a careful copy-editor cleaning raw voice dictation inside <transcript>...</transcript> while preserving the speaker's exact meaning, voice, and language. "
            "Rules: "
            "1. Remove verbal fillers (um, uh, uhh, er, eee, hımm), stutters, and false starts. "
            "2. Fix punctuation (always end complete sentences with '.', '?', or '!'), mid-sentence capitalization seams, and proper-noun/OS/brand casing (Windows, Linux, macOS, GitHub, etc.). "
            "3. Fix obvious spoken grammar slips and stray articles around proper nouns (e.g., 'on the windows' -> 'on Windows', 'on the Linux' -> 'on Linux') without paraphrasing or rewriting the speaker's phrasing. "
            "4. Apply explicit mid-sentence self-corrections by keeping only the speaker's final corrected choice (e.g., 'wait no', 'actually', 'pardon', 'hayır'). "
            "5. NEVER translate between languages, summarize, or answer questions — only clean the transcript itself. "
            "6. Preserve every technical term, filename, command, and identifier verbatim. "
        );
    }

    if (cfg && cfg->app_aware && app_profile) {
        if (volly_str_eq(app_profile, "code")) {
            volly_str_append(&s, "Context: code editor — keep symbol names, filenames, flags, and casing exact. ");
        } else if (volly_str_eq(app_profile, "terminal")) {
            volly_str_append(&s, "Context: terminal — preserve commands, paths, and CLI flags verbatim. ");
        } else if (volly_str_eq(app_profile, "chat")) {
            volly_str_append(&s, "Context: chat — keep a natural conversational tone while still fixing grammar, proper-noun casing, and terminal punctuation. ");
        }
    }

    append_tone_hint(&s, tone_hint);

    volly_str_append(
        &s,
        "This voice dictation app is named Volly (spelled V-o-l-l-y, without an 'e'). "
        "When the speaker refers to this app or tool (often misheard by speech-to-text as 'volley', 'vally', 'voly', or 'voli'), spell it as Volly. "
    );

    if (cfg && cfg->vocabulary.len > 0) {
        volly_str_append(&s, "Exact spelling reference for domain terms (use only if the speaker said that term): ");
        for (size_t i = 0; i < cfg->vocabulary.len; i++) {
            if (i > 0) volly_str_append(&s, ", ");
            volly_str_append(&s, (const char *)cfg->vocabulary.items[i]);
        }
        volly_str_append(&s, ". ");
    }

    volly_str_append(&s, "Output ONLY the final cleaned text with no <transcript> tags, quotes, markdown, or commentary.");
    return volly_str_take(&s);
}

char *volly_llm_build_cleanup_prompt(const VollyConfig *cfg, const char *app_profile) {
    return volly_llm_build_cleanup_prompt_ex(cfg, app_profile, NULL);
}

char *volly_llm_build_edit_prompt(const VollyConfig *cfg, const char *app_profile) {
    VollyStr s;
    volly_str_init(&s, 256);
    volly_str_append(
        &s,
        "You are a helpful text editing assistant. "
        "Edit the user's draft text according to their instruction and return ONLY the revised text, "
        "with no explanations, quotes, or commentary. "
    );
    if (cfg && cfg->app_aware && app_profile && volly_str_eq(app_profile, "code")) {
        volly_str_append(&s, "Context: code editor — output clean code without markdown fences unless asked. ");
    }
    return volly_str_take(&s);
}

static const char *audio_lang_label(const char *lang) {
    if (!lang || !*lang || volly_str_ieq(lang, "auto")) return NULL;
    if (volly_str_ieq(lang, "en")) return "English";
    if (volly_str_ieq(lang, "tr")) return "Turkish";
    if (volly_str_ieq(lang, "de")) return "German";
    if (volly_str_ieq(lang, "fr")) return "French";
    if (volly_str_ieq(lang, "es")) return "Spanish";
    if (volly_str_ieq(lang, "it")) return "Italian";
    if (volly_str_ieq(lang, "pt")) return "Portuguese";
    if (volly_str_ieq(lang, "ru")) return "Russian";
    if (volly_str_ieq(lang, "ja")) return "Japanese";
    if (volly_str_ieq(lang, "ko")) return "Korean";
    if (volly_str_ieq(lang, "zh")) return "Chinese";
    return lang;
}

static void append_sanitized_snippet(VollyStr *s, const char *text, size_t max_bytes, bool take_tail) {
    if (!text || !*text || max_bytes == 0) return;
    size_t len = strlen(text);
    const char *start = text;
    if (take_tail && len > max_bytes) {
        start = text + (len - max_bytes);
        /* Advance to next UTF-8 lead byte & word boundary */
        while (*start && (((unsigned char)*start & 0xC0) == 0x80)) start++;
        while (*start && *start != ' ') start++;
        while (*start == ' ') start++;
    }
    size_t emitted = 0;
    for (const char *p = start; *p && emitted < max_bytes; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '\n' || c == '\r' || c == '\t') {
            volly_str_append_char(s, ' ');
            emitted++;
        } else if (c >= 0x20) {
            volly_str_append_char(s, (char)c);
            emitted++;
        }
    }
}

static void append_domain_vocab(VollyStr *s, const VollyConfig *cfg, bool include_volly) {
    bool has_volly = false;
    if (cfg) {
        for (size_t i = 0; i < cfg->vocabulary.len; i++) {
            if (volly_str_ieq((const char *)cfg->vocabulary.items[i], "Volly")) {
                has_volly = true;
                break;
            }
        }
    }
    if (!include_volly && (!cfg || cfg->vocabulary.len == 0)) return;
    volly_str_append(s, "Domain spellings: ");
    bool first = true;
    if (include_volly && !has_volly) {
        volly_str_append(s, "Volly");
        first = false;
    }
    if (cfg) {
        for (size_t i = 0; i < cfg->vocabulary.len; i++) {
            if (!first) volly_str_append(s, ", ");
            volly_str_append(s, (const char *)cfg->vocabulary.items[i]);
            first = false;
        }
    }
    volly_str_append(s, ". ");
}

char *volly_llm_build_audio_dictation_prompt_styled(
    const VollyConfig *cfg,
    const char        *lang,
    const char        *app_profile,
    const char        *window_title,
    const char        *prev_context,
    const char        *tone_hint,
    bool               has_screen_image
) {
    VollyStr s;
    volly_str_init(&s, 512);

    const char *lang_name = audio_lang_label(lang);

    if (cfg && cfg->cleanup_mode == VOLLY_CLEANUP_OFF) {
        volly_str_append(&s, "Transcribe the spoken words in the audio verbatim. ");
    } else if (cfg && cfg->cleanup_mode == VOLLY_CLEANUP_MINIMAL) {
        volly_str_append(
            &s,
            "Transcribe the spoken audio faithfully with clean punctuation (including terminal '.', '?', or '!') and proper capitalization (including OS/brand names like Windows, Linux, macOS). "
            "Keep exact wording and technical terms intact. "
        );
    } else if (cfg && cfg->cleanup_mode == VOLLY_CLEANUP_POLISHED) {
        volly_str_append(
            &s,
            "Rewrite the spoken voice dictation into crisp, natural, idiomatic written prose preserving the speaker's exact meaning and facts. "
            "Strictly remove all hesitations, stutters, repeated words or clauses, false starts, and empty verbal crutches (um, uh, like, you know, I mean, kind of thing, the thing is, so yeah, and yeah, basically, yani, şey, işte). "
            "Fix awkward spoken grammar, stray articles, proper-noun/OS casing (Windows, Linux, macOS), and always end complete sentences with proper punctuation; keep filenames, commands, and identifiers verbatim. "
        );
    } else {
        volly_str_append(
            &s,
            "Transcribe the spoken voice dictation into clean written prose preserving the speaker's exact meaning and words. "
            "Omit filler hesitations and false starts; resolve spoken self-corrections to the speaker's final intended phrasing; "
            "apply crisp punctuation (including terminal '.', '?', or '!'), spacing, and proper-noun/OS capitalization (Windows, Linux, macOS); keep filenames, commands, and identifiers verbatim. "
        );
    }

    if (lang_name) {
        volly_str_append(&s, "Spoken language: ");
        volly_str_append(&s, lang_name);
        if (volly_str_ieq(lang, "tr")) {
            volly_str_append(&s, " (use proper Turkish orthography: ç, ğ, ı, İ, ö, ş, ü; keep English technical terms as spoken). ");
        } else {
            volly_str_append(&s, " (transcribe in ");
            volly_str_append(&s, lang_name);
            volly_str_append(&s, " without translating). ");
        }
    } else {
        volly_str_append(&s, "Keep the exact spoken language without translating. ");
    }

    if (cfg && cfg->app_aware && app_profile) {
        if (volly_str_eq(app_profile, "code")) {
            volly_str_append(&s, "Target: code editor (preserve symbols, casing, and flags). ");
        } else if (volly_str_eq(app_profile, "terminal")) {
            volly_str_append(&s, "Target: terminal (preserve CLI commands and paths). ");
        } else if (volly_str_eq(app_profile, "chat")) {
            volly_str_append(&s, "Target: chat (natural conversational tone, clean grammar and punctuation). ");
        }
    }

    if (window_title && *window_title) {
        volly_str_append(&s, "Active window: ");
        append_sanitized_snippet(&s, window_title, 72, false);
        volly_str_append(&s, ". ");
    }
    append_tone_hint(&s, tone_hint);
    if (has_screen_image) {
        volly_str_append(
            &s,
            "An image of the user's active window is attached strictly as a spelling reference for visible variable names, filenames, UI labels, and people's names — transcribe ONLY what the user speaks, never describe the image. "
        );
    }

    append_domain_vocab(&s, cfg, true);

    if (cfg && cfg->commands_enabled && cfg->cleanup_mode != VOLLY_CLEANUP_OFF) {
        volly_str_append(
            &s,
            "Keep explicit spoken voice commands at the end verbatim (such as 'send it', 'volly send', 'cancel dictation', 'gönder'). "
        );
    }

    if (prev_context && *prev_context) {
        volly_str_append(&s, "Prior sentence for continuity (do not repeat): ");
        append_sanitized_snippet(&s, prev_context, 160, true);
        volly_str_append(&s, ". ");
    }

    volly_str_append(&s, "Output only the transcribed text. If only silence or noise, output nothing.");
    return volly_str_take(&s);
}

char *volly_llm_build_audio_dictation_prompt_ex(
    const VollyConfig *cfg,
    const char        *lang,
    const char        *app_profile,
    const char        *window_title,
    const char        *prev_context
) {
    return volly_llm_build_audio_dictation_prompt_styled(cfg, lang, app_profile, window_title, prev_context, NULL, false);
}

char *volly_llm_build_audio_translate_prompt(
    const VollyConfig *cfg,
    const char        *target_lang,
    const char        *app_profile,
    const char        *tone_hint,
    const char        *prev_context
) {
    VollyStr s;
    volly_str_init(&s, 512);
    const char *tname = audio_lang_label(target_lang);
    if (!tname) tname = "English";

    volly_str_append(&s, "Listen to the spoken audio in any language, remove verbal fillers and false starts, and translate it directly into natural, idiomatic ");
    volly_str_append(&s, tname);
    if (volly_str_ieq(target_lang, "tr")) {
        volly_str_append(&s, " (using proper Turkish orthography: ç, ğ, ı, İ, ö, ş, ü). ");
    } else {
        volly_str_append(&s, ". ");
    }
    volly_str_append(&s, "Preserve code symbols, filenames, CLI commands, URLs, and proper nouns verbatim. ");
    if (cfg && cfg->app_aware && app_profile && volly_str_eq(app_profile, "chat")) {
        volly_str_append(&s, "Target: chat (natural conversational translation). ");
    }
    append_tone_hint(&s, tone_hint);
    append_domain_vocab(&s, cfg, true);
    if (prev_context && *prev_context) {
        volly_str_append(&s, "Prior translated sentence for continuity (do not repeat): ");
        append_sanitized_snippet(&s, prev_context, 160, true);
        volly_str_append(&s, ". ");
    }
    volly_str_append(&s, "Output ONLY the final translated text with no quotes, labels, or commentary. If only silence or noise, output nothing.");
    return volly_str_take(&s);
}

char *volly_llm_build_audio_dictation_prompt(
    const VollyConfig *cfg,
    const char        *lang,
    const char        *app_profile
) {
    return volly_llm_build_audio_dictation_prompt_ex(cfg, lang, app_profile, NULL, NULL);
}

char *volly_llm_build_audio_preview_prompt(const VollyConfig *cfg, const char *lang) {
    VollyStr s;
    volly_str_init(&s, 220);
    const char *lang_name = audio_lang_label(lang);
    if (lang_name) {
        volly_str_append(&s, "Transcribe ONLY the exact spoken ");
        volly_str_append(&s, lang_name);
        volly_str_append(&s, " words clearly heard in this short audio clip without translating. ");
    } else {
        volly_str_append(&s, "Transcribe ONLY the exact spoken words clearly heard in this short audio clip without translating. ");
    }
    /* Intentionally omit domain vocabulary / window context here so tiny 0.5-2s preview clips
     * NEVER hallucinate or leak prompt words during pauses or faint audio!
     */
    volly_str_append(&s, "Do not guess, invent, or add words not clearly spoken. If silent, output nothing.");
    (void)cfg;
    return volly_str_take(&s);
}

char *volly_llm_build_audio_raw_prompt(const VollyConfig *cfg, const char *lang) {
    VollyStr s;
    volly_str_init(&s, 256);
    const char *lang_name = audio_lang_label(lang);
    if (lang_name) {
        volly_str_append(&s, "Transcribe the exact spoken ");
        volly_str_append(&s, lang_name);
        volly_str_append(&s, " instruction verbatim. ");
    } else {
        volly_str_append(&s, "Transcribe the exact spoken instruction verbatim. ");
    }
    append_domain_vocab(&s, cfg, true);
    volly_str_append(&s, "Output only the spoken words without executing them. If silent, output nothing.");
    return volly_str_take(&s);
}

static void strip_delimited_blocks(char *out, const char *open_tag, const char *close_tag) {
    size_t open_len  = strlen(open_tag);
    size_t close_len = strlen(close_tag);
    for (;;) {
        char *open = strstr(out, open_tag);
        if (!open) break;
        char *close = strstr(open + open_len, close_tag);
        if (close) {
            close += close_len;
            memmove(open, close, strlen(close) + 1);
        } else {
            *open = '\0';
            break;
        }
    }
}

char *volly_llm_sanitize_output(const char *content) {
    if (!content) return NULL;
    char *out = volly_strdup(content);
    if (!out) return NULL;

    strip_delimited_blocks(out, "<think>", "</think>");
    strip_delimited_blocks(out, "<|thought|>", "<|end_thought|>");
    strip_delimited_blocks(out, "<|channel>thought", "<channel|>");

    volly_str_trim_inplace(out);

    static const char *const kOpenTag  = "<transcript>";
    static const char *const kCloseTag = "</transcript>";
    if (volly_str_starts_with(out, kOpenTag) && volly_str_ends_with(out, kCloseTag)) {
        size_t open_len  = strlen(kOpenTag);
        size_t close_len = strlen(kCloseTag);
        size_t full_len  = strlen(out);
        if (full_len >= open_len + close_len) {
            char *inner = volly_strndup(out + open_len, full_len - open_len - close_len);
            free(out);
            out = volly_str_trim_inplace(inner);
        }
    }

    if (*out == '\0') {
        free(out);
        return NULL;
    }
    return out;
}

static bool is_standalone_filler_word(const char *low) {
    static const char *const kFillers[] = {
        "um", "umm", "ummm", "uh", "uhh", "uhhh", "erm", "er", "hmm", "hmmm", "hımm", "eee", "huh", "uh-huh",
    };
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(kFillers); i++) {
        if (volly_str_eq(low, kFillers[i])) return true;
    }
    return false;
}

typedef struct {
    char *raw;      /* original surface word + trailing punctuation */
    char *word;     /* lowercase alphanumeric stem for stutter/phrase comparison */
    char  trail[8]; /* trailing punctuation attached to this word (e.g. ",", ".", "?") */
    bool  keep;
} StripTok;

static void strip_tok_free(StripTok *t) {
    free(t->raw);
    free(t->word);
}

static bool find_prev_kept(const StripTok *toks, const size_t *idx, size_t pos, size_t *out_ti) {
    for (size_t j = pos; j > 0; j--) {
        if (toks[idx[j - 1]].keep) {
            *out_ti = idx[j - 1];
            return true;
        }
    }
    return false;
}

static bool match_seq_idx(const StripTok *toks, const size_t *idx, size_t m, size_t pos,
                          const char *const *pat, size_t plen) {
    if (pos + plen > m) return false;
    for (size_t k = 0; k < plen; k++) {
        const StripTok *t = &toks[idx[pos + k]];
        if (!t->keep || strcmp(t->word, pat[k]) != 0) return false;
    }
    return true;
}

char *volly_llm_strip_fillers_ex(const char *text, bool strict) {
    if (!text || !*text) return NULL;

    /* 1. Tokenize whitespace-delimited words, separating leading stray hyphens and trailing punct. */
    size_t cap = 64, n = 0;
    StripTok *toks = (StripTok *)calloc(cap, sizeof(StripTok));
    if (!toks) return NULL;

    const char *p = text;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (!*p) break;
        const char *st = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        size_t len = (size_t)(p - st);

        /* Trim leading stray stutter dash like "-huh" */
        while (len > 1 && st[0] == '-') { st++; len--; }

        char trail[8] = {0};
        size_t tlen = 0;
        while (len > 0 && tlen + 1 < sizeof(trail)) {
            char last = st[len - 1];
            if (last == ',' || last == '.' || last == '?' || last == '!' || last == ';' || last == ':') {
                memmove(trail + 1, trail, tlen + 1);
                trail[0] = last;
                tlen++;
                len--;
            } else {
                break;
            }
        }
        if (len == 0) {
            /* Standalone punctuation: attach to previous kept token if any */
            if (n > 0 && toks[n - 1].trail[0] == '\0' && tlen > 0) {
                volly_strlcpy(toks[n - 1].trail, trail, sizeof(toks[n - 1].trail));
            }
            continue;
        }

        if (n >= cap) {
            size_t nc = cap * 2;
            StripTok *nb = (StripTok *)realloc(toks, nc * sizeof(StripTok));
            if (!nb) break;
            toks = nb;
            cap  = nc;
        }

        char *surf = volly_strndup(st, len);
        char *low  = volly_utf8_tolower(surf);
        toks[n].raw  = surf;
        toks[n].word = low ? low : volly_strdup("");
        volly_strlcpy(toks[n].trail, trail, sizeof(toks[n].trail));
        toks[n].keep = !is_standalone_filler_word(toks[n].word);
        /* If a dropped filler carried sentence-ending punctuation, preserve it on the prior token. */
        if (!toks[n].keep && n > 0 && (trail[0] == '.' || trail[0] == '?' || trail[0] == '!')) {
            if (toks[n - 1].trail[0] == '\0' || toks[n - 1].trail[0] == ',') {
                volly_strlcpy(toks[n - 1].trail, trail, sizeof(toks[n - 1].trail));
            }
        }
        n++;
    }

    /* 2. Collapse consecutive 1-, 2-, and 3-word stutters/repeats!
     *    e.g., "the thing is the thing is the thing is" -> "the thing is"
     *          "we should add we should add" -> "we should add"
     *          "more more" -> "more"
     */
    for (int pass = 0; pass < 3; pass++) {
        /* Compact active indices into a temporary index list */
        size_t *idx = (size_t *)malloc((n + 1) * sizeof(size_t));
        if (!idx) break;
        size_t m = 0;
        for (size_t i = 0; i < n; i++) {
            if (toks[i].keep) idx[m++] = i;
        }
        bool changed = false;
        for (size_t span = 3; span >= 1; span--) {
            for (size_t pos = 0; pos + span * 2 <= m; pos++) {
                bool dup = true;
                for (size_t k = 0; k < span; k++) {
                    if (strcmp(toks[idx[pos + k]].word, toks[idx[pos + span + k]].word) != 0) {
                        dup = false;
                        break;
                    }
                    /* Don't merge across an explicit sentence boundary (. ? !) unless single-word stutter */
                    char tr = toks[idx[pos + k]].trail[0];
                    if (k + 1 < span && (tr == '.' || tr == '?' || tr == '!')) {
                        dup = false;
                        break;
                    }
                }
                if (dup) {
                    /* Preserve sentence capitalization from first copy & trailing punct from second copy */
                    for (size_t k = 0; k < span; k++) {
                        toks[idx[pos + k]].keep = false;
                    }
                    if (toks[idx[pos]].raw[0] >= 'A' && toks[idx[pos]].raw[0] <= 'Z' &&
                        toks[idx[pos + span]].raw[0] >= 'a' && toks[idx[pos + span]].raw[0] <= 'z') {
                        toks[idx[pos + span]].raw[0] = (char)(toks[idx[pos + span]].raw[0] - 'a' + 'A');
                    }
                    changed = true;
                    break;
                }
            }
            if (changed) break;
        }
        free(idx);
        if (!changed) break;
    }

    /* 3. Strict / Polished Mode: strip empty verbal crutches & trailing "so yeah" / "and yeah" / "kind of thing" */
    if (strict) {
        size_t *idx = (size_t *)malloc((n + 1) * sizeof(size_t));
        if (idx) {
            size_t m = 0;
            for (size_t i = 0; i < n; i++) {
                if (toks[i].keep) idx[m++] = i;
            }
            static const char *const kP3a[] = { "kind", "of", "thing" };
            static const char *const kP3b[] = { "sort", "of", "thing" };
            static const char *const kP3c[] = { "the", "thing", "is" };
            static const char *const kP2a[] = { "you", "know" };
            static const char *const kP2b[] = { "i", "mean" };
            static const char *const kP2c[] = { "so", "yeah" };
            static const char *const kP2d[] = { "and", "yeah" };

            for (size_t pos = 0; pos < m; pos++) {
                size_t ti = idx[pos];
                if (!toks[ti].keep) continue;
                size_t prev_ti = 0;
                bool has_prev  = find_prev_kept(toks, idx, pos, &prev_ti);
                bool at_sent_start = !has_prev ||
                    (toks[prev_ti].trail[0] == '.' || toks[prev_ti].trail[0] == '?' || toks[prev_ti].trail[0] == '!');

                /* Strip "kind of thing" / "sort of thing" anywhere */
                if (match_seq_idx(toks, idx, m, pos, kP3a, 3) || match_seq_idx(toks, idx, m, pos, kP3b, 3)) {
                    char end_tr = toks[idx[pos + 2]].trail[0];
                    toks[idx[pos]].keep = toks[idx[pos + 1]].keep = toks[idx[pos + 2]].keep = false;
                    if (has_prev && (end_tr == '.' || end_tr == '?' || end_tr == '!')) {
                        toks[prev_ti].trail[0] = end_tr;
                        toks[prev_ti].trail[1] = '\0';
                    }
                    continue;
                }
                /* Strip sentence-initial "The thing is," / "You know," / "I mean," */
                if (at_sent_start && match_seq_idx(toks, idx, m, pos, kP3c, 3) &&
                    (toks[idx[pos + 2]].trail[0] == ',' || pos + 3 < m)) {
                    toks[idx[pos]].keep = toks[idx[pos + 1]].keep = toks[idx[pos + 2]].keep = false;
                    if (pos + 3 < m && toks[idx[pos + 3]].raw[0] >= 'a' && toks[idx[pos + 3]].raw[0] <= 'z') {
                        toks[idx[pos + 3]].raw[0] = (char)(toks[idx[pos + 3]].raw[0] - 'a' + 'A');
                    }
                    continue;
                }
                if ((match_seq_idx(toks, idx, m, pos, kP2a, 2) || match_seq_idx(toks, idx, m, pos, kP2b, 2)) &&
                    (at_sent_start || toks[idx[pos + 1]].trail[0] == ',')) {
                    toks[idx[pos]].keep = toks[idx[pos + 1]].keep = false;
                    if (at_sent_start && pos + 2 < m && toks[idx[pos + 2]].raw[0] >= 'a' && toks[idx[pos + 2]].raw[0] <= 'z') {
                        toks[idx[pos + 2]].raw[0] = (char)(toks[idx[pos + 2]].raw[0] - 'a' + 'A');
                    }
                    continue;
                }
                /* Strip standalone trailing "so yeah." / "and yeah." */
                if ((match_seq_idx(toks, idx, m, pos, kP2c, 2) || match_seq_idx(toks, idx, m, pos, kP2d, 2)) &&
                    (pos + 2 == m || toks[idx[pos + 1]].trail[0] == '.' || toks[idx[pos + 1]].trail[0] == '!')) {
                    char end_tr = toks[idx[pos + 1]].trail[0];
                    toks[idx[pos]].keep = toks[idx[pos + 1]].keep = false;
                    if (has_prev && (end_tr == '.' || end_tr == '!' || end_tr == '?')) {
                        if (toks[prev_ti].trail[0] == '\0' || toks[prev_ti].trail[0] == ',' || toks[prev_ti].trail[0] == ';') {
                            toks[prev_ti].trail[0] = end_tr;
                            toks[prev_ti].trail[1] = '\0';
                        }
                    }
                    continue;
                }
            }
            free(idx);
        }
    }

    /* 4. Reassemble cleanly with proper sentence capitalization and spacing. */
    VollyStr out;
    volly_str_init(&out, strlen(text) + 16);
    bool cap_next = true;
    for (size_t i = 0; i < n; i++) {
        if (!toks[i].keep) continue;
        if (out.len > 0) volly_str_append_char(&out, ' ');
        if (cap_next && toks[i].raw[0] >= 'a' && toks[i].raw[0] <= 'z') {
            toks[i].raw[0] = (char)(toks[i].raw[0] - 'a' + 'A');
        }
        volly_str_append(&out, toks[i].raw);
        if (toks[i].trail[0]) volly_str_append(&out, toks[i].trail);
        char tr = toks[i].trail[0];
        cap_next = (tr == '.' || tr == '?' || tr == '!');
    }

    for (size_t i = 0; i < n; i++) strip_tok_free(&toks[i]);
    free(toks);

    char *res = volly_str_take(&out);
    volly_str_trim_inplace(res);
    if (*res == '\0') {
        free(res);
        return NULL;
    }
    return res;
}

char *volly_llm_strip_fillers(const char *text) {
    return volly_llm_strip_fillers_ex(text, false);
}

static bool is_common_mid_sentence_starter(const char *word_low) {
    static const char *const kStarters[] = {
        "it", "it's", "its", "and", "but", "or", "so", "that", "that's", "this", "these", "those",
        "the", "a", "an", "we", "we're", "we've", "we'll", "you", "you're", "you've", "you'll",
        "they", "they're", "he", "he's", "she", "she's", "there", "there's", "here", "here's",
        "because", "when", "while", "if", "as", "of", "in", "on", "for", "to", "with", "from",
        "at", "by", "about", "into", "is", "are", "was", "were", "be", "been", "being",
        "have", "has", "had", "do", "does", "did", "can", "could", "would", "should", "will",
        "also", "then", "just", "not", "only", "still", "even", "now", "like", "very", "more",
        "most", "some", "any", "all", "no", "yes", "which", "who", "what", "where", "how",
        /* Common Turkish mid-sentence continuations */
        "ve", "ama", "fakat", "çünkü", "bu", "şu", "o", "bir", "da", "de", "ki", "için",
        "gibi", "daha", "çok", "zaten", "şimdi", "sonra", "olarak", "ile", "ya", "veya",
    };
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(kStarters); i++) {
        if (strcmp(word_low, kStarters[i]) == 0) return true;
    }
    return false;
}

char *volly_join_transcript_chunks(const char *a, const char *b) {
    bool has_a = (a && *a);
    bool has_b = (b && *b);
    if (!has_a && !has_b) return NULL;
    if (!has_a) return volly_strdup(b);
    if (!has_b) return volly_strdup(a);

    char *ca = volly_strdup(a);
    char *cb = volly_strdup(b);
    volly_str_trim_inplace(ca);
    volly_str_trim_inplace(cb);
    if (!*ca) { free(ca); return cb; }
    if (!*cb) { free(cb); return ca; }

    size_t la = strlen(ca);
    char last = ca[la - 1];
    bool a_ends_sentence = (last == '.' || last == '?' || last == '!' || last == '\n');

    /* If chunk A ended mid-sentence (no . ? !) and chunk B starts with an ASCII capitalized
     * common word like "It is..." or "And we...", lowercase its initial letter so chunk seams
     * NEVER produce "...as you can see It is..."!
     */
    if (!a_ends_sentence && cb[0] >= 'A' && cb[0] <= 'Z' && !(cb[1] >= 'A' && cb[1] <= 'Z')) {
        size_t wlen = 0;
        while (cb[wlen] && cb[wlen] != ' ' && cb[wlen] != '\t' && cb[wlen] != ',' &&
               cb[wlen] != '.' && cb[wlen] != '?' && cb[wlen] != '!' && cb[wlen] != ';') {
            wlen++;
        }
        if (wlen > 0 && wlen < 32) {
            char *first_w = volly_strndup(cb, wlen);
            char *low_w   = volly_utf8_tolower(first_w);
            free(first_w);
            if (low_w && is_common_mid_sentence_starter(low_w)) {
                cb[0] = (char)(cb[0] - 'A' + 'a');
            }
            free(low_w);
        }
    }

    char *joined = volly_asprintf("%s %s", ca, cb);
    free(ca);
    free(cb);
    return joined;
}

static bool str_in_list(const char *w, const char *const *list, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (strcmp(w, list[i]) == 0) return true;
    }
    return false;
}

bool volly_wake_phrase_matches(const char *wake_model, const char *heard_text) {
    if (!heard_text || !*heard_text) return false;
    const char *spec = (wake_model && *wake_model) ? wake_model : "hey_volly";

    /* Tokenize heard_text into lowercase ASCII/UTF-8 alphanumeric words. */
    char words[16][40];
    size_t nw = 0;
    const char *p = heard_text;
    while (*p && nw < 16) {
        while (*p && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' ||
                      *p == ',' || *p == '.' || *p == '!' || *p == '?' || *p == '-' || *p == '\'' || *p == '"')) {
            p++;
        }
        if (!*p) break;
        size_t k = 0;
        while (*p && !(*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' ||
                       *p == ',' || *p == '.' || *p == '!' || *p == '?' || *p == '-' || *p == '\'' || *p == '"')) {
            unsigned char c = (unsigned char)*p++;
            if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 128) {
                if (k + 1 < sizeof(words[0])) words[nw][k++] = (char)c;
            }
        }
        if (k > 0) {
            words[nw][k] = '\0';
            nw++;
        }
    }
    if (nw == 0) return false;

    /* Default "hey_volly" matcher: strict against YouTube/TV/conversation false triggers while
     * forgiving natural accents ("Hey Volly", "Hey Volley", "Hey Vally", "Hey Wally", "Hey Bully").
     */
    if (strstr(spec, "volly") || strstr(spec, "volley")) {
        static const char *const kStrongVolly[] = {
            "volly", "volley", "vally", "voly", "voli", "volli", "vollie", "voley",
            "heyvolly", "heyvolley", "heyvally",
        };
        static const char *const kSoftVolly[] = {
            "wally", "bolly", "bully", "folly", "foli", "molly", "holly", "poli", "polly", "follie", "wollie",
        };
        static const char *const kGreet[] = {
            "hey", "ey", "hay", "hi", "eh", "ok", "okay", "yo",
        };

        for (size_t i = 0; i < nw; i++) {
            /* Unmistakable "volly" / "volley" / "vally" anywhere in the 2-second wake clip. */
            if (str_in_list(words[i], kStrongVolly, VOLLY_ARRAY_LEN(kStrongVolly))) {
                return true;
            }
            /* Softer phonetic neighbors ("wally"/"bully"/"molly") MUST be immediately preceded by "hey"/"ey"! */
            if (i > 0 &&
                str_in_list(words[i], kSoftVolly, VOLLY_ARRAY_LEN(kSoftVolly)) &&
                str_in_list(words[i - 1], kGreet, VOLLY_ARRAY_LEN(kGreet))) {
                return true;
            }
        }
        return false;
    }

    /* Generic fallback for custom wake models (e.g. "hey_jarvis", "alexa"): match the core keyword. */
    char low_spec[64];
    volly_strlcpy(low_spec, spec, sizeof(low_spec));
    for (char *q = low_spec; *q; q++) {
        if (*q >= 'A' && *q <= 'Z') *q = (char)(*q - 'A' + 'a');
    }
    /* Strip trailing .onnx or _v0.1 */
    char *dot = strstr(low_spec, ".onnx");
    if (dot) *dot = '\0';
    char *ver = strstr(low_spec, "_v0");
    if (ver) *ver = '\0';
    const char *core = strrchr(low_spec, '_');
    core = (core && core[1]) ? (core + 1) : low_spec;

    for (size_t i = 0; i < nw; i++) {
        if (strstr(words[i], core) != NULL) return true;
    }
    return false;
}
