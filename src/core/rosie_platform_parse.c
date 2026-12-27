/* Pure C17 Portable Platform Parsers & Cross-OS Key Combo Normalizer Implementation. */
#include "core/rosie_platform_parse.h"

#include "core/rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *canonicalize_key_token(const char *tok) {
    if (!tok || !*tok) return "";
    if (rosie_str_ieq(tok, "enter") || rosie_str_ieq(tok, "return")) return "Return";
    if (rosie_str_ieq(tok, "esc")   || rosie_str_ieq(tok, "escape")) return "Escape";
    if (rosie_str_ieq(tok, "tab"))                                   return "Tab";
    if (rosie_str_ieq(tok, "space") || strcmp(tok, " ") == 0)        return "space";
    if (rosie_str_ieq(tok, "backspace") || rosie_str_ieq(tok, "bs")) return "BackSpace";
    if (rosie_str_ieq(tok, "delete") || rosie_str_ieq(tok, "del"))   return "Delete";
    if (rosie_str_ieq(tok, "insert") || rosie_str_ieq(tok, "ins"))   return "Insert";
    if (rosie_str_ieq(tok, "up"))                                    return "Up";
    if (rosie_str_ieq(tok, "down"))                                  return "Down";
    if (rosie_str_ieq(tok, "left"))                                  return "Left";
    if (rosie_str_ieq(tok, "right"))                                 return "Right";
    if (rosie_str_ieq(tok, "home"))                                  return "Home";
    if (rosie_str_ieq(tok, "end"))                                   return "End";
    if (rosie_str_ieq(tok, "pageup")   || rosie_str_ieq(tok, "pgup") || rosie_str_ieq(tok, "prior")) return "Prior";
    if (rosie_str_ieq(tok, "pagedown") || rosie_str_ieq(tok, "pgdn") || rosie_str_ieq(tok, "next"))  return "Next";
    return tok;
}

bool rosie_platform_parse_key_combo(const char *combo, RosiePlatformKeyCombo *out) {
    if (!combo || !*combo || !out) return false;
    memset(out, 0, sizeof(*out));

    char buf[128];
    rosie_strlcpy(buf, combo, sizeof(buf));
    char *p = buf;
    while (*p) {
        while (*p == '+' || *p == ' ' || *p == '\t') p++;
        if (!*p) break;
        char *start = p;
        while (*p && *p != '+' && *p != ' ' && *p != '\t') p++;
        char saved = *p;
        *p = '\0';

        if (rosie_str_ieq(start, "ctrl") || rosie_str_ieq(start, "control")) {
            out->ctrl = true;
        } else if (rosie_str_ieq(start, "alt")) {
            out->alt = true;
        } else if (rosie_str_ieq(start, "shift")) {
            out->shift = true;
        } else if (rosie_str_ieq(start, "super") || rosie_str_ieq(start, "meta") ||
                   rosie_str_ieq(start, "win")   || rosie_str_ieq(start, "logo") ||
                   rosie_str_ieq(start, "cmd")) {
            out->super_key = true;
        } else {
            const char *canon = canonicalize_key_token(start);
            rosie_strlcpy(out->key, canon, sizeof(out->key));
            /* Normalize single ASCII letters to lowercase so Shift+v / Ctrl+c are consistent */
            if (out->key[0] && out->key[1] == '\0' && isupper((unsigned char)out->key[0])) {
                out->key[0] = (char)tolower((unsigned char)out->key[0]);
            }
        }
        if (!saved) break;
        p++;
    }
    return out->key[0] != '\0' || out->ctrl || out->alt || out->shift || out->super_key;
}

bool rosie_platform_format_xdotool_combo(const RosiePlatformKeyCombo *kc, char *out, size_t out_cap) {
    if (!kc || !out || out_cap == 0u) return false;
    out[0] = '\0';
    RosieStr s;
    rosie_str_init(&s, 64u);
    if (kc->ctrl)      rosie_str_append(&s, "ctrl+");
    if (kc->alt)       rosie_str_append(&s, "alt+");
    if (kc->shift)     rosie_str_append(&s, "shift+");
    if (kc->super_key) rosie_str_append(&s, "super+");

    if (kc->key[0]) {
        rosie_str_append(&s, kc->key);
    } else if (s.len > 0u && s.data[s.len - 1u] == '+') {
        /* Modifier-only tap (e.g. "Super" -> "Super_L") */
        s.len--;
        s.data[s.len] = '\0';
        if (strcmp(s.data, "super") == 0)      { s.len = 0; rosie_str_append(&s, "Super_L"); }
        else if (strcmp(s.data, "ctrl") == 0)  { s.len = 0; rosie_str_append(&s, "Control_L"); }
        else if (strcmp(s.data, "alt") == 0)   { s.len = 0; rosie_str_append(&s, "Alt_L"); }
        else if (strcmp(s.data, "shift") == 0) { s.len = 0; rosie_str_append(&s, "Shift_L"); }
    }

    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    rosie_str_clear(&s);
    return out[0] != '\0';
}

