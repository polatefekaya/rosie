/* Native Windows Media Auto-Pause / Resume via WinRT SMTC (pure C17 COM ABI).
 *
 * Implements `src/core/rosie_media.h`:
 *  - Dynamically loads `combase.dll` (`RoGetActivationFactory`, `WindowsCreateStringReference`)
 *    so zero extra SDK/C++/WinRT libraries are needed under MinGW-w64 or MSVC.
 *  - Queries `Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager`
 *    for ALL active media sessions (Chrome/Edge/Firefox YouTube, Spotify, VLC, etc.).
 *  - Pauses ONLY sessions whose `PlaybackStatus == Playing (4)` (NEVER blindly sends
 *    VK_MEDIA_PLAY_PAUSE, so already-paused videos never accidentally start!).
 *  - Resumes ONLY the exact sessions Rosie paused (and only if still `Paused (5)`).
 */
#define WIN32_LEAN_AND_MEAN

#include "core/rosie_media.h"

#include <stdint.h>
#include <string.h>
#include <windows.h>

#define ROSIE_WIN_MAX_PAUSED 16

/* Minimal HSTRING / WinRT COM ABI declarations (100% MinGW + MSVC C17 safe). */
typedef void *RosieHString;

typedef struct {
    union {
        void *reserved1;
        char  reserved2[24];
    } reserved;
} RosieHStringHeader;

typedef HRESULT (WINAPI *PFN_RoInitialize)(int init_type);
typedef HRESULT (WINAPI *PFN_WindowsCreateStringReference)(
    LPCWSTR source, UINT32 length, RosieHStringHeader *header, RosieHString *hstr
);
typedef HRESULT (WINAPI *PFN_RoGetActivationFactory)(
    RosieHString activatable_class_id, REFIID iid, void **factory
);

/* Standard COM IInspectable vtable header (slots 0..5). */
#define ROSIE_IINSPECTABLE_METHODS(T) \
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(T *This, REFIID riid, void **ppv); \
    ULONG   (STDMETHODCALLTYPE *AddRef)(T *This); \
    ULONG   (STDMETHODCALLTYPE *Release)(T *This); \
    HRESULT (STDMETHODCALLTYPE *GetIids)(T *This, ULONG *iidCount, IID **iids); \
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(T *This, RosieHString *className); \
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(T *This, int *trustLevel)

typedef struct VAsyncInfo     VAsyncInfo;
typedef struct VAsyncOp       VAsyncOp;
typedef struct VPlaybackInfo  VPlaybackInfo;
typedef struct VSession       VSession;
typedef struct VSessionVec    VSessionVec;
typedef struct VSessionMgr    VSessionMgr;
typedef struct VSessionMgrSt  VSessionMgrSt;

struct VAsyncInfo {
    const struct {
        ROSIE_IINSPECTABLE_METHODS(VAsyncInfo);
        HRESULT (STDMETHODCALLTYPE *get_Id)(VAsyncInfo *This, UINT32 *id);
        HRESULT (STDMETHODCALLTYPE *get_Status)(VAsyncInfo *This, INT32 *status);
        HRESULT (STDMETHODCALLTYPE *get_ErrorCode)(VAsyncInfo *This, HRESULT *err);
        HRESULT (STDMETHODCALLTYPE *Cancel)(VAsyncInfo *This);
        HRESULT (STDMETHODCALLTYPE *Close)(VAsyncInfo *This);
    } *lpVtbl;
};

struct VAsyncOp {
    const struct {
        ROSIE_IINSPECTABLE_METHODS(VAsyncOp);
        HRESULT (STDMETHODCALLTYPE *put_Completed)(VAsyncOp *This, void *handler);
        HRESULT (STDMETHODCALLTYPE *get_Completed)(VAsyncOp *This, void **handler);
        HRESULT (STDMETHODCALLTYPE *GetResults)(VAsyncOp *This, void *result_out);
    } *lpVtbl;
};

struct VPlaybackInfo {
    const struct {
        ROSIE_IINSPECTABLE_METHODS(VPlaybackInfo);
        HRESULT (STDMETHODCALLTYPE *get_Controls)(VPlaybackInfo *This, void **controls);
        HRESULT (STDMETHODCALLTYPE *get_PlaybackStatus)(VPlaybackInfo *This, INT32 *status);
    } *lpVtbl;
};

