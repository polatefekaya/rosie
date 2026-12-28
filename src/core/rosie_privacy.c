/* Pure C17 Privacy Guard, Auto-Hush, Halo State & Local PII Redactor implementation. */
#include "core/rosie_privacy.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* ---------- 1. State Lifecycle & Controls ---------- */

void rosie_privacy_init(RosiePrivacyState *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->quiet_start_hour = 23;
    st->quiet_end_hour   = 7;
}

void rosie_privacy_panic_lock(RosiePrivacyState *st) {
    if (!st) return;
    st->locked    = true;
    st->incognito = false;
}

void rosie_privacy_set_incognito(RosiePrivacyState *st, bool on) {
    if (!st) return;
    st->incognito = on;
}

/* ---------- 2. Sensitive Window Auto-Hush ---------- */

static void set_priv_reason(char *out, size_t cap, const char *msg) {
    if (!out || cap == 0u) return;
    rosie_strlcpy(out, msg ? msg : "", cap);
}

static bool is_ascii_word_char(char c) {
    unsigned char u = (unsigned char)c;
    return isalnum(u) || u == '_';
}

/* Match `needle` inside lowercase `haystack` on ASCII word boundaries to avoid false hits. */
static bool contains_word(const char *haystack, const char *needle) {
    if (!haystack || !needle || !*needle) return false;
    size_t nlen = strlen(needle);
    const char *p = haystack;
    while ((p = strstr(p, needle)) != NULL) {
        bool left_ok  = (p == haystack) || !is_ascii_word_char(p[-1]);
        bool right_ok = (p[nlen] == '\0') || !is_ascii_word_char(p[nlen]);
        if (left_ok && right_ok) return true;
        p += 1;
    }
    return false;
}

static bool contains_any_substr(const char *s, const char *const *list, size_t count) {
    if (!s || !*s) return false;
    for (size_t i = 0u; i < count; i++) {
        if (strstr(s, list[i]) != NULL) return true;
    }
    return false;
}

bool rosie_privacy_is_sensitive_window(const char *app_id,
                                       const char *win_title,
                                       char *reason_out,
                                       size_t reason_cap) {
    set_priv_reason(reason_out, reason_cap, "");

    char *app_lc   = rosie_utf8_tolower(app_id ? app_id : "");
    char *title_lc = rosie_utf8_tolower(win_title ? win_title : "");
    bool  sensitive = false;

    static const char *const k_pw_managers[] = {
        "bitwarden", "vaultwarden", "1password", "keepass", "proton pass", "protonpass",
        "enpass", "dashlane", "lastpass", "nordpass", "roboform",
        "passbolt", "seahorse", "kwallet", "gopass", "authy",
        "ente auth", "authenticator", "metamask", "ledger", "trezor"
    };
    static const char *const k_auth_prompts[] = {
        "polkit", "pinentry", "ssh-askpass", "gcr-prompter", "ksshaskpass",
        "authentication required", "unlock keyring", "unlock login keyring",
        "enter password"
    };
    static const char *const k_private_browser[] = {
        "private browsing", "private window", "inprivate", "incognito", "tor browser",
        "gizli pencere", "gizli mod"
    };
    static const char *const k_banking_titles[] = {
        "banking", "bank login", "bank account", "internet bank",
        "recovery phrase", "seed phrase", "secret vault", "password vault"
    };

    if (contains_any_substr(app_lc, k_pw_managers, ROSIE_ARRAY_LEN(k_pw_managers)) ||
        contains_any_substr(title_lc, k_pw_managers, ROSIE_ARRAY_LEN(k_pw_managers))) {
        set_priv_reason(reason_out, reason_cap, "password manager");
        sensitive = true;
    } else if (contains_any_substr(app_lc, k_auth_prompts, ROSIE_ARRAY_LEN(k_auth_prompts)) ||
               contains_any_substr(title_lc, k_auth_prompts, ROSIE_ARRAY_LEN(k_auth_prompts)) ||
               contains_word(app_lc, "sudo") ||
               contains_word(title_lc, "sudo") ||
               contains_word(app_lc, "2fa") ||
               contains_word(title_lc, "2fa")) {
        set_priv_reason(reason_out, reason_cap, "auth prompt");
        sensitive = true;
    } else if (contains_any_substr(app_lc, k_private_browser, ROSIE_ARRAY_LEN(k_private_browser)) ||
               contains_any_substr(title_lc, k_private_browser, ROSIE_ARRAY_LEN(k_private_browser))) {
        set_priv_reason(reason_out, reason_cap, "private browsing");
        sensitive = true;
    } else if (contains_any_substr(title_lc, k_banking_titles, ROSIE_ARRAY_LEN(k_banking_titles)) ||
               contains_word(title_lc, "vault") ||
               contains_word(title_lc, "banka")) {
        set_priv_reason(reason_out, reason_cap, "banking/vault");
        sensitive = true;
    }

    free(app_lc);
    free(title_lc);
    return sensitive;
}

