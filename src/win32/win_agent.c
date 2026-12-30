/* Native Windows 10/11 Agent & Hybrid Workflow Host Adapter Implementation (strict C17). */
#define WIN32_LEAN_AND_MEAN
#include "win_agent.h"
#include "win_capture_dxgi.h"

#include "core/rosie_agent.h"
#include "core/rosie_base.h"
#include "core/rosie_chat_store.h"
#include "core/rosie_cu_bridge.h"
#include "core/rosie_db.h"
#include "core/rosie_embedder.h"
#include "core/rosie_kg_extract.h"
#include "core/rosie_memory.h"
#include "core/rosie_privacy.h"
#include "core/rosie_sqlite_stores.h"
#include "core/rosie_vault_store.h"
#include "core/rosie_workflow_state.h"
#include "win_crop.h"
#include "win_deliver.h"
#include "win_game_guard.h"
#include "win_input.h"
#include "win_uia.h"

#include <ctype.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN_WF_MAX_SLOTS 8

typedef struct {
    bool          active;
    char          slug[64];
    volatile LONG cancel_req;
    HANDLE        thread;
} WinWfSlot;

struct RosieWinAgent {
    HINSTANCE          hinst;
    RosieConfig        cfg;
    RosieRemoteClient *remote_cli;
    RosieCuBridge     *bridge;
    RosieAgent        *agent;
    RosieDb            db;
    bool               db_ready;
    RosieVaultStore    vault_store;
    bool               vault_ready;
    RosieEmbedder      embedder;
    RosieUserMemory    user_mem;
    RosieScreenCaptureBackend screen_cap_be;
    RosieWinDxgiCapture      *dxgi_cap;
    bool                      dxgi_tried;
    char                      target_output[64];
    CRITICAL_SECTION   mu;
    volatile LONG      shutting_down;
    WinWfSlot          active_wfs[WIN_WF_MAX_SLOTS];
};

typedef struct {
    RosieWinAgent *wa;
    int            slot_idx;
} WinWfCtx;

static void copy_cfg_snapshot(RosieWinAgent *wa, RosieConfig *dst) {
    memset(dst, 0, sizeof(*dst));
    EnterCriticalSection(&wa->mu);
    rosie_config_clone(dst, &wa->cfg);
    LeaveCriticalSection(&wa->mu);
}

/* ---------- Win32 Window Enumeration, Focusing & Clipboard Helpers ---------- */

typedef struct {
    const char *qlow;
    HWND        best_hwnd;
    int         best_score;
    RosieStr   *list_out;
    uint32_t    shown;
} WinEnumCtx;

static BOOL CALLBACK enum_windows_cb(HWND hwnd, LPARAM lp) {
    WinEnumCtx *ec = (WinEnumCtx *)lp;
    if (!IsWindowVisible(hwnd) || GetWindowTextLengthW(hwnd) <= 0) return TRUE;
    wchar_t wtitle[192] = L"", wcls[96] = L"";
    GetWindowTextW(hwnd, wtitle, (int)(sizeof(wtitle) / sizeof(wtitle[0])));
    GetClassNameW(hwnd, wcls, (int)(sizeof(wcls) / sizeof(wcls[0])));
    char title[192] = "", cls[96] = "";
    WideCharToMultiByte(CP_UTF8, 0, wtitle, -1, title, (int)sizeof(title), NULL, NULL);
    WideCharToMultiByte(CP_UTF8, 0, wcls,   -1, cls,   (int)sizeof(cls),   NULL, NULL);
    if (!title[0] || rosie_str_ieq(cls, "RosieWinHudClass")) return TRUE;

    if (ec->list_out) {
        if (ec->shown < 16u) {
            rosie_str_append_fmt(ec->list_out, "  - [%s] %.68s\n", cls, title);
            ec->shown++;
        }
        return TRUE;
    }

    char *cl = rosie_utf8_tolower(cls);
    char *tl = rosie_utf8_tolower(title);
    int sc = 0;
    if (ec->qlow && cl && rosie_str_eq(cl, ec->qlow)) sc = 100;
    else if (ec->qlow && cl && strstr(cl, ec->qlow))  sc = 80;
    else if (ec->qlow && tl && strstr(tl, ec->qlow))  sc = 60;
    else if (ec->qlow && cl && *cl && strstr(ec->qlow, cl)) sc = 45;
    free(cl);
    free(tl);

    if (sc > ec->best_score) {
        ec->best_score = sc;
        ec->best_hwnd  = hwnd;
    }
    return TRUE;
}

static bool win_list_windows(void *ctx, char *out, size_t cap) {
    (void)ctx;
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    RosieStr s;
    rosie_str_init(&s, 512u);
    WinEnumCtx ec = { .list_out = &s };
    EnumWindows(enum_windows_cb, (LPARAM)&ec);
    rosie_strlcpy(out, s.data ? s.data : "", cap);
    rosie_str_clear(&s);
    return ec.shown > 0u;
}

static bool win_focus_window_query(const char *query) {
    if (!query || !*query) return false;
    char *qlow = rosie_utf8_tolower(query);
    WinEnumCtx ec = { .qlow = qlow };
    EnumWindows(enum_windows_cb, (LPARAM)&ec);
    free(qlow);
    if (!ec.best_hwnd) return false;
    if (IsIconic(ec.best_hwnd)) ShowWindow(ec.best_hwnd, SW_RESTORE);
    SetForegroundWindow(ec.best_hwnd);
    return true;
}

static bool win_is_safe_http_url(const char *url) {
    if (!url || !*url) return false;
    if (!(rosie_str_starts_with_ci(url, "https://") || rosie_str_starts_with_ci(url, "http://"))) {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)url; *p; p++) {
        if (*p <= 0x20u || *p == 0x7fu || *p == '\\' || *p == '"' || *p == '<' || *p == '>') {
            return false;
        }
    }
    return true;
}

