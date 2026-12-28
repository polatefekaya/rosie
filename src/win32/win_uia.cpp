/* Native Windows UI Automation (`IUIAutomation` COM) Actionable Accessibility Bridge.
 *
 * Compiles cleanly under MinGW-w64 (`x86_64-w64-mingw32-g++ -std=c++17 -fno-exceptions -fno-rtti`)
 * and MSVC without external libraries.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <uiautomation.h>

#include "win32/win_uia.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

/* Per-call MTA COM apartment guard.
 * Never clobbers an existing STA apartment (e.g. Win32 UI thread): when CoInitializeEx
 * returns RPC_E_CHANGED_MODE, should_uninit stays false and callers marshal onto a
 * dedicated MTA worker thread so IUIAutomation always runs in a clean MTA apartment. */
struct MtaGuard {
    bool is_mta;
    bool should_uninit;

    MtaGuard() : is_mta(false), should_uninit(false) {
        HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
        if (SUCCEEDED(hr)) {
            is_mta = true;
            should_uninit = true;
        }
    }
    ~MtaGuard() {
        if (should_uninit) {
            CoUninitialize();
        }
    }
};

static IUIAutomation *create_local_uia(void) {
    IUIAutomation *uia = NULL;
    if (FAILED(CoCreateInstance(CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER,
                                IID_IUIAutomation, (void **)&uia))) {
        return NULL;
    }
    return uia;
}

typedef bool (*UiaMtaFn)(IUIAutomation *uia, void *arg);

struct UiaThreadCall {
    UiaMtaFn fn;
    void    *arg;
    bool     ok;
};

static DWORD WINAPI uia_mta_worker_proc(LPVOID lp) {
    UiaThreadCall *call = (UiaThreadCall *)lp;
    if (!call || !call->fn) return 0;
    MtaGuard com;
    if (!com.is_mta) return 0;
    IUIAutomation *uia = create_local_uia();
    if (!uia) return 0;
    call->ok = call->fn(uia, call->arg);
    uia->Release();
    return 0;
}

static bool run_in_mta(UiaMtaFn fn, void *arg) {
    if (!fn) return false;
    MtaGuard com;
    if (com.is_mta) {
        IUIAutomation *uia = create_local_uia();
        if (!uia) return false;
        bool ok = fn(uia, arg);
        uia->Release();
        return ok;
    }
    /* Current thread is STA (e.g. Win32 UI thread): dispatch to a dedicated MTA thread
     * so we never clobber the caller's COM apartment or deadlock UIA callbacks. */
    UiaThreadCall call = { fn, arg, false };
    HANDLE th = CreateThread(NULL, 0, uia_mta_worker_proc, &call, 0, NULL);
    if (!th) return false;
    WaitForSingleObject(th, INFINITE);
    CloseHandle(th);
    return call.ok;
}

static void bstr_to_utf8(BSTR b, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!b) return;
    int len = (int)SysStringLen(b);
    if (len <= 0) return;
    int n = WideCharToMultiByte(CP_UTF8, 0, b, len, out, (int)(cap - 1u), NULL, NULL);
    out[n > 0 ? (size_t)n : 0u] = '\0';
}

static bool ci_has_substr(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t k = 0u;
        while (k < nl && p[k] &&
               tolower((unsigned char)p[k]) == tolower((unsigned char)needle[k])) {
            k++;
        }
        if (k == nl) return true;
    }
    return false;
}

static RosieUiRole map_uia_role(CONTROLTYPEID ct) {
    switch (ct) {
        case UIA_WindowControlTypeId:   return ROSIE_ROLE_WINDOW;
        case UIA_ButtonControlTypeId:
        case UIA_SplitButtonControlTypeId: return ROSIE_ROLE_BUTTON;
        case UIA_EditControlTypeId:
        case UIA_DocumentControlTypeId: return ROSIE_ROLE_TEXT_INPUT;
        case UIA_TextControlTypeId:     return ROSIE_ROLE_TEXT_BLOCK;
        case UIA_ListItemControlTypeId:
        case UIA_TreeItemControlTypeId: return ROSIE_ROLE_LIST_ITEM;
        case UIA_MenuItemControlTypeId: return ROSIE_ROLE_MENU_ITEM;
        case UIA_TabItemControlTypeId:  return ROSIE_ROLE_TAB;
        case UIA_CheckBoxControlTypeId:
        case UIA_RadioButtonControlTypeId: return ROSIE_ROLE_CHECKBOX;
        case UIA_HyperlinkControlTypeId: return ROSIE_ROLE_LINK;
        case UIA_ImageControlTypeId:    return ROSIE_ROLE_IMAGE;
        default:                        return ROSIE_ROLE_UNKNOWN;
    }
}