bool rosie_privacy_update_window(RosiePrivacyState *st,
                                 const char *app_id,
                                 const char *win_title) {
    if (!st) return false;
    char reason[64] = {0};
    st->auto_hushed = rosie_privacy_is_sensitive_window(app_id, win_title, reason, sizeof(reason));
    rosie_strlcpy(st->hush_reason, st->auto_hushed ? reason : "", sizeof(st->hush_reason));
    return st->auto_hushed;
}

bool rosie_privacy_allows_disk_write(const RosiePrivacyState *st) {
    if (!st) return false;
    return !(st->incognito || st->locked || st->auto_hushed);
}

/* ---------- 3. Co-Occupancy, Halo & TTS Attenuation ---------- */

bool rosie_privacy_is_co_occupied(const RosiePrivacyState *st, int64_t now_ms) {
    if (!st) return false;
    return st->co_occupied_until_ms > 0 && now_ms < st->co_occupied_until_ms;
}

void rosie_privacy_note_other_voice(RosiePrivacyState *st, int64_t now_ms, int64_t hold_ms) {
    if (!st || hold_ms <= 0) return;
    int64_t until = now_ms + hold_ms;
    if (until > st->co_occupied_until_ms) {
        st->co_occupied_until_ms = until;
    }
}

RosiePrivacyHalo rosie_privacy_get_halo(const RosiePrivacyState *st,
                                        RosieRole active_role,
                                        bool waiting_tier2) {
    if (!st || st->locked)               return ROSIE_HALO_LOCKED;
    if (waiting_tier2)                   return ROSIE_HALO_APPROVAL;
    if (st->incognito || st->auto_hushed) return ROSIE_HALO_INCOGNITO;
    if (active_role == ROSIE_ROLE_OWNER) return ROSIE_HALO_OWNER;
    return ROSIE_HALO_TRUSTED;
}

static bool is_quiet_hour(const RosiePrivacyState *st, int local_hour) {
    if (local_hour < 0 || local_hour > 23) return false;
    int start = st ? st->quiet_start_hour : 23;
    int end   = st ? st->quiet_end_hour   : 7;
    if (start == end) return false;
    if (start > end) {
        return local_hour >= start || local_hour < end;
    }
    return local_hour >= start && local_hour < end;
}

float rosie_privacy_tts_gain(const RosiePrivacyState *st,
                             int local_hour,
                             float mic_rms,
                             bool *text_only_out) {
    if (text_only_out) *text_only_out = false;

    if (st && (st->locked || st->auto_hushed)) {
        if (text_only_out) *text_only_out = true;
        return 0.0f;
    }

    /* Whisper detection: very low positive RMS switches to text-only with low gain.
     * Typed turns pass `mic_rms == 0.0f` and must NOT trigger whisper mode. */
    if (mic_rms > 0.0005f && mic_rms < 0.022f) {
        if (text_only_out) *text_only_out = true;
        return 0.25f;
    }

    if (is_quiet_hour(st, local_hour)) {
        return 0.45f;
    }

    return 1.0f;
}

