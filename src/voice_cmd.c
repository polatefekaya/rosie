/* Implementation of Volly's opt-in bilingual voice commands. */
#include "voice_cmd.h"

#include "state.h"

#include <glib.h>
#include <string.h>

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

static char *fold_cmd_text(const char *s) {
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

static bool matches_lang_target(const char *folded, const char *code) {
    if (!folded || !*folded || !code || !*code) return false;
    g_autofree char *c_low = g_utf8_strdown(code, -1);
    g_autofree char *d_low = g_utf8_strdown(vox_language_display_name(code), -1);

    if (g_strcmp0(folded, c_low) == 0 || g_strcmp0(folded, d_low) == 0) return true;

    g_autofree char *p1 = g_strdup_printf("switch to %s", d_low);
    g_autofree char *p2 = g_strdup_printf("speak %s", d_low);
    if (g_strcmp0(folded, p1) == 0 || g_strcmp0(folded, p2) == 0) return true;

    /* Common English/Turkish phrasing for en & tr */
    if (g_strcmp0(c_low, "en") == 0) {
        return g_strcmp0(folded, "ingilizce") == 0 ||
               g_strcmp0(folded, "ingilizceye geç") == 0 ||
               g_strcmp0(folded, "ingilizce konuş") == 0;
    }
    if (g_strcmp0(c_low, "tr") == 0) {
        return g_strcmp0(folded, "turkish") == 0 ||
               g_strcmp0(folded, "switch to turkish") == 0 ||
               g_strcmp0(folded, "speak turkish") == 0 ||
               g_strcmp0(folded, "türkçe") == 0 ||
               g_strcmp0(folded, "türkçeye geç") == 0 ||
               g_strcmp0(folded, "türkçe konuş") == 0;
    }
    return false;
}

/* Strip a trailing multi-word suffix at a word boundary, returning text before it (or NULL). */
static char *strip_trailing_cue(const char *text, const char *folded_cue) {
    g_auto(GStrv) pat_words = g_strsplit(folded_cue, " ", -1);
    size_t pat_n = 0;
    while (pat_words && pat_words[pat_n]) pat_n++;
    if (pat_n == 0) return NULL;

    GArray *wstarts = g_array_new(FALSE, FALSE, sizeof(size_t));
    GArray *wends   = g_array_new(FALSE, FALSE, sizeof(size_t));
    const char *p = text;
    while (*p) {
        gunichar ch = g_utf8_get_char(p);
        if (g_unichar_isalnum(ch)) {
            size_t st = (size_t)(p - text);
            while (*p && g_unichar_isalnum(g_utf8_get_char(p))) {
                p = g_utf8_next_char(p);
            }
            size_t en = (size_t)(p - text);
            g_array_append_val(wstarts, st);
            g_array_append_val(wends, en);
        } else {
            p = g_utf8_next_char(p);
        }
    }

    char *before = NULL;
    /* Must have at least 1 real content word BEFORE the trailing send cue. */
    if (wstarts->len > pat_n) {
        size_t first_idx = wstarts->len - pat_n;
        bool ok = true;
        for (size_t i = 0; i < pat_n; i++) {
            size_t st = g_array_index(wstarts, size_t, first_idx + i);
            size_t en = g_array_index(wends, size_t, first_idx + i);
            g_autofree char *slice = g_strndup(text + st, en - st);
            g_autofree char *low   = utf8_lower_clean(slice);
            if (g_strcmp0(low, pat_words[i]) != 0) {
                ok = false;
                break;
            }
        }
        if (ok) {
            size_t cut = g_array_index(wstarts, size_t, first_idx);
            before = g_strndup(text, cut);
            g_strstrip(before);
            /* Trim dangling comma/dash before the send cue. */
            size_t blen = strlen(before);
            while (blen > 0 && (before[blen - 1] == ',' || before[blen - 1] == '-' || before[blen - 1] == ':')) {
                before[--blen] = '\0';
                g_strstrip(before);
                blen = strlen(before);
            }
            if (*before == '\0') {
                g_free(before);
                before = NULL;
            }
        }
    }

    g_array_unref(wstarts);
    g_array_unref(wends);
    return before;
}

VoxVoiceCmdResult vox_voice_cmd_match(const VoxConfig *cfg, const char *text) {
    VoxVoiceCmdResult res = { .kind = VOX_VCMD_NONE, .stripped_text = NULL };
    if (!cfg || !cfg->commands_enabled || !text || !*text) return res;

    g_autofree char *folded = fold_cmd_text(text);
    if (!*folded) return res;

    /* 1. Exact standalone toggle-language commands */
    static const char *const kToggleCmds[] = {
        "switch language", "change language", "toggle language",
        "dil değiştir", "dili değiştir", "volly switch language",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(kToggleCmds); i++) {
        if (g_strcmp0(folded, kToggleCmds[i]) == 0) {
            res.kind = VOX_VCMD_LANG_TOGGLE;
            return res;
        }
    }

    /* 2. Exact standalone primary/secondary language selection */
    if (matches_lang_target(folded, cfg->primary_language)) {
        res.kind = VOX_VCMD_LANG_PRIMARY;
        return res;
    }
    if (matches_lang_target(folded, cfg->secondary_language)) {
        res.kind = VOX_VCMD_LANG_SECONDARY;
        return res;
    }

    /* 3. Exact standalone cancel commands */
    static const char *const kCancelCmds[] = {
        "cancel dictation", "cancel recording", "never mind", "nevermind",
        "iptal et", "kaydı iptal et", "vazgeç",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(kCancelCmds); i++) {
        if (g_strcmp0(folded, kCancelCmds[i]) == 0) {
            res.kind = VOX_VCMD_CANCEL;
            return res;
        }
    }

    /* 4. Exact standalone send commands ("Hey Volly -> Send it" / "Gönder" presses Enter without pasting) */
    static const char *const kStandaloneSend[] = {
        "send it", "send that", "send message", "volly send",
        "gönder", "gönder bunu", "mesajı gönder",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(kStandaloneSend); i++) {
        if (g_strcmp0(folded, kStandaloneSend[i]) == 0) {
            res.kind = VOX_VCMD_SEND_ONLY;
            return res;
        }
    }

    /* 5. Optional trailing send cues ("... send it" / "... volly send" / "... gönder bunu") */
    if (cfg->commands_trailing_send) {
        static const char *const kTrailingSend[] = {
            "volly send", "send it", "send that", "gönder bunu", "mesajı gönder",
        };
        for (size_t i = 0; i < G_N_ELEMENTS(kTrailingSend); i++) {
            char *trimmed = strip_trailing_cue(text, kTrailingSend[i]);
            if (trimmed) {
                res.kind = VOX_VCMD_SEND_TRAILING;
                res.stripped_text = trimmed;
                return res;
            }
        }
    }

    return res;
}

void vox_voice_cmd_clear(VoxVoiceCmdResult *res) {
    if (!res) return;
    g_clear_pointer(&res->stripped_text, g_free);
    res->kind = VOX_VCMD_NONE;
}