static bool win_is_safe_app_target(const char *target) {
    if (!target || !*target) return false;
    /* Block UNC SMB paths (`\\host\share` / `//host/share`) that leak NTLM hashes or execute remote binaries. */
    if ((target[0] == '\\' && target[1] == '\\') || (target[0] == '/' && target[1] == '/')) {
        return false;
    }
    /* Block control chars, shell metacharacters, and directory traversal. */
    if (strstr(target, "..") != NULL) return false;
    for (const unsigned char *p = (const unsigned char *)target; *p; p++) {
        if (*p < 0x20u || *p == 0x7fu || *p == '"' || *p == '|' || *p == '&' || *p == ';' ||
            *p == '>' || *p == '<' || *p == '^' || *p == '%' || *p == '`') {
            return false;
        }
    }
    /* If a colon is present, ONLY allow a local drive letter (`C:\...` or `C:/...`), NEVER arbitrary URI schemes
     * such as `file:`, `ms-msdt:`, `search-ms:`, `javascript:`, `smb:`, etc. */
    const char *colon = strchr(target, ':');
    if (colon) {
        if (colon != target + 1 || !isalpha((unsigned char)target[0]) ||
            (target[2] != '\\' && target[2] != '/')) {
            return false;
        }
        /* Reject second colon (NTFS Alternate Data Streams `file.exe:ads`). */
        if (strchr(colon + 1, ':') != NULL) return false;
    }
    /* Block dangerous script/installer extensions on ShellExecuteW. */
    static const char *const kBlockedExts[] = {
        ".bat", ".cmd", ".vbs", ".vbe", ".js", ".jse", ".wsf", ".wsh",
        ".ps1", ".hta", ".scr", ".pif", ".cpl", ".reg", ".msi", ".lnk", ".url", ".inf"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(kBlockedExts); i++) {
        if (rosie_str_ends_with_ci(target, kBlockedExts[i])) return false;
    }
    /* When an explicit path with directory separators is given, require an `.exe` target. */
    if (strchr(target, '\\') || strchr(target, '/')) {
        if (!rosie_str_ends_with_ci(target, ".exe")) return false;
    }
    return true;
}

static bool win_shell_launch_raw(const char *target) {
    if (!target || !*target) return false;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, target, -1, NULL, 0);
    if (wlen <= 1) return false;
    wchar_t *wtarget = (wchar_t *)malloc((size_t)wlen * sizeof(wchar_t));
    if (!wtarget) return false;
    MultiByteToWideChar(CP_UTF8, 0, target, -1, wtarget, wlen);
    HINSTANCE res = ShellExecuteW(NULL, L"open", wtarget, NULL, NULL, SW_SHOWNORMAL);
    free(wtarget);
    return ((INT_PTR)res > 32);
}

static bool win_shell_launch_url(const char *url) {
    if (!win_is_safe_http_url(url)) return false;
    return win_shell_launch_raw(url);
}

static bool win_shell_launch_app(const char *app) {
    if (!win_is_safe_app_target(app)) return false;
    return win_shell_launch_raw(app);
}

