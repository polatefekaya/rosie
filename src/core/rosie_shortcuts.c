/* Pure C17 Portable Keyboard Shortcut Registry, Parser & Compositor Formatter. */
#include "rosie_shortcuts.h"

#include "rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static const RosieShortcutMeta kShortcutTable[ROSIE_SC_COUNT] = {
    { ROSIE_SC_MEETING_HUB,        "meeting_hub",        "Meeting Hub",   "RCtrl+RAlt+M", "rosie meeting hub" },
    { ROSIE_SC_MEETING_SUBTITLES,  "meeting_subtitles",  "Live Subtitles","RCtrl+RAlt+S", "rosie meeting subtitles-start" },
    { ROSIE_SC_MEETING_TRANSCRIBE, "meeting_transcribe", "Transcribe File","RCtrl+RAlt+F","rosie meeting transcribe-pick" },
    { ROSIE_SC_MEETING_VAULT,      "meeting_vault",      "Meeting Vault", "RCtrl+RAlt+U", "rosie meeting pick" },
    { ROSIE_SC_TRANSLATE,          "translate",          "Translate",     "RCtrl+RAlt+L", "rosie translate toggle" },
    { ROSIE_SC_EDIT,               "edit",               "Voice Edit",    "RCtrl+RAlt+E", "rosie edit toggle" },
    { ROSIE_SC_HISTORY,            "history",            "History",       "RCtrl+RAlt+H", "rosie history pick" },
    { ROSIE_SC_SETTINGS,           "settings",           "Rosie Menu",    "RCtrl+RAlt+,", "rosie settings" },
    { ROSIE_SC_PASTE_LAST,         "paste_last",         "Paste Last",    "RCtrl+RAlt+V", "rosie paste-last" },
};

const RosieShortcutMeta *rosie_shortcut_meta(RosieShortcutId id) {
    if ((int)id < 0 || id >= ROSIE_SC_COUNT) return &kShortcutTable[0];
    return &kShortcutTable[id];
}

bool rosie_shortcut_id_from_key(const char *config_key, RosieShortcutId *out) {
    if (!config_key || !*config_key || !out) return false;
    for (int i = 0; i < ROSIE_SC_COUNT; i++) {
        if (rosie_str_ieq(kShortcutTable[i].config_key, config_key)) {
            *out = kShortcutTable[i].id;
            return true;
        }
    }
    return false;
}

static void canonicalize_key_token(const char *tok, char *out, size_t cap) {
    if (!tok || !*tok || !out || cap == 0) {
        if (out && cap > 0) out[0] = '\0';
        return;
    }
    if (strcmp(tok, ",") == 0 || rosie_str_ieq(tok, "comma"))       { rosie_strlcpy(out, "comma", cap); return; }
    if (strcmp(tok, ".") == 0 || rosie_str_ieq(tok, "period"))      { rosie_strlcpy(out, "period", cap); return; }
    if (strcmp(tok, "/") == 0 || rosie_str_ieq(tok, "slash"))       { rosie_strlcpy(out, "slash", cap); return; }
    if (strcmp(tok, ";") == 0 || rosie_str_ieq(tok, "semicolon"))   { rosie_strlcpy(out, "semicolon", cap); return; }
    if (strcmp(tok, "-") == 0 || rosie_str_ieq(tok, "minus"))       { rosie_strlcpy(out, "minus", cap); return; }
    if (strcmp(tok, "=") == 0 || rosie_str_ieq(tok, "equal"))       { rosie_strlcpy(out, "equal", cap); return; }
    if (rosie_str_ieq(tok, "space"))                                { rosie_strlcpy(out, "space", cap); return; }
    if (rosie_str_ieq(tok, "tab"))                                  { rosie_strlcpy(out, "Tab", cap); return; }
    if (rosie_str_ieq(tok, "return") || rosie_str_ieq(tok, "enter")){ rosie_strlcpy(out, "Return", cap); return; }

    /* Single ASCII letter -> uppercase */
    if (strlen(tok) == 1 && isalpha((unsigned char)tok[0])) {
        out[0] = (char)toupper((unsigned char)tok[0]);
        out[1] = '\0';
        return;
    }
    /* Function keys F1..F12 -> uppercase */
    if ((tok[0] == 'f' || tok[0] == 'F') && isdigit((unsigned char)tok[1])) {
        rosie_strlcpy(out, tok, cap);
        out[0] = 'F';
        return;
    }
    rosie_strlcpy(out, tok, cap);
}