static void walk_uia_tree(IUIAutomationTreeWalker *walker, IUIAutomationElement *el,
                          RosieSceneGraph *g, uint32_t max_nodes, int depth) {
    if (!walker || !el || !g || depth > 8 || g->n_nodes >= max_nodes) return;

    BOOL offscreen = FALSE;
    (void)el->get_CurrentIsOffscreen(&offscreen);
    if (offscreen && depth > 1) return;

    CONTROLTYPEID ct = 0;
    (void)el->get_CurrentControlType(&ct);
    RosieUiRole role = map_uia_role(ct);

    if (role != ROSIE_ROLE_UNKNOWN && role != ROSIE_ROLE_WINDOW) {
        RECT r = { 0, 0, 0, 0 };
        if (SUCCEEDED(el->get_CurrentBoundingRectangle(&r)) &&
            (r.right - r.left) > 2 && (r.bottom - r.top) > 2) {
            RosieSceneNode node;
            memset(&node, 0, sizeof(node));
            node.role        = role;
            node.rect        = { (int32_t)r.left, (int32_t)r.top,
                                 (int32_t)(r.right - r.left), (int32_t)(r.bottom - r.top) };
            node.source_mask = ROSIE_SRC_A11Y;
            node.confidence  = 0.99f;
            node.state_flags |= ROSIE_UI_STATE_VISIBLE;

            BOOL enabled = TRUE, focused = FALSE;
            (void)el->get_CurrentIsEnabled(&enabled);
            (void)el->get_CurrentHasKeyboardFocus(&focused);
            if (enabled) node.state_flags |= ROSIE_UI_STATE_ENABLED;
            if (focused) node.state_flags |= ROSIE_UI_STATE_FOCUSED;

            BSTR bname = NULL;
            if (SUCCEEDED(el->get_CurrentName(&bname)) && bname) {
                bstr_to_utf8(bname, node.label, sizeof(node.label));
                SysFreeString(bname);
            }

            IUIAutomationValuePattern *vp = NULL;
            BOOL is_password = FALSE;
            (void)el->get_CurrentIsPassword(&is_password);
            if (SUCCEEDED(el->GetCurrentPatternAs(UIA_ValuePatternId, IID_IUIAutomationValuePattern, (void **)&vp)) && vp) {
                BOOL readonly = FALSE;
                (void)vp->get_CurrentIsReadOnly(&readonly);
                if (!readonly) {
                    node.state_flags |= ROSIE_UI_STATE_EDITABLE;
                    if (focused) g->active_editable = true;
                }
                /* Never read or transmit password field contents into the scene graph. */
                BSTR bval = NULL;
                if (!is_password && SUCCEEDED(vp->get_CurrentValue(&bval)) && bval) {
                    bstr_to_utf8(bval, node.value, sizeof(node.value));
                    SysFreeString(bval);
                }
                vp->Release();
            }
            rosie_scene_upsert_node(g, &node, 0.65f);
        }
    }

    IUIAutomationElement *child = NULL;
    if (SUCCEEDED(walker->GetFirstChildElement(el, &child)) && child) {
        int seen = 0;
        while (child && seen < 48 && g->n_nodes < max_nodes) {
            walk_uia_tree(walker, child, g, max_nodes, depth + 1);
            IUIAutomationElement *next = NULL;
            HRESULT hr = walker->GetNextSiblingElement(child, &next);
            child->Release();
            child = SUCCEEDED(hr) ? next : NULL;
            seen++;
        }
        if (child) child->Release();
    }
}