/* ---------- 4. Single-Pass Local PII & Secret Redactor (<1 ms) ---------- */

static bool is_ascii_alpha(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static bool is_ascii_upper(char c) {
    return c >= 'A' && c <= 'Z';
}

static bool is_ascii_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool is_ascii_alnum(char c) {
    return is_ascii_alpha(c) || is_ascii_digit(c);
}

static bool is_token_char(char c) {
    return is_ascii_alnum(c) || c == '_' || c == '-';
}

static bool is_bearer_tok_char(char c) {
    return is_ascii_alnum(c) || c == '.' || c == '_' || c == '-' ||
           c == '~' || c == '+' || c == '/' || c == '=';
}

static bool is_email_local_char(char c) {
    return is_ascii_alnum(c) || c == '.' || c == '_' || c == '%' || c == '+' || c == '-';
}

static bool ascii_starts_with_ci(const char *s, const char *prefix) {
    while (*prefix) {
        char a = *s++;
        char b = *prefix++;
        if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z') b = (char)(b + ('a' - 'A'));
        if (a != b) return false;
    }
    return true;
}

/* 4a. PEM private key block: `-----BEGIN ... PRIVATE KEY-----` ... `-----END ...-----`. */
static size_t match_pem_block(const char *p) {
    static const char k_begin[] = "-----BEGIN ";
    if (strncmp(p, k_begin, sizeof(k_begin) - 1u) != 0) return 0u;

    const char *hdr = p + (sizeof(k_begin) - 1u);
    const char *hdr_end = strstr(hdr, "-----");
    if (!hdr_end || (size_t)(hdr_end - hdr) > 80u) return 0u;

    /* Ensure header contains "PRIVATE KEY" on the same line. */
    for (const char *q = hdr; q < hdr_end; q++) {
        if (*q == '\n' || *q == '\r') return 0u;
    }
    const char *pk = strstr(hdr, "PRIVATE KEY");
    if (!pk || pk >= hdr_end) return 0u;

    const char *end_mark = strstr(hdr_end + 5, "-----END ");
    if (end_mark) {
        const char *close = strstr(end_mark + 9, "-----");
        if (close) {
            return (size_t)((close + 5) - p);
        }
    }
    /* Truncated PEM private key: redact through end of input so key material cannot leak. */
    return strlen(p);
}

/* 4b. Bearer token or known API key prefix. */
static size_t match_api_secret(const char *in, size_t idx, const char **repl_out) {
    const char *p = in + idx;
    bool left_boundary = (idx == 0u) || !(is_ascii_alnum(in[idx - 1u]) || in[idx - 1u] == '_');
    if (!left_boundary) return 0u;

    /* `Bearer <token>` (case-insensitive header scheme). */
    if (ascii_starts_with_ci(p, "Bearer") && (p[6] == ' ' || p[6] == '\t')) {
        size_t j = 6u;
        while (p[j] == ' ' || p[j] == '\t') j++;
        size_t tstart = j;
        while (is_bearer_tok_char(p[j])) j++;
        if (j - tstart >= 12u) {
            *repl_out = "Bearer [REDACTED_SECRET]";
            return j;
        }
    }

    typedef enum {
        KEY_MODE_TOKEN = 0,
        KEY_MODE_UPPER_ALNUM,
        KEY_MODE_DOT_TOKEN,
        KEY_MODE_JWT
    } KeyCharMode;

    typedef struct {
        const char  *prefix;
        size_t       min_tail;
        KeyCharMode  mode;
    } KeySpec;

    static const KeySpec k_specs[] = {
        { "github_pat_", 20u, KEY_MODE_TOKEN       },
        { "ghp_",        20u, KEY_MODE_TOKEN       },
        { "gho_",        20u, KEY_MODE_TOKEN       },
        { "ghs_",        20u, KEY_MODE_TOKEN       },
        { "ghu_",        20u, KEY_MODE_TOKEN       },
        { "ghr_",        20u, KEY_MODE_TOKEN       },
        { "glpat-",      16u, KEY_MODE_TOKEN       },
        { "sk_live_",    16u, KEY_MODE_TOKEN       },
        { "rk_live_",    16u, KEY_MODE_TOKEN       },
        { "sk-",         16u, KEY_MODE_TOKEN       },
        { "AKIA",        16u, KEY_MODE_UPPER_ALNUM },
        { "ASIA",        16u, KEY_MODE_UPPER_ALNUM },
        { "AIza",        20u, KEY_MODE_TOKEN       },
        { "ya29.",       16u, KEY_MODE_DOT_TOKEN   },
        { "eyJ",         20u, KEY_MODE_JWT         },
        { "npm_",        16u, KEY_MODE_TOKEN       },
        { "pypi-",       16u, KEY_MODE_TOKEN       },
        { "hf_",         16u, KEY_MODE_TOKEN       },
        { "xoxb-",       12u, KEY_MODE_TOKEN       },
        { "xoxp-",       12u, KEY_MODE_TOKEN       }
    };

    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_specs); i++) {
        size_t plen = strlen(k_specs[i].prefix);
        if (strncmp(p, k_specs[i].prefix, plen) != 0) continue;

        size_t j = plen;
        size_t dots = 0u;
        if (k_specs[i].mode == KEY_MODE_UPPER_ALNUM) {
            while (is_ascii_upper(p[j]) || is_ascii_digit(p[j])) j++;
        } else if (k_specs[i].mode == KEY_MODE_DOT_TOKEN || k_specs[i].mode == KEY_MODE_JWT) {
            while (is_token_char(p[j]) || p[j] == '.') {
                if (p[j] == '.') dots++;
                j++;
            }
            while (j > plen && p[j - 1u] == '.') {
                j--;
                if (dots > 0u) dots--;
            }
        } else {
            while (is_token_char(p[j])) j++;
        }
        if (k_specs[i].mode == KEY_MODE_JWT && dots < 1u) {
            continue;
        }
        if (j - plen >= k_specs[i].min_tail) {
            *repl_out = "[REDACTED_SECRET]";
            return j;
        }
    }

    return 0u;
}