bool rosie_shortcut_parse(const char *combo, RosieShortcutSpec *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!combo || !*combo) return false;

    char copy[128];
    rosie_strlcpy(copy, combo, sizeof(copy));
    rosie_str_trim_inplace(copy);
    if (!copy[0] || rosie_str_ieq(copy, "none") || rosie_str_ieq(copy, "off")) return false;

    char *p = copy;
    while (*p) {
        while (*p && (isspace((unsigned char)*p) || *p == '+')) p++;
        if (!*p) break;
        char *start = p;
        while (*p && *p != '+') p++;
        char saved = *p;
        *p = '\0';
        char *tok = rosie_str_trim_inplace(start);

        if (rosie_str_ieq(tok, "rctrl") || rosie_str_ieq(tok, "rcontrol")) {
            out->mods |= ROSIE_MOD_CTRL | ROSIE_MOD_RCTRL_HINT;
        } else if (rosie_str_ieq(tok, "ctrl") || rosie_str_ieq(tok, "control") || rosie_str_ieq(tok, "lctrl")) {
            out->mods |= ROSIE_MOD_CTRL;
        } else if (rosie_str_ieq(tok, "ralt") || rosie_str_ieq(tok, "altgr") || rosie_str_ieq(tok, "mod5")) {
            out->mods |= ROSIE_MOD_ALT | ROSIE_MOD_RALT_HINT;
        } else if (rosie_str_ieq(tok, "alt") || rosie_str_ieq(tok, "mod1") || rosie_str_ieq(tok, "lalt")) {
            out->mods |= ROSIE_MOD_ALT;
        } else if (rosie_str_ieq(tok, "rshift")) {
            out->mods |= ROSIE_MOD_SHIFT | ROSIE_MOD_RSHIFT_HINT;
        } else if (rosie_str_ieq(tok, "shift") || rosie_str_ieq(tok, "lshift")) {
            out->mods |= ROSIE_MOD_SHIFT;
        } else if (rosie_str_ieq(tok, "super") || rosie_str_ieq(tok, "meta") ||
                   rosie_str_ieq(tok, "win") || rosie_str_ieq(tok, "mod4")) {
            out->mods |= ROSIE_MOD_SUPER;
        } else if (*tok) {
            canonicalize_key_token(tok, out->key, sizeof(out->key));
        }

        if (saved == '\0') break;
        p++;
    }

    if (out->key[0] == '\0') return false;
    out->valid = true;
    return true;
}

void rosie_shortcut_format(const RosieShortcutSpec *spec, char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (!spec || !spec->valid || !spec->key[0]) {
        rosie_strlcpy(out, "Unbound", cap);
        return;
    }

    const char *disp_key = spec->key;
    if (rosie_str_ieq(disp_key, "comma"))     disp_key = ",";
    else if (rosie_str_ieq(disp_key, "period")) disp_key = ".";
    else if (rosie_str_ieq(disp_key, "slash"))  disp_key = "/";
    else if (rosie_str_ieq(disp_key, "space"))  disp_key = "Space";

    char buf[96] = "";
    if (spec->mods & ROSIE_MOD_SUPER) strncat(buf, "Super+", sizeof(buf) - strlen(buf) - 1);
    if (spec->mods & ROSIE_MOD_CTRL)  strncat(buf, (spec->mods & ROSIE_MOD_RCTRL_HINT)  ? "RCtrl+"  : "Ctrl+",  sizeof(buf) - strlen(buf) - 1);
    if (spec->mods & ROSIE_MOD_ALT)   strncat(buf, (spec->mods & ROSIE_MOD_RALT_HINT)   ? "RAlt+"   : "Alt+",   sizeof(buf) - strlen(buf) - 1);
    if (spec->mods & ROSIE_MOD_SHIFT) strncat(buf, (spec->mods & ROSIE_MOD_RSHIFT_HINT) ? "RShift+" : "Shift+", sizeof(buf) - strlen(buf) - 1);
    strncat(buf, disp_key, sizeof(buf) - strlen(buf) - 1);
    rosie_strlcpy(out, buf, cap);
}

bool rosie_shortcut_to_hypr(
    const RosieShortcutSpec *spec,
    bool                     altgr_variant,
    char                    *mods_out,
    size_t                   mods_cap,
    char                    *key_out,
    size_t                   key_cap
) {
    if (!spec || !spec->valid || !spec->key[0] || !mods_out || !key_out) return false;
    char mb[64] = "";
    if (spec->mods & ROSIE_MOD_SUPER) strncat(mb, "SUPER ", sizeof(mb) - strlen(mb) - 1);
    if (spec->mods & ROSIE_MOD_CTRL)  strncat(mb, "CTRL ",  sizeof(mb) - strlen(mb) - 1);
    if (spec->mods & ROSIE_MOD_ALT) {
        strncat(mb, altgr_variant ? "MOD5 " : "ALT ", sizeof(mb) - strlen(mb) - 1);
    }
    if (spec->mods & ROSIE_MOD_SHIFT) strncat(mb, "SHIFT ", sizeof(mb) - strlen(mb) - 1);
    size_t mlen = strlen(mb);
    if (mlen > 0 && mb[mlen - 1] == ' ') mb[mlen - 1] = '\0';

    rosie_strlcpy(mods_out, mb, mods_cap);
    rosie_strlcpy(key_out, spec->key, key_cap);
    return true;
}