static bool uia_element_matches(IUIAutomationElement *el, const char *label_hint, RosieCuRect rect_hint) {
    if (rect_hint.w > 2 && rect_hint.h > 2) {
        RECT r = { 0, 0, 0, 0 };
        if (SUCCEEDED(el->get_CurrentBoundingRectangle(&r)) &&
            (r.right - r.left) > 2 && (r.bottom - r.top) > 2) {
            int cx = (int)((r.left + r.right) / 2);
            int cy = (int)((r.top + r.bottom) / 2);
            int hx = rect_hint.x + rect_hint.w / 2;
            int hy = rect_hint.y + rect_hint.h / 2;
            if (abs(cx - hx) <= 8 && abs(cy - hy) <= 8) return true;
        }
    }
    if (label_hint && *label_hint) {
        BSTR bname = NULL;
        if (SUCCEEDED(el->get_CurrentName(&bname)) && bname) {
            char name[128] = "";
            bstr_to_utf8(bname, name, sizeof(name));
            SysFreeString(bname);
            if (ci_has_substr(name, label_hint)) return true;
        }
    }
    return false;
}

static bool uia_walk_and_act(IUIAutomationTreeWalker *walker, IUIAutomationElement *el,
                             const char *label_hint, RosieCuRect rect_hint,
                             const char *set_text_val, int depth, int *visited) {
    if (!walker || !el || depth > 8 || *visited > 256) return false;
    (*visited)++;

    BOOL enabled = TRUE;
    (void)el->get_CurrentIsEnabled(&enabled);
    if (enabled && uia_element_matches(el, label_hint, rect_hint)) {
        if (set_text_val) {
            IUIAutomationValuePattern *vp = NULL;
            if (SUCCEEDED(el->GetCurrentPatternAs(UIA_ValuePatternId, IID_IUIAutomationValuePattern, (void **)&vp)) && vp) {
                int wlen = MultiByteToWideChar(CP_UTF8, 0, set_text_val, -1, NULL, 0);
                if (wlen > 0) {
                    BSTR bval = SysAllocStringLen(NULL, (UINT)(wlen - 1));
                    if (bval) {
                        MultiByteToWideChar(CP_UTF8, 0, set_text_val, -1, bval, wlen);
                        HRESULT hr = vp->SetValue(bval);
                        SysFreeString(bval);
                        vp->Release();
                        if (SUCCEEDED(hr)) return true;
                    } else {
                        vp->Release();
                    }
                } else {
                    vp->Release();
                }
            }
        } else {
            IUIAutomationInvokePattern *inv = NULL;
            if (SUCCEEDED(el->GetCurrentPatternAs(UIA_InvokePatternId, IID_IUIAutomationInvokePattern, (void **)&inv)) && inv) {
                HRESULT hr = inv->Invoke();
                inv->Release();
                if (SUCCEEDED(hr)) return true;
            }
            IUIAutomationTogglePattern *tog = NULL;
            if (SUCCEEDED(el->GetCurrentPatternAs(UIA_TogglePatternId, IID_IUIAutomationTogglePattern, (void **)&tog)) && tog) {
                HRESULT hr = tog->Toggle();
                tog->Release();
                if (SUCCEEDED(hr)) return true;
            }
            IUIAutomationSelectionItemPattern *sel = NULL;
            if (SUCCEEDED(el->GetCurrentPatternAs(UIA_SelectionItemPatternId, IID_IUIAutomationSelectionItemPattern, (void **)&sel)) && sel) {
                HRESULT hr = sel->Select();
                sel->Release();
                if (SUCCEEDED(hr)) return true;
            }
        }
    }

    IUIAutomationElement *child = NULL;
    if (SUCCEEDED(walker->GetFirstChildElement(el, &child)) && child) {
        int seen = 0;
        while (child && seen < 48) {
            bool ok = uia_walk_and_act(walker, child, label_hint, rect_hint, set_text_val, depth + 1, visited);
            IUIAutomationElement *next = NULL;
            HRESULT hr = ok ? E_FAIL : walker->GetNextSiblingElement(child, &next);
            child->Release();
            if (ok) return true;
            child = SUCCEEDED(hr) ? next : NULL;
            seen++;
        }
        if (child) child->Release();
    }
    return false;
}