/* 4c. Email address (`local@domain.tld`). */
static size_t match_email(const char *in, size_t idx) {
    const char *p = in + idx;
    if (idx > 0u && is_email_local_char(in[idx - 1u])) return 0u;
    if (!is_ascii_alnum(p[0])) return 0u;

    size_t i = 0u;
    while (p[i] && is_email_local_char(p[i]) && i < 64u) {
        if (p[i] == '.' && i > 0u && p[i - 1u] == '.') return 0u;
        i++;
    }
    if (i == 0u || p[i - 1u] == '.' || p[i] != '@') return 0u;
    i++; /* skip '@' */

    /* Domain: one or more dot-separated labels ending in a 2..24-letter TLD. */
    size_t dots       = 0u;
    size_t label_len  = 0u;
    size_t last_start = i;
    while (p[i]) {
        char c = p[i];
        if (c == '.') {
            if (label_len == 0u || p[i - 1u] == '-') return 0u;
            dots++;
            label_len  = 0u;
            last_start = i + 1u;
            i++;
        } else if (is_ascii_alnum(c) || c == '-') {
            if (label_len == 0u && c == '-') return 0u;
            if (label_len >= 63u) return 0u;
            label_len++;
            i++;
        } else {
            break;
        }
    }

    if (dots == 0u || label_len < 2u || label_len > 24u) return 0u;
    for (size_t k = last_start; k < i; k++) {
        if (!is_ascii_alpha(p[k])) return 0u;
    }
    if (p[i] != '\0' && (is_ascii_alnum(p[i]) || p[i] == '_' || p[i] == '-')) return 0u;
    return i;
}