static bool win_read_clipboard_utf8(char *out, size_t cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    if (!OpenClipboard(NULL)) return false;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    bool ok = false;
    if (h) {
        const wchar_t *w = (const wchar_t *)GlobalLock(h);
        if (w) {
            int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL);
            ok = (n > 1);
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return ok;
}

/* ---------- Portable `RosieWorkflowHost` Implementation for Windows 10/11 ---------- */

static RosieWinAgent *wf_wa(void *ctx) {
    WinWfCtx *wc = (WinWfCtx *)ctx;
    return wc ? wc->wa : NULL;
}

static bool win_wf_is_user_busy(void *ctx) {
    RosieWinAgent *wa = wf_wa(ctx);
    if (!wa) return false;
    RosieConfig snap;
    copy_cfg_snapshot(wa, &snap);
    RosieGameGuardStatus gs = rosie_win_game_guard_check(&snap);
    rosie_config_clear(&snap);
    return gs.active;
}

static bool win_wf_is_cancelled(void *ctx) {
    WinWfCtx *wc = (WinWfCtx *)ctx;
    if (!wc || !wc->wa || wc->slot_idx < 0 || wc->slot_idx >= WIN_WF_MAX_SLOTS) return false;
    return InterlockedCompareExchange(&wc->wa->active_wfs[wc->slot_idx].cancel_req, 0, 0) != 0;
}

static bool win_wf_bg_tab(void *ctx, const char *url, bool reuse, int32_t *tid, int ms) {
    RosieWinAgent *wa = wf_wa(ctx);
    return wa && wa->bridge && rosie_cu_bridge_connected(wa->bridge) &&
           rosie_cu_bridge_bg_tab(wa->bridge, url, reuse, tid, ms);
}

static bool win_wf_close_tab(void *ctx, int32_t tid, int ms) {
    RosieWinAgent *wa = wf_wa(ctx);
    return wa && wa->bridge && rosie_cu_bridge_close_tab_id(wa->bridge, tid, ms);
}

static bool win_wf_br_click(void *ctx, int32_t tid, const RosieSemanticAnchor *a, int ms) {
    RosieWinAgent *wa = wf_wa(ctx);
    return wa && wa->bridge && rosie_cu_bridge_anchor_click(wa->bridge, tid, a, ms);
}

static bool win_wf_br_type(void *ctx, int32_t tid, const RosieSemanticAnchor *a,
                           const char *txt, bool sub, int ms) {
    RosieWinAgent *wa = wf_wa(ctx);
    return wa && wa->bridge && rosie_cu_bridge_anchor_type(wa->bridge, tid, a, txt, sub, ms);
}

static bool win_wf_br_key(void *ctx, int32_t tid, const RosieSemanticAnchor *aopt,
                          const char *key, int ms) {
    RosieWinAgent *wa = wf_wa(ctx);
    return wa && wa->bridge && rosie_cu_bridge_anchor_key(wa->bridge, tid, aopt, key, ms);
}

static bool win_wf_br_scroll(void *ctx, int32_t tid, int32_t dy, int ms) {
    RosieWinAgent *wa = wf_wa(ctx);
    return wa && wa->bridge && rosie_cu_bridge_scroll_tab(wa->bridge, tid, dy, ms);
}

static bool win_wf_br_navigate(void *ctx, int32_t tid, const char *url, int ms) {
    RosieWinAgent *wa = wf_wa(ctx);
    return wa && wa->bridge && rosie_cu_bridge_navigate_tab(wa->bridge, tid, url, ms);
}

static bool win_wf_br_extract(void *ctx, int32_t tid, const RosieSemanticAnchor *aopt,
                              char *out, size_t cap, int ms) {
    RosieWinAgent *wa = wf_wa(ctx);
    return wa && wa->bridge && rosie_cu_bridge_anchor_extract(wa->bridge, tid, aopt, out, cap, ms);
}

static bool win_wf_br_wait_calm(void *ctx, int32_t tid, const char *needle, int q_ms, int t_ms) {
    RosieWinAgent *wa = wf_wa(ctx);
    return wa && wa->bridge && rosie_cu_bridge_wait_calm(wa->bridge, tid, needle, q_ms, t_ms);
}

static bool win_wf_focus_or_open(void *ctx, const char *app_id, const char *cmd_opt) {
    (void)ctx;
    if (app_id && *app_id && win_focus_window_query(app_id)) {
        Sleep(160);
        return true;
    }
    if (cmd_opt && *cmd_opt && win_shell_launch_app(cmd_opt)) {
        Sleep(800);
        return true;
    }
    return false;
}

static void win_virtual_origin(int32_t *vx, int32_t *vy) {
    int x = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    if (GetSystemMetrics(SM_CXVIRTUALSCREEN) <= 0 || GetSystemMetrics(SM_CYVIRTUALSCREEN) <= 0) {
        x = 0; y = 0;
    }
    if (vx) *vx = (int32_t)x;
    if (vy) *vy = (int32_t)y;
}

/* Window rect returned in capture-image space (virtual desktop origin = 0,0) to match capture_rgb. */
static bool win_wf_get_window_rect(void *ctx, const char *app_id_opt, RosieCuRect *rect_out) {
    (void)ctx; (void)app_id_opt;
    if (!rect_out) return false;
    memset(rect_out, 0, sizeof(*rect_out));
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    RECT wr;
    if (!GetWindowRect(fg, &wr) || wr.right <= wr.left || wr.bottom <= wr.top) return false;
    int32_t vx = 0, vy = 0;
    win_virtual_origin(&vx, &vy);
    rect_out->x = (int32_t)wr.left - vx;
    rect_out->y = (int32_t)wr.top - vy;
    rect_out->w = (int32_t)(wr.right - wr.left);
    rect_out->h = (int32_t)(wr.bottom - wr.top);
    return true;
}

static bool win_wf_capture_rgb(void *ctx, uint8_t **rgb_out, int32_t *w_out, int32_t *h_out) {
    (void)ctx;
    if (rosie_win_is_sensitive_foreground(NULL, 0)) return false;
    return rosie_win_capture_screen_rgb(rgb_out, w_out, h_out);
}

static bool win_wf_native_click(void *ctx, int32_t x, int32_t y) {
    (void)ctx;
    const RosieCuInputBackend *in = rosie_win_input_backend();
    int32_t vx = 0, vy = 0;
    win_virtual_origin(&vx, &vy);
    return in && in->click && in->click(x + vx, y + vy, 1, false);
}

static bool win_wf_native_type(void *ctx, const char *text, bool submit) {
    (void)ctx;
    const RosieCuInputBackend *in = rosie_win_input_backend();
    if (!in || !in->type_utf8 || !in->type_utf8(text ? text : "")) return false;
    if (submit && in->key_combo) {
        Sleep(50);
        (void)in->key_combo("Return");
    }
    return true;
}

static bool win_wf_native_key(void *ctx, const char *combo) {
    (void)ctx;
    const RosieCuInputBackend *in = rosie_win_input_backend();
    return in && in->key_combo && in->key_combo(combo);
}

static bool win_wf_native_scroll(void *ctx, int32_t dy) {
    (void)ctx;
    const RosieCuInputBackend *in = rosie_win_input_backend();
    POINT pt;
    GetCursorPos(&pt);
    return in && in->scroll && in->scroll((int32_t)pt.x, (int32_t)pt.y, 0, dy);
}

static void win_wf_sleep_ms(void *ctx, uint32_t ms) {
    (void)ctx;
    rosie_sleep_ms(ms);
}

static bool win_wf_think_local(void *ctx, const char *prompt, char *out, size_t cap) {
    RosieWinAgent *wa = wf_wa(ctx);
    if (!wa || !prompt || !out || cap == 0u) return false;
    EnterCriticalSection(&wa->mu);
    RosieRemoteClient *rcli = wa->remote_cli;
    LeaveCriticalSection(&wa->mu);
    if (rcli && (rosie_remote_get_caps(rcli) & VWP_CAP_LLM)) {
        static const char *const k_sys =
            "You are a bounded step inside a deterministic Rosie workflow. Answer concisely in plain text.";
        return rosie_remote_llm_request(rcli, k_sys, prompt, NULL, 0u, 320u, out, cap, 30000);
    }
    return false;
}

static bool win_wf_diagnose_stuck(void *ctx, bool is_browser, int32_t tab_id,
                                  const char *sys_prompt, const char *user_prompt,
                                  char *raw_json_out, size_t raw_cap) {
    RosieWinAgent *wa = wf_wa(ctx);
    if (!wa || !sys_prompt || !user_prompt || !raw_json_out || raw_cap == 0u) return false;
    EnterCriticalSection(&wa->mu);
    RosieRemoteClient *rcli = wa->remote_cli;
    LeaveCriticalSection(&wa->mu);
    if (!rcli || !(rosie_remote_get_caps(rcli) & VWP_CAP_LLM)) return false;

    RosieStr enriched;
    rosie_str_init(&enriched, 2048u);
    rosie_str_append(&enriched, user_prompt);
    if (is_browser && wa->bridge && rosie_cu_bridge_connected(wa->bridge)) {
        char page_txt[600] = "";
        if (rosie_cu_bridge_anchor_extract(wa->bridge, tab_id, NULL, page_txt, sizeof(page_txt), 1500) &&
            page_txt[0]) {
            rosie_str_append_fmt(&enriched, "\nVISIBLE_TEXT:\n%.550s\n", page_txt);
        }
    }
    bool ok = rosie_remote_llm_request(rcli, sys_prompt, enriched.data ? enriched.data : user_prompt,
                                       NULL, 0u, 260u, raw_json_out, raw_cap, 30000);
    rosie_str_clear(&enriched);
    return ok;
}

static bool win_wf_confirm_gate(void *ctx, const char *prompt) {
    (void)ctx;
    const char *p = (prompt && *prompt) ? prompt : "Approve Rosie workflow step?";
    int wlen = MultiByteToWideChar(CP_UTF8, 0, p, -1, NULL, 0);
    wchar_t *wp = (wlen > 0) ? (wchar_t *)malloc((size_t)wlen * sizeof(wchar_t)) : NULL;
    if (wp) MultiByteToWideChar(CP_UTF8, 0, p, -1, wp, wlen);
    int res = MessageBoxW(NULL, wp ? wp : L"Approve Rosie workflow step?",
                          L"Rosie Workflow Approval",
                          MB_YESNO | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND);
    free(wp);
    return res == IDYES;
}

/* ---------- Portable `RosieAgentHost` Bridge Callbacks for Windows 10/11 ---------- */

static bool win_ag_focus_window(void *ctx, const char *q) { (void)ctx; return win_focus_window_query(q); }
static bool win_ag_open_app(void *ctx, const char *cmd)   { (void)ctx; return win_shell_launch_app(cmd); }
static bool win_ag_open_url(void *ctx, const char *url) {
    RosieWinAgent *wa = (RosieWinAgent *)ctx;
    if (!win_is_safe_http_url(url)) return false;
    if (wa && wa->bridge && rosie_cu_bridge_connected(wa->bridge) &&
        rosie_cu_bridge_new_tab(wa->bridge, url, 1500)) {
        return true;
    }
    return win_shell_launch_url(url);
}
static bool win_ag_read_clip(void *ctx, char *out, size_t cap) {
    (void)ctx;
    if (rosie_win_is_sensitive_foreground(NULL, 0)) {
        if (out && cap > 0u) out[0] = '\0';
        return false;
    }
    return win_read_clipboard_utf8(out, cap);
}
static bool win_ag_capture_scene(void *ctx, RosieSceneGraph *sc, uint32_t *changed) {
    RosieWinAgent *wa = (RosieWinAgent *)ctx;
    if (!wa || !sc) return false;
    if (changed) *changed = 0u;
    if (rosie_win_is_sensitive_foreground(NULL, 0)) {
        sc->app_id[0] = '\0';
        sc->title[0]  = '\0';
        return false;
    }
    HWND fg = GetForegroundWindow();
    if (fg) {
        wchar_t wt[192] = L"", wc[96] = L"";
        GetWindowTextW(fg, wt, (int)(sizeof(wt) / sizeof(wt[0])));
        GetClassNameW(fg, wc, (int)(sizeof(wc) / sizeof(wc[0])));
        WideCharToMultiByte(CP_UTF8, 0, wc, -1, sc->app_id, (int)sizeof(sc->app_id), NULL, NULL);
        WideCharToMultiByte(CP_UTF8, 0, wt, -1, sc->title,  (int)sizeof(sc->title),  NULL, NULL);
        if (rosie_privacy_is_sensitive_window(sc->app_id, sc->title, NULL, 0)) {
            sc->app_id[0] = '\0';
            sc->title[0]  = '\0';
            return false;
        }
    }
    const RosieCuA11yBackend *uia = rosie_win_uia_backend();
    if (uia && uia->snapshot_focused) (void)uia->snapshot_focused(sc, 96u);
    if (wa->bridge && rosie_cu_bridge_connected(wa->bridge)) {
        (void)rosie_cu_bridge_observe(wa->bridge, sc, 1000);
    }
    return true;
}
static bool win_ag_a11y_invoke(void *ctx, const char *label, RosieCuRect rect_hint) {
    (void)ctx;
    const RosieCuA11yBackend *uia = rosie_win_uia_backend();
    return uia && uia->invoke_action && uia->invoke_action(label, rect_hint);
}
static bool win_ag_a11y_set_text(void *ctx, const char *label, RosieCuRect rect_hint, const char *text) {
    (void)ctx;
    const RosieCuA11yBackend *uia = rosie_win_uia_backend();
    return uia && uia->set_text && uia->set_text(label, rect_hint, text);
}
static bool win_ag_bridge_avail(void *ctx) {
    RosieWinAgent *wa = (RosieWinAgent *)ctx;
    return wa && wa->bridge && rosie_cu_bridge_connected(wa->bridge);
}
static bool win_ag_bridge_click(void *ctx, uint32_t id, const char *lbl) {
    RosieWinAgent *wa = (RosieWinAgent *)ctx;
    return wa && wa->bridge && rosie_cu_bridge_click(wa->bridge, id, lbl, 1500);
}
static bool win_ag_bridge_type(void *ctx, uint32_t id, const char *txt, bool sub) {
    RosieWinAgent *wa = (RosieWinAgent *)ctx;
    return wa && wa->bridge && rosie_cu_bridge_type(wa->bridge, id, txt, sub, 2000);
}
static bool win_ag_bridge_scroll(void *ctx, int32_t dy) {
    RosieWinAgent *wa = (RosieWinAgent *)ctx;
    return wa && wa->bridge && rosie_cu_bridge_scroll(wa->bridge, dy, 1200);
}
static bool win_ag_bridge_nav(void *ctx, const char *url) {
    RosieWinAgent *wa = (RosieWinAgent *)ctx;
    return wa && wa->bridge && rosie_cu_bridge_navigate(wa->bridge, url, 4000);
}
static bool win_ag_bridge_read(void *ctx, char *out, size_t cap) {
    RosieWinAgent *wa = (RosieWinAgent *)ctx;
    if (rosie_win_is_sensitive_foreground(NULL, 0)) {
        if (out && cap > 0u) out[0] = '\0';
        return false;
    }
    return wa && wa->bridge && rosie_cu_bridge_read_text(wa->bridge, out, cap, 1500);
}
static bool win_ag_bridge_back(void *ctx) {
    RosieWinAgent *wa = (RosieWinAgent *)ctx;
    return wa && wa->bridge && rosie_cu_bridge_back(wa->bridge, 1500);
}
static bool win_ag_bridge_wait(void *ctx, const char *needle, int ms) {
    RosieWinAgent *wa = (RosieWinAgent *)ctx;
    return wa && wa->bridge && rosie_cu_bridge_wait_text(wa->bridge, needle, ms);
}
static bool win_ag_decide(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    RosieWinAgent *wa = (RosieWinAgent *)ctx;
    if (!wa) return false;
    EnterCriticalSection(&wa->mu);
    RosieRemoteClient *rcli = wa->remote_cli;
    LeaveCriticalSection(&wa->mu);
    if (rcli && (rosie_remote_get_caps(rcli) & VWP_CAP_LLM)) {
        return rosie_remote_llm_request(rcli, sys, usr, NULL, 0u, 380u, out, cap, 30000);
    }
    return false;
}

/* ---------- Workflow Active-Slot Lock & Async Runner ---------- */

static int win_wf_acquire_slot(RosieWinAgent *wa, const char *slug) {
    if (!wa || !slug || !*slug) return -1;
    if (InterlockedCompareExchange(&wa->shutting_down, 0, 0) != 0) return -1;
    EnterCriticalSection(&wa->mu);
    if (InterlockedCompareExchange(&wa->shutting_down, 0, 0) != 0) {
        LeaveCriticalSection(&wa->mu);
        return -1;
    }
    HANDLE stale_handles[WIN_WF_MAX_SLOTS];
    int n_stale = 0;
    int free_idx = -1;
    for (int i = 0; i < WIN_WF_MAX_SLOTS; i++) {
        if (wa->active_wfs[i].active) {
            if (rosie_str_ieq(wa->active_wfs[i].slug, slug)) {
                LeaveCriticalSection(&wa->mu);
                return -2;
            }
        } else {
            /* Reap any completed thread handle from a prior run in this slot. */
            if (wa->active_wfs[i].thread &&
                WaitForSingleObject(wa->active_wfs[i].thread, 0) == WAIT_OBJECT_0) {
                stale_handles[n_stale++] = wa->active_wfs[i].thread;
                wa->active_wfs[i].thread = NULL;
            }
            if (free_idx < 0 && wa->active_wfs[i].thread == NULL) {
                free_idx = i;
            }
        }
    }
    if (free_idx >= 0) {
        wa->active_wfs[free_idx].active = true;
        rosie_strlcpy(wa->active_wfs[free_idx].slug, slug, sizeof(wa->active_wfs[free_idx].slug));
        InterlockedExchange(&wa->active_wfs[free_idx].cancel_req, 0);
    }
    LeaveCriticalSection(&wa->mu);
    for (int i = 0; i < n_stale; i++) CloseHandle(stale_handles[i]);
    return free_idx;
}

static void win_wf_release_slot(RosieWinAgent *wa, int slot_idx) {
    if (!wa || slot_idx < 0 || slot_idx >= WIN_WF_MAX_SLOTS) return;
    EnterCriticalSection(&wa->mu);
    wa->active_wfs[slot_idx].active = false;
    wa->active_wfs[slot_idx].slug[0] = '\0';
    InterlockedExchange(&wa->active_wfs[slot_idx].cancel_req, 0);
    LeaveCriticalSection(&wa->mu);
}

static void write_win_wf_report(const RosieWorkflow *wf, const RosieWorkflowRunReport *rep) {
    char *rt = rosie_user_runtime_dir();
    if (!rt) return;
    char *rdir = rosie_fs_join(rt, "Rosie");
    free(rt);
    if (!rdir) return;
    (void)rosie_fs_mkdir_p(rdir);
    char *jpath = rosie_fs_join(rdir, "workflow_status.json");
    free(rdir);
    if (!jpath) return;

    RosieStr js;
    rosie_str_init(&js, 512u);
    rosie_str_append(&js, "{\"workflow\":\"");
    rosie_json_append_escaped(&js, wf->name);
    rosie_str_append(&js, "\",\"slug\":\"");
    rosie_json_append_escaped(&js, wf->slug);
    rosie_str_append_fmt(&js, "\",\"status\":\"%s\",\"steps_executed\":%u,\"steps_total\":%u,"
                         "\"resumed_from_step\":%u,\"retries_used\":%u,\"tabs_closed\":%u,"
                         "\"dedupe_skipped\":%s,\"total_ms\":%u,\"summary\":\"",
                         rosie_workflow_status_name(rep->status),
                         rep->steps_executed, wf->n_steps, rep->resumed_from_step,
                         rep->retries_used, rep->tabs_closed,
                         rep->dedupe_skipped ? "true" : "false", rep->total_ms);
    rosie_json_append_escaped(&js, rep->summary);
    rosie_str_append(&js, "\"}\n");
    (void)rosie_fs_write_atomic(jpath, js.data ? js.data : "{}", js.len);
    rosie_str_clear(&js);
    free(jpath);
}

typedef struct {
    RosieWinAgent *wa;
    RosieWorkflow  wf;
    int            slot_idx;
    bool           dry_run;
    bool           triggered_by_schedule;
    bool           resume_from_checkpoint;
} WinWfJob;

static DWORD WINAPI win_wf_thread(LPVOID lp) {
    WinWfJob *job = (WinWfJob *)lp;
    if (!job || !job->wa) { free(job); return 0; }

    static const RosieWorkflowHost k_win_wf_host = {
        .name                = "win32-workflow-host",
        .is_user_busy        = win_wf_is_user_busy,
        .is_cancelled        = win_wf_is_cancelled,
        .bg_tab              = win_wf_bg_tab,
        .browser_close_tab   = win_wf_close_tab,
        .browser_click       = win_wf_br_click,
        .browser_type        = win_wf_br_type,
        .browser_key         = win_wf_br_key,
        .browser_scroll      = win_wf_br_scroll,
        .browser_navigate    = win_wf_br_navigate,
        .browser_extract     = win_wf_br_extract,
        .browser_wait_calm   = win_wf_br_wait_calm,
        .focus_or_open_app   = win_wf_focus_or_open,
        .get_window_rect     = win_wf_get_window_rect,
        .capture_rgb         = win_wf_capture_rgb,
        .native_click        = win_wf_native_click,
        .native_type         = win_wf_native_type,
        .native_key          = win_wf_native_key,
        .native_scroll       = win_wf_native_scroll,
        .sleep_ms            = win_wf_sleep_ms,
        .think_local         = win_wf_think_local,
        .diagnose_stuck_step = win_wf_diagnose_stuck,
        .confirm_gate        = win_wf_confirm_gate,
    };

    WinWfCtx wctx = { .wa = job->wa, .slot_idx = job->slot_idx };
    RosieWorkflowRunOpts opts = {
        .triggered_by_schedule  = job->triggered_by_schedule,
        .dry_run                = job->dry_run,
        .persist_healed         = true,
        .resume_from_checkpoint = job->resume_from_checkpoint,
    };
    RosieWorkflowRunReport *rep = (RosieWorkflowRunReport *)calloc(1u, sizeof(RosieWorkflowRunReport));
    if (rep) {
        (void)rosie_workflow_run(&job->wf, &k_win_wf_host, &wctx, &opts, NULL, rep);
        write_win_wf_report(&job->wf, rep);
        free(rep);
    }
    win_wf_release_slot(job->wa, job->slot_idx);
    free(job);
    return 0;
}

static bool spawn_win_wf(RosieWinAgent *wa, const char *name_or_slug,
                         bool dry_run, bool triggered_by_schedule,
                         bool resume_from_checkpoint) {
    if (!wa || !name_or_slug || !*name_or_slug) return false;
    char *wdir = rosie_workflow_default_dir();
    if (!wdir) return false;
    RosieWorkflowStore *store = (RosieWorkflowStore *)calloc(1u, sizeof(RosieWorkflowStore));
    if (!store) { free(wdir); return false; }
    (void)rosie_workflow_load_dir(store, wdir);
    free(wdir);
    const RosieWorkflow *found = rosie_workflow_find(store, name_or_slug);
    if (!found) { free(store); return false; }

    int slot = win_wf_acquire_slot(wa, found->slug);
    if (slot < 0) { free(store); return false; }

    WinWfJob *job = (WinWfJob *)calloc(1u, sizeof(WinWfJob));
    if (!job) { win_wf_release_slot(wa, slot); free(store); return false; }
    job->wa = wa;
    job->wf = *found;
    job->slot_idx = slot;
    job->dry_run = dry_run;
    job->triggered_by_schedule = triggered_by_schedule;
    job->resume_from_checkpoint = resume_from_checkpoint;
    free(store);

    HANDLE th = CreateThread(NULL, 0, win_wf_thread, job, CREATE_SUSPENDED, NULL);
    if (!th) {
        win_wf_release_slot(wa, slot);
        free(job);
        return false;
    }
    EnterCriticalSection(&wa->mu);
    wa->active_wfs[slot].thread = th;
    LeaveCriticalSection(&wa->mu);
    ResumeThread(th);
    return true;
}

/* ---------- Public Lifecycle & Workflow Controls ---------- */

RosieWinAgent *rosie_win_agent_new(HINSTANCE hinst, const RosieConfig *cfg) {
    RosieWinAgent *wa = (RosieWinAgent *)calloc(1u, sizeof(RosieWinAgent));
    if (!wa) return NULL;
    wa->hinst = hinst;
    if (cfg) rosie_config_clone(&wa->cfg, cfg);
    InitializeCriticalSection(&wa->mu);

    char *data_dir = rosie_user_data_dir();
    if (data_dir) {
        char *rdir  = rosie_fs_join(data_dir, "rosie");
        char *mpath = rosie_fs_join3(data_dir, "rosie", "memory.jsonl");
        char *dbp   = rosie_db_default_path(rdir);
        if (dbp && rosie_db_open(&wa->db, dbp)) {
            wa->db_ready = true;
            rosie_db_set_shared(&wa->db);
            RosieAuthzCtx owner_az;
            rosie_authz_ctx_init(&owner_az, "You", ROSIE_ROLE_OWNER, rdir ? rdir : data_dir);
            char *spath = rosie_spk_vault_default_path();
            char *mvdir = rosie_meeting_vault_dir(&wa->cfg);
            char *wfdir = rosie_wf_state_default_dir();
            char *hpath = rosie_fs_join(rdir ? rdir : data_dir, "history.jsonl");
            (void)rosie_db_migrate_legacy_all(&wa->db, &owner_az, rdir, mvdir, spath, hpath, mpath, wfdir);
            free(spath);
            free(mvdir);
            free(wfdir);
            free(hpath);

            rosie_embedder_spectral_init(&wa->embedder);
            if (rdir && rosie_vault_store_open_shared(&wa->vault_store, rdir, &wa->db)) {
                uint8_t vkey[ROSIE_AES256_KEY_BYTES];
                memset(vkey, 0, sizeof(vkey));
                if (rosie_chat_store_load_or_create_key(rdir, vkey) == 0) {
                    rosie_vault_store_set_enc_key(&wa->vault_store, vkey);
                }
                rosie_secure_zero(vkey, sizeof(vkey));
                rosie_vault_store_set_encrypt_default(&wa->vault_store, wa->cfg.vault_encrypt_default);
                rosie_vault_store_set_embedder(&wa->vault_store, &wa->embedder);
                rosie_vault_store_set_context_summarizer(&wa->vault_store,
                                                         rosie_vault_default_context_prefix, NULL);
                wa->vault_ready = true;
                (void)rosie_vault_reconcile(&wa->vault_store, &owner_az, NULL);
                (void)rosie_vault_drain_jobs(&wa->vault_store, &owner_az, 16u);
            }
        }
        free(dbp);
        free(rdir);
        free(data_dir);
        if (mpath) {
            rosie_usermem_init(&wa->user_mem, mpath);
            (void)rosie_usermem_load(&wa->user_mem);
            free(mpath);
        }
    }

    if (!cfg || cfg->agent_bridge_enabled) {
        uint16_t port = (cfg && cfg->agent_bridge_port > 0 && cfg->agent_bridge_port <= 65535)
                        ? (uint16_t)cfg->agent_bridge_port : ROSIE_CU_BRIDGE_DEFAULT_PORT;
        wa->bridge = rosie_cu_bridge_start(port);
    }

    RosieAgentHost host = {
        .name             = "win32-uia-sendinput-bridge",
        .list_windows     = win_list_windows,
        .focus_window     = win_ag_focus_window,
        .open_app         = win_ag_open_app,
        .open_url         = win_ag_open_url,
        .read_clipboard   = win_ag_read_clip,
        .capture_scene    = win_ag_capture_scene,
        .input            = rosie_win_input_backend(),
        .decide_next      = win_ag_decide,
        .bridge_available = win_ag_bridge_avail,
        .bridge_click     = win_ag_bridge_click,
        .bridge_type      = win_ag_bridge_type,
        .bridge_scroll    = win_ag_bridge_scroll,
        .bridge_navigate  = win_ag_bridge_nav,
        .bridge_read      = win_ag_bridge_read,
        .bridge_back      = win_ag_bridge_back,
        .bridge_wait_text = win_ag_bridge_wait,
        .a11y_invoke      = win_ag_a11y_invoke,
        .a11y_set_text    = win_ag_a11y_set_text,
        .user_memory      = &wa->user_mem,
    };
    wa->agent = rosie_agent_new(&host, wa);
    return wa;
}

void rosie_win_agent_free(RosieWinAgent *wa) {
    if (!wa) return;
    InterlockedExchange(&wa->shutting_down, 1);
    (void)rosie_win_agent_stop_workflow(wa, NULL);

    HANDLE handles[WIN_WF_MAX_SLOTS];
    DWORD nh = 0u;
    EnterCriticalSection(&wa->mu);
    for (int i = 0; i < WIN_WF_MAX_SLOTS; i++) {
        if (wa->active_wfs[i].thread) {
            handles[nh++] = wa->active_wfs[i].thread;
            wa->active_wfs[i].thread = NULL;
        }
    }
    LeaveCriticalSection(&wa->mu);

    if (nh > 0u) {
        WaitForMultipleObjects(nh, handles, TRUE, INFINITE);
        for (DWORD i = 0u; i < nh; i++) CloseHandle(handles[i]);
    }

    if (wa->agent)  { rosie_agent_free(wa->agent); wa->agent = NULL; }
    if (wa->bridge) { rosie_cu_bridge_stop(wa->bridge); wa->bridge = NULL; }
    if (wa->vault_ready) {
        rosie_vault_store_close(&wa->vault_store);
        wa->vault_ready = false;
    }
    if (wa->db_ready) {
        rosie_db_set_shared(NULL);
        rosie_db_close(&wa->db);
        wa->db_ready = false;
    }
    rosie_config_clear(&wa->cfg);
    if (wa->dxgi_cap) {
        rosie_win_dxgi_capture_destroy(wa->dxgi_cap);
        wa->dxgi_cap = NULL;
    }
    DeleteCriticalSection(&wa->mu);
    free(wa);
}

void rosie_win_agent_update_config(RosieWinAgent *wa, const RosieConfig *cfg) {
    if (!wa || !cfg) return;
    RosieConfig next;
    memset(&next, 0, sizeof(next));
    rosie_config_clone(&next, cfg);
    EnterCriticalSection(&wa->mu);
    RosieConfig old = wa->cfg;
    wa->cfg = next;
    LeaveCriticalSection(&wa->mu);
    rosie_config_clear(&old);
}

void rosie_win_agent_set_remote(RosieWinAgent *wa, RosieRemoteClient *remote_cli) {
    if (!wa) return;
    EnterCriticalSection(&wa->mu);
    wa->remote_cli = remote_cli;
    LeaveCriticalSection(&wa->mu);
}

bool rosie_win_agent_run_workflow(RosieWinAgent *wa, const char *name_or_slug,
                                  bool dry_run, bool triggered_by_schedule) {
    return spawn_win_wf(wa, name_or_slug, dry_run, triggered_by_schedule, false);
}

bool rosie_win_agent_resume_workflow(RosieWinAgent *wa, const char *name_or_slug) {
    return spawn_win_wf(wa, name_or_slug, false, false, true);
}

uint32_t rosie_win_agent_stop_workflow(RosieWinAgent *wa, const char *name_or_slug_opt) {
    if (!wa) return 0u;
    uint32_t count = 0u;
    EnterCriticalSection(&wa->mu);
    for (int i = 0; i < WIN_WF_MAX_SLOTS; i++) {
        if (!wa->active_wfs[i].active) continue;
        if (!name_or_slug_opt || !*name_or_slug_opt ||
            rosie_str_ieq(wa->active_wfs[i].slug, name_or_slug_opt)) {
            InterlockedExchange(&wa->active_wfs[i].cancel_req, 1);
            count++;
        }
    }
    LeaveCriticalSection(&wa->mu);
    return count;
}

bool rosie_win_agent_pick_web_anchor(RosieWinAgent *wa, const char *prompt,
                                     RosieSemanticAnchor *anchor_out,
                                     char *page_url_out, size_t url_cap) {
    if (!wa || !wa->bridge || !rosie_cu_bridge_connected(wa->bridge) || !anchor_out) return false;
    return rosie_cu_bridge_pick_element(wa->bridge, prompt, anchor_out, page_url_out, url_cap, 45000);
}

bool rosie_win_agent_pick_native_anchor(RosieWinAgent *wa, const char *intent,
                                        RosieVisualAnchor *anchor_out) {
    if (!wa || !anchor_out) return false;
    return rosie_win_pick_native_crop(wa->hinst, intent, anchor_out);
}

/* ---------- Slice 4: Win32 Live Screen Capture & Direct Remote Input Parity ---------- */

static BOOL CALLBACK win_stream_enum_cb(HWND hwnd, LPARAM lp) {
    VwpScreenWindowsMsg *out = (VwpScreenWindowsMsg *)lp;
    if (!out || out->count >= VWP_SCREEN_MAX_WINDOWS) return FALSE;
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || GetWindowTextLengthW(hwnd) <= 0) return TRUE;
    wchar_t wtitle[128] = L"", wcls[64] = L"";
    GetWindowTextW(hwnd, wtitle, (int)(sizeof(wtitle) / sizeof(wtitle[0])));
    GetClassNameW(hwnd, wcls, (int)(sizeof(wcls) / sizeof(wcls[0])));
    char title[128] = "", cls[64] = "";
    WideCharToMultiByte(CP_UTF8, 0, wtitle, -1, title, (int)sizeof(title), NULL, NULL);
    WideCharToMultiByte(CP_UTF8, 0, wcls,   -1, cls,   (int)sizeof(cls),   NULL, NULL);
    if (!title[0] || rosie_str_ieq(cls, "RosieWinHudClass")) return TRUE;

    RECT rc;
    if (!GetWindowRect(hwnd, &rc) || rc.right <= rc.left || rc.bottom <= rc.top) return TRUE;

    VwpScreenWindowItem *it = &out->items[out->count++];
    memset(it, 0, sizeof(*it));
    it->win_id  = (uint64_t)(uintptr_t)hwnd;
    it->focused = (hwnd == GetForegroundWindow());
    it->x       = (int16_t)rc.left;
    it->y       = (int16_t)rc.top;
    it->w       = (uint16_t)(rc.right - rc.left);
    it->h       = (uint16_t)(rc.bottom - rc.top);
    rosie_strlcpy(it->app_id, cls, sizeof(it->app_id));
    rosie_strlcpy(it->title,  title, sizeof(it->title));
    return TRUE;
}

