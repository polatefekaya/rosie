/* Pure C17 Real-Time Execution & CommitJIT Transactional Core (Block 6).
 *
 * Combines:
 *   - Bank-1 Immutable Constraint Gate (blocks forbidden apps/commands before OS injection)
 *   - Bank-4 Dead-End Ban Check (forbids repeating known no-op actions)
 *   - Chronotope EODA Live Retargeting (KEEP / UPDATE / REDECIDE right before click)
 *   - CommitJIT Fenced Work Lease (arXiv:2611.39728 — 0 duplicate commits on async UIs!)
 *   - Atomic Hardware Kill-Switch (`Escape` aborts immediately & releases all virtual keys)
 *
 * ZERO GLib / GTK / Wayland / Win32 dependencies.
 */
#ifndef ROSIE_CORE_CU_EXEC_H
#define ROSIE_CORE_CU_EXEC_H

#include "core/rosie_cu_memory.h"
#include "core/rosie_cu_scene.h"
#include "core/rosie_cu_tracker.h"

#include <stdatomic.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ROSIE_ACT_CLICK = 0,
    ROSIE_ACT_DOUBLE_CLICK,
    ROSIE_ACT_RIGHT_CLICK,
    ROSIE_ACT_TYPE_TEXT,
    ROSIE_ACT_KEY_COMBO,
    ROSIE_ACT_SCROLL
} RosieCuActionKind;

typedef struct {
    RosieCuActionKind    kind;
    uint64_t             win_id;
    char                 app_id[96];
    uint32_t             som_id;
    RosieCuPendingAction pending;
    char                 text[512];   /* text to type or key combo e.g. "Ctrl+Z", "Return" */
    int32_t              scroll_dx;
    int32_t              scroll_dy;
    uint32_t             settle_budget_ms; /* CommitJIT bounded settle window */
} RosieCuAction;

typedef enum {
    ROSIE_EXEC_COMMITTED = 0,
    ROSIE_EXEC_IN_FLIGHT_LEASE = 1, /* fenced lease active — do NOT duplicate-retry! */
    ROSIE_EXEC_REDECIDE_MOVED = 2,  /* Chronotope aborted before click (occluded/mutated) */
    ROSIE_EXEC_BLOCKED_SAFETY = 3,  /* Bank-1 Immutable Constraint Gate blocked */
    ROSIE_EXEC_NEED_CONFIRM = 4,    /* Bank-1 requires user voice/HUD confirmation */
    ROSIE_EXEC_BANNED_DEAD_END = 5, /* Bank-4 blocked duplicate failed (state, action) */
    ROSIE_EXEC_KILLED = 6,          /* Hardware Escape kill-switch triggered */
    ROSIE_EXEC_NOOP_FAILED = 7      /* Executed, settle window expired with zero state change */
} RosieExecStatus;

typedef struct {
    RosieExecStatus       status;
    RosieCuRetargetResult retarget;
    uint64_t              lease_id;
    const char           *reason;
} RosieExecOutcome;

/* Platform-agnostic Virtual Input Vtable (Wayland virtual_pointer/keyboard | Win32 SendInput). */
typedef struct {
    const char *name;
    bool (*click)(int32_t x, int32_t y, int button, bool double_click);
    bool (*drag)(int32_t x1, int32_t y1, int32_t x2, int32_t y2, uint32_t duration_ms);
    bool (*drag_ex)(int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                    int button, const char *modifier, uint32_t duration_ms);
    bool (*scroll)(int32_t x, int32_t y, int32_t dx, int32_t dy);
    bool (*type_utf8)(const char *text);
    bool (*key_combo)(const char *combo);
    void (*release_all)(void);
    /* Optional fast-path live remote control hooks (Slice 5A) */
    bool (*pointer_btn)(int32_t x, int32_t y, int button, bool pressed);
    bool (*move_norm)(uint16_t x_norm, uint16_t y_norm);
    /* Optional target output binding (e.g. "HEADLESS-2" for headless virtual display input). */
    void (*set_target_output)(const char *output_name);
} RosieCuInputBackend;

typedef struct {
    const RosieCuInputBackend *input;
    atomic_bool                killed;
    uint64_t                   active_lease_id;
    uint64_t                   lease_action_sig;
    uint64_t                   lease_state_before;
    uint64_t                   lease_expires_us;
    uint64_t                   next_lease_id;
    float                      inject_lead_ms;
} RosieCuExecutor;

void rosie_cu_exec_init(RosieCuExecutor *ex, const RosieCuInputBackend *input);
void rosie_cu_exec_kill(RosieCuExecutor *ex);
void rosie_cu_exec_clear_kill(RosieCuExecutor *ex);
bool rosie_cu_exec_is_killed(const RosieCuExecutor *ex);

/* Dispatch a single action through Bank-1 Gate -> Bank-4 Dead-End check -> CommitJIT Lease ->
 * Chronotope Live Retargeter -> Virtual Input Backend. */
RosieExecOutcome rosie_cu_exec_dispatch(RosieCuExecutor *ex,
                                        RosieCuMemory *mem,
                                        const RosieCuTileEngine *tiles,
                                        const RosieCuTracker *trk,
                                        uint64_t state_hash_before,
                                        const RosieCuAction *act,
                                        bool user_confirmed,
                                        uint64_t now_us);

/* CommitJIT settle-and-reconcile check: call once state changes OR settle deadline elapses.
 * Records VERIFIED or NOOP_FAILED (+ dead-end ban!) into Bank 4 and releases the fenced lease. */
RosieExecStatus rosie_cu_exec_reconcile(RosieCuExecutor *ex,
                                        RosieCuMemory *mem,
                                        uint32_t goal_step_idx,
                                        uint64_t state_hash_after,
                                        bool tile_semantic_changed,
                                        const char *action_desc,
                                        const char *inverse_hint,
                                        uint64_t now_us);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_EXEC_H */