/* 4d. IBAN (`CCdd` + 11..30 uppercase alphanumerics, optional single spaces). */
static size_t match_iban(const char *in, size_t idx) {
    const char *p = in + idx;
    if (idx > 0u && is_ascii_alnum(in[idx - 1u])) return 0u;
    if (!is_ascii_upper(p[0]) || !is_ascii_upper(p[1]) ||
        !is_ascii_digit(p[2]) || !is_ascii_digit(p[3])) {
        return 0u;
    }

    size_t i        = 4u;
    size_t alnums   = 4u;
    size_t digits   = 2u;
    size_t last_end = 4u;

    while (p[i]) {
        char c = p[i];
        if (is_ascii_upper(c) || is_ascii_digit(c)) {
            alnums++;
            if (is_ascii_digit(c)) digits++;
            if (alnums > 34u) return 0u;
            last_end = i + 1u;
            i++;
        } else if (c == ' ') {
            /* Peek at the next token after the space: only consume if it is a pure
             * uppercase/digit IBAN group (not a capitalized word like "Card" or "Please"). */
            size_t t = i + 1u;
            size_t t_alnums = 0u;
            bool   valid_group = true;
            while (p[t] && is_ascii_alnum(p[t])) {
                if (!is_ascii_upper(p[t]) && !is_ascii_digit(p[t])) {
                    valid_group = false;
                    break;
                }
                t_alnums++;
                t++;
            }
            if (!valid_group || t_alnums == 0u || alnums + t_alnums > 34u) {
                break;
            }
            i++; /* consume space; loop body consumes the validated group */
        } else {
            break;
        }
    }

    if (alnums < 15u || alnums > 34u || digits < 10u) return 0u;
    if (p[last_end] != '\0' && is_ascii_alnum(p[last_end])) return 0u;
    return last_end;
}

/* 4e. Luhn-validated credit card number (13..19 digits, optional single space or '-'). */
static bool luhn_valid(const char *digits, size_t n) {
    if (n < 13u || n > 19u) return false;
    int  sum = 0;
    bool dbl = false;
    for (size_t i = n; i > 0u; i--) {
        int d = digits[i - 1u] - '0';
        if (dbl) {
            d *= 2;
            if (d > 9) d -= 9;
        }
        sum += d;
        dbl = !dbl;
    }
    return (sum % 10) == 0;
}

static size_t match_luhn_card(const char *in, size_t idx) {
    const char *p = in + idx;
    if (idx > 0u) {
        char prev = in[idx - 1u];
        if (is_ascii_alnum(prev) || prev == '+' || prev == '.') return 0u;
    }
    if (!is_ascii_digit(p[0]) || p[0] == '0') return 0u;

    char   digits[24];
    size_t dcount   = 0u;
    size_t i        = 0u;
    size_t last_end = 0u;
    size_t best_end = 0u;
    bool   prev_sep = false;

    while (p[i]) {
        char c = p[i];
        if (is_ascii_digit(c)) {
            if (dcount >= 19u) return best_end;
            digits[dcount++] = c;
            prev_sep = false;
            last_end = i + 1u;
            i++;
            /* Record valid Luhn candidate only at clean space/end boundaries (never mid-hyphen). */
            if (dcount >= 13u &&
                (p[i] == '\0' || (!is_ascii_alnum(p[i]) && p[i] != '.' && p[i] != '-')) &&
                luhn_valid(digits, dcount)) {
                best_end = last_end;
            }
        } else if ((c == ' ' || c == '-') && !prev_sep && dcount > 0u) {
            if (c == ' ' && !is_ascii_digit(p[i + 1u])) break;
            prev_sep = true;
            i++;
        } else {
            break;
        }
    }

    if (dcount >= 13u && dcount <= 19u &&
        (p[last_end] == '\0' || (!is_ascii_alnum(p[last_end]) && p[last_end] != '.')) &&
        luhn_valid(digits, dcount)) {
        return last_end;
    }
    return best_end;
}