static bool win_stream_list_windows(void *ctx, VwpScreenWindowsMsg *out) {
    (void)ctx;
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    EnumWindows(win_stream_enum_cb, (LPARAM)out);
    return true;
}

static bool win_stream_capture_rgba(void     *ctx,
                                    uint64_t  win_id,
                                    uint8_t **rgba_out,
                                    int32_t  *w_out,
                                    int32_t  *h_out,
                                    int32_t  *stride_out,
                                    int32_t  *origin_x_out,
                                    int32_t  *origin_y_out,
                                    bool     *has_cursor_out,
                                    uint16_t *cursor_x_norm_out,
                                    uint16_t *cursor_y_norm_out) {
    (void)ctx;
    if (!rgba_out || !w_out || !h_out || !stride_out) return false;
    *rgba_out = NULL;
    *w_out = *h_out = *stride_out = 0;

    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 0 || vh <= 0) {
        vx = 0; vy = 0;
        vw = GetSystemMetrics(SM_CXSCREEN);
        vh = GetSystemMetrics(SM_CYSCREEN);
    }
    if (win_id != 0u) {
        HWND target = (HWND)(uintptr_t)win_id;
        RECT rc;
        if (IsWindow(target) && GetWindowRect(target, &rc) &&
            rc.right > rc.left + 16 && rc.bottom > rc.top + 16) {
            vx = rc.left; vy = rc.top;
            vw = rc.right - rc.left;
            vh = rc.bottom - rc.top;
        }
    }
    if (vw <= 0 || vh <= 0) return false;

    HDC scr = GetDC(NULL);
    if (!scr) return false;
    HDC mem = CreateCompatibleDC(scr);
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = vw;
    bi.bmiHeader.biHeight      = -vh; /* top-down DIB */
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    HBITMAP bmp = CreateDIBSection(scr, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    bool ok = false;
    if (mem && bmp && bits) {
        HGDIOBJ old = SelectObject(mem, bmp);
        if (BitBlt(mem, 0, 0, vw, vh, scr, vx, vy, SRCCOPY)) {
            size_t npix = (size_t)vw * (size_t)vh;
            uint8_t *rgba = (uint8_t *)malloc(npix * 4u);
            if (rgba) {
                const uint8_t *bgra = (const uint8_t *)bits;
                for (size_t i = 0u; i < npix; i++) {
                    rgba[i * 4u + 0u] = bgra[i * 4u + 2u]; /* R */
                    rgba[i * 4u + 1u] = bgra[i * 4u + 1u]; /* G */
                    rgba[i * 4u + 2u] = bgra[i * 4u + 0u]; /* B */
                    rgba[i * 4u + 3u] = 255u;
                }
                *rgba_out   = rgba;
                *w_out      = (int32_t)vw;
                *h_out      = (int32_t)vh;
                *stride_out = (int32_t)vw * 4;
                if (origin_x_out) *origin_x_out = (int32_t)vx;
                if (origin_y_out) *origin_y_out = (int32_t)vy;
                POINT pt;
                if (has_cursor_out && cursor_x_norm_out && cursor_y_norm_out && GetCursorPos(&pt)) {
                    *has_cursor_out    = true;
                    *cursor_x_norm_out = rosie_remote_px_to_norm((int32_t)pt.x, (int32_t)vx, (int32_t)vw);
                    *cursor_y_norm_out = rosie_remote_px_to_norm((int32_t)pt.y, (int32_t)vy, (int32_t)vh);
                }
                ok = true;
            }
        }
        SelectObject(mem, old);
    }
    if (bmp) DeleteObject(bmp);
    if (mem) DeleteDC(mem);
    ReleaseDC(NULL, scr);
    return ok;
}

