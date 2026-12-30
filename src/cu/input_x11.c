/* Universal X11 XTest Input implementation (runtime `dlopen` — zero link dep, zero forks). */
#define _POSIX_C_SOURCE 200809L
#include "cu/input_x11.h"
#include "core/rosie_keymap.h"
#include "core/rosie_platform_parse.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct _XDisplay Display;
typedef unsigned long KeySym;
typedef unsigned char KeyCode;
typedef int Bool;

typedef Display *(*FnXOpenDisplay)(const char *);
typedef int      (*FnXDefaultScreen)(Display *);
typedef int      (*FnXDisplayWidth)(Display *, int);
typedef int      (*FnXDisplayHeight)(Display *, int);
typedef int      (*FnXFlush)(Display *);
typedef KeyCode  (*FnXKeysymToKeycode)(Display *, KeySym);
typedef int      (*FnXTestFakeMotionEvent)(Display *, int, int, int, unsigned long);
typedef int      (*FnXTestFakeButtonEvent)(Display *, unsigned int, Bool, unsigned long);
typedef int      (*FnXTestFakeKeyEvent)(Display *, unsigned int, Bool, unsigned long);

typedef struct {
    pthread_mutex_t        mu;
    bool                   tried;
    bool                   ready;
    void                  *lib_x11;
    void                  *lib_xtst;
    Display               *dpy;
    int                    screen;
    FnXDisplayWidth        pWidth;
    FnXDisplayHeight       pHeight;
    FnXFlush               pFlush;
    FnXKeysymToKeycode     pKeysymToKeycode;
    FnXTestFakeMotionEvent pMotion;
    FnXTestFakeButtonEvent pButton;
    FnXTestFakeKeyEvent    pKey;
    uint32_t               held_btn_mask;
} X11InputState;

static X11InputState g_x11 = { .mu = PTHREAD_MUTEX_INITIALIZER };

static bool x11_ensure_locked(void) {
    if (g_x11.ready && g_x11.dpy) return true;
    if (g_x11.tried) return false;
    g_x11.tried = true;

    const char *disp = getenv("DISPLAY");
    if (!disp || !*disp) return false;

    void *lx11  = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
    void *lxtst = dlopen("libXtst.so.6", RTLD_LAZY | RTLD_LOCAL);
    if (!lx11 || !lxtst) {
        if (lxtst) dlclose(lxtst);
        if (lx11)  dlclose(lx11);
        return false;
    }

    FnXOpenDisplay pOpen = NULL;
    FnXDefaultScreen pDefScr = NULL;
    *(void **)&pOpen                    = dlsym(lx11,  "XOpenDisplay");
    *(void **)&pDefScr                  = dlsym(lx11,  "XDefaultScreen");
    *(void **)&g_x11.pWidth             = dlsym(lx11,  "XDisplayWidth");
    *(void **)&g_x11.pHeight            = dlsym(lx11,  "XDisplayHeight");
    *(void **)&g_x11.pFlush             = dlsym(lx11,  "XFlush");
    *(void **)&g_x11.pKeysymToKeycode   = dlsym(lx11,  "XKeysymToKeycode");
    *(void **)&g_x11.pMotion            = dlsym(lxtst, "XTestFakeMotionEvent");
    *(void **)&g_x11.pButton            = dlsym(lxtst, "XTestFakeButtonEvent");
    *(void **)&g_x11.pKey               = dlsym(lxtst, "XTestFakeKeyEvent");

    if (!pOpen || !pDefScr || !g_x11.pFlush || !g_x11.pMotion || !g_x11.pButton || !g_x11.pKey) {
        dlclose(lxtst);
        dlclose(lx11);
        return false;
    }

    Display *dpy = pOpen(disp);
    if (!dpy) {
        dlclose(lxtst);
        dlclose(lx11);
        return false;
    }

    g_x11.lib_x11  = lx11;
    g_x11.lib_xtst = lxtst;
    g_x11.dpy      = dpy;
    g_x11.screen   = pDefScr(dpy);
    g_x11.ready    = true;
    return true;
}

bool rosie_input_x11_available(void) {
    pthread_mutex_lock(&g_x11.mu);
    bool ok = x11_ensure_locked();
    pthread_mutex_unlock(&g_x11.mu);
    return ok;
}