uint16_t rosie_platform_key_to_vk(const char *key) {
    if (!key || !*key) return 0u;
    if (key[1] == '\0') {
        unsigned char c = (unsigned char)key[0];
        if (c >= 'a' && c <= 'z') return (uint16_t)(c - 'a' + 'A');
        if (c >= 'A' && c <= 'Z') return (uint16_t)c;
        if (c >= '0' && c <= '9') return (uint16_t)c;
        switch (c) {
            case ' ':  return 0x20u; /* VK_SPACE */
            case '-':  return 0xBDu; /* VK_OEM_MINUS */
            case '=':  return 0xBBu; /* VK_OEM_PLUS */
            case '[':  return 0xDBu; /* VK_OEM_4 */
            case ']':  return 0xDDu; /* VK_OEM_6 */
            case ';':  return 0xBAu; /* VK_OEM_1 */
            case '\'': return 0xDEu; /* VK_OEM_7 */
            case ',':  return 0xBCu; /* VK_OEM_COMMA */
            case '.':  return 0xBEu; /* VK_OEM_PERIOD */
            case '/':  return 0xBFu; /* VK_OEM_2 */
            case '\\': return 0xDCu; /* VK_OEM_5 */
            case '`':  return 0xC0u; /* VK_OEM_3 */
            default:   return 0u;
        }
    }
    if ((key[0] == 'F' || key[0] == 'f') && isdigit((unsigned char)key[1])) {
        long fn = strtol(key + 1, NULL, 10);
        if (fn >= 1 && fn <= 24) return (uint16_t)(0x70 + (fn - 1)); /* VK_F1 .. VK_F24 */
    }
    if (rosie_str_ieq(key, "Return") || rosie_str_ieq(key, "Enter")) return 0x0Du;
    if (rosie_str_ieq(key, "Escape") || rosie_str_ieq(key, "Esc"))   return 0x1Bu;
    if (rosie_str_ieq(key, "Tab"))                                   return 0x09u;
    if (rosie_str_ieq(key, "space"))                                 return 0x20u;
    if (rosie_str_ieq(key, "BackSpace"))                             return 0x08u;
    if (rosie_str_ieq(key, "Delete"))                                return 0x2Eu;
    if (rosie_str_ieq(key, "Insert"))                                return 0x2Du;
    if (rosie_str_ieq(key, "Left"))                                  return 0x25u;
    if (rosie_str_ieq(key, "Up"))                                    return 0x26u;
    if (rosie_str_ieq(key, "Right"))                                 return 0x27u;
    if (rosie_str_ieq(key, "Down"))                                  return 0x28u;
    if (rosie_str_ieq(key, "Home"))                                  return 0x24u;
    if (rosie_str_ieq(key, "End"))                                   return 0x23u;
    if (rosie_str_ieq(key, "Prior") || rosie_str_ieq(key, "PageUp")) return 0x21u;
    if (rosie_str_ieq(key, "Next")  || rosie_str_ieq(key, "PageDown")) return 0x22u;
    return 0u;
}

bool rosie_platform_parse_x11_geometry(const char *shell_out,
                                       int32_t *x_out, int32_t *y_out,
                                       int32_t *w_out, int32_t *h_out) {
    if (!shell_out || !*shell_out) return false;
    bool got_x = false, got_y = false, got_w = false, got_h = false;
    int32_t x = 0, y = 0, w = 0, h = 0;

    const char *p = shell_out;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[128];
        size_t take = (len < sizeof(line) - 1u) ? len : (sizeof(line) - 1u);
        memcpy(line, p, take);
        line[take] = '\0';
        p = eol ? (eol + 1) : (p + len);
        rosie_str_trim_inplace(line);

        if (strncmp(line, "X=", 2) == 0)           { x = (int32_t)strtol(line + 2, NULL, 10); got_x = true; }
        else if (strncmp(line, "Y=", 2) == 0)      { y = (int32_t)strtol(line + 2, NULL, 10); got_y = true; }
        else if (strncmp(line, "WIDTH=", 6) == 0)  { w = (int32_t)strtol(line + 6, NULL, 10); got_w = true; }
        else if (strncmp(line, "HEIGHT=", 7) == 0) { h = (int32_t)strtol(line + 7, NULL, 10); got_h = true; }
    }

    if (!got_x || !got_y || !got_w || !got_h || w <= 0 || h <= 0) return false;
    if (x_out) *x_out = x;
    if (y_out) *y_out = y;
    if (w_out) *w_out = w;
    if (h_out) *h_out = h;
    return true;
}