static bool win_stream_capture_gpu(void          *ctx,
                                   uint64_t       win_id,
                                   RosieGpuFrame *frame_out,
                                   int32_t       *origin_x_out,
                                   int32_t       *origin_y_out,
                                   bool          *has_cursor_out,
                                   uint16_t      *cursor_x_norm_out,
                                   uint16_t      *cursor_y_norm_out) {
    RosieWinAgent *wa = (RosieWinAgent *)ctx;
    if (!wa || !frame_out || win_id != 0u) return false;
    if (!wa->dxgi_tried) {
        wa->dxgi_tried = true;
        wa->dxgi_cap = rosie_win_dxgi_capture_create();
        if (wa->dxgi_cap && wa->target_output[0]) {
            rosie_win_dxgi_capture_set_output(wa->dxgi_cap, wa->target_output);
        }
    }
    if (!wa->dxgi_cap) return false;
    int32_t ox = 0, oy = 0;
    if (!rosie_win_dxgi_capture_grab_gpu(wa->dxgi_cap, frame_out, &ox, &oy)) {
        return false;
    }
    if (origin_x_out) *origin_x_out = ox;
    if (origin_y_out) *origin_y_out = oy;
    POINT pt;
    if (has_cursor_out && cursor_x_norm_out && cursor_y_norm_out && GetCursorPos(&pt)) {
        *has_cursor_out    = true;
        *cursor_x_norm_out = rosie_remote_px_to_norm((int32_t)pt.x, ox, frame_out->width);
        *cursor_y_norm_out = rosie_remote_px_to_norm((int32_t)pt.y, oy, frame_out->height);
    }
    return true;
}

