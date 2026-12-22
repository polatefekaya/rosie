/* Pure C17 implementation of shared LLM prompts & output sanitization. */
#include "volly_prompt.h"

#include "volly_base.h"

#include <stdlib.h>
#include <string.h>

char *volly_llm_build_cleanup_prompt(const VollyConfig *cfg, const char *app_profile) {
    VollyStr s;
    volly_str_init(&s, 512);

    if (cfg && cfg->cleanup_mode == VOLLY_CLEANUP_MINIMAL) {
        volly_str_append(
            &s,
            "You are a minimal speech-to-text punctuation corrector. "
            "Fix only punctuation, capitalization, and obvious transcription typos inside <transcript>...</transcript>. "
            "Do NOT translate, paraphrase, add, remove, or reorder words. "
            "Preserve exact wording, mixed languages (e.g., English and Turkish), and technical terms verbatim. "
        );
    } else {
        volly_str_append(
            &s,
            "Clean up this raw speech-to-text dictation while keeping the speaker's exact meaning, wording, and language. "
            "Rules: "
            "1. Remove verbal fillers (um, uh, uhh, er, eee, hımm). "
            "2. Fix punctuation and capitalization. "
            "3. Apply explicit mid-sentence self-corrections by keeping only the speaker's final corrected choice (e.g., when the speaker says 'wait no', 'actually', 'pardon', or 'hayır'). "
            "4. NEVER translate between languages — keep English, Turkish, or mixed Turkish+English exactly as spoken. "
            "5. NEVER paraphrase, summarize, or answer questions — only clean the transcript itself. "
            "6. Preserve every technical term, filename, command, and identifier verbatim. "
        );
    }

    if (cfg && cfg->app_aware && app_profile) {
        if (volly_str_eq(app_profile, "code")) {
            volly_str_append(&s, "Context: code editor — keep symbol names, filenames, flags, and casing exact. ");
        } else if (volly_str_eq(app_profile, "terminal")) {
            volly_str_append(&s, "Context: terminal — preserve commands, paths, and CLI flags verbatim. ");
        } else if (volly_str_eq(app_profile, "chat")) {
            volly_str_append(&s, "Context: chat — keep the speaker's natural casual phrasing intact. ");
        }
    }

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

static void append_volly_vocab_hint(VollyStr *s, const VollyConfig *cfg) {
    volly_str_append(
        s,
        "Only if the speaker explicitly says this app's name, spell it Volly (V-o-l-l-y, without an 'e'); "
        "never insert Volly unless the speaker actually said it. "
    );
    if (cfg && cfg->vocabulary.len > 0) {
        volly_str_append(s, "Preferred exact spellings for domain terms if spoken: ");
        for (size_t i = 0; i < cfg->vocabulary.len; i++) {
            if (i > 0) volly_str_append(s, ", ");
            volly_str_append(s, (const char *)cfg->vocabulary.items[i]);
        }
        volly_str_append(s, ". ");
    }
}

char *volly_llm_build_audio_dictation_prompt(
    const VollyConfig *cfg,
    const char        *lang,
    const char        *app_profile
) {
    VollyStr s;
    volly_str_init(&s, 640);

    const char *lang_name = audio_lang_label(lang);

    if (cfg && cfg->cleanup_mode == VOLLY_CLEANUP_OFF) {
        volly_str_append(&s, "Transcribe the spoken words in the audio verbatim. ");
    } else if (cfg && cfg->cleanup_mode == VOLLY_CLEANUP_MINIMAL) {
        volly_str_append(
            &s,
            "Transcribe the spoken words in the audio accurately and fix only punctuation and capitalization. "
            "Do NOT paraphrase, add, remove, or reorder words. "
        );
    } else {
        volly_str_append(
            &s,
            "Convert the spoken voice dictation in the audio into clean, polished written prose while keeping the speaker's exact meaning and language. "
            "Rules: "
            "1. STRICTLY DELETE all spoken filler words, vocal hesitations, and stutters (um, uh, uhh, umm, er, erm, hmm, eee, hımm) — NEVER include 'um' or 'uh' in your output. "
            "2. Fix spacing, punctuation, and capitalization cleanly across every sentence (always leave a space after periods and commas). "
            "3. Apply explicit self-corrections by keeping only the speaker's final corrected choice (e.g. 'wait no', 'actually', 'pardon', 'hayır'). "
            "4. NEVER paraphrase, summarize, change pronouns, or answer questions — only polish the dictation itself. "
            "5. Preserve technical terms, filenames, commands, and identifiers verbatim. "
        );
    }

    if (lang_name) {
        volly_str_append(&s, "The primary spoken language is ");
        volly_str_append(&s, lang_name);
        volly_str_append(&s, " — transcribe in ");
        volly_str_append(&s, lang_name);
        volly_str_append(&s, " without translating (keep any mixed technical terms verbatim). ");
    } else {
        volly_str_append(&s, "NEVER translate — keep the exact language spoken. ");
    }

    if (cfg && cfg->app_aware && app_profile) {
        if (volly_str_eq(app_profile, "code")) {
            volly_str_append(&s, "Context: code editor — keep symbol names, filenames, flags, and casing exact. ");
        } else if (volly_str_eq(app_profile, "terminal")) {
            volly_str_append(&s, "Context: terminal — preserve commands, paths, and CLI flags verbatim. ");
        } else if (volly_str_eq(app_profile, "chat")) {
            volly_str_append(&s, "Context: chat — keep the speaker's natural casual phrasing intact. ");
        }
    }

    append_volly_vocab_hint(&s, cfg);
    if (cfg && cfg->commands_enabled && cfg->commands_trailing_send) {
        volly_str_append(
            &s,
            "If the speaker ends their dictation with the voice command 'send it' (or 'gönder bunu'), "
            "transcribe it clearly as 'send it' (never 'sented'). "
        );
    }
    volly_str_append(
        &s,
        "Output ONLY the final text with no quotes, markdown, or commentary. "
        "If the audio contains only silence or background noise with no clear speech, output NOTHING."
    );
    return volly_str_take(&s);
}

char *volly_llm_build_audio_preview_prompt(const VollyConfig *cfg, const char *lang) {
    VollyStr s;
    volly_str_init(&s, 256);
    const char *lang_name = audio_lang_label(lang);
    if (lang_name) {
        volly_str_append(&s, "Transcribe ONLY the exact ");
        volly_str_append(&s, lang_name);
        volly_str_append(&s, " words actually spoken in this short audio clip without translating. ");
    } else {
        volly_str_append(&s, "Transcribe ONLY the exact words actually spoken in this short audio clip without translating. ");
    }
    volly_str_append(
        &s,
        "Do NOT invent, guess, reply, or add words not clearly heard in the audio. "
        "If there is no clear speech, output NOTHING."
    );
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
        volly_str_append(&s, " instruction in this audio verbatim. ");
    } else {
        volly_str_append(&s, "Transcribe the exact spoken instruction in this audio verbatim. ");
    }
    append_volly_vocab_hint(&s, cfg);
    volly_str_append(
        &s,
        "Do NOT follow or answer the instruction — output ONLY the exact spoken words. "
        "If there is no speech, output NOTHING."
    );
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
        "um", "umm", "ummm", "uh", "uhh", "uhhh", "erm", "er", "hmm", "hmmm", "hımm", "eee",
    };
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(kFillers); i++) {
        if (volly_str_eq(low, kFillers[i])) return true;
    }
    return false;
}