struct VSession {
    const struct {
        ROSIE_IINSPECTABLE_METHODS(VSession);
        HRESULT (STDMETHODCALLTYPE *get_SourceAppUserModelId)(VSession *This, RosieHString *val);
        HRESULT (STDMETHODCALLTYPE *TryGetMediaPropertiesAsync)(VSession *This, VAsyncOp **op);
        HRESULT (STDMETHODCALLTYPE *GetTimelineProperties)(VSession *This, void **props);
        HRESULT (STDMETHODCALLTYPE *GetPlaybackInfo)(VSession *This, VPlaybackInfo **info);
        HRESULT (STDMETHODCALLTYPE *TryPlayAsync)(VSession *This, VAsyncOp **op);
        HRESULT (STDMETHODCALLTYPE *TryPauseAsync)(VSession *This, VAsyncOp **op);
        HRESULT (STDMETHODCALLTYPE *TryStopAsync)(VSession *This, VAsyncOp **op);
    } *lpVtbl;
};

struct VSessionVec {
    const struct {
        ROSIE_IINSPECTABLE_METHODS(VSessionVec);
        HRESULT (STDMETHODCALLTYPE *GetAt)(VSessionVec *This, UINT32 index, VSession **item);
        HRESULT (STDMETHODCALLTYPE *get_Size)(VSessionVec *This, UINT32 *size);
    } *lpVtbl;
};

struct VSessionMgr {
    const struct {
        ROSIE_IINSPECTABLE_METHODS(VSessionMgr);
        HRESULT (STDMETHODCALLTYPE *GetCurrentSession)(VSessionMgr *This, VSession **session);
        HRESULT (STDMETHODCALLTYPE *GetSessions)(VSessionMgr *This, VSessionVec **sessions);
    } *lpVtbl;
};

struct VSessionMgrSt {
    const struct {
        ROSIE_IINSPECTABLE_METHODS(VSessionMgrSt);
        HRESULT (STDMETHODCALLTYPE *RequestAsync)(VSessionMgrSt *This, VAsyncOp **op);
    } *lpVtbl;
};

/* Official Windows 10/11 WinRT IIDs */
static const GUID kIID_IAsyncInfo = {
    0x00000036, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 }
};
static const GUID kIID_SessionManagerStatics = {
    0x2050c4ee, 0x11a0, 0x57de, { 0xae, 0xd7, 0xc9, 0x7c, 0x70, 0x33, 0x82, 0x45 }
};

enum {
    WINRT_ASYNC_STARTED   = 0,
    WINRT_ASYNC_COMPLETED = 1,
    SMTC_STATUS_PLAYING   = 4,
    SMTC_STATUS_PAUSED    = 5,
};

static HMODULE                          g_combase       = NULL;
static PFN_RoInitialize                 g_ro_init       = NULL;
static PFN_WindowsCreateStringReference g_win_str_ref   = NULL;
static PFN_RoGetActivationFactory       g_ro_factory    = NULL;
static bool                             g_combase_tried = false;

static VSession *g_paused_sessions[ROSIE_WIN_MAX_PAUSED];
static int       g_paused_count = 0;

static bool ensure_winrt(void) {
    if (g_combase_tried) return (g_win_str_ref && g_ro_factory);
    g_combase_tried = true;

    g_combase = LoadLibraryW(L"combase.dll");
    if (!g_combase) return false;

    FARPROC fp_init = GetProcAddress(g_combase, "RoInitialize");
    FARPROC fp_str  = GetProcAddress(g_combase, "WindowsCreateStringReference");
    FARPROC fp_fact = GetProcAddress(g_combase, "RoGetActivationFactory");
    if (fp_init) memcpy(&g_ro_init,     &fp_init, sizeof(g_ro_init));
    if (fp_str)  memcpy(&g_win_str_ref, &fp_str,  sizeof(g_win_str_ref));
    if (fp_fact) memcpy(&g_ro_factory,  &fp_fact, sizeof(g_ro_factory));

    if (g_ro_init) {
        /* 0 = RO_INIT_SINGLETHREADED (compatible with UI message loop thread; RPC_E_CHANGED_MODE is fine). */
        (void)g_ro_init(0);
    }
    return (g_win_str_ref && g_ro_factory);
}