static bool uia_snapshot_impl(IUIAutomation *uia, void *arg);
static bool uia_invoke_impl(IUIAutomation *uia, void *arg);
static bool uia_set_text_impl(IUIAutomation *uia, void *arg);

struct UiaSnapshotArgs {
    RosieSceneGraph *g;
    uint32_t         max_nodes;
    HWND             hwnd;
};

struct UiaActArgs {
    const char *label_hint;
    RosieCuRect rect_hint;
    const char *text;
    HWND        hwnd;
};

static bool uia_snapshot_impl(IUIAutomation *uia, void *arg) {
    UiaSnapshotArgs *a = (UiaSnapshotArgs *)arg;
    if (!uia || !a || !a->g || !a->hwnd) return false;
    RosieSceneGraph *g = a->g;

    IUIAutomationElement *root = NULL;
    if (FAILED(uia->ElementFromHandle(a->hwnd, &root)) || !root) return false;

    BSTR btitle = NULL;
    if (SUCCEEDED(root->get_CurrentName(&btitle)) && btitle) {
        bstr_to_utf8(btitle, g->title, sizeof(g->title));
        SysFreeString(btitle);
    }
    IUIAutomationTreeWalker *walker = NULL;
    if (SUCCEEDED(uia->get_ControlViewWalker(&walker)) && walker) {
        walk_uia_tree(walker, root, g, a->max_nodes ? a->max_nodes : 128u, 0);
        walker->Release();
    }
    root->Release();
    return true;
}

static bool uia_act_common(IUIAutomation *uia, UiaActArgs *a, const char *set_text_val) {
    if (!uia || !a || !a->hwnd) return false;
    IUIAutomationElement *root = NULL;
    if (FAILED(uia->ElementFromHandle(a->hwnd, &root)) || !root) return false;
    IUIAutomationTreeWalker *walker = NULL;
    bool ok = false;
    if (SUCCEEDED(uia->get_ControlViewWalker(&walker)) && walker) {
        int visited = 0;
        ok = uia_walk_and_act(walker, root, a->label_hint, a->rect_hint, set_text_val, 0, &visited);
        walker->Release();
    }
    root->Release();
    return ok;
}

static bool uia_invoke_impl(IUIAutomation *uia, void *arg) {
    return uia_act_common(uia, (UiaActArgs *)arg, NULL);
}

static bool uia_set_text_impl(IUIAutomation *uia, void *arg) {
    UiaActArgs *a = (UiaActArgs *)arg;
    return a && a->text && uia_act_common(uia, a, a->text);
}

static bool win_uia_snapshot_focused(RosieSceneGraph *g, uint32_t max_nodes) {
    if (!g) return false;
    HWND hwnd = GetForegroundWindow();
    if (!hwnd) return false;
    UiaSnapshotArgs a = { g, max_nodes, hwnd };
    return run_in_mta(uia_snapshot_impl, &a);
}

static bool win_uia_invoke_action(const char *label_hint, RosieCuRect rect_hint) {
    HWND hwnd = GetForegroundWindow();
    if (!hwnd) return false;
    UiaActArgs a = { label_hint, rect_hint, NULL, hwnd };
    return run_in_mta(uia_invoke_impl, &a);
}

static bool win_uia_set_text(const char *label_hint, RosieCuRect rect_hint, const char *text) {
    if (!text) return false;
    HWND hwnd = GetForegroundWindow();
    if (!hwnd) return false;
    UiaActArgs a = { label_hint, rect_hint, text, hwnd };
    return run_in_mta(uia_set_text_impl, &a);
}

static const RosieCuA11yBackend k_win_uia_backend = {
    "win32-uia-actionable",
    win_uia_snapshot_focused,
    win_uia_invoke_action,
    win_uia_set_text
};

} // namespace

extern "C" const RosieCuA11yBackend *rosie_win_uia_backend(void) {
    return &k_win_uia_backend;
}
