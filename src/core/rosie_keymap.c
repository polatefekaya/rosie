/* Pure C17 Universal KeySym / UTF-8 / Button Keymap implementation. */
#include "core/rosie_keymap.h"

#include <ctype.h>
#include <string.h>

static bool eq_ci(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

uint32_t rosie_keymap_button_to_evdev(int button) {
    if (button == 2) return ROSIE_EVDEV_BTN_MIDDLE;
    if (button == 3) return ROSIE_EVDEV_BTN_RIGHT;
    return ROSIE_EVDEV_BTN_LEFT;
}

uint32_t rosie_keymap_next_utf8(const char **p_io) {
    if (!p_io || !*p_io || **p_io == '\0') return 0u;
    const unsigned char *s = (const unsigned char *)(*p_io);
    unsigned char c0 = s[0];
    if (c0 < 0x80u) {
        *p_io = (const char *)(s + 1);
        return (uint32_t)c0;
    }
    if ((c0 & 0xE0u) == 0xC0u && (s[1] & 0xC0u) == 0x80u) {
        uint32_t cp = ((uint32_t)(c0 & 0x1Fu) << 6) | (uint32_t)(s[1] & 0x3Fu);
        *p_io = (const char *)(s + 2);
        return cp >= 0x80u ? cp : 0xFFFDu;
    }
    if ((c0 & 0xF0u) == 0xE0u && (s[1] & 0xC0u) == 0x80u && (s[2] & 0xC0u) == 0x80u) {
        uint32_t cp = ((uint32_t)(c0 & 0x0Fu) << 12) |
                      ((uint32_t)(s[1] & 0x3Fu) << 6) |
                      (uint32_t)(s[2] & 0x3Fu);
        *p_io = (const char *)(s + 3);
        return cp >= 0x800u ? cp : 0xFFFDu;
    }
    if ((c0 & 0xF8u) == 0xF0u && (s[1] & 0xC0u) == 0x80u &&
        (s[2] & 0xC0u) == 0x80u && (s[3] & 0xC0u) == 0x80u) {
        uint32_t cp = ((uint32_t)(c0 & 0x07u) << 18) |
                      ((uint32_t)(s[1] & 0x3Fu) << 12) |
                      ((uint32_t)(s[2] & 0x3Fu) << 6) |
                      (uint32_t)(s[3] & 0x3Fu);
        *p_io = (const char *)(s + 4);
        return (cp >= 0x10000u && cp <= 0x10FFFFu) ? cp : 0xFFFDu;
    }
    *p_io = (const char *)(s + 1);
    return 0xFFFDu;
}

uint32_t rosie_keymap_codepoint_to_keysym(uint32_t cp) {
    if (cp == 0u || cp > 0x10FFFFu) return 0u;
    if (cp == '\n' || cp == '\r') return 0xFF0Du; /* XK_Return */
    if (cp == '\t')               return 0xFF09u; /* XK_Tab */
    if (cp == 0x08u)              return 0xFF08u; /* XK_BackSpace */
    if (cp == 0x1Bu)              return 0xFF1Bu; /* XK_Escape */
    if (cp >= 0x20u && cp <= 0x7Eu) return cp;    /* Printable Latin-1 ASCII */
    if (cp >= 0xA0u && cp <= 0xFFu) return cp;    /* Direct Latin-1 Supplement */
    return 0x01000000u | cp;                      /* Standard X11 Unicode KeySym */
}

uint32_t rosie_keymap_name_to_keysym(const char *name) {
    if (!name || !*name) return 0u;
    if (name[1] == '\0') {
        unsigned char ch = (unsigned char)name[0];
        if (ch >= 0x20u && ch <= 0x7Eu) return (uint32_t)ch;
    }

    static const struct {
        const char *name;
        uint32_t    ks;
    } k_table[] = {
        { "return",     0xFF0Du }, { "enter",      0xFF0Du },
        { "escape",     0xFF1Bu }, { "esc",        0xFF1Bu },
        { "tab",        0xFF09u }, { "iso_left_tab", 0xFE20u },
        { "backspace",  0xFF08u }, { "bksp",       0xFF08u },
        { "delete",     0xFFFFu }, { "del",        0xFFFFu },
        { "insert",     0xFF63u }, { "space",      0x0020u },
        { "home",       0xFF50u }, { "end",        0xFF57u },
        { "left",       0xFF51u }, { "up",         0xFF52u },
        { "right",      0xFF53u }, { "down",       0xFF54u },
        { "page_up",    0xFF55u }, { "pageup",     0xFF55u }, { "prior", 0xFF55u },
        { "page_down",  0xFF56u }, { "pagedown",   0xFF56u }, { "next",  0xFF56u },
        { "super",      ROSIE_KEYSYM_SUPER_L }, { "super_l", ROSIE_KEYSYM_SUPER_L },
        { "meta",       ROSIE_KEYSYM_SUPER_L }, { "logo",    ROSIE_KEYSYM_SUPER_L },
        { "control_l",  ROSIE_KEYSYM_CONTROL_L }, { "ctrl",  ROSIE_KEYSYM_CONTROL_L },
        { "alt_l",      ROSIE_KEYSYM_ALT_L },     { "alt",   ROSIE_KEYSYM_ALT_L },
        { "shift_l",    ROSIE_KEYSYM_SHIFT_L },   { "shift", ROSIE_KEYSYM_SHIFT_L },
        { "minus",      0x002Du }, { "plus",       0x002Bu }, { "equal", 0x003Du },
        { "slash",      0x002Fu }, { "period",     0x002Eu }, { "comma", 0x002Cu },
        { "f1",  0xFFBEu }, { "f2",  0xFFBFu }, { "f3",  0xFFC0u }, { "f4",  0xFFC1u },
        { "f5",  0xFFC2u }, { "f6",  0xFFC3u }, { "f7",  0xFFC4u }, { "f8",  0xFFC5u },
        { "f9",  0xFFC6u }, { "f10", 0xFFC7u }, { "f11", 0xFFC8u }, { "f12", 0xFFC9u },
    };
    for (size_t i = 0u; i < sizeof(k_table) / sizeof(k_table[0]); i++) {
        if (eq_ci(name, k_table[i].name)) return k_table[i].ks;
    }

    const char *p = name;
    uint32_t cp = rosie_keymap_next_utf8(&p);
    if (cp != 0u && *p == '\0') return rosie_keymap_codepoint_to_keysym(cp);
    return 0u;
}