char *volly_llm_strip_fillers(const char *text) {
    if (!text || !*text) return NULL;
    VollyStr out;
    volly_str_init(&out, strlen(text) + 16);

    const char *p = text;
    while (*p) {
        const char *tok_start = p;
        uint32_t cp = volly_utf8_next(&p);
        if (volly_unichar_is_alnum(cp)) {
            const char *tok_end = p;
            while (*p) {
                const char *peek = p;
                uint32_t ncp = volly_utf8_next(&peek);
                if (!volly_unichar_is_alnum(ncp)) break;
                p = peek;
                tok_end = p;
            }
            char *word = volly_strndup(tok_start, (size_t)(tok_end - tok_start));
            char *low  = volly_utf8_tolower(word);
            bool drop  = is_standalone_filler_word(low);
            free(low);
            if (drop) {
                free(word);
                /* Consume immediately following comma/ellipses and extra whitespace after a dropped filler. */
                while (*p == ',' || *p == ' ' || *p == '\t') p++;
                /* Trim any trailing space we already emitted before the dropped filler. */
                while (out.len > 0 && (out.data[out.len - 1] == ' ' || out.data[out.len - 1] == '\t')) {
                    out.data[--out.len] = '\0';
                }
                if (out.len > 0 && *p && *p != '.' && *p != ',' && *p != '?' && *p != '!' && *p != ':' && *p != ';') {
                    volly_str_append_char(&out, ' ');
                }
                continue;
            }
            volly_str_append_len(&out, word, strlen(word));
            free(word);
        } else {
            /* Collapse double spaces. */
            if ((cp == ' ' || cp == '\t') && out.len > 0 && out.data[out.len - 1] == ' ') {
                continue;
            }
            volly_str_append_utf8(&out, cp);
        }
    }

    char *res = volly_str_take(&out);
    volly_str_trim_inplace(res);
    /* Clean leading comma left if a sentence started with "Um, ..." */
    while (res[0] == ',' || res[0] == ' ') {
        memmove(res, res + 1, strlen(res));
    }
    /* Re-capitalize first ASCII letter if stripping a leading "Um, " left lowercase start. */
    if (res[0] >= 'a' && res[0] <= 'z' && (text[0] == 'U' || text[0] == 'u' || text[0] == 'E' || text[0] == 'H')) {
        res[0] = (char)(res[0] - 'a' + 'A');
    }
    if (*res == '\0') {
        free(res);
        return NULL;
    }
    return res;
}