bool rosie_input_x11_move(int32_t x, int32_t y) {
    pthread_mutex_lock(&g_x11.mu);
    if (!x11_ensure_locked()) { pthread_mutex_unlock(&g_x11.mu); return false; }
    g_x11.pMotion(g_x11.dpy, g_x11.screen, x < 0 ? 0 : x, y < 0 ? 0 : y, 0UL);
    g_x11.pFlush(g_x11.dpy);
    pthread_mutex_unlock(&g_x11.mu);
    return true;
}

bool rosie_input_x11_move_norm(uint16_t x_norm, uint16_t y_norm) {
    pthread_mutex_lock(&g_x11.mu);
    if (!x11_ensure_locked()) { pthread_mutex_unlock(&g_x11.mu); return false; }
    int w = g_x11.pWidth  ? g_x11.pWidth(g_x11.dpy, g_x11.screen)  : 1920;
    int h = g_x11.pHeight ? g_x11.pHeight(g_x11.dpy, g_x11.screen) : 1080;
    if (w <= 0) w = 1920;
    if (h <= 0) h = 1080;
    int px = (int)(((int64_t)(x_norm <= 10000u ? x_norm : 10000u) * (int64_t)(w - 1)) / 10000LL);
    int py = (int)(((int64_t)(y_norm <= 10000u ? y_norm : 10000u) * (int64_t)(h - 1)) / 10000LL);
    g_x11.pMotion(g_x11.dpy, g_x11.screen, px, py, 0UL);
    g_x11.pFlush(g_x11.dpy);
    pthread_mutex_unlock(&g_x11.mu);
    return true;
}

bool rosie_input_x11_button(int32_t x, int32_t y, int button, bool pressed) {
    pthread_mutex_lock(&g_x11.mu);
    if (!x11_ensure_locked()) { pthread_mutex_unlock(&g_x11.mu); return false; }
    if (x >= 0 && y >= 0) {
        g_x11.pMotion(g_x11.dpy, g_x11.screen, x, y, 0UL);
    }
    unsigned int xb = (button == 2) ? 2u : (button == 3 ? 3u : 1u);
    uint32_t bit = 1u << (xb - 1u);
    g_x11.pButton(g_x11.dpy, xb, pressed ? 1 : 0, 0UL);
    g_x11.pFlush(g_x11.dpy);
    if (pressed) g_x11.held_btn_mask |= bit;
    else         g_x11.held_btn_mask &= ~bit;
    pthread_mutex_unlock(&g_x11.mu);
    return true;
}

bool rosie_input_x11_click(int32_t x, int32_t y, int button, bool dbl) {
    pthread_mutex_lock(&g_x11.mu);
    if (!x11_ensure_locked()) { pthread_mutex_unlock(&g_x11.mu); return false; }
    g_x11.pMotion(g_x11.dpy, g_x11.screen, x < 0 ? 0 : x, y < 0 ? 0 : y, 0UL);
    if (button > 0) {
        unsigned int xb = (button == 2) ? 2u : (button == 3 ? 3u : 1u);
        int reps = dbl ? 2 : 1;
        for (int i = 0; i < reps; i++) {
            g_x11.pButton(g_x11.dpy, xb, 1, 0UL);
            g_x11.pButton(g_x11.dpy, xb, 0, 0UL);
        }
    }
    g_x11.pFlush(g_x11.dpy);
    pthread_mutex_unlock(&g_x11.mu);
    return true;
}

bool rosie_input_x11_scroll(int32_t x, int32_t y, int32_t dx, int32_t dy) {
    pthread_mutex_lock(&g_x11.mu);
    if (!x11_ensure_locked()) { pthread_mutex_unlock(&g_x11.mu); return false; }
    g_x11.pMotion(g_x11.dpy, g_x11.screen, x < 0 ? 0 : x, y < 0 ? 0 : y, 0UL);
    if (dy != 0) {
        unsigned int btn = dy > 0 ? 5u : 4u;
        int n = dy > 0 ? dy : -dy;
        if (n > 20) n = 20;
        for (int i = 0; i < n; i++) {
            g_x11.pButton(g_x11.dpy, btn, 1, 0UL);
            g_x11.pButton(g_x11.dpy, btn, 0, 0UL);
        }
    }
    if (dx != 0) {
        unsigned int btn = dx > 0 ? 7u : 6u;
        int n = dx > 0 ? dx : -dx;
        if (n > 20) n = 20;
        for (int i = 0; i < n; i++) {
            g_x11.pButton(g_x11.dpy, btn, 1, 0UL);
            g_x11.pButton(g_x11.dpy, btn, 0, 0UL);
        }
    }
    g_x11.pFlush(g_x11.dpy);
    pthread_mutex_unlock(&g_x11.mu);
    return true;
}