static void key_to_xkb_lower(const char *key, char *out, size_t cap) {
    if (!key || !*key || !out || cap == 0) {
        if (out && cap > 0) out[0] = '\0';
        return;
    }
    if (strlen(key) == 1 && isalpha((unsigned char)key[0])) {
        out[0] = (char)tolower((unsigned char)key[0]);
        out[1] = '\0';
        return;
    }
    rosie_strlcpy(out, key, cap);
}

bool rosie_shortcut_to_xdg(const RosieShortcutSpec *spec, char *out, size_t cap) {
    if (!spec || !spec->valid || !spec->key[0] || !out || cap == 0) return false;
    char k[32];
    key_to_xkb_lower(spec->key, k, sizeof(k));
    char buf[96] = "";
    if (spec->mods & ROSIE_MOD_SUPER) strncat(buf, "<Super>",   sizeof(buf) - strlen(buf) - 1);
    if (spec->mods & ROSIE_MOD_CTRL)  strncat(buf, "<Control>", sizeof(buf) - strlen(buf) - 1);
    if (spec->mods & ROSIE_MOD_ALT)   strncat(buf, "<Alt>",     sizeof(buf) - strlen(buf) - 1);
    if (spec->mods & ROSIE_MOD_SHIFT) strncat(buf, "<Shift>",   sizeof(buf) - strlen(buf) - 1);
    strncat(buf, k, sizeof(buf) - strlen(buf) - 1);
    rosie_strlcpy(out, buf, cap);
    return true;
}

bool rosie_shortcut_to_sway(const RosieShortcutSpec *spec, char *out, size_t cap) {
    if (!spec || !spec->valid || !spec->key[0] || !out || cap == 0) return false;
    char k[32];
    key_to_xkb_lower(spec->key, k, sizeof(k));
    char buf[96] = "";
    if (spec->mods & ROSIE_MOD_SUPER) strncat(buf, "Mod4+",    sizeof(buf) - strlen(buf) - 1);
    if (spec->mods & ROSIE_MOD_CTRL)  strncat(buf, "Control+", sizeof(buf) - strlen(buf) - 1);
    if (spec->mods & ROSIE_MOD_ALT)   strncat(buf, "Mod1+",    sizeof(buf) - strlen(buf) - 1);
    if (spec->mods & ROSIE_MOD_SHIFT) strncat(buf, "Shift+",   sizeof(buf) - strlen(buf) - 1);
    strncat(buf, k, sizeof(buf) - strlen(buf) - 1);
    rosie_strlcpy(out, buf, cap);
    return true;
}

bool rosie_shortcut_to_niri(const RosieShortcutSpec *spec, char *out, size_t cap) {
    if (!spec || !spec->valid || !spec->key[0] || !out || cap == 0) return false;
    const char *k = spec->key;
    if (rosie_str_ieq(k, "comma"))          k = "Comma";
    else if (rosie_str_ieq(k, "period"))    k = "Period";
    else if (rosie_str_ieq(k, "slash"))     k = "Slash";
    else if (rosie_str_ieq(k, "semicolon")) k = "Semicolon";
    else if (rosie_str_ieq(k, "minus"))     k = "Minus";
    else if (rosie_str_ieq(k, "equal"))     k = "Equal";
    else if (rosie_str_ieq(k, "space"))     k = "Space";

    char buf[96] = "";
    if (spec->mods & ROSIE_MOD_SUPER) strncat(buf, "Super+", sizeof(buf) - strlen(buf) - 1);
    if (spec->mods & ROSIE_MOD_CTRL)  strncat(buf, "Ctrl+",  sizeof(buf) - strlen(buf) - 1);
    if (spec->mods & ROSIE_MOD_ALT)   strncat(buf, "Alt+",   sizeof(buf) - strlen(buf) - 1);
    if (spec->mods & ROSIE_MOD_SHIFT) strncat(buf, "Shift+", sizeof(buf) - strlen(buf) - 1);
    strncat(buf, k, sizeof(buf) - strlen(buf) - 1);
    rosie_strlcpy(out, buf, cap);
    return true;
}