static bool extract_last_quoted(const char *line, char *out, size_t cap) {
    if (!line || !out || cap == 0u) return false;
    const char *q1 = NULL, *q2 = NULL;
    for (const char *p = line; *p; p++) {
        if (*p == '"') {
            const char *s = p + 1;
            const char *e = s;
            while (*e && *e != '"') {
                if (*e == '\\' && e[1]) e++;
                e++;
            }
            if (*e == '"') {
                q1 = s;
                q2 = e;
                p = e;
            }
        }
    }
    if (!q1 || !q2 || q2 <= q1) return false;
    size_t o = 0u;
    for (const char *p = q1; p < q2 && o + 1u < cap; p++) {
        if (*p == '\\' && p + 1 < q2) p++;
        out[o++] = *p;
    }
    out[o] = '\0';
    return o > 0u;
}

bool rosie_platform_parse_x11_xprop(const char *xprop_out, RosiePlatformWindowInfo *io) {
    if (!xprop_out || !*xprop_out || !io) return false;
    bool got_any = false;
    const char *p = xprop_out;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[512];
        size_t take = (len < sizeof(line) - 1u) ? len : (sizeof(line) - 1u);
        memcpy(line, p, take);
        line[take] = '\0';
        p = eol ? (eol + 1) : (p + len);

        if (strncmp(line, "WM_CLASS(", 9) == 0) {
            if (extract_last_quoted(line, io->app_class, sizeof(io->app_class))) got_any = true;
        } else if (strncmp(line, "_NET_WM_NAME(", 13) == 0) {
            if (extract_last_quoted(line, io->title, sizeof(io->title))) got_any = true;
        } else if (strncmp(line, "WM_NAME(", 8) == 0 && !io->title[0]) {
            if (extract_last_quoted(line, io->title, sizeof(io->title))) got_any = true;
        } else if (strncmp(line, "_NET_WM_STATE(", 14) == 0) {
            if (strstr(line, "_NET_WM_STATE_FULLSCREEN") != NULL) {
                io->fullscreen = true;
            }
            got_any = true;
        }
    }
    return got_any;
}

uint32_t rosie_platform_parse_wmctrl_list(const char *wmctrl_out,
                                          RosiePlatformWindowInfo *out,
                                          uint32_t max_out) {
    if (!wmctrl_out || !*wmctrl_out || !out || max_out == 0u) return 0u;
    uint32_t count = 0u;
    const char *p = wmctrl_out;
    while (*p && count < max_out) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[512];
        size_t take = (len < sizeof(line) - 1u) ? len : (sizeof(line) - 1u);
        memcpy(line, p, take);
        line[take] = '\0';
        p = eol ? (eol + 1) : (p + len);
        if (take > 0u && line[take - 1u] == '\r') line[--take] = '\0';

        /* Format of `wmctrl -lpGx`:
         * <wid> <desk> <pid> <x> <y> <w> <h> <wm_class> <host> <title...> */
        char wid[32] = "", wmcls[96] = "", host[64] = "";
        int desk = -1;
        long pid = 0;
        int x = 0, y = 0, w = 0, h = 0;
        int consumed = 0;
        if (sscanf(line, "%31s %d %ld %d %d %d %d %95s %63s%n",
                   wid, &desk, &pid, &x, &y, &w, &h, wmcls, host, &consumed) < 9) {
            continue;
        }
        (void)pid; (void)host;
        const char *title = line + consumed;
        while (*title == ' ' || *title == '\t') title++;

        RosiePlatformWindowInfo *wi = &out[count++];
        memset(wi, 0, sizeof(*wi));
        rosie_strlcpy(wi->win_id, wid, sizeof(wi->win_id));
        wi->workspace = (int32_t)desk;
        /* wmctrl formats WM_CLASS as "instance.Class" -> prefer Class after '.' if present */
        const char *dot = strrchr(wmcls, '.');
        rosie_strlcpy(wi->app_class, (dot && dot[1]) ? (dot + 1) : wmcls, sizeof(wi->app_class));
        rosie_strlcpy(wi->title, title, sizeof(wi->title));
        if (w > 0 && h > 0) {
            wi->has_rect = true;
            wi->x = (int32_t)x; wi->y = (int32_t)y; wi->w = (int32_t)w; wi->h = (int32_t)h;
        }
    }
    return count;
}