static bool wait_async_op(VAsyncOp *op, DWORD timeout_ms) {
    if (!op) return false;
    VAsyncInfo *info = NULL;
    if (FAILED(op->lpVtbl->QueryInterface(op, &kIID_IAsyncInfo, (void **)&info)) || !info) {
        return false;
    }

    ULONGLONG t0 = GetTickCount64();
    INT32 st = WINRT_ASYNC_STARTED;
    while (SUCCEEDED(info->lpVtbl->get_Status(info, &st)) && st == WINRT_ASYNC_STARTED) {
        if ((GetTickCount64() - t0) >= timeout_ms) break;
        Sleep(2);
    }
    info->lpVtbl->Release(info);
    return (st == WINRT_ASYNC_COMPLETED);
}

static int session_playback_status(VSession *sess) {
    if (!sess) return 0;
    VPlaybackInfo *pinfo = NULL;
    if (FAILED(sess->lpVtbl->GetPlaybackInfo(sess, &pinfo)) || !pinfo) return 0;
    INT32 status = 0;
    (void)pinfo->lpVtbl->get_PlaybackStatus(pinfo, &status);
    pinfo->lpVtbl->Release(pinfo);
    return (int)status;
}

static VSessionMgr *acquire_session_manager(void) {
    if (!ensure_winrt()) return NULL;

    static const WCHAR kClassName[] =
        L"Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager";
    RosieHStringHeader hdr;
    RosieHString hstr = NULL;
    if (FAILED(g_win_str_ref(kClassName, (UINT32)(sizeof(kClassName) / sizeof(WCHAR) - 1), &hdr, &hstr))) {
        return NULL;
    }

    VSessionMgrSt *factory = NULL;
    if (FAILED(g_ro_factory(hstr, &kIID_SessionManagerStatics, (void **)&factory)) || !factory) {
        return NULL;
    }

    VAsyncOp *op = NULL;
    HRESULT hr = factory->lpVtbl->RequestAsync(factory, &op);
    factory->lpVtbl->Release(factory);
    if (FAILED(hr) || !op) return NULL;

    VSessionMgr *mgr = NULL;
    if (wait_async_op(op, 180)) {
        (void)op->lpVtbl->GetResults(op, &mgr);
    }
    op->lpVtbl->Release(op);
    return mgr;
}

int rosie_media_pause_if_playing(void) {
    if (g_paused_count > 0) return g_paused_count;

    VSessionMgr *mgr = acquire_session_manager();
    if (!mgr) return 0;

    VSessionVec *vec = NULL;
    if (FAILED(mgr->lpVtbl->GetSessions(mgr, &vec)) || !vec) {
        mgr->lpVtbl->Release(mgr);
        return 0;
    }

    UINT32 count = 0;
    (void)vec->lpVtbl->get_Size(vec, &count);

    int paused_now = 0;
    for (UINT32 i = 0; i < count && g_paused_count < ROSIE_WIN_MAX_PAUSED; i++) {
        VSession *sess = NULL;
        if (FAILED(vec->lpVtbl->GetAt(vec, i, &sess)) || !sess) continue;

        if (session_playback_status(sess) == SMTC_STATUS_PLAYING) {
            VAsyncOp *pop = NULL;
            if (SUCCEEDED(sess->lpVtbl->TryPauseAsync(sess, &pop)) && pop) {
                (void)wait_async_op(pop, 90);
                pop->lpVtbl->Release(pop);
            }
            /* Keep owning reference to resume ONLY this exact session later. */
            g_paused_sessions[g_paused_count++] = sess;
            paused_now++;
        } else {
            sess->lpVtbl->Release(sess);
        }
    }

    vec->lpVtbl->Release(vec);
    mgr->lpVtbl->Release(mgr);
    return paused_now;
}

void rosie_media_resume_paused(void) {
    for (int i = 0; i < g_paused_count; i++) {
        VSession *sess = g_paused_sessions[i];
        g_paused_sessions[i] = NULL;
        if (!sess) continue;

        if (session_playback_status(sess) == SMTC_STATUS_PAUSED) {
            VAsyncOp *rop = NULL;
            if (SUCCEEDED(sess->lpVtbl->TryPlayAsync(sess, &rop)) && rop) {
                (void)wait_async_op(rop, 90);
                rop->lpVtbl->Release(rop);
            }
        }
        sess->lpVtbl->Release(sess);
    }
    g_paused_count = 0;
}

void rosie_media_reset(void) {
    for (int i = 0; i < g_paused_count; i++) {
        if (g_paused_sessions[i]) {
            g_paused_sessions[i]->lpVtbl->Release(g_paused_sessions[i]);
            g_paused_sessions[i] = NULL;
        }
    }
    g_paused_count = 0;
}