static bool x11_emit_keysym_locked(uint32_t ks, bool pressed) {
    if (!g_x11.pKeysymToKeycode || ks == 0u) return false;
    KeyCode kc = g_x11.pKeysymToKeycode(g_x11.dpy, (KeySym)ks);
    if (kc == 0) return false;
    g_x11.pKey(g_x11.dpy, (unsigned int)kc, pressed ? 1 : 0, 0UL);
    return true;
}

bool rosie_input_x11_key_combo(const char *combo) {
    RosiePlatformKeyCombo kc;
    if (!rosie_platform_parse_key_combo(combo, &kc)) return false;
    pthread_mutex_lock(&g_x11.mu);
    if (!x11_ensure_locked()) { pthread_mutex_unlock(&g_x11.mu); return false; }

    uint32_t mods[4];
    int n_mods = 0;
    if (kc.ctrl)      mods[n_mods++] = ROSIE_KEYSYM_CONTROL_L;
    if (kc.alt)       mods[n_mods++] = ROSIE_KEYSYM_ALT_L;
    if (kc.shift)     mods[n_mods++] = ROSIE_KEYSYM_SHIFT_L;
    if (kc.super_key) mods[n_mods++] = ROSIE_KEYSYM_SUPER_L;

    for (int i = 0; i < n_mods; i++) (void)x11_emit_keysym_locked(mods[i], true);
    if (kc.key[0]) {
        uint32_t ks = rosie_keymap_name_to_keysym(kc.key);
        if (ks != 0u) {
            (void)x11_emit_keysym_locked(ks, true);
            (void)x11_emit_keysym_locked(ks, false);
        }
    }
    for (int i = n_mods - 1; i >= 0; i--) (void)x11_emit_keysym_locked(mods[i], false);
    g_x11.pFlush(g_x11.dpy);
    pthread_mutex_unlock(&g_x11.mu);
    return true;
}

bool rosie_input_x11_type_utf8(const char *text) {
    if (!text || !*text) return true;
    pthread_mutex_lock(&g_x11.mu);
    if (!x11_ensure_locked() || !g_x11.pKeysymToKeycode) {
        pthread_mutex_unlock(&g_x11.mu);
        return false;
    }
    const char *p = text;
    bool all_ok = true;
    while (*p) {
        uint32_t cp = rosie_keymap_next_utf8(&p);
        uint32_t ks = rosie_keymap_codepoint_to_keysym(cp);
        KeyCode kc = ks ? g_x11.pKeysymToKeycode(g_x11.dpy, (KeySym)ks) : 0;
        if (kc == 0) { all_ok = false; break; }
        bool need_shift = (cp >= 'A' && cp <= 'Z');
        if (need_shift) (void)x11_emit_keysym_locked(ROSIE_KEYSYM_SHIFT_L, true);
        g_x11.pKey(g_x11.dpy, (unsigned int)kc, 1, 0UL);
        g_x11.pKey(g_x11.dpy, (unsigned int)kc, 0, 0UL);
        if (need_shift) (void)x11_emit_keysym_locked(ROSIE_KEYSYM_SHIFT_L, false);
    }
    g_x11.pFlush(g_x11.dpy);
    pthread_mutex_unlock(&g_x11.mu);
    return all_ok;
}

void rosie_input_x11_release_all(void) {
    pthread_mutex_lock(&g_x11.mu);
    if (!g_x11.ready || !g_x11.dpy) { pthread_mutex_unlock(&g_x11.mu); return; }
    for (unsigned int b = 1u; b <= 3u; b++) {
        if (g_x11.held_btn_mask & (1u << (b - 1u))) {
            g_x11.pButton(g_x11.dpy, b, 0, 0UL);
        }
    }
    g_x11.held_btn_mask = 0u;
    (void)x11_emit_keysym_locked(ROSIE_KEYSYM_CONTROL_L, false);
    (void)x11_emit_keysym_locked(ROSIE_KEYSYM_ALT_L, false);
    (void)x11_emit_keysym_locked(ROSIE_KEYSYM_SHIFT_L, false);
    (void)x11_emit_keysym_locked(ROSIE_KEYSYM_SUPER_L, false);
    g_x11.pFlush(g_x11.dpy);
    pthread_mutex_unlock(&g_x11.mu);
}