/* 4f. International phone number (`+CC ...`, 8..15 digits, ITU-T E.164). */
static size_t match_intl_phone(const char *in, size_t idx) {
    const char *p = in + idx;
    if (p[0] != '+' || p[1] < '1' || p[1] > '9') return 0u;
    if (idx > 0u) {
        char prev = in[idx - 1u];
        if (is_ascii_alnum(prev) || prev == '_') return 0u;
    }

    size_t i        = 1u;
    size_t digits   = 0u;
    size_t last_end = 0u;
    size_t best_end = 0u;
    int    paren    = 0;
    bool   prev_sep = false;

    while (p[i]) {
        char c = p[i];
        if (is_ascii_digit(c)) {
            if (digits >= 15u) return best_end;
            digits++;
            prev_sep = false;
            last_end = i + 1u;
            i++;
            if (digits >= 8u && paren != 1 &&
                (p[i] == '\0' || (!is_ascii_alnum(p[i]) && p[i] != '-' && p[i] != '.'))) {
                best_end = last_end;
            }
        } else if (c == '(' && paren == 0 && digits >= 1u) {
            paren    = 1;
            prev_sep = true;
            i++;
        } else if (c == ')' && paren == 1 && !prev_sep) {
            paren    = 2;
            last_end = i + 1u;
            prev_sep = false;
            i++;
        } else if ((c == ' ' || c == '-' || c == '.') && !prev_sep && digits >= 1u) {
            if (c == ' ' && !is_ascii_digit(p[i + 1u]) && p[i + 1u] != '(') break;
            prev_sep = true;
            i++;
        } else {
            break;
        }
    }

    if (paren == 1) return 0u; /* Unclosed '(' */
    if (digits >= 8u && digits <= 15u &&
        (p[last_end] == '\0' || !is_ascii_alnum(p[last_end]))) {
        return last_end;
    }
    return best_end;
}

static void redact_emit(char *out, size_t out_cap, size_t *pos, const char *s, size_t n) {
    for (size_t i = 0u; i < n; i++) {
        if (out && out_cap > 0u && (*pos) + 1u < out_cap) {
            out[*pos] = s[i];
        }
        (*pos)++;
    }
}

size_t rosie_privacy_redact_text(const char *in,
                                 char *out,
                                 size_t out_cap,
                                 uint32_t *redacted_count_out) {
    if (redacted_count_out) *redacted_count_out = 0u;
    if (out && out_cap > 0u) out[0] = '\0';
    if (!in) return 0u;

    size_t   len   = strlen(in);
    size_t   i     = 0u;
    size_t   opos  = 0u;
    uint32_t count = 0u;

    while (i < len) {
        size_t      mlen = 0u;
        const char *repl = NULL;

        if (in[i] == '-') {
            mlen = match_pem_block(in + i);
            if (mlen > 0u) repl = "[REDACTED_PRIVATE_KEY]";
        }
        if (mlen == 0u) {
            mlen = match_api_secret(in, i, &repl);
        }
        if (mlen == 0u) {
            mlen = match_email(in, i);
            if (mlen > 0u) repl = "[REDACTED_EMAIL]";
        }
        if (mlen == 0u) {
            mlen = match_iban(in, i);
            if (mlen > 0u) repl = "[REDACTED_IBAN]";
        }
        if (mlen == 0u) {
            mlen = match_luhn_card(in, i);
            if (mlen > 0u) repl = "[REDACTED_CARD]";
        }
        if (mlen == 0u) {
            mlen = match_intl_phone(in, i);
            if (mlen > 0u) repl = "[REDACTED_PHONE]";
        }

        if (mlen > 0u && repl) {
            redact_emit(out, out_cap, &opos, repl, strlen(repl));
            i += mlen;
            count++;
        } else {
            redact_emit(out, out_cap, &opos, in + i, 1u);
            i++;
        }
    }

    if (redacted_count_out) *redacted_count_out = count;
    if (out && out_cap > 0u) {
        size_t written = (opos < out_cap) ? opos : (out_cap - 1u);
        out[written] = '\0';
        return written;
    }
    return opos;
}