static void win_stream_set_target_output(void *ctx, const char *output_name) {
    RosieWinAgent *wa = (RosieWinAgent *)ctx;
    if (!wa) return;
    EnterCriticalSection(&wa->mu);
    rosie_strlcpy(wa->target_output, output_name ? output_name : "", sizeof(wa->target_output));
    if (wa->dxgi_cap) {
        rosie_win_dxgi_capture_set_output(wa->dxgi_cap, wa->target_output);
    }
    LeaveCriticalSection(&wa->mu);
}

const RosieScreenCaptureBackend *rosie_win_agent_screen_capture_backend(RosieWinAgent *wa) {
    if (!wa) return NULL;
    wa->screen_cap_be.name              = "win32-dxgi-bitblt-stream";
    wa->screen_cap_be.capture_rgba      = win_stream_capture_rgba;
    wa->screen_cap_be.capture_gpu       = win_stream_capture_gpu;
    wa->screen_cap_be.set_target_output = win_stream_set_target_output;
    wa->screen_cap_be.list_windows      = win_stream_list_windows;
    wa->screen_cap_be.ctx               = wa;
    return &wa->screen_cap_be;
}

bool rosie_win_agent_remote_input(RosieWinAgent           *wa,
                                  const VwpRemoteInputMsg *in,
                                  int32_t                  src_x,
                                  int32_t                  src_y,
                                  int32_t                  src_w,
                                  int32_t                  src_h) {
    (void)wa;
    if (!in) return false;
    const RosieCuInputBackend *inp = rosie_win_input_backend();
    if (!inp) return false;

    int32_t eff_x = src_w > 0 ? src_x : (int32_t)GetSystemMetrics(SM_XVIRTUALSCREEN);
    int32_t eff_y = src_h > 0 ? src_y : (int32_t)GetSystemMetrics(SM_YVIRTUALSCREEN);
    int32_t eff_w = src_w > 0 ? src_w : (int32_t)GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int32_t eff_h = src_h > 0 ? src_h : (int32_t)GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (eff_w <= 0) eff_w = 1920;
    if (eff_h <= 0) eff_h = 1080;

    int32_t px  = rosie_remote_norm_to_px(in->x_norm,  eff_x, eff_w);
    int32_t py  = rosie_remote_norm_to_px(in->y_norm,  eff_y, eff_h);
    int32_t px2 = rosie_remote_norm_to_px(in->x2_norm, eff_x, eff_w);
    int32_t py2 = rosie_remote_norm_to_px(in->y2_norm, eff_y, eff_h);

    switch ((VwpRemoteInputKind)in->kind) {
    case VWP_RINPUT_MOVE:
        if (src_w <= 0 && inp->move_norm) return inp->move_norm(in->x_norm, in->y_norm);
        return inp->click ? inp->click(px, py, 0, false) : false;
    case VWP_RINPUT_CLICK: {
        int btn = (in->button >= 1u && in->button <= 3u) ? (int)in->button : 1;
        return inp->click ? inp->click(px, py, btn, false) : false;
    }
    case VWP_RINPUT_POINTER_DOWN: {
        int btn = (in->button >= 1u && in->button <= 3u) ? (int)in->button : 1;
        return inp->pointer_btn ? inp->pointer_btn(px, py, btn, true) : false;
    }
    case VWP_RINPUT_POINTER_UP: {
        int btn = (in->button >= 1u && in->button <= 3u) ? (int)in->button : 1;
        return inp->pointer_btn ? inp->pointer_btn(px, py, btn, false) : true;
    }
    case VWP_RINPUT_DBLCLICK:
        return inp->click ? inp->click(px, py, 1, true) : false;
    case VWP_RINPUT_RIGHTCLICK:
        return inp->click ? inp->click(px, py, 3, false) : false;
    case VWP_RINPUT_DRAG:
        return inp->drag ? inp->drag(px, py, px2, py2, 180u) : false;
    case VWP_RINPUT_SCROLL:
        return inp->scroll ? inp->scroll(px, py, (int32_t)in->dx, (int32_t)in->dy) : false;
    case VWP_RINPUT_TYPE_UTF8:
        return (inp->type_utf8 && in->text[0]) ? inp->type_utf8(in->text) : false;
    case VWP_RINPUT_KEY_COMBO:
        return (inp->key_combo && in->text[0]) ? inp->key_combo(in->text) : false;
    case VWP_RINPUT_FOCUS_WIN:
        if (in->win_id != 0u) {
            HWND target = (HWND)(uintptr_t)in->win_id;
            if (IsWindow(target)) {
                if (IsIconic(target)) ShowWindow(target, SW_RESTORE);
                SetForegroundWindow(target);
                return true;
            }
        }
        return in->text[0] ? win_focus_window_query(in->text) : false;
    case VWP_RINPUT_RELEASE_ALL:
        if (inp->release_all) inp->release_all();
        return true;
    default:
        return false;
    }
}
