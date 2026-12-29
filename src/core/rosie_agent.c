/* Pure C17 Hybrid OS Agent Core Implementation (`RosieAgent`).
 *
 * Zero GLib / GTK / Wayland dependencies — compiles cleanly on Linux, Windows, and macOS.
 */
#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#endif
#include "core/rosie_agent.h"

#include "core/rosie_base.h"
#include "core/rosie_cu_contracts.h"
#include "core/rosie_cu_desktop_ctx.h"
#include "core/rosie_skills.h"

#include <ctype.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Portable POSIX / Win32 thread + mutex + condvar primitives (builds cleanly on MSVC, MinGW & Linux). */
#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>

typedef CRITICAL_SECTION   AgMutex;
typedef CONDITION_VARIABLE AgCond;
typedef HANDLE             AgThread;
typedef void *(*AgThreadFn)(void *);

typedef struct {
    AgThreadFn fn;
    void      *arg;
} AgWinThreadStart;

static DWORD WINAPI ag_win_thread_trampoline(LPVOID p) {
    AgWinThreadStart *st = (AgWinThreadStart *)p;
    AgThreadFn fn = st->fn;
    void *arg = st->arg;
    free(st);
    (void)fn(arg);
    return 0u;
}

static inline void ag_mutex_init(AgMutex *m)            { InitializeCriticalSection(m); }
static inline void ag_mutex_destroy(AgMutex *m)         { DeleteCriticalSection(m); }
static inline void ag_mutex_lock(AgMutex *m)            { EnterCriticalSection(m); }
static inline void ag_mutex_unlock(AgMutex *m)          { LeaveCriticalSection(m); }
static inline void ag_cond_init(AgCond *c)              { InitializeConditionVariable(c); }
static inline void ag_cond_destroy(AgCond *c)           { (void)c; }
static inline void ag_cond_wait(AgCond *c, AgMutex *m)  { (void)SleepConditionVariableCS(c, m, INFINITE); }
static inline void ag_cond_broadcast(AgCond *c)         { WakeAllConditionVariable(c); }
static inline bool ag_thread_create(AgThread *t, AgThreadFn fn, void *arg) {
    AgWinThreadStart *st = (AgWinThreadStart *)malloc(sizeof(*st));
    if (!st) return false;
    st->fn  = fn;
    st->arg = arg;
    HANDLE h = CreateThread(NULL, 0u, ag_win_thread_trampoline, st, 0u, NULL);
    if (!h) { free(st); return false; }
    *t = h;
    return true;
}
static inline void ag_thread_join(AgThread t) {
    if (t) {
        (void)WaitForSingleObject(t, INFINITE);
        CloseHandle(t);
    }
}
#else
#  include <pthread.h>

typedef pthread_mutex_t AgMutex;
typedef pthread_cond_t  AgCond;
typedef pthread_t       AgThread;
typedef void *(*AgThreadFn)(void *);

static inline void ag_mutex_init(AgMutex *m)            { (void)pthread_mutex_init(m, NULL); }
static inline void ag_mutex_destroy(AgMutex *m)         { (void)pthread_mutex_destroy(m); }
static inline void ag_mutex_lock(AgMutex *m)            { (void)pthread_mutex_lock(m); }
static inline void ag_mutex_unlock(AgMutex *m)          { (void)pthread_mutex_unlock(m); }
static inline void ag_cond_init(AgCond *c)              { (void)pthread_cond_init(c, NULL); }
static inline void ag_cond_destroy(AgCond *c)           { (void)pthread_cond_destroy(c); }
static inline void ag_cond_wait(AgCond *c, AgMutex *m)  { (void)pthread_cond_wait(c, m); }
static inline void ag_cond_broadcast(AgCond *c)         { (void)pthread_cond_broadcast(c); }
static inline bool ag_thread_create(AgThread *t, AgThreadFn fn, void *arg) {
    return pthread_create(t, NULL, fn, arg) == 0;
}
static inline void ag_thread_join(AgThread t) {
    (void)pthread_join(t, NULL);
}
#endif

static const char *const k_agent_plan_prompt =
    "You are Rosie's concise desktop task planner. Break the user's goal into an ordered list of 1 to 12 short, concrete atomic substeps.\n"
    "Rules:\n"
    "- Deduplicate repeated sentences from spoken transcripts, NEVER split one action into two synonymous lines (e.g. 'Press Escape' + 'Exit fullscreen' is ONE step).\n"
    "- Keep EVERY distinct action requested by the user — NEVER drop the final clause (e.g. 'and then return to the homepage').\n"
    "- For ANY information-gathering goal (search, look up, research, compare, find out, check status/logs, read and report), ALWAYS include a final step to read the actual results (and open a specific result/item if the overview snippet is too brief) and report the concrete extracted facts.\n"
    "- Keep typing and pressing Enter as ONE combined step ('Type \"...\" and press Enter') — NEVER split one multi-sentence message or filling one form field into two lines (e.g. 'Enter Service' + 'Enter SVC-904' is ONE line: 'Type \"SVC-904\" into Service')!\n"
    "- NEVER invent extra searches, clicks, or text to type that the user did not explicitly request! If the user only asked to switch to an app, tab, or website, STOP once that app/tab/website is visible.\n"
    "- Keep each step concise, one concrete action per line (no numbering, no markdown, no bullets).\n"
    "- Example input: 'switch to workspace 2, open example.com, click the search field, type quarterly report and press enter'\n"
    "  Output:\n"
    "  Switch to workspace 2\n"
    "  Open https://example.com\n"
    "  Click the search field\n"
    "  Type \"quarterly report\" and press Enter\n"
    "- Example input: 'exit full screen and go back to the homepage'\n"
    "  Output:\n"
    "  Exit full screen mode\n"
    "  Return to the homepage\n"
    "Reply ONLY with the step lines, one per line.";

static const char *const k_agent_sys_prompt =
    "You are Rosie, an autonomous hybrid desktop agent. Execute ONE action for CURRENT_SUBSTEP; skip [x] DONE steps; call DONE immediately once the goal is satisfied.\n"
    "RULES:\n"
    "- Autonomous: NEVER call ASK unless CURRENT_SUBSTEP explicitly requires user input and you have not asked yet.\n"
    "- Browser Tabs & URLs: if OPEN_TABS already contains the requested tab, use SWITCH_TAB \"<title or domain>\" (NEVER open a duplicate tab!). Use OPEN_URL \"https://...\" or NEW_TAB \"https://...\" for new pages (never SHELL firefox). NEVER call CLOSE_TAB unless the user's goal explicitly asks to close a tab! If ACTIVE_WINDOW url already matches the goal, call DONE immediately!\n"
    "- Inputs & Pointers: prefer CLICK <id> or TYPE <id> \"text\" with \"submit\":true ONLY when that <id>'s label actually matches your target (NEVER click an unrelated element ID to guess!). To paste clipboard content, use KEY \"Ctrl+V\" (apps) or KEY \"Ctrl+Shift+V\" (terminals) — NEVER re-type a truncated CLIPBOARD preview! If your target is not in A11Y_ELEMENTS, use OPEN_URL (if you know/saw its URL), FIND_CLICK \"<exact visible text or icon>\", or SCROLL! Use DOUBLE_CLICK / RIGHT_CLICK / SCROLL_AT / DRAG as needed.\n"
    "- Terminals/CLIs: when ACTIVE_WINDOW is already a terminal, NEVER click the terminal — emit TYPE \"<text>\" (submit:true/false) or KEY \"Ctrl+Shift+V\" (to paste clipboard) directly (NEVER SHELL xclip/wl-copy); use WATCH until spinning output settles, READ_SCREEN for raw text, REMEMBER to save facts. Use WAIT_TEXT only for short literal text expected to appear on screen (never generic phrases like \"full text\").\n"
    "- Verify & Anti-Loop: NEVER repeat an action that just failed or stayed on the same URL; pick a different channel or call BACKSTEP / DONE / ASK. NEVER call DONE claiming a tab/page/app switched or a button opened unless ACTIVE_WINDOW title/URL or SCREEN_OR_TERMINAL_TEXT visibly confirms the change (e.g. do NOT claim Google Drive opened while ACTIVE_WINDOW still says YouTube or Picture-in-Picture!).\n"
    "- Spoken Answers & Info-Gathering: for ANY search, lookup, comparison, research, or check-and-report goal, NEVER call DONE immediately after navigating or pressing Enter! First call READ_SCREEN (or LOOK) to read the actual results — open a specific result/item if the overview is too brief — and put the concrete extracted facts/numbers directly in DONE's \"arg\"! If the answer is ALREADY in ACTIVE_WINDOW, A11Y_ELEMENTS, SCREEN_OR_TERMINAL_TEXT, or LAST_SHELL_OUTPUT, put the exact answer directly in DONE's \"arg\". Call LOOK \"<question>\" ONLY once per screen state. Never put 'Goal is satisfied' or 'search is complete' in DONE's \"arg\".\n"
    "ACTIONS:\n"
    "DONE \"<answer>\" | BACKSTEP \"<why>\" | GO_BACK | WAIT_TEXT \"<text>\" | WORKSPACE \"<1..10|next|prev>\" | FOCUS_WIN \"<app>\" | SWITCH_TAB \"<query|index>\" | NEW_TAB \"<url>\" | CLOSE_TAB [\"<query>\"] | OPEN_URL \"<url>\" | OPEN_APP \"<cmd>\" | SHELL \"<cmd>\" | LOOK \"<q>\" | READ_SCREEN | CLICK <id> | FIND_CLICK \"<desc>\" | DOUBLE_CLICK [<id>] [\"<desc>\"] | RIGHT_CLICK [<id>] [\"<desc>\"] | DRAG \"<from>\" (arg2:\"<to>\") | TYPE [<id>] \"<text>\" (submit:true/false) | KEY \"<combo>\" | SCROLL \"up|down\" (amount) | SCROLL_AT \"<pane or x,y>\" (arg2:up|down, amount) | SCROLL_UNTIL \"<text>\" (arg2:up|down) | HOVER_PROBE \"<x,y>\" | REMEMBER \"<k>\" (arg2:\"<v>\") | WATCH <3..60> \"<why>\" | SCHEDULE \"<when>\" (arg2:\"<cmd>\") | NOTIFY \"<msg>\" | ASK \"<q>\"\n"
    "Reply ONLY ONE compact JSON object:\n"
    "{\"thought\":\"<=10 words\",\"action\":\"...\",\"id\":0,\"arg\":\"...\",\"arg2\":\"\",\"submit\":false}\n";

struct RosieAgent {
    RosieAgentHost     host;
    void              *host_ctx;
    RosieCuMemory      mem;
    RosieCuLedger      ledger;
    RosieTaskQueue     queue;
    RosieCuExecutor    exec;
    RosieAaptTree      aapt;
    RosieUiJitGraph    uijit;
    char               uijit_path[512];
    char               skills_dir[512];
    char               queue_path[512];

    int                job_kind; /* 0 = mission, 1 = skill save, 2 = skill refine, 3 = resume queue */
    bool               force_split_req;
    bool               checkpoint_mode_req;
    bool               phase_skip_req;
    bool               phase_retry_req;
    char               active_phase_goal[512];
    char               skill_req_arg[256];
    char               active_skill_playbook[2048];
    char               last_completed_goal[512];
    char               last_completed_trail[512];

    AgMutex            mu;
    AgCond             cv;
    AgThread           thread;
    bool               thread_alive;
    bool               starting; /* serializes start/resume/skill_job transitions (no TOCTOU double-spawn!) */

    atomic_bool        stop_req;
    bool               pause_req;
    bool               confirm_answered;
    bool               confirm_approved;
    bool               reply_pending;
    bool               asked_once;
    bool               steer_pending;
    char               reply_buf[256];
    char               steer_notes[384];
    char               pending_steer_msg[384];
    char               recovery_hint[256];

    RosieAgentSnapshot snap;
    char               plan_steps[ROSIE_LEDGER_MAX_MILESTONES][256];
    uint32_t           n_plan_steps;
    uint32_t           plan_idx;
    char               workflow_key[64];
    RosieUiJitSlotBinding jit_slots[2];
    size_t             n_jit_slots;
    uint32_t           jit_step_ord;
    uint32_t           deopt_edge_id;
    char               last_shell_out[1024];
    char               last_read_text[2048];
    char               last_look_answer[512];
    char               last_look_url[256];
    uint64_t           last_look_hash;
    uint64_t           last_look_win;
    char               last_obs_url[256];
    uint64_t           last_obs_win;
    RosieCuRect        last_watch_roi;
    char               last_diff_text[256];
    uint32_t           unchanged_streak;
    uint32_t           backstep_count;
    uint32_t           watch_streak;
    uint32_t           consecutive_look_count;
    uint32_t           consecutive_scroll_count;
    char               same_url_act_sig[128];
    char               same_url_act_url[256];
    uint32_t           same_url_act_count;
    uint32_t           same_url_elem_id;
    uint32_t           same_url_elem_count;
    char               last_typed_text[256];
    uint32_t           last_typed_step;
    uint64_t           last_typed_win;
    char               last_act_sig[128];
    bool               last_act_ok;
    bool               had_mutating_action;
    bool               last_mutating_ok;
    bool               read_nudge_sent;
    uint32_t           done_reject_count;
    bool               escalated_last_step;
    bool               cycle_triggered;
    char               banned_sigs[8][96];
    uint32_t           n_banned_sigs;
};

const char *rosie_agent_state_name(RosieAgentState st) {
    switch (st) {
        case ROSIE_AGENT_IDLE:       return "idle";
        case ROSIE_AGENT_RUNNING:    return "running";
        case ROSIE_AGENT_WATCHING:   return "watching";
        case ROSIE_AGENT_PAUSED:     return "paused";
        case ROSIE_AGENT_CONFIRMING: return "confirming";
        case ROSIE_AGENT_ASKING:     return "asking";
        case ROSIE_AGENT_DONE:       return "done";
        case ROSIE_AGENT_STOPPED:    return "stopped";
        case ROSIE_AGENT_FAILED:     return "failed";
    }
    return "idle";
}

/* Safety classifier & action parser live in dedicated stateless `rosie_agent_parse.c` (SRP). */

/* Detect whether two TYPE payloads are exact or rephrased duplicates (>= 45% shared words
 * or shared 14-char prefix) so an agent never spams a terminal/chat box with reworded retries!
 */
static bool type_payloads_similar(const char *a, const char *b) {
    if (!a || !*a || !b || !*b) return false;
    if (rosie_str_ieq(a, b)) return true;

    /* Prefix match (first 14 non-space chars case-insensitive) */
    char pa[20] = "", pb[20] = "";
    size_t na = 0, nb = 0;
    for (const char *p = a; *p && na < 16; p++) {
        if (isalnum((unsigned char)*p)) pa[na++] = (char)tolower((unsigned char)*p);
    }
    for (const char *p = b; *p && nb < 16; p++) {
        if (isalnum((unsigned char)*p)) pb[nb++] = (char)tolower((unsigned char)*p);
    }
    if (na >= 12 && nb >= 12 && strncmp(pa, pb, na < nb ? na : nb) == 0) return true;

    /* Word-overlap check across tokens >= 3 chars */
    char low_b[260];
    size_t bl = 0;
    for (const char *p = b; *p && bl + 1 < sizeof(low_b); p++) {
        low_b[bl++] = isalnum((unsigned char)*p) ? (char)tolower((unsigned char)*p) : ' ';
    }
    low_b[bl] = '\0';

    int total = 0, matched = 0;
    const char *p = a;
    while (*p) {
        while (*p && !isalnum((unsigned char)*p)) p++;
        char tok[32];
        size_t tl = 0;
        while (*p && isalnum((unsigned char)*p) && tl + 1 < sizeof(tok)) {
            tok[tl++] = (char)tolower((unsigned char)*p++);
        }
        tok[tl] = '\0';
        if (tl >= 3u) {
            total++;
            if (strstr(low_b, tok) != NULL) matched++;
        }
    }
    return (total >= 2 && matched * 100 >= total * 45);
}

bool rosie_agent_goal_requires_reading(const char *goal) {
    if (!goal || !*goal) return false;
    char *low = rosie_utf8_tolower(goal);
    if (!low) return false;

    bool has_info_verb =
        (strstr(low, "find out") != NULL || strstr(low, "look up") != NULL ||
         strstr(low, "research") != NULL || strstr(low, "compare") != NULL ||
         strstr(low, "summarize") != NULL || strstr(low, "report") != NULL ||
         strstr(low, "tell me") != NULL || strstr(low, "read the") != NULL ||
         strstr(low, "read and") != NULL || strstr(low, "check what") != NULL ||
         strstr(low, "what is") != NULL || strstr(low, "how much") != NULL ||
         strstr(low, "how many") != NULL || strstr(low, "araştır") != NULL ||
         strstr(low, "karşılaştır") != NULL || strstr(low, "özetle") != NULL ||
         strstr(low, "oku ve") != NULL || strstr(low, "bana söyle") != NULL);

    if (!has_info_verb && (strstr(low, "search") != NULL || strstr(low, "ara ") != NULL)) {
        if (strstr(low, "for ") != NULL || strstr(low, "about ") != NULL ||
            strstr(low, "tell") != NULL || strstr(low, "answer") != NULL ||
            strstr(low, "find") != NULL || strstr(low, "read") != NULL ||
            strstr(low, "check") != NULL || strstr(low, "explain") != NULL ||
            strstr(low, "söyle") != NULL || strstr(low, "oku") != NULL) {
            has_info_verb = true;
        }
    }

    free(low);
    return has_info_verb;
}

/* Pure deterministic guard: when ACTIVE_WINDOW is ALREADY a terminal emulator, generic clicks
 * targeting the terminal itself or its text input/prompt ("terminal input", "command line",
 * "kitty", etc.) are redundant no-ops that would otherwise trigger slow visual grounding!
 * Explicit UI chrome clicks ("tab", "close", "button", "menu", "icon", "link") still pass through.
 */
bool rosie_agent_is_terminal_focus_click(const char *app_id, const char *target_desc) {
    if (!rosie_cu_app_is_terminal(app_id)) return false;
    if (!target_desc || !*target_desc) return true;

    char *low = rosie_utf8_tolower(target_desc);
    if (!low) return false;
    rosie_str_trim_inplace(low);
    if (!low[0]) { free(low); return true; }

    /* Never suppress explicit chrome/control clicks inside a terminal window. */
    static const char *const k_chrome[] = {
        "tab", "button", "btn", "close", "minimize", "maximize", "menu",
        "icon", "link", "scroll", "split", "settings", "search", "sidebar", "copy"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_chrome); i++) {
        if (strstr(low, k_chrome[i]) != NULL) {
            free(low);
            return false;
        }
    }

    static const char *const k_term_input[] = {
        "terminal", "kitty", "alacritty", "wezterm", "ghostty", "foot", "konsole",
        "xterm", "console", "shell", "cli", "command", "prompt", "input",
        "text box", "textbox", "textarea", "chat box", "message box", "cursor", "window"
    };
    bool match = false;
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_term_input); i++) {
        if (strstr(low, k_term_input[i]) != NULL) {
            match = true;
            break;
        }
    }
    free(low);
    return match;
}

/* Detect generic internal chain-of-thought boilerplate so Rosie NEVER speaks it aloud! */
static bool is_meta_done_boilerplate(const char *s) {
    if (!s || !*s) return true;
    char low[192];
    rosie_strlcpy(low, s, sizeof(low));
    for (char *p = low; *p; p++) *p = (char)tolower((unsigned char)*p);
    return strstr(low, "goal is satisfied") != NULL ||
           strstr(low, "goal seems satisfied") != NULL ||
           strstr(low, "goal satisfied") != NULL ||
           strstr(low, "all steps completed") != NULL ||
           strstr(low, "all steps were attempted") != NULL ||
           strstr(low, "steps are complete") != NULL ||
           strstr(low, "mission complete") != NULL ||
           strstr(low, "task completed") != NULL;
}

/* ---------- Snapshot & Trail Helpers ---------- */

static void agent_emit_snapshot_locked(RosieAgent *a) {
    a->snap.updated_us = (uint64_t)rosie_time_monotonic_us();
    RosieAgentSnapshot copy = a->snap;
    ag_mutex_unlock(&a->mu);
    if (a->host.on_snapshot) {
        a->host.on_snapshot(a->host_ctx, &copy);
    }
    ag_mutex_lock(&a->mu);
}

static void agent_push_trail_locked(RosieAgent *a, uint32_t step, const char *channel,
                                    const char *summary, const char *outcome, bool ok) {
    if (a->snap.trail_count >= ROSIE_AGENT_TRAIL_CAP) {
        memmove(&a->snap.trail[0], &a->snap.trail[1],
                (ROSIE_AGENT_TRAIL_CAP - 1u) * sizeof(RosieAgentTrailItem));
        a->snap.trail_count = ROSIE_AGENT_TRAIL_CAP - 1u;
    }
    RosieAgentTrailItem *it = &a->snap.trail[a->snap.trail_count++];
    memset(it, 0, sizeof(*it));
    it->step_num = step;
    rosie_strlcpy(it->channel, channel ? channel : "OS", sizeof(it->channel));
    rosie_strlcpy(it->summary, summary ? summary : "", sizeof(it->summary));
    rosie_strlcpy(it->outcome, outcome ? outcome : "", sizeof(it->outcome));
    it->ok = ok;
}

static void agent_sleep(RosieAgent *a, uint32_t ms) {
    if (a->host.sleep_ms) a->host.sleep_ms(a->host_ctx, ms);
    else rosie_sleep_ms((int)ms);
}

/* ---------- Compact Anti-Drift Prompt Builder (<1.2K tokens!) ---------- */

static void build_step_prompt(const RosieAgent *a,
                              const char *windows_list,
                              const char *clip_preview,
                              const RosieSceneGraph *scene,
                              char *out, size_t cap) {
    RosieStr s;
    rosie_str_init(&s, 2048);

    const char *effective_goal = (a->queue.n_tasks > 1u && a->active_phase_goal[0])
                                 ? a->active_phase_goal : a->snap.goal;
    rosie_str_append_fmt(&s, "GOAL: %s\nSTEP: %u/%u\n", effective_goal, a->snap.step, a->snap.max_steps);
    if (a->queue.n_tasks > 1u) {
        char qbuf[720] = "";
        if (rosie_cu_queue_format_handoff(&a->queue, qbuf, sizeof(qbuf)) > 0u && qbuf[0]) {
            rosie_str_append(&s, qbuf);
        }
    }
    if (a->active_skill_playbook[0]) {
        rosie_str_append_fmt(&s, "ACTIVE_SKILL_PLAYBOOK (follow these adaptive steps!):\n%.900s\n",
                             a->active_skill_playbook);
    }
    if (a->n_plan_steps > 0u) {
        rosie_str_append(&s, "PLAN:\n");
        for (uint32_t i = 0; i < a->n_plan_steps; i++) {
            const char *mark = (i < a->plan_idx) ? "[x]" : ((i == a->plan_idx) ? "[>]" : "[ ]");
            rosie_str_append_fmt(&s, "  %s %u. %s\n", mark, i + 1u, a->plan_steps[i]);
        }
        if (a->plan_idx < a->n_plan_steps) {
            rosie_str_append_fmt(&s, "CURRENT_SUBSTEP (%u/%u): %s\n",
                                 a->plan_idx + 1u, a->n_plan_steps, a->plan_steps[a->plan_idx]);
        } else {
            rosie_str_append(
                &s,
                "VERIFICATION_CHECKPOINT: All planned steps succeeded. Inspect ACTIVE_WINDOW, URL, and RECENT_STEPS honestly: "
                "if the user's GOAL is satisfied, emit DONE immediately (do NOT repeat an already-succeeded click or action!). "
                "If a previous step genuinely missed its target, emit BACKSTEP \"<what went wrong>\" to retry cleanly.\n"
            );
        }
    }
    if (a->steer_notes[0]) {
        if (a->asked_once) {
            rosie_str_append_fmt(
                &s,
                "USER_ALREADY_ANSWERED: \"%s\" (You ALREADY asked the user — DO NOT call ASK again! Act on their answer NOW!)\n",
                a->steer_notes
            );
        } else {
            rosie_str_append_fmt(
                &s,
                "USER_MIDFLIGHT_STEERING (HIGH PRIORITY — adjust your next step immediately!): %s\n",
                a->steer_notes
            );
        }
    }
    if (a->recovery_hint[0]) {
        rosie_str_append_fmt(&s, "RECOVERY_HINT: %s\n", a->recovery_hint);
    }
    if (a->host.format_user_memory) {
        char umem[480] = "";
        if (a->host.format_user_memory(a->host_ctx, umem, sizeof(umem)) > 0u && umem[0]) {
            rosie_str_append(&s, umem);
        }
    } else if (a->host.user_memory && a->host.user_memory->count > 0u) {
        char umem[480] = "";
        if (rosie_usermem_format_prompt(a->host.user_memory, umem, sizeof(umem)) > 0u && umem[0]) {
            rosie_str_append(&s, umem);
        }
    }
    if (windows_list && *windows_list) {
        rosie_str_append_fmt(&s, "OPEN_WINDOWS:\n%s\n", windows_list);
    }
    if (scene) {
        rosie_str_append_fmt(&s, "ACTIVE_WINDOW: app=\"%s\" title=\"%s\"",
                             scene->app_id[0] ? scene->app_id : "unknown",
                             scene->title[0]  ? scene->title  : "");
        if (scene->url[0]) {
            rosie_str_append_fmt(&s, " url=\"%.140s\" active_editable=%s",
                                 scene->url, scene->active_editable ? "yes" : "no");
        }
        rosie_str_append_char(&s, '\n');
        if (scene->page_restricted) {
            rosie_str_append(&s, "PAGE_NOTE: Restricted/error browser page (no DOM scripts). Use SWITCH_TAB, OPEN_URL, GO_BACK, or DONE.\n");
        }
        if (scene->n_tabs > 0u) {
            rosie_str_append(&s, "OPEN_TABS: ");
            for (uint32_t ti = 0u; ti < scene->n_tabs; ti++) {
                const RosieSceneTab *tb = &scene->tabs[ti];
                if (ti > 0u) rosie_str_append(&s, " | ");
                rosie_str_append_fmt(&s, "[%u%s] %.44s (%.60s)",
                                     tb->id, tb->active ? "*" : "",
                                     tb->title[0] ? tb->title : "untitled",
                                     tb->url[0]   ? tb->url   : "");
            }
            rosie_str_append_char(&s, '\n');
        }
    }
    if (clip_preview && *clip_preview) {
        size_t clen = strlen(clip_preview);
        if (clen > 120u) {
            rosie_str_append_fmt(
                &s,
                "CLIPBOARD (%zu chars, truncated preview — paste full text with KEY \"Ctrl+Shift+V\" in terminals or KEY \"Ctrl+V\" in apps; NEVER re-type this preview): %.120s...\n",
                clen, clip_preview
            );
        } else {
            rosie_str_append_fmt(
                &s,
                "CLIPBOARD (paste with KEY \"Ctrl+Shift+V\" in terminals or KEY \"Ctrl+V\" in apps): %s\n",
                clip_preview
            );
        }
    }
    if (a->last_shell_out[0]) {
        rosie_str_append_fmt(&s, "LAST_SHELL_OUTPUT: %s\n", a->last_shell_out);
    }
    if (a->last_read_text[0]) {
        rosie_str_append_fmt(&s, "SCREEN_OR_TERMINAL_TEXT:\n%s\n", a->last_read_text);
    }
    if (a->last_diff_text[0]) {
        rosie_str_append_fmt(&s, "LAST_DIFF: %s\n", a->last_diff_text);
    }
    {
        char bb[512] = "";
        if (rosie_cu_mem_format_needed(&a->mem, bb, sizeof(bb)) > 0u && bb[0]) {
            rosie_str_append_fmt(&s, "BLACKBOARD_MEMORY:\n%s", bb);
        }
    }
    if (a->ledger.n_facts > 0u || a->ledger.active_idx > 0u ||
        a->ledger.n_milestones > 4u || a->ledger.n_dead_pairs > 0u) {
        char lbuf[900] = "";
        if (rosie_cu_ledger_format(&a->ledger, lbuf, sizeof(lbuf)) > 0u && lbuf[0]) {
            rosie_str_append(&s, lbuf);
        }
    }
    if (a->host.bridges) {
        char tbuf[768] = "";
        if (rosie_bridges_format_tools(a->host.bridges, tbuf, sizeof(tbuf)) > 0u && tbuf[0]) {
            rosie_str_append(
                &s,
                "AVAILABLE_BRIDGE_TOOLS (invoke with {\"thought\":\"...\",\"action\":\"TOOL\",\"arg\":\"<tool_name>\",\"arg2\":\"<json_args>\"}):\n"
            );
            rosie_str_append(&s, tbuf);
        }
    }
    if (rosie_goal_requests_guide(effective_goal)) {
        rosie_str_append(
            &s,
            "VISUAL_GUIDE_AVAILABLE: The user asked you to SHOW/POINT/HIGHLIGHT without clicking! "
            "Emit {\"thought\":\"...\",\"action\":\"GUIDE\",\"id\":<a11y_id>,\"arg\":\"<short callout>\"} "
            "(or \"id\":0 and \"arg\":\"<target description>\" for visual fallback) instead of CLICK.\n"
        );
    }

    if (scene && scene->n_nodes > 0u) {
        rosie_str_append(&s, "A11Y_ELEMENTS:\n");
        uint32_t limit = scene->n_nodes < 32u ? scene->n_nodes : 32u;
        for (uint32_t i = 0; i < limit; i++) {
            const RosieSceneNode *n = &scene->nodes[i];
            const char *rname = "item";
            switch (n->role) {
                case ROSIE_ROLE_BUTTON:     rname = "button"; break;
                case ROSIE_ROLE_TEXT_INPUT: rname = "input"; break;
                case ROSIE_ROLE_LINK:       rname = "link"; break;
                case ROSIE_ROLE_TAB:        rname = "tab"; break;
                case ROSIE_ROLE_MENU_ITEM:  rname = "menu"; break;
                case ROSIE_ROLE_CHECKBOX:   rname = "checkbox"; break;
                case ROSIE_ROLE_LIST_ITEM:  rname = "list"; break;
                case ROSIE_ROLE_TEXT_BLOCK: rname = "text"; break;
                default: break;
            }
            int32_t cx = n->rect.x + n->rect.w / 2;
            int32_t cy = n->rect.y + n->rect.h / 2;
            rosie_str_append_fmt(&s, "  [%u] %s \"%s\" @(%d,%d)%s%s",
                                 i + 1u, rname, n->label[0] ? n->label : "(unlabeled)",
                                 cx, cy,
                                 (n->state_flags & ROSIE_UI_STATE_FOCUSED)  ? " [FOCUSED]"  : "",
                                 (n->state_flags & ROSIE_UI_STATE_EDITABLE) ? " [EDITABLE]" : "");
            if (n->value[0]) {
                rosie_str_append_fmt(&s, " val=\"%.40s\"", n->value);
            }
            rosie_str_append_char(&s, '\n');
        }
        if (scene->n_nodes < 3u && !scene->url[0] && !rosie_cu_app_is_terminal(scene->app_id)) {
            rosie_str_append(&s, "NATIVE_VISUAL_HINT: Sparse A11y tree — prefer FIND_CLICK, DOUBLE_CLICK, RIGHT_CLICK, or DRAG (8B Vision Specialist) for canvas, toolbar, and icon targets.\n");
        }
    } else {
        rosie_str_append(&s, "A11Y_ELEMENTS: (none exposed — use FIND_CLICK / DOUBLE_CLICK / RIGHT_CLICK / DRAG with 8B Vision Specialist, or FOCUS_WIN, KEY, SHELL)\n");
    }

    if (a->snap.trail_count > 0u) {
        rosie_str_append(&s, "RECENT_STEPS:\n");
        for (uint32_t i = 0; i < a->snap.trail_count; i++) {
            const RosieAgentTrailItem *t = &a->snap.trail[i];
            rosie_str_append_fmt(&s, "  #%u [%s] %s -> %s\n",
                                 t->step_num, t->channel, t->summary, t->outcome);
        }
    }

    if (a->n_banned_sigs > 0u) {
        rosie_str_append(&s, "FAILED_DO_NOT_REPEAT (already tried with 0 effect): ");
        for (uint32_t i = 0; i < a->n_banned_sigs; i++) {
            if (i > 0u) rosie_str_append(&s, ", ");
            rosie_str_append(&s, a->banned_sigs[i]);
        }
        rosie_str_append(&s, "\n");
    }

    if (a->unchanged_streak >= 1u && a->last_shell_out[0]) {
        rosie_str_append(
            &s,
            "LOOP_GUARD_WARNING: You ALREADY have the command output in LAST_SHELL_OUTPUT above! "
            "Do NOT run the same SHELL command again. Use the output to take the next step or emit DONE now.\n"
        );
    } else if (a->unchanged_streak >= 2u) {
        rosie_str_append(
            &s,
            "LOOP_GUARD_WARNING: The last 2 actions produced 0 visible screen changes! "
            "Do NOT repeat the same action. Try a different channel (FOCUS_WIN, KEY, SCROLL, "
            "FIND_CLICK, SHELL) or ASK the user.\n"
        );
    }

    rosie_str_append(&s, "Decide the single best NEXT action as one JSON object.");
    rosie_strlcpy(out, s.data ? s.data : "", cap);
    rosie_str_clear(&s);
}

static bool agent_is_banned_locked(const RosieAgent *a, const char *sig) {
    for (uint32_t i = 0; i < a->n_banned_sigs; i++) {
        if (strcmp(a->banned_sigs[i], sig) == 0) return true;
    }
    return false;
}

static void agent_ban_sig_locked(RosieAgent *a, const char *sig) {
    if (!sig || !*sig || agent_is_banned_locked(a, sig)) return;
    if (a->n_banned_sigs < 8u) {
        rosie_strlcpy(a->banned_sigs[a->n_banned_sigs++], sig, sizeof(a->banned_sigs[0]));
    }
}

/* Invalidate stale visual/text perception whenever URL or window changes so old error pages
 * (e.g. SSL warnings) can NEVER poison subsequent steps on a newly loaded destination page! */
static void agent_invalidate_page_perception_locked(RosieAgent *a) {
    a->last_look_answer[0]    = '\0';
    a->last_read_text[0]      = '\0';
    a->last_look_url[0]       = '\0';
    a->last_look_hash         = 0u;
    a->last_look_win          = 0u;
    a->consecutive_look_count = 0u;
    for (uint32_t i = 0u; i < a->mem.n_regs; i++) {
        if (strcmp(a->mem.regs[i].key, "visual_answer") == 0) {
            a->mem.regs[i].status   = ROSIE_REG_STALE;
            a->mem.regs[i].value[0] = '\0';
        }
    }
}

/* Resolve either explicit "x,y" coordinates, a matching DOM/A11y label, or 8B Vision Specialist! */
static bool resolve_point_or_vision(RosieAgent *a, const RosieSceneGraph *scene,
                                    const char *spec, int32_t *x_out, int32_t *y_out) {
    if (!a || !spec || !*spec || !x_out || !y_out) return false;
    int px = -1, py = -1;
    if (sscanf(spec, " %d , %d", &px, &py) == 2 && px >= 0 && py >= 0) {
        *x_out = px;
        *y_out = py;
        return true;
    }
    if (scene) {
        const RosieSceneNode *hit = rosie_scene_find_label(scene, spec, ROSIE_ROLE_UNKNOWN);
        if (hit) {
            *x_out = hit->rect.x + hit->rect.w / 2;
            *y_out = hit->rect.y + hit->rect.h / 2;
            return true;
        }
    }
    return a->host.visual_ground &&
           a->host.visual_ground(a->host_ctx, spec, x_out, y_out) &&
           *x_out >= 0 && *y_out >= 0;
}

static void parse_plan_lines(RosieAgent *a, const char *raw) {
    a->n_plan_steps = 0u;
    a->plan_idx = 0u;
    if (!raw || !*raw) return;

    /* Reject JSON replies if a mock/model returned an action instead of a checklist */
    const char *trim = raw;
    while (*trim && isspace((unsigned char)*trim)) trim++;
    if (*trim == '{') return;

    const char *p = raw;
    while (*p && a->n_plan_steps < ROSIE_LEDGER_MAX_MILESTONES) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[256];
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = '\0';
        rosie_str_trim_inplace(line);

        /* Strip leading list markers ("1. ", "- ", "* ", "[ ] ") */
        char *s = line;
        while (*s && (isdigit((unsigned char)*s) || *s == '.' || *s == ')' || *s == '-' || *s == '*' || *s == ' ')) {
            s++;
        }
        rosie_str_trim_inplace(s);
        if (strlen(s) >= 4u && strchr(s, '{') == NULL) {
            /* Skip meta-only filler steps like "Finish the task" / "Done" (DONE runs after plan!) */
            char low_l[256];
            rosie_strlcpy(low_l, s, sizeof(low_l));
            for (char *q = low_l; *q; q++) *q = (char)tolower((unsigned char)*q);
            bool meta_end = (strncmp(low_l, "finish", 6) == 0 || strncmp(low_l, "done", 4) == 0 ||
                             strncmp(low_l, "complete the task", 17) == 0);
            /* Deduplicate identical consecutive lines */
            bool dup = (a->n_plan_steps > 0u && rosie_str_ieq(a->plan_steps[a->n_plan_steps - 1u], s));
            if (!dup && !meta_end) {
                /* Coalesce consecutive "Report X" / "Report Y" lines into ONE final spoken-report step! */
                bool cur_rep = (strncmp(low_l, "report ", 7) == 0 || strncmp(low_l, "state ", 6) == 0 ||
                                strncmp(low_l, "return ", 7) == 0 || strncmp(low_l, "tell ", 5) == 0);
                if (cur_rep && a->n_plan_steps > 0u) {
                    char prev_l[256];
                    rosie_strlcpy(prev_l, a->plan_steps[a->n_plan_steps - 1u], sizeof(prev_l));
                    for (char *q = prev_l; *q; q++) *q = (char)tolower((unsigned char)*q);
                    bool prev_rep = (strncmp(prev_l, "report ", 7) == 0 || strncmp(prev_l, "state ", 6) == 0 ||
                                     strncmp(prev_l, "return ", 7) == 0 || strncmp(prev_l, "tell ", 5) == 0);
                    if (prev_rep) {
                        const char *rest = strchr(s, ' ');
                        if (rest && rest[1]) {
                            char merged[256];
                            snprintf(merged, sizeof(merged), "%.180s, and %.64s",
                                     a->plan_steps[a->n_plan_steps - 1u], rest + 1);
                            rosie_strlcpy(a->plan_steps[a->n_plan_steps - 1u], merged, sizeof(a->plan_steps[0]));
                            if (!eol) break;
                            p = eol + 1;
                            continue;
                        }
                    }
                }
                rosie_strlcpy(a->plan_steps[a->n_plan_steps++], s, sizeof(a->plan_steps[0]));
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
}

/* Normalize a spoken goal into a collision-free UI-JIT workflow key + extract quoted `$arg0` slot.
 * Hashes the ENTIRE normalized goal with 64-bit FNV-1a and appends `_<8hex>` so two different
 * long goals sharing the same opening phrase ("switch to workspace one...") NEVER collide!
 */
static void derive_workflow_key_and_slots(const char *goal, char *key_out, size_t key_cap,
                                          RosieUiJitSlotBinding *slots, size_t *n_slots_out) {
    if (key_out && key_cap > 0) key_out[0] = '\0';
    if (n_slots_out) *n_slots_out = 0u;
    if (!goal || !key_out || key_cap == 0) return;

    size_t max_prefix = (key_cap > 12u) ? (key_cap - 11u) : (key_cap - 1u);
    size_t k = 0u;
    size_t ns = 0u;
    uint64_t h = 1469598103934665603ULL;
    const char *p = goal;
    while (*p) {
        if ((*p == '"' || *p == '\'') && ns < 2u) {
            char q = *p++;
            const char *end = strchr(p, q);
            if (end && end > p) {
                if (slots) {
                    snprintf(slots[ns].key, sizeof(slots[ns].key), "$arg%zu", ns);
                    size_t vlen = (size_t)(end - p);
                    if (vlen >= sizeof(slots[ns].value)) vlen = sizeof(slots[ns].value) - 1u;
                    memcpy(slots[ns].value, p, vlen);
                    slots[ns].value[vlen] = '\0';
                }
                ns++;
                static const char k_sl[] = "slot";
                for (size_t j = 0; j < 4u; j++) {
                    h = (h ^ (uint64_t)(unsigned char)k_sl[j]) * 1099511628211ULL;
                    if (k < max_prefix) key_out[k++] = k_sl[j];
                }
                p = end + 1;
                continue;
            }
        }
        unsigned char c = (unsigned char)*p++;
        if (isalnum(c)) {
            char lc = (char)tolower(c);
            h = (h ^ (uint64_t)(unsigned char)lc) * 1099511628211ULL;
            if (k < max_prefix) key_out[k++] = lc;
        } else if (k > 0u && key_out[k - 1u] != '_') {
            h = (h ^ (uint64_t)'_') * 1099511628211ULL;
            if (k < max_prefix) key_out[k++] = '_';
        }
    }
    while (k > 0u && key_out[k - 1u] == '_') k--;
    key_out[k] = '\0';
    if (k > 0u && key_cap > 12u) {
        snprintf(key_out + k, key_cap - k, "_%08x", (uint32_t)(h ^ (h >> 32)));
    }
    if (n_slots_out) *n_slots_out = ns;
}

static bool map_ag_to_cu_kind(RosieAgentActionKind ag, RosieCuActionKind *out) {
    switch (ag) {
        case ROSIE_AG_CLICK_A11Y:
        case ROSIE_AG_FIND_CLICK: *out = ROSIE_ACT_CLICK; return true;
        case ROSIE_AG_TYPE:       *out = ROSIE_ACT_TYPE_TEXT; return true;
        case ROSIE_AG_KEY:        *out = ROSIE_ACT_KEY_COMBO; return true;
        case ROSIE_AG_SCROLL:     *out = ROSIE_ACT_SCROLL; return true;
        default: return false;
    }
}

/* ---------- Worker Thread: Hybrid Observe -> AAPT/UI-JIT -> Decide -> Gate -> Act -> Verify ---------- */

static void agent_snapshot_completed_mission_locked(RosieAgent *a) {
    if (!a || !a->snap.goal[0]) return;
    rosie_strlcpy(a->last_completed_goal, a->snap.goal, sizeof(a->last_completed_goal));
    RosieStr ts;
    rosie_str_init(&ts, 256);
    for (uint32_t i = 0u; i < a->snap.trail_count; i++) {
        if (i > 0u) rosie_str_append(&ts, " -> ");
        rosie_str_append(&ts, a->snap.trail[i].summary);
    }
    rosie_strlcpy(a->last_completed_trail, ts.data ? ts.data : "", sizeof(a->last_completed_trail));
    rosie_str_clear(&ts);
}

/* Conversational Ask-Before-Saving & Voice Refinement worker flow (reuses exact ASK/Auto-Listen!). */
static void *agent_skill_author_main(RosieAgent *a) {
    bool is_refine = (a->job_kind == 2);
    RosieSkillStore *store = (RosieSkillStore *)calloc(1u, sizeof(RosieSkillStore));
    if (!store) return NULL;

    char sdir[512] = "";
    if (a->skills_dir[0]) {
        rosie_strlcpy(sdir, a->skills_dir, sizeof(sdir));
    } else {
        char *def = rosie_skills_default_dir();
        if (def) { rosie_strlcpy(sdir, def, sizeof(sdir)); free(def); }
    }
    if (sdir[0]) (void)rosie_skills_load_dir(store, sdir);

    RosieSkill target_sk;
    memset(&target_sk, 0, sizeof(target_sk));
    bool has_target = false;

    if (is_refine) {
        const RosieSkill *found = a->skill_req_arg[0] ? rosie_skills_find(store, a->skill_req_arg) : NULL;
        if (!found && store->count == 1u) found = &store->items[0];
        if (!found) {
            char msg[192];
            if (store->count == 0u) {
                rosie_strlcpy(msg, "You do not have any saved skills yet.", sizeof(msg));
            } else {
                snprintf(msg, sizeof(msg), "I could not find a skill matching %.80s.",
                         a->skill_req_arg[0] ? a->skill_req_arg : "that");
            }
            ag_mutex_lock(&a->mu);
            a->snap.state = ROSIE_AGENT_DONE;
            a->snap.phase = ROSIE_APHASE_DONE;
            rosie_strlcpy(a->snap.status_line, msg, sizeof(a->snap.status_line));
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);
            if (a->host.notify_user) a->host.notify_user(a->host_ctx, "Rosie Skills", msg, false, false);
            free(store);
            return NULL;
        }
        target_sk = *found;
        has_target = true;
    }

    /* Ask-Before-Saving / Ask-What-To-Refine via Rosie's native ASK + Auto-Listen loop! */
    char ask_q[220];
    if (is_refine && has_target) {
        snprintf(ask_q, sizeof(ask_q), "What would you like to change in %.60s — its triggers, steps, or preferences?",
                 target_sk.name);
    } else {
        rosie_strlcpy(ask_q, "What should I name this skill, and what phrase should trigger it?", sizeof(ask_q));
    }

    ag_mutex_lock(&a->mu);
    a->snap.state = ROSIE_AGENT_ASKING;
    a->snap.phase = ROSIE_APHASE_ASKING;
    rosie_strlcpy(a->snap.channel, "Skills", sizeof(a->snap.channel));
    rosie_strlcpy(a->snap.prompt_text, ask_q, sizeof(a->snap.prompt_text));
    rosie_strlcpy(a->snap.status_line, ask_q, sizeof(a->snap.status_line));
    a->reply_pending = false;
    agent_emit_snapshot_locked(a);
    ag_mutex_unlock(&a->mu);

    if (a->host.notify_user) {
        a->host.notify_user(a->host_ctx, "Rosie Skills", ask_q, true, false);
    }

    char user_ans[256] = "";
    ag_mutex_lock(&a->mu);
    while (!a->reply_pending && !atomic_load(&a->stop_req)) {
        ag_cond_wait(&a->cv, &a->mu);
    }
    bool cancelled = atomic_load(&a->stop_req);
    if (!cancelled && a->reply_pending) {
        rosie_strlcpy(user_ans, a->reply_buf, sizeof(user_ans));
        a->reply_pending = false;
    }
    a->snap.prompt_text[0] = '\0';
    if (cancelled || !user_ans[0]) {
        a->snap.state = ROSIE_AGENT_STOPPED;
        a->snap.phase = ROSIE_APHASE_STOPPED;
        rosie_strlcpy(a->snap.status_line, "Skill cancelled", sizeof(a->snap.status_line));
        agent_emit_snapshot_locked(a);
        ag_mutex_unlock(&a->mu);
        free(store);
        return NULL;
    }
    a->snap.state = ROSIE_AGENT_RUNNING;
    a->snap.phase = ROSIE_APHASE_THINKING;
    rosie_strlcpy(a->snap.status_line, is_refine ? "Updating skill" : "Saving skill", sizeof(a->snap.status_line));
    agent_emit_snapshot_locked(a);
    ag_mutex_unlock(&a->mu);

    /* Distill / refine into clean coordinate-free Markdown via resident LLM */
    char *uprompt = (char *)calloc(1u, 3600u);
    char *md_out  = (char *)calloc(1u, 3600u);
    bool saved = false;
    RosieSkill authored;
    memset(&authored, 0, sizeof(authored));

    if (uprompt && md_out && a->host.decide_next) {
        if (is_refine && has_target) {
            rosie_skills_build_refine_prompt(&target_sk, user_ans, uprompt, 3600u);
        } else {
            char hint_combined[512];
            if (a->skill_req_arg[0]) {
                snprintf(hint_combined, sizeof(hint_combined), "%.240s (%.240s)", user_ans, a->skill_req_arg);
            } else {
                rosie_strlcpy(hint_combined, user_ans, sizeof(hint_combined));
            }
            rosie_skills_build_distill_prompt(a->last_completed_goal, a->last_completed_trail,
                                              hint_combined, uprompt, 3600u);
        }

        if (a->host.decide_next(a->host_ctx, rosie_skills_author_system_prompt(), uprompt, md_out, 3600u) &&
            rosie_skills_parse_md(md_out, is_refine ? target_sk.slug : NULL,
                                  is_refine ? target_sk.path : NULL, &authored)) {
            if (!is_refine || !authored.path[0]) {
                char fn[80];
                snprintf(fn, sizeof(fn), "%s.md", authored.slug);
                char *fp = rosie_fs_join(sdir[0] ? sdir : ".", fn);
                if (fp) {
                    rosie_strlcpy(authored.path, fp, sizeof(authored.path));
                    free(fp);
                }
            }
            saved = rosie_skills_save_file(&authored);
        }
    }
    free(uprompt);
    free(md_out);
    free(store);

    char done_msg[220];
    if (saved) {
        if (is_refine) {
            snprintf(done_msg, sizeof(done_msg), "Updated skill %.64s.", authored.name);
        } else if (authored.n_triggers > 0u) {
            snprintf(done_msg, sizeof(done_msg), "Saved skill %.50s. Say %.64s anytime.",
                     authored.name, authored.triggers[0]);
        } else {
            snprintf(done_msg, sizeof(done_msg), "Saved skill %.64s.", authored.name);
        }
    } else {
        rosie_strlcpy(done_msg, "Could not save the skill right now.", sizeof(done_msg));
    }

    ag_mutex_lock(&a->mu);
    a->snap.state = saved ? ROSIE_AGENT_DONE : ROSIE_AGENT_FAILED;
    a->snap.phase = saved ? ROSIE_APHASE_DONE : ROSIE_APHASE_FAILED;
    rosie_strlcpy(a->snap.channel, "Skills", sizeof(a->snap.channel));
    rosie_strlcpy(a->snap.status_line, done_msg, sizeof(a->snap.status_line));
    agent_emit_snapshot_locked(a);
    ag_mutex_unlock(&a->mu);
    if (a->host.notify_user) a->host.notify_user(a->host_ctx, "Rosie Skills", done_msg, false, false);
    return NULL;
}

/* Detect simple single-clause goals (e.g. "Click Export Report", "Open youtube.com") so we can
 * skip the Step-0 checklist LLM call and jump straight into Step 1 (~0.5-0.8s faster!). */
static bool goal_is_single_clause(const char *goal) {
    if (!goal || !*goal) return false;
    size_t len = strlen(goal);
    if (len > 72u) return false;
    char low[80];
    for (size_t i = 0u; i < len; i++) low[i] = (char)tolower((unsigned char)goal[i]);
    low[len] = '\0';
    if (strchr(low, ',') || strchr(low, ';') || strchr(low, '\n') || strstr(low, "->")) return false;
    if (strstr(low, " then ") || strstr(low, " and ") || strstr(low, " after ") ||
        strstr(low, " first ") || strstr(low, " next ")) return false;
    return true;
}

static void agent_persist_queue_locked(const RosieAgent *a) {
    if (a && a->queue_path[0] && a->queue.n_tasks > 0u) {
        (void)rosie_cu_queue_save(&a->queue, a->queue_path);
    }
}

static void agent_sync_queue_snap_locked(RosieAgent *a) {
    if (!a) return;
    a->snap.phase_total           = a->queue.n_tasks;
    a->snap.queue_checkpoint_mode = a->queue.checkpoint_mode;
    const RosieSubTask *cur = rosie_cu_queue_current_const(&a->queue);
    if (cur) {
        a->snap.phase_idx = a->queue.active_idx + 1u;
        rosie_strlcpy(a->snap.phase_title, cur->title, sizeof(a->snap.phase_title));
        rosie_strlcpy(a->active_phase_goal, cur->goal, sizeof(a->active_phase_goal));
    } else {
        a->snap.phase_idx = a->queue.n_tasks;
        a->snap.phase_title[0] = '\0';
    }
}

/* Milestone 19.5: Fluent Natural-Language Mid-Flight Steering Controller.
 * Classifies any natural user remark (EN/TR/any language) into structured queue control
 * (add phase, replan tail, skip, retry, pause, resume, approve, stop, or in-place adjust).
 * Returns: 0 = continue current phase/wait, 1 = phase changed (break inner loop), 2 = stopped.
 */
static int agent_process_pending_steer(RosieAgent *a, uint32_t cur_step,
                                       bool *mission_finished_or_aborted) {
    if (!a) return 0;
    char msg[384] = "";
    char sprompt[1400] = "";

    ag_mutex_lock(&a->mu);
    if (!a->steer_pending) {
        ag_mutex_unlock(&a->mu);
        return 0;
    }
    rosie_strlcpy(msg, a->pending_steer_msg, sizeof(msg));
    a->steer_pending = false;
    a->pending_steer_msg[0] = '\0';
    (void)rosie_cu_queue_build_steer_prompt(&a->queue, msg, sprompt, sizeof(sprompt));
    ag_mutex_unlock(&a->mu);

    char raw[384] = "";
    if (a->host.decide_next) {
        (void)a->host.decide_next(a->host_ctx, rosie_cu_queue_steer_prompt(),
                                  sprompt, raw, sizeof(raw));
    }
    RosieSteerIntent si;
    (void)rosie_cu_queue_parse_steer_intent(raw, msg, &si);

    ag_mutex_lock(&a->mu);
    switch (si.kind) {
        case ROSIE_STEER_ADD_PHASE: {
            a->steer_notes[0] = '\0';
            const char *add_goal  = si.arg[0] ? si.arg : msg;
            const char *add_title = si.title[0] ? si.title : NULL;
            if (rosie_cu_queue_add_task(&a->queue, add_title, add_goal, NULL, ROSIE_QUEUE_DEFAULT_BUDGET)) {
                uint32_t tot_b = 0u;
                for (uint32_t qi = 0u; qi < a->queue.n_tasks; qi++) tot_b += a->queue.tasks[qi].step_budget;
                if (tot_b > a->snap.max_steps) {
                    a->snap.max_steps = (tot_b <= ROSIE_AGENT_MAX_STEPS) ? tot_b : ROSIE_AGENT_MAX_STEPS;
                }
                agent_sync_queue_snap_locked(a);
                agent_persist_queue_locked(a);
                char notice[180];
                snprintf(notice, sizeof(notice), "Added phase %u: %.110s",
                         a->queue.n_tasks, a->queue.tasks[a->queue.n_tasks - 1u].title);
                rosie_strlcpy(a->snap.last_notice, notice, sizeof(a->snap.last_notice));
                agent_push_trail_locked(a, cur_step, "Queue", notice, "added", true);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                if (a->host.notify_user) {
                    a->host.notify_user(a->host_ctx, "Rosie Queue", notice, false, false);
                }
                return 0;
            }
            ag_mutex_unlock(&a->mu);
            return 0;
        }

        case ROSIE_STEER_REPLAN_TAIL: {
            a->steer_notes[0] = '\0';
            rosie_cu_queue_absorb_ledger(&a->queue, &a->ledger);
            const char *new_dir = si.arg[0] ? si.arg : msg;
            char rprompt[1600] = "";
            (void)rosie_cu_queue_build_replan_prompt(&a->queue, new_dir, rprompt, sizeof(rprompt));
            ag_mutex_unlock(&a->mu);

            char rraw[1536] = "";
            bool got_rp = a->host.decide_next &&
                          a->host.decide_next(a->host_ctx, rosie_cu_queue_splitter_prompt(),
                                              rprompt, rraw, sizeof(rraw));

            ag_mutex_lock(&a->mu);
            uint32_t repl_n = got_rp ? rosie_cu_queue_replan_tail(&a->queue, rraw) : 0u;
            if (repl_n == 0u) {
                uint32_t keep = (a->queue.active_idx < a->queue.n_tasks) ? a->queue.active_idx : a->queue.n_tasks;
                a->queue.n_tasks = keep;
                (void)rosie_cu_queue_add_task(&a->queue, si.title[0] ? si.title : NULL,
                                              new_dir, NULL, ROSIE_QUEUE_DEFAULT_BUDGET);
                for (uint32_t qi = 0u; qi < a->queue.n_tasks; qi++) a->queue.tasks[qi].id = qi + 1u;
            }
            uint32_t tot_b = 0u;
            for (uint32_t qi = 0u; qi < a->queue.n_tasks; qi++) tot_b += a->queue.tasks[qi].step_budget;
            if (tot_b > a->snap.max_steps) {
                a->snap.max_steps = (tot_b <= ROSIE_AGENT_MAX_STEPS) ? tot_b : ROSIE_AGENT_MAX_STEPS;
            }
            a->pause_req = false;
            a->confirm_answered = false;
            agent_sync_queue_snap_locked(a);
            agent_persist_queue_locked(a);
            char notice[180];
            const RosieSubTask *ncur = rosie_cu_queue_current_const(&a->queue);
            snprintf(notice, sizeof(notice), "Replanned -> %.120s", ncur ? ncur->title : new_dir);
            rosie_strlcpy(a->snap.last_notice, notice, sizeof(a->snap.last_notice));
            rosie_strlcpy(a->snap.status_line, notice, sizeof(a->snap.status_line));
            agent_push_trail_locked(a, cur_step, "Queue", notice, "replan", true);
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);
            if (a->host.notify_user) {
                a->host.notify_user(a->host_ctx, "Rosie Plan Updated", notice, false, false);
            }
            return 1;
        }

        case ROSIE_STEER_SKIP_PHASE: {
            a->steer_notes[0] = '\0';
            rosie_cu_queue_absorb_ledger(&a->queue, &a->ledger);
            rosie_cu_queue_skip_current(&a->queue, "Skipped by natural steering");
            (void)rosie_cu_queue_advance(&a->queue);
            a->pause_req = false;
            agent_sync_queue_snap_locked(a);
            agent_persist_queue_locked(a);
            agent_push_trail_locked(a, cur_step, "Queue", "Skipped phase", "skipped", true);
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);
            return 1;
        }

        case ROSIE_STEER_RETRY_PHASE: {
            a->steer_notes[0] = '\0';
            rosie_cu_queue_absorb_ledger(&a->queue, &a->ledger);
            rosie_cu_queue_retry_current(&a->queue);
            a->pause_req = false;
            agent_persist_queue_locked(a);
            agent_push_trail_locked(a, cur_step, "Queue", "Retrying phase", "retry", true);
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);
            return 1;
        }

        case ROSIE_STEER_PAUSE:
            a->steer_notes[0] = '\0';
            a->pause_req = true;
            ag_mutex_unlock(&a->mu);
            return 0;

        case ROSIE_STEER_RESUME:
        case ROSIE_STEER_APPROVE:
            a->steer_notes[0] = '\0';
            a->pause_req = false;
            a->confirm_approved = true;
            a->confirm_answered = true;
            ag_mutex_unlock(&a->mu);
            return 0;

        case ROSIE_STEER_STOP:
            a->steer_notes[0] = '\0';
            atomic_store(&a->stop_req, true);
            a->snap.state = ROSIE_AGENT_STOPPED;
            rosie_strlcpy(a->snap.status_line, "Stopped by user", sizeof(a->snap.status_line));
            agent_persist_queue_locked(a);
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);
            if (mission_finished_or_aborted) *mission_finished_or_aborted = true;
            return 2;

        case ROSIE_STEER_ADJUST:
        default:
            rosie_strlcpy(a->steer_notes, si.arg[0] ? si.arg : msg, sizeof(a->steer_notes));
            a->pause_req           = false;
            a->snap.yielded_to_user = false;
            a->unchanged_streak    = 0u;
            a->n_banned_sigs       = 0u;
            a->ledger.n_dead_pairs = 0u;
            a->recovery_hint[0]    = '\0';
            agent_push_trail_locked(a, cur_step, "Steer", a->steer_notes, "adjusted", true);
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);
            return 0;
    }
}

static void *agent_worker_main(void *arg) {
    RosieAgent *a = (RosieAgent *)arg;
    if (a->job_kind == 1 || a->job_kind == 2) {
        return agent_skill_author_main(a);
    }

    RosieSceneGraph *scene = (RosieSceneGraph *)calloc(1u, sizeof(RosieSceneGraph));
    if (!scene) return NULL;

    /* Milestone 15: Live Semantic Markdown Skills matching (<1 ms trigger -> semantic catalog fallback) */
    char skill_catalog[640] = "";
    if (a->job_kind == 0) {
        char sdir[512] = "";
        if (a->skills_dir[0]) rosie_strlcpy(sdir, a->skills_dir, sizeof(sdir));
        else {
            char *def = rosie_skills_default_dir();
            if (def) { rosie_strlcpy(sdir, def, sizeof(sdir)); free(def); }
        }
        if (sdir[0]) {
            RosieSkillStore *store = (RosieSkillStore *)calloc(1u, sizeof(RosieSkillStore));
            if (store && rosie_skills_load_dir(store, sdir) > 0u) {
                RosieSkillMatch sm;
                if (rosie_skills_match_trigger(store, a->snap.goal, &sm)) {
                    const RosieSkill *sk = &store->items[sm.skill_idx];
                    rosie_skills_render_playbook(sk, &sm, a->active_skill_playbook, sizeof(a->active_skill_playbook));
                    ag_mutex_lock(&a->mu);
                    snprintf(a->snap.status_line, sizeof(a->snap.status_line), "Using %.64s", sk->name);
                    agent_emit_snapshot_locked(a);
                    ag_mutex_unlock(&a->mu);
                } else {
                    rosie_skills_format_catalog(store, skill_catalog, sizeof(skill_catalog));
                }
            }
            free(store);
        }
    }

    /* Milestone 19: Hierarchical Mission Splitting into Manageable Sub-Tasks (`RosieTaskQueue`)!
     * Short single-phase goals bypass the splitter at 0 ms overhead; complex/explicit goals split cleanly! */
    if (a->job_kind == 0) {
        ag_mutex_lock(&a->mu);
        rosie_cu_queue_init(&a->queue, a->snap.goal, a->checkpoint_mode_req);
        uint32_t exp_n = rosie_cu_queue_parse_explicit(&a->queue, a->snap.goal);
        bool want_llm_split = (exp_n == 0u) && !a->active_skill_playbook[0] &&
                              (a->force_split_req ||
                               (a->host.task_auto_split && rosie_cu_queue_should_split(a->snap.goal)));
        ag_mutex_unlock(&a->mu);

        if (want_llm_split && a->host.decide_next && !atomic_load(&a->stop_req)) {
            ag_mutex_lock(&a->mu);
            a->snap.phase = ROSIE_APHASE_PLANNING;
            rosie_strlcpy(a->snap.status_line, "Splitting mission into manageable phases", sizeof(a->snap.status_line));
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);

            char split_raw[1536] = "";
            if (a->host.decide_next(a->host_ctx, rosie_cu_queue_splitter_prompt(),
                                    a->snap.goal, split_raw, sizeof(split_raw))) {
                RosieTaskQueue tmp_q;
                rosie_cu_queue_init(&tmp_q, a->snap.goal, a->checkpoint_mode_req);
                if (rosie_cu_queue_parse_llm_phases(&tmp_q, split_raw) > 0u) {
                    ag_mutex_lock(&a->mu);
                    /* Preserve any tasks dynamically appended via rosie_agent_add_subtask() during splitting! */
                    for (uint32_t di = 0u; di < a->queue.n_tasks; di++) {
                        (void)rosie_cu_queue_add_task(&tmp_q, a->queue.tasks[di].title,
                                                      a->queue.tasks[di].goal,
                                                      a->queue.tasks[di].expected_output,
                                                      a->queue.tasks[di].step_budget);
                    }
                    a->queue = tmp_q;
                    ag_mutex_unlock(&a->mu);
                }
            }
        }

        ag_mutex_lock(&a->mu);
        if (a->queue.n_tasks == 0u) {
            (void)rosie_cu_queue_add_task(&a->queue, NULL, a->snap.goal, NULL, a->snap.max_steps);
        } else if (a->queue.n_tasks > 1u) {
            uint32_t total_budget = 0u;
            for (uint32_t i = 0u; i < a->queue.n_tasks; i++) total_budget += a->queue.tasks[i].step_budget;
            if (total_budget > a->snap.max_steps) {
                a->snap.max_steps = (total_budget <= ROSIE_AGENT_MAX_STEPS) ? total_budget : ROSIE_AGENT_MAX_STEPS;
            }
        }
        agent_sync_queue_snap_locked(a);
        agent_persist_queue_locked(a);
        ag_mutex_unlock(&a->mu);
    } else {
        /* Resuming persisted queue: ensure max_steps accommodates remaining phase budgets */
        ag_mutex_lock(&a->mu);
        uint32_t rem_budget = 0u;
        for (uint32_t i = a->queue.active_idx; i < a->queue.n_tasks; i++) {
            if (a->queue.tasks[i].status != ROSIE_TASK_DONE &&
                a->queue.tasks[i].status != ROSIE_TASK_SKIPPED) {
                rem_budget += a->queue.tasks[i].step_budget;
            }
        }
        if (rem_budget > a->snap.max_steps) {
            a->snap.max_steps = (rem_budget <= ROSIE_AGENT_MAX_STEPS) ? rem_budget : ROSIE_AGENT_MAX_STEPS;
        }
        agent_sync_queue_snap_locked(a);
        ag_mutex_unlock(&a->mu);
    }

    char last_phase_done_msg[220] = "All phases completed.";

    /* Outer Hierarchical Phase Supervisor Loop (runs 1 iteration for single-phase goals, N for split missions!) */
    for (;;) {
        ag_mutex_lock(&a->mu);
        if (atomic_load(&a->stop_req)) {
            a->snap.state = ROSIE_AGENT_STOPPED;
            rosie_strlcpy(a->snap.status_line, "Stopped by user", sizeof(a->snap.status_line));
            agent_persist_queue_locked(a);
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);
            break;
        }
        while (a->queue.active_idx < a->queue.n_tasks &&
               (a->queue.tasks[a->queue.active_idx].status == ROSIE_TASK_DONE ||
                a->queue.tasks[a->queue.active_idx].status == ROSIE_TASK_SKIPPED)) {
            a->queue.active_idx++;
        }
        RosieSubTask *cur_phase = rosie_cu_queue_current(&a->queue);
        if (!cur_phase) {
            agent_sync_queue_snap_locked(a);
            agent_persist_queue_locked(a);
            agent_snapshot_completed_mission_locked(a);
            a->snap.state = ROSIE_AGENT_DONE;
            a->snap.phase = ROSIE_APHASE_DONE;
            rosie_strlcpy(a->snap.channel, "Done", sizeof(a->snap.channel));
            rosie_strlcpy(a->snap.status_line, last_phase_done_msg, sizeof(a->snap.status_line));
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);
            if (a->host.notify_user) {
                a->host.notify_user(a->host_ctx, "Rosie Finished", last_phase_done_msg, false, false);
            }
            break;
        }

        bool is_multi_phase = (a->queue.n_tasks > 1u);
        rosie_cu_queue_mark_running(&a->queue);
        agent_sync_queue_snap_locked(a);
        char phase_goal[512];
        rosie_strlcpy(phase_goal, cur_phase->goal, sizeof(phase_goal));
        uint32_t phase_budget = is_multi_phase ? cur_phase->step_budget : a->snap.max_steps;
        if (phase_budget < 4u) phase_budget = 4u;
        uint32_t phase_steps_taken = 0u;

        /* Fresh per-phase local context seeded with ALL verified carried-over queue facts! */
        a->n_plan_steps        = 0u;
        a->plan_idx            = 0u;
        a->unchanged_streak    = 0u;
        a->backstep_count      = 0u;
        a->watch_streak        = 0u;
        a->consecutive_look_count   = 0u;
        a->consecutive_scroll_count = 0u;
        a->same_url_act_sig[0]      = '\0';
        a->same_url_act_url[0]      = '\0';
        a->same_url_act_count       = 0u;
        a->same_url_elem_id         = 0u;
        a->same_url_elem_count      = 0u;
        a->last_obs_url[0]          = '\0';
        a->last_obs_win             = 0u;
        agent_invalidate_page_perception_locked(a);
        a->n_banned_sigs       = 0u;
        a->read_nudge_sent     = false;
        a->done_reject_count   = 0u;
        a->had_mutating_action = false;
        a->last_mutating_ok    = false;
        a->escalated_last_step = false;
        a->cycle_triggered     = false;
        a->phase_skip_req      = false;
        a->phase_retry_req     = false;
        a->last_typed_text[0]  = '\0';
        a->last_act_sig[0]     = '\0';
        a->last_act_ok         = false;
        a->last_shell_out[0]   = '\0';
        a->last_read_text[0]   = '\0';
        a->last_diff_text[0]   = '\0';
        rosie_cu_ledger_init(&a->ledger);
        rosie_cu_queue_seed_ledger(&a->queue, &a->ledger);
        a->snap.ledger_facts = a->ledger.n_facts;
        if (is_multi_phase) {
            snprintf(a->snap.status_line, sizeof(a->snap.status_line),
                     "Phase %u/%u: %.140s", a->queue.active_idx + 1u, a->queue.n_tasks, cur_phase->title);
        }
        agent_persist_queue_locked(a);
        agent_emit_snapshot_locked(a);
        ag_mutex_unlock(&a->mu);

        /* Step 0 (Per-Phase): Fast 1-shot Goal-to-Checklist Decomposition (skipped on simple 1-clause goals!) */
        if (!a->active_skill_playbook[0] && goal_is_single_clause(phase_goal)) {
            ag_mutex_lock(&a->mu);
            rosie_strlcpy(a->plan_steps[0], phase_goal, sizeof(a->plan_steps[0]));
            a->n_plan_steps = 1u;
            a->plan_idx     = 0u;
            rosie_cu_ledger_add_milestone(&a->ledger, a->plan_steps[0]);
            ag_mutex_unlock(&a->mu);
        } else if (a->host.decide_next && !atomic_load(&a->stop_req)) {
            ag_mutex_lock(&a->mu);
            a->snap.phase = ROSIE_APHASE_PLANNING;
            if (!a->active_skill_playbook[0]) {
                rosie_strlcpy(a->snap.status_line, "Planning steps", sizeof(a->snap.status_line));
                agent_emit_snapshot_locked(a);
            }
            ag_mutex_unlock(&a->mu);

            char plan_prompt[2400];
            if (a->active_skill_playbook[0]) {
                snprintf(plan_prompt, sizeof(plan_prompt),
                         "USER GOAL: %.480s\n\nMATCHED_SKILL_PLAYBOOK:\n%.1200s",
                         phase_goal, a->active_skill_playbook);
            } else if (is_multi_phase) {
                char qh[700] = "";
                ag_mutex_lock(&a->mu);
                (void)rosie_cu_queue_format_handoff(&a->queue, qh, sizeof(qh));
                ag_mutex_unlock(&a->mu);
                snprintf(plan_prompt, sizeof(plan_prompt),
                         "USER GOAL: %.480s\n\n%.700s", phase_goal, qh);
            } else if (skill_catalog[0]) {
                snprintf(plan_prompt, sizeof(plan_prompt),
                         "USER GOAL: %.480s\n\nAVAILABLE_SKILLS (use if relevant):\n%.512s",
                         phase_goal, skill_catalog);
            } else {
                snprintf(plan_prompt, sizeof(plan_prompt), "USER GOAL: %.480s", phase_goal);
            }
            char plan_raw[1536] = "";
            if (a->host.decide_next(a->host_ctx, k_agent_plan_prompt, plan_prompt, plan_raw, sizeof(plan_raw))) {
                ag_mutex_lock(&a->mu);
                parse_plan_lines(a, plan_raw);
                for (uint32_t mi = 0u; mi < a->n_plan_steps; mi++) {
                    rosie_cu_ledger_add_milestone(&a->ledger, a->plan_steps[mi]);
                }
                ag_mutex_unlock(&a->mu);
            }
        }

        bool mission_finished_or_aborted = false;

        for (;;) {
        ag_mutex_lock(&a->mu);
        while (a->pause_req && !a->steer_pending && !atomic_load(&a->stop_req)) {
            a->snap.state = ROSIE_AGENT_PAUSED;
            rosie_strlcpy(a->snap.status_line, "Paused — say 'resume agent' or press Enter", sizeof(a->snap.status_line));
            agent_emit_snapshot_locked(a);
            ag_cond_wait(&a->cv, &a->mu);
        }
        if (a->steer_pending && !atomic_load(&a->stop_req)) {
            uint32_t st_step = a->snap.step;
            ag_mutex_unlock(&a->mu);
            int sr = agent_process_pending_steer(a, st_step, &mission_finished_or_aborted);
            if (sr == 2 || sr == 1) break;
            continue;
        }
        if (atomic_load(&a->stop_req)) {
            a->snap.state = ROSIE_AGENT_STOPPED;
            rosie_strlcpy(a->snap.status_line, "Stopped by user", sizeof(a->snap.status_line));
            agent_persist_queue_locked(a);
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);
            mission_finished_or_aborted = true;
            break;
        }
        if (a->phase_skip_req) {
            a->phase_skip_req = false;
            rosie_cu_queue_absorb_ledger(&a->queue, &a->ledger);
            rosie_cu_queue_skip_current(&a->queue, "Skipped by user");
            (void)rosie_cu_queue_advance(&a->queue);
            agent_sync_queue_snap_locked(a);
            agent_persist_queue_locked(a);
            agent_push_trail_locked(a, a->snap.step, "Queue", "Skipped phase", "skipped", true);
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);
            break;
        }
        if (a->phase_retry_req) {
            a->phase_retry_req = false;
            rosie_cu_queue_absorb_ledger(&a->queue, &a->ledger);
            rosie_cu_queue_retry_current(&a->queue);
            agent_persist_queue_locked(a);
            agent_push_trail_locked(a, a->snap.step, "Queue", "Retrying phase", "retry", true);
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);
            break;
        }
        if (phase_steps_taken >= phase_budget || a->snap.step >= ROSIE_AGENT_MAX_STEPS) {
            rosie_cu_queue_absorb_ledger(&a->queue, &a->ledger);
            RosieSubTask *pt = rosie_cu_queue_current(&a->queue);
            if (a->queue.n_tasks > 1u && pt && pt->retries < pt->max_retries &&
                a->snap.step + 4u <= ROSIE_AGENT_MAX_STEPS) {
                rosie_cu_queue_retry_current(&a->queue);
                rosie_strlcpy(a->recovery_hint,
                              "Phase retry: previous attempt hit step budget — check CARRIED_FACTS and take the direct path!",
                              sizeof(a->recovery_hint));
                agent_persist_queue_locked(a);
                agent_push_trail_locked(a, a->snap.step, "Queue", "Auto-retrying phase", "retry", false);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                break;
            }
            rosie_cu_queue_fail_current(&a->queue, "Reached step cap", phase_steps_taken);
            agent_persist_queue_locked(a);
            a->snap.state = ROSIE_AGENT_FAILED;
            snprintf(a->snap.status_line, sizeof(a->snap.status_line),
                     "Reached step cap (%u) — use 'rosie agent resume-queue' or 'retry'", a->snap.max_steps);
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);
            if (a->host.notify_user) {
                a->host.notify_user(a->host_ctx, "Rosie Agent Paused", a->snap.status_line, false, false);
            }
            mission_finished_or_aborted = true;
            break;
        }

        a->snap.step++;
        phase_steps_taken++;
        uint32_t cur_step = a->snap.step;
        a->snap.state = ROSIE_AGENT_RUNNING;
        rosie_strlcpy(a->snap.channel, "Observe", sizeof(a->snap.channel));
        snprintf(a->snap.status_line, sizeof(a->snap.status_line), "Reading desktop & A11y tree...");
        agent_emit_snapshot_locked(a);
        ag_mutex_unlock(&a->mu);

        /* 1) Observe desktop (Open Windows + A11y Tree + Tile Diff + Clipboard) */
        char win_list[768] = "";
        char clip_buf[160] = "";
        uint32_t pre_changed = 0u;
        memset(scene, 0, sizeof(*scene));
        if (a->host.list_windows)   a->host.list_windows(a->host_ctx, win_list, sizeof(win_list));
        if (a->host.read_clipboard) a->host.read_clipboard(a->host_ctx, clip_buf, sizeof(clip_buf));
        if (a->host.capture_scene)  a->host.capture_scene(a->host_ctx, scene, &pre_changed);

        /* Automatic Perception Invalidation: whenever the live URL or active window changes,
         * wipe stale LOOK/READ_SCREEN text so old error pages NEVER haunt new navigations! */
        {
            ag_mutex_lock(&a->mu);
            bool url_changed = (a->last_obs_url[0] && scene->url[0] &&
                                strcmp(a->last_obs_url, scene->url) != 0);
            bool win_changed = (a->last_obs_win != 0u && scene->win_id != 0u &&
                                a->last_obs_win != scene->win_id);
            if (url_changed || win_changed) {
                agent_invalidate_page_perception_locked(a);
                a->same_url_act_count       = 0u;
                a->consecutive_scroll_count = 0u;
            }
            if (scene->url[0])    rosie_strlcpy(a->last_obs_url, scene->url, sizeof(a->last_obs_url));
            if (scene->win_id != 0u) a->last_obs_win = scene->win_id;
            bool need_auto_look = (a->host.look_screen != NULL &&
                                   a->last_look_answer[0] == '\0' &&
                                   !rosie_cu_app_is_terminal(scene->app_id) &&
                                   (scene->page_restricted ||
                                    (scene->n_nodes == 0u && (scene->app_id[0] != '\0' || scene->url[0] != '\0'))));
            ag_mutex_unlock(&a->mu);

            /* Universal Auto-Visual Fallback on restricted browser pages OR any 0-A11y native desktop app
             * (Blender, GIMP, games, Electron/Qt/Vulkan canvases): one crisp 1440px+OCR look so the
             * planner immediately sees the live screen instead of flailing blindly! */
            if (need_auto_look && !atomic_load(&a->stop_req)) {
                char auto_ans[512] = "";
                const char *auto_q = scene->url[0]
                    ? "Briefly state what page, error, or canvas content is shown on screen."
                    : "Briefly describe the active application window, main panels, toolbars, and visible text on screen.";
                if (a->host.look_screen(a->host_ctx, auto_q, NULL, auto_ans, sizeof(auto_ans)) && auto_ans[0]) {
                    ag_mutex_lock(&a->mu);
                    rosie_strlcpy(a->last_look_answer, auto_ans, sizeof(a->last_look_answer));
                    rosie_strlcpy(a->last_read_text, auto_ans, sizeof(a->last_read_text));
                    rosie_strlcpy(a->last_look_url, scene->url, sizeof(a->last_look_url));
                    a->last_look_hash = scene->structural_hash;
                    a->last_look_win  = scene->win_id;
                    ag_mutex_unlock(&a->mu);
                }
            }
        }
        if (a->host.bridges) {
            RosieBridgeEvent bev;
            if (rosie_bridges_poll_event(a->host.bridges, &bev) && bev.summary[0]) {
                ag_mutex_lock(&a->mu);
                (void)rosie_cu_ledger_ingest_text(&a->ledger, bev.provider[0] ? bev.provider : "bridge", bev.summary);
                a->snap.ledger_facts = a->ledger.n_facts;
                rosie_strlcpy(a->snap.last_notice, bev.summary, sizeof(a->snap.last_notice));
                agent_push_trail_locked(a, cur_step, "Event", bev.summary, "event", true);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                if (a->host.notify_user) {
                    a->host.notify_user(a->host_ctx, "Rosie Bridge Event", bev.summary, false, false);
                }
            }
        }
        uint64_t node_hash_before = rosie_uijit_fingerprint_node(scene);
        uint64_t now_us = (uint64_t)rosie_time_monotonic_us();

        /* 1b) Drop B — AAPT < 50 us Anticipatory Policy Tree (0 LLM calls on matched events!) */
        RosieAaptDecision aapt_dec = rosie_aapt_evaluate(&a->aapt, scene, NULL, now_us);
        if (aapt_dec.matched) {
            if (aapt_dec.act_kind == ROSIE_AAPT_ACT_HUD_NOTIFY) {
                ag_mutex_lock(&a->mu);
                rosie_strlcpy(a->snap.last_notice, aapt_dec.message, sizeof(a->snap.last_notice));
                rosie_strlcpy(a->snap.status_line, aapt_dec.message, sizeof(a->snap.status_line));
                a->snap.tool_hits++;
                agent_push_trail_locked(a, cur_step, "AAPT", aapt_dec.message, "notified", true);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                if (a->host.notify_user) {
                    a->host.notify_user(a->host_ctx, "Rosie Milestone", aapt_dec.message, false, false);
                }
                continue;
            }
            if (aapt_dec.act_kind == ROSIE_AAPT_ACT_KEY_COMBO && a->host.input && a->host.input->key_combo) {
                bool kok = a->host.input->key_combo(aapt_dec.action.text);
                ag_mutex_lock(&a->mu);
                a->snap.tool_hits++;
                agent_push_trail_locked(a, cur_step, "AAPT", aapt_dec.action.text, kok ? "ok" : "err", kok);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                continue;
            }
        }

        /* 1c) Drop C — UI-JIT Guarded Fast-Path Replay (0 LLM calls, 0% drift, single-step deopt!) */
        RosieAgentAction act;
        memset(&act, 0, sizeof(act));
        bool from_uijit = false;
        if (a->workflow_key[0] && a->deopt_edge_id == 0u) {
            RosieJitStepResult jr = rosie_uijit_step_compiled(
                &a->uijit, a->workflow_key, a->jit_step_ord, scene, a->jit_slots, a->n_jit_slots
            );
            if (jr.status == ROSIE_JIT_STEP_READY) {
                from_uijit = true;
                rosie_strlcpy(act.thought, "UI-JIT compiled fast-path", sizeof(act.thought));
                if (jr.action_out.kind == ROSIE_ACT_CLICK && jr.action_out.som_id > 0u) {
                    act.kind = ROSIE_AG_CLICK_A11Y;
                    act.a11y_id = jr.action_out.som_id;
                } else if (jr.action_out.kind == ROSIE_ACT_TYPE_TEXT && a->n_jit_slots > 0u) {
                    act.kind = ROSIE_AG_TYPE;
                    rosie_strlcpy(act.arg1, jr.action_out.text, sizeof(act.arg1));
                } else if (jr.action_out.kind == ROSIE_ACT_KEY_COMBO) {
                    act.kind = ROSIE_AG_KEY;
                    rosie_strlcpy(act.arg1, jr.action_out.text, sizeof(act.arg1));
                } else {
                    from_uijit = false;
                }
            } else if (jr.status == ROSIE_JIT_DEOPT_SINGLE_STEP) {
                a->deopt_edge_id = jr.edge_id;
                snprintf(a->recovery_hint, sizeof(a->recovery_hint),
                         "UI-JIT single-step deopt (%s) — locate moved element to self-heal edge!",
                         jr.reason ? jr.reason : "guard");
            }
        }

        if (!from_uijit) {
            ag_mutex_lock(&a->mu);
            rosie_strlcpy(a->snap.active_app, scene->app_id[0] ? scene->app_id : "desktop", sizeof(a->snap.active_app));
            char prompt_buf[6144];
            build_step_prompt(a, win_list, clip_buf, scene, prompt_buf, sizeof(prompt_buf));
            bool boundary_critic = (a->ledger.n_milestones >= 4u && cur_step >= 6u && (cur_step % 6u) == 0u);
            bool should_escalate = (a->host.decide_escalate != NULL) &&
                                   (a->unchanged_streak >= 2u || a->backstep_count >= 1u ||
                                    a->cycle_triggered || boundary_critic) &&
                                   !a->escalated_last_step;
            rosie_strlcpy(a->snap.channel, should_escalate ? "Escalate" : "Gemma 4", sizeof(a->snap.channel));
            a->snap.phase = ROSIE_APHASE_THINKING;
            rosie_strlcpy(a->snap.status_line, should_escalate ? "Escalating stuck step" : "Thinking",
                          sizeof(a->snap.status_line));
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);

            if (atomic_load(&a->stop_req)) continue;

            /* 2) Decide single next step: fast local model by default; stuck/cycle/boundary escalation! */
            char raw_resp[512] = "";
            bool got_dec = false;
            if (a->host.set_llm_busy) a->host.set_llm_busy(a->host_ctx, true);
            if (should_escalate) {
                got_dec = a->host.decide_escalate(a->host_ctx, k_agent_sys_prompt, prompt_buf,
                                                  raw_resp, sizeof(raw_resp));
                if (got_dec) {
                    ag_mutex_lock(&a->mu);
                    a->snap.escalate_hits++;
                    a->escalated_last_step = true;
                    a->cycle_triggered = false;
                    ag_mutex_unlock(&a->mu);
                }
            }
            if (!got_dec) {
                got_dec = a->host.decide_next &&
                          a->host.decide_next(a->host_ctx, k_agent_sys_prompt, prompt_buf,
                                              raw_resp, sizeof(raw_resp));
                ag_mutex_lock(&a->mu);
                a->escalated_last_step = false;
                ag_mutex_unlock(&a->mu);
            }
            if (a->host.set_llm_busy) a->host.set_llm_busy(a->host_ctx, false);
            if (!got_dec || !rosie_agent_parse_action(raw_resp, &act)) {
                ag_mutex_lock(&a->mu);
                agent_push_trail_locked(a, cur_step, should_escalate ? "Escalate" : "Gemma 4",
                                        "Unparseable action reply", "retry", false);
                a->unchanged_streak++;
                ag_mutex_unlock(&a->mu);
                agent_sleep(a, 150u);
                continue;
            }
        } else {
            ag_mutex_lock(&a->mu);
            a->snap.jit_hits++;
            ag_mutex_unlock(&a->mu);
        }

        if (atomic_load(&a->stop_req)) continue;

        /* Milestone 21 Native Human-Priority Yield: if the user physically moved the mouse or took
         * over input before a mutating action, yield politely into PAUSED instead of fighting!
         * Never yield on read-only actions (DONE/READ_SCREEN/LOOK/GUIDE) that do not touch input. */
        if (act.kind != ROSIE_AG_DONE && act.kind != ROSIE_AG_ABORT && act.kind != ROSIE_AG_GUIDE &&
            act.kind != ROSIE_AG_READ_SCREEN && act.kind != ROSIE_AG_LOOK &&
            a->host.poll_user_takeover && a->host.poll_user_takeover(a->host_ctx)) {
            ag_mutex_lock(&a->mu);
            a->pause_req            = true;
            a->snap.yielded_to_user = true;
            a->snap.state           = ROSIE_AGENT_PAUSED;
            rosie_strlcpy(a->snap.channel, "Yield", sizeof(a->snap.channel));
            rosie_strlcpy(a->snap.status_line, "Yielded to you — say anything or resume when ready",
                          sizeof(a->snap.status_line));
            agent_push_trail_locked(a, cur_step, "Yield", "User took control", "paused", true);
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);
            if (a->host.notify_user) {
                a->host.notify_user(a->host_ctx, "Rosie Paused", "You have the cursor — tell me whenever to continue.", false, false);
            }
            continue;
        }

        /* Auto-normalize SHELL browser URL launches into instant Tier-1 OPEN_URL! */
        if (act.kind == ROSIE_AG_SHELL) {
            const char *http = strstr(act.arg1, "https://");
            if (!http) http = strstr(act.arg1, "http://");
            if (http && (strstr(act.arg1, "firefox") || strstr(act.arg1, "chrom") ||
                         strstr(act.arg1, "brave") || strstr(act.arg1, "xdg-open"))) {
                char url[256];
                size_t ulen = 0;
                while (http[ulen] && !isspace((unsigned char)http[ulen]) &&
                       http[ulen] != '"' && http[ulen] != '\'' && ulen + 1 < sizeof(url)) {
                    url[ulen] = http[ulen];
                    ulen++;
                }
                url[ulen] = '\0';
                if (ulen > 8u) {
                    act.kind = ROSIE_AG_OPEN_URL;
                    rosie_strlcpy(act.arg1, url, sizeof(act.arg1));
                }
            }
        }

        /* Prevent nagging ASK loop right after the user ALREADY answered a question! */
        ag_mutex_lock(&a->mu);
        bool repeat_ask_blocked = (act.kind == ROSIE_AG_ASK && a->asked_once);
        ag_mutex_unlock(&a->mu);
        if (repeat_ask_blocked) {
            ag_mutex_lock(&a->mu);
            rosie_strlcpy(
                a->recovery_hint,
                "You ALREADY asked the user and received USER_ALREADY_ANSWERED above! Do NOT call ASK again — execute the next concrete action (WORKSPACE/FOCUS_WIN/OPEN_URL/FIND_CLICK/SHELL/DONE) immediately!",
                sizeof(a->recovery_hint)
            );
            ag_mutex_unlock(&a->mu);
            continue;
        }

        /* Hard deterministic dead-action / stuck-loop / idempotent-done guard: */
        char pre_sig[96];
        snprintf(pre_sig, sizeof(pre_sig), "%d:%u:%.48s", (int)act.kind, act.a11y_id, act.arg1);
        /* Canonical element-target key `(action, a11y_id)` so slight arg wording variations
         * (e.g. `CLICK 5 "Yeni sohbet"` vs `CLICK 5 ""` or `TYPE 1 "foo"` vs `TYPE 1 "for foo"`)
         * can NEVER bypass the 2-strike same-URL runaway-loop lock! */
        char elem_sig[64] = "";
        bool has_elem_target = (act.a11y_id > 0u &&
                                (act.kind == ROSIE_AG_CLICK_A11Y || act.kind == ROSIE_AG_DOUBLE_CLICK ||
                                 act.kind == ROSIE_AG_RIGHT_CLICK || act.kind == ROSIE_AG_TYPE));
        if (has_elem_target) {
            snprintf(elem_sig, sizeof(elem_sig), "%d:#%u", (int)act.kind, act.a11y_id);
        }
        const char *url_key = elem_sig[0] ? elem_sig : pre_sig;
        bool force_ask_stuck = false;
        bool force_done_idempotent = false;
        bool skip_banned_retry = false;
        ag_mutex_lock(&a->mu);
        /* Hard C17 repetition & oscillation enforcer (catches reload loops, duplicate LOOKs, and scroll ping-pong!) */
        {
            bool abort_loop = false;
            const char *abort_msg = NULL;
            if (act.kind == ROSIE_AG_LOOK) {
                bool same_screen = (a->last_look_answer[0] != '\0' &&
                                    a->last_look_win == scene->win_id &&
                                    a->last_look_hash == scene->structural_hash &&
                                    strcmp(a->last_look_url, scene->url) == 0);
                if (same_screen) {
                    a->consecutive_look_count++;
                    if (a->consecutive_look_count >= 2u) {
                        abort_loop = true;
                        abort_msg = "Stopped: target not found on screen after repeated visual checks.";
                    } else {
                        skip_banned_retry = true;
                        rosie_strlcpy(a->recovery_hint,
                                      "You ALREADY looked at this exact unchanged screen above! Pick a concrete action (SWITCH_TAB, OPEN_URL, FIND_CLICK, DONE) instead of LOOK.",
                                      sizeof(a->recovery_hint));
                    }
                }
            } else if (act.kind == ROSIE_AG_SCROLL) {
                a->consecutive_scroll_count++;
                if (a->consecutive_scroll_count >= 4u) {
                    abort_loop = true;
                    abort_msg = "Stopped: repeated scrolling did not find the target.";
                }
            } else {
                a->consecutive_scroll_count = 0u;
                a->consecutive_look_count   = 0u;
                if (act.kind != ROSIE_AG_DONE && act.kind != ROSIE_AG_ASK &&
                    act.kind != ROSIE_AG_NOTIFY && act.kind != ROSIE_AG_WATCH &&
                    act.kind != ROSIE_AG_DRAG && scene->url[0]) {
                    bool same_page = (strcmp(scene->url, a->same_url_act_url) == 0);
                    if (same_page && strcmp(url_key, a->same_url_act_sig) == 0) {
                        a->same_url_act_count++;
                        if (a->same_url_act_count == 2u) {
                            /* 2-strike redirect BEFORE hard-killing: block duplicate click/type on
                             * the exact same unchanged page (even if arg text varies) and nudge! */
                            skip_banned_retry = true;
                            agent_ban_sig_locked(a, pre_sig);
                            if (elem_sig[0]) agent_ban_sig_locked(a, elem_sig);
                            a->unchanged_streak++;
                            rosie_strlcpy(
                                a->recovery_hint,
                                "You ALREADY ran that action on this exact element and the page did not change! Do NOT repeat it — if the goal is already done call DONE or READ_SCREEN, otherwise pick a DIFFERENT element or channel.",
                                sizeof(a->recovery_hint)
                            );
                        } else if (a->same_url_act_count >= 3u) {
                            abort_loop = true;
                            abort_msg = "Stopped: repeated the same action on the same page without progress.";
                        }
                    } else {
                        rosie_strlcpy(a->same_url_act_sig, url_key, sizeof(a->same_url_act_sig));
                        rosie_strlcpy(a->same_url_act_url, scene->url, sizeof(a->same_url_act_url));
                        a->same_url_act_count = 1u;
                    }

                    /* Cross-action oscillation lock on the SAME element (e.g. TYPE #1 <-> CLICK #1):
                     * allows at most 1 CLICK + 1 TYPE on the same element on an unchanged URL;
                     * 3rd touch redirects, 4th touch stops cleanly instead of spamming 10x! */
                    if (!abort_loop && !skip_banned_retry && has_elem_target) {
                        if (same_page && act.a11y_id == a->same_url_elem_id) {
                            a->same_url_elem_count++;
                            if (a->same_url_elem_count == 3u) {
                                skip_banned_retry = true;
                                agent_ban_sig_locked(a, elem_sig);
                                a->unchanged_streak++;
                                rosie_strlcpy(
                                    a->recovery_hint,
                                    "You ALREADY interacted with this exact element multiple times on this page! Do NOT click or re-type into it again — call READ_SCREEN, WAIT_TEXT, DONE, or pick a different element.",
                                    sizeof(a->recovery_hint)
                                );
                            } else if (a->same_url_elem_count >= 4u) {
                                abort_loop = true;
                                abort_msg = "Stopped: repeated interactions on the same element without progress.";
                            }
                        } else {
                            a->same_url_elem_id    = act.a11y_id;
                            a->same_url_elem_count = 1u;
                        }
                    } else if (!has_elem_target) {
                        a->same_url_elem_id    = 0u;
                        a->same_url_elem_count = 0u;
                    }
                }
            }
            if (abort_loop && abort_msg) {
                rosie_strlcpy(a->snap.status_line, abort_msg, sizeof(a->snap.status_line));
                a->snap.state = ROSIE_AGENT_FAILED;
                a->snap.phase = ROSIE_APHASE_DONE;
                agent_push_trail_locked(a, cur_step, "LoopGuard", abort_msg, "stopped", false);
                agent_emit_snapshot_locked(a);
                mission_finished_or_aborted = true;
            }
            if (abort_loop) {
                ag_mutex_unlock(&a->mu);
                break;
            }
            if (skip_banned_retry) {
                ag_mutex_unlock(&a->mu);
                continue;
            }
        }

        bool is_idempotent = (act.kind == ROSIE_AG_WORKSPACE ||
                              act.kind == ROSIE_AG_FOCUS_WIN ||
                              act.kind == ROSIE_AG_OPEN_URL ||
                              act.kind == ROSIE_AG_SWITCH_TAB);
        bool on_final_substep = (a->n_plan_steps == 0u || a->plan_idx + 1u >= a->n_plan_steps);
        if (is_idempotent && a->last_act_ok && strcmp(pre_sig, a->last_act_sig) == 0) {
            if (on_final_substep) {
                force_done_idempotent = true;
            } else {
                /* Multi-step goal! Do NOT finish early — advance checklist cursor & nudge next substep! */
                if (a->plan_idx + 1u < a->n_plan_steps) a->plan_idx++;
                skip_banned_retry = true;
                snprintf(a->recovery_hint, sizeof(a->recovery_hint),
                         "Previous step ALREADY succeeded! Move immediately to CURRENT_SUBSTEP: %.120s",
                         a->plan_steps[a->plan_idx]);
            }
        } else if (act.kind != ROSIE_AG_DONE && act.kind != ROSIE_AG_ASK && act.kind != ROSIE_AG_NOTIFY &&
                   act.kind != ROSIE_AG_WATCH) {
            if (a->n_banned_sigs >= 3u || a->unchanged_streak >= 5u) {
                force_ask_stuck = true;
            } else if (agent_is_banned_locked(a, pre_sig) ||
                       (elem_sig[0] && agent_is_banned_locked(a, elem_sig)) ||
                       rosie_cu_ledger_is_dead_at_state(&a->ledger, node_hash_before, pre_sig)) {
                skip_banned_retry = true;
                a->unchanged_streak++;
                if (act.kind == ROSIE_AG_TYPE) {
                    rosie_strlcpy(
                        a->recovery_hint,
                        "TYPE already failed with 0 screen changes because no input field is focused! Call FIND_CLICK \"<search/input box>\" FIRST to focus it, THEN call TYPE!",
                        sizeof(a->recovery_hint)
                    );
                } else {
                    snprintf(a->recovery_hint, sizeof(a->recovery_hint),
                             "Action '%.64s' already failed — do NOT repeat it! Choose a COMPLETELY DIFFERENT action (e.g. FOCUS_WIN, WORKSPACE, FIND_CLICK, OPEN_URL, READ_SCREEN, KEY, SCROLL, or DONE)!",
                             act.arg1);
                }
            }
        }
        ag_mutex_unlock(&a->mu);
        if (skip_banned_retry) {
            continue;
        }
        if (force_done_idempotent) {
            char prev_arg[128];
            rosie_strlcpy(prev_arg, act.thought[0] ? act.thought : act.arg1, sizeof(prev_arg));
            act.kind = ROSIE_AG_DONE;
            snprintf(act.arg1, sizeof(act.arg1), "Done: %.140s", prev_arg);
        } else if (force_ask_stuck) {
            char prev_arg[128];
            rosie_strlcpy(prev_arg, act.arg1[0] ? act.arg1 : "that action", sizeof(prev_arg));
            act.kind = ROSIE_AG_ASK;
            snprintf(act.arg1, sizeof(act.arg1),
                     "I got stuck trying '%.120s' with no effect — how should I do this?",
                     prev_arg);
        }

        /* 3) 3-Tier Safety Classifier (Bank-1 Hard Block / Tier-2 User Confirm / Tier-1 Auto) */
        char safety_reason[192] = "";
        RosieSafetyTier tier = rosie_agent_classify_safety(&a->mem, &act, scene, safety_reason, sizeof(safety_reason));
        if (tier == ROSIE_TIER_3_BLOCKED) {
            ag_mutex_lock(&a->mu);
            agent_push_trail_locked(a, cur_step, "Safety", safety_reason, "blocked", false);
            rosie_strlcpy(a->snap.status_line, safety_reason, sizeof(a->snap.status_line));
            a->unchanged_streak++;
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);
            if (a->host.notify_user) {
                a->host.notify_user(a->host_ctx, "Rosie Safety Blocked Action", safety_reason, true, false);
            }
            continue;
        }

        if (tier == ROSIE_TIER_2_CONFIRM) {
            ag_mutex_lock(&a->mu);
            a->confirm_answered = false;
            a->confirm_approved = false;
            a->snap.state = ROSIE_AGENT_CONFIRMING;
            rosie_strlcpy(a->snap.channel, "Confirm", sizeof(a->snap.channel));
            rosie_strlcpy(a->snap.prompt_text, safety_reason[0] ? safety_reason : act.arg1, sizeof(a->snap.prompt_text));
            snprintf(a->snap.status_line, sizeof(a->snap.status_line), "Approve? %.195s", a->snap.prompt_text);
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);

            if (a->host.notify_user) {
                a->host.notify_user(a->host_ctx, "Rosie Needs Approval", a->snap.prompt_text, true, true);
            }

            ag_mutex_lock(&a->mu);
            while (!a->confirm_answered && !atomic_load(&a->stop_req)) {
                ag_cond_wait(&a->cv, &a->mu);
            }
            bool approved = a->confirm_approved && !atomic_load(&a->stop_req);
            a->snap.prompt_text[0] = '\0';
            if (!approved) {
                agent_push_trail_locked(a, cur_step, "Safety", safety_reason, "denied", false);
                rosie_strlcpy(a->snap.status_line, "Action denied by user — adapting plan", sizeof(a->snap.status_line));
                a->unchanged_streak++;
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                continue;
            }
            a->snap.state = ROSIE_AGENT_RUNNING;
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);
            agent_sleep(a, 160u); /* let Wayland return focus from Rosie HUD to target window */
        }

        /* 4) Execute chosen hybrid channel! */
        bool ok = false;
        const char *chan = "OS";
        char step_desc[128] = "";
        bool mutates_ui = false;
        if (act.kind != ROSIE_AG_WATCH) {
            a->watch_streak = 0u;
        }

        switch (act.kind) {
            case ROSIE_AG_BACKSTEP: {
                chan = "Backstep";
                const char *why = act.arg1[0] ? act.arg1 : (act.thought[0] ? act.thought : "Previous step missed target");
                char inv_key[64] = "";
                ag_mutex_lock(&a->mu);
                const RosieEpisodeNode *undone = rosie_cu_mem_pop_undo(&a->mem);
                if (undone && undone->inverse_hint[0]) {
                    rosie_strlcpy(inv_key, undone->inverse_hint, sizeof(inv_key));
                }
                a->backstep_count++;
                if (a->backstep_count <= 2u) {
                    if (a->plan_idx >= 2u) a->plan_idx -= 2u;
                    else a->plan_idx = 0u;
                    rosie_cu_ledger_rewind(&a->ledger, 2u);
                    a->last_typed_text[0] = '\0';
                    snprintf(a->recovery_hint, sizeof(a->recovery_hint),
                             "BACKSTEP #%u (%.60s): previous attempt (%.40s) missed! Use a more specific target "
                             "(e.g. specify 'text input box' instead of a button icon) or a different channel.",
                             a->backstep_count, why, undone ? undone->action_desc : "last step");
                    a->unchanged_streak = 0u;
                } else {
                    rosie_strlcpy(a->recovery_hint,
                                  "Already backstepped twice — ask the user or try a completely different channel.",
                                  sizeof(a->recovery_hint));
                }
                snprintf(step_desc, sizeof(step_desc), "Trying another way");
                agent_push_trail_locked(a, cur_step, chan, step_desc, "rolled-back", true);
                a->snap.phase = ROSIE_APHASE_ACTING;
                rosie_strlcpy(a->snap.channel, chan, sizeof(a->snap.channel));
                rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                if (inv_key[0] && a->host.input && a->host.input->key_combo) {
                    (void)a->host.input->key_combo(inv_key);
                    agent_sleep(a, 140u);
                }
                continue;
            }

            case ROSIE_AG_DONE: {
                /* Contract 3 (Pre-DONE Evidence Guard): refuse premature DONE when last mutating
                 * step failed / had 0 verified effect, unless forced by idempotent completion!
                 */
                if (!force_done_idempotent) {
                    ag_mutex_lock(&a->mu);
                    RosieContractVerdict dv = rosie_cu_contract_pre_done(
                        a->had_mutating_action, a->last_mutating_ok,
                        a->plan_idx, a->n_plan_steps, act.arg1, a->done_reject_count
                    );
                    if (dv.status == ROSIE_CONTRACT_REJECT) {
                        a->done_reject_count++;
                        a->snap.contract_blocks++;
                        rosie_strlcpy(a->recovery_hint, dv.hint, sizeof(a->recovery_hint));
                        agent_push_trail_locked(a, cur_step, "Contract", dv.reason, "blocked-done", false);
                        rosie_strlcpy(a->snap.channel, "Contract", sizeof(a->snap.channel));
                        rosie_strlcpy(a->snap.status_line, "Verifying completion", sizeof(a->snap.status_line));
                        agent_emit_snapshot_locked(a);
                        ag_mutex_unlock(&a->mu);
                        continue;
                    }
                    ag_mutex_unlock(&a->mu);
                }

                /* Contract 3b (Universal Read-Before-Done Invariant):
                 * For information-gathering goals (search/research/compare/read-and-report in ANY
                 * app), NEVER stop at navigation/submit without reading the actual result first! */
                if (!force_done_idempotent) {
                    const char *eff_g = (a->queue.n_tasks > 1u && a->active_phase_goal[0])
                                        ? a->active_phase_goal : a->snap.goal;
                    ag_mutex_lock(&a->mu);
                    bool missing_read = (!a->read_nudge_sent &&
                                         rosie_agent_goal_requires_reading(eff_g) &&
                                         a->last_read_text[0] == '\0' &&
                                         a->last_look_answer[0] == '\0' &&
                                         a->last_shell_out[0] == '\0');
                    if (missing_read) {
                        a->read_nudge_sent = true;
                        a->snap.contract_blocks++;
                        rosie_strlcpy(
                            a->recovery_hint,
                            "You have NOT read the actual result yet! Call READ_SCREEN (or LOOK) to extract the real facts/numbers from the current view (click into a specific result/source first if needed), then put the concrete answer in DONE.",
                            sizeof(a->recovery_hint)
                        );
                        agent_push_trail_locked(a, cur_step, "Contract", "Reading results before finishing", "needs-read", false);
                        rosie_strlcpy(a->snap.channel, "Contract", sizeof(a->snap.channel));
                        rosie_strlcpy(a->snap.status_line, "Reading results", sizeof(a->snap.status_line));
                        agent_emit_snapshot_locked(a);
                        ag_mutex_unlock(&a->mu);
                        continue;
                    }
                    ag_mutex_unlock(&a->mu);
                }

                /* Spoken-Answer Discipline: NEVER speak internal chain-of-thought boilerplate!
                 * Prefer real explicit DONE arg -> LOOK visual answer -> WATCH/NOTIFY summary -> "Done."
                 */
                const char *msg = "Done.";
                if (act.arg1[0] && !is_meta_done_boilerplate(act.arg1)) {
                    msg = act.arg1;
                } else if (a->last_look_answer[0]) {
                    msg = a->last_look_answer;
                } else if (a->snap.last_notice[0] && !is_meta_done_boilerplate(a->snap.last_notice)) {
                    msg = a->snap.last_notice;
                } else if (act.arg1[0]) {
                    msg = act.arg1;
                }
                /* Drop C: Persist verified UI-JIT topological graph atomically on mission completion! */
                if (a->uijit_path[0] && a->uijit.n_edges > 0u) {
                    (void)rosie_uijit_save(&a->uijit, a->uijit_path);
                }

                /* Milestone 19: Absorb phase facts & advance hierarchical queue (or checkpoint pause!) */
                ag_mutex_lock(&a->mu);
                (void)rosie_cu_ledger_ingest_text(&a->ledger, "phase", msg);
                rosie_cu_queue_absorb_ledger(&a->queue, &a->ledger);
                a->snap.ledger_facts = a->queue.n_facts > a->ledger.n_facts ? a->queue.n_facts : a->ledger.n_facts;
                rosie_strlcpy(last_phase_done_msg, msg, sizeof(last_phase_done_msg));
                rosie_cu_queue_complete_current(&a->queue, msg, phase_steps_taken);
                bool has_more_phases = (a->queue.n_tasks > 1u) && rosie_cu_queue_advance(&a->queue);
                agent_sync_queue_snap_locked(a);
                if (has_more_phases) {
                    char psum[128];
                    snprintf(psum, sizeof(psum), "Phase %u/%u done: %.72s",
                             a->queue.active_idx, a->queue.n_tasks, msg);
                    agent_push_trail_locked(a, cur_step, "Phase", psum, "done", true);
                    rosie_strlcpy(a->snap.last_notice, psum, sizeof(a->snap.last_notice));
                    bool want_ckpt = a->queue.checkpoint_mode;
                    if (want_ckpt) {
                        RosieSubTask *nxt = rosie_cu_queue_current(&a->queue);
                        if (nxt) nxt->status = ROSIE_TASK_CHECKPOINT;
                        agent_persist_queue_locked(a);
                        a->confirm_answered = false;
                        a->confirm_approved = false;
                        a->phase_skip_req   = false;
                        a->phase_retry_req  = false;
                        a->snap.state = ROSIE_AGENT_CONFIRMING;
                        a->snap.phase = ROSIE_APHASE_ASKING;
                        rosie_strlcpy(a->snap.channel, "Checkpoint", sizeof(a->snap.channel));
                        snprintf(a->snap.prompt_text, sizeof(a->snap.prompt_text),
                                 "Phase %u/%u done (%.60s). Continue to Phase %u: %.60s?",
                                 a->queue.active_idx, a->queue.n_tasks, msg,
                                 a->queue.active_idx + 1u, nxt ? nxt->title : "next");
                        rosie_strlcpy(a->snap.status_line, a->snap.prompt_text, sizeof(a->snap.status_line));
                        agent_emit_snapshot_locked(a);
                        ag_mutex_unlock(&a->mu);

                        if (a->host.notify_user) {
                            a->host.notify_user(a->host_ctx, "Rosie Phase Checkpoint", a->snap.prompt_text, false, true);
                        }

                        ag_mutex_lock(&a->mu);
                        for (;;) {
                            while (!a->confirm_answered && !a->phase_skip_req && !a->phase_retry_req &&
                                   !a->steer_pending && !atomic_load(&a->stop_req)) {
                                ag_cond_wait(&a->cv, &a->mu);
                            }
                            if (a->steer_pending && !atomic_load(&a->stop_req)) {
                                ag_mutex_unlock(&a->mu);
                                int sr = agent_process_pending_steer(a, cur_step, &mission_finished_or_aborted);
                                if (sr == 2 || sr == 1) goto exit_phase_inner;
                                ag_mutex_lock(&a->mu);
                                if (a->confirm_answered || a->phase_skip_req || a->phase_retry_req ||
                                    atomic_load(&a->stop_req)) {
                                    break;
                                }
                                continue;
                            }
                            break;
                        }
                        a->snap.prompt_text[0] = '\0';
                        if (atomic_load(&a->stop_req)) {
                            /* Keep queue persisted at NEXT phase so `resume-queue` picks up cleanly! */
                            agent_persist_queue_locked(a);
                            a->snap.state = ROSIE_AGENT_STOPPED;
                            rosie_strlcpy(a->snap.status_line, "Paused at checkpoint — saved for resume", sizeof(a->snap.status_line));
                            agent_emit_snapshot_locked(a);
                            ag_mutex_unlock(&a->mu);
                            mission_finished_or_aborted = true;
                            goto exit_phase_inner;
                        }
                        if (a->phase_retry_req) {
                            a->phase_retry_req = false;
                            if (a->queue.active_idx > 0u) a->queue.active_idx--;
                            rosie_cu_queue_retry_current(&a->queue);
                            agent_sync_queue_snap_locked(a);
                            agent_persist_queue_locked(a);
                        } else if (a->phase_skip_req || (a->confirm_answered && !a->confirm_approved)) {
                            a->phase_skip_req = false;
                            rosie_cu_queue_skip_current(&a->queue, "Skipped at checkpoint");
                            (void)rosie_cu_queue_advance(&a->queue);
                            agent_sync_queue_snap_locked(a);
                            agent_persist_queue_locked(a);
                        } else {
                            RosieSubTask *nx2 = rosie_cu_queue_current(&a->queue);
                            if (nx2 && nx2->status == ROSIE_TASK_CHECKPOINT) nx2->status = ROSIE_TASK_PENDING;
                            agent_persist_queue_locked(a);
                        }
                        a->snap.state = ROSIE_AGENT_RUNNING;
                        agent_emit_snapshot_locked(a);
                        ag_mutex_unlock(&a->mu);
                        goto exit_phase_inner;
                    }
                    agent_persist_queue_locked(a);
                    agent_emit_snapshot_locked(a);
                    ag_mutex_unlock(&a->mu);
                    if (a->host.notify_user) {
                        a->host.notify_user(a->host_ctx, "Rosie Phase Complete", psum, false, false);
                    }
                    goto exit_phase_inner;
                }

                agent_persist_queue_locked(a);
                agent_push_trail_locked(a, cur_step, "Done", msg, "done", true);
                agent_snapshot_completed_mission_locked(a);
                a->snap.state = ROSIE_AGENT_DONE;
                a->snap.phase = ROSIE_APHASE_DONE;
                rosie_strlcpy(a->snap.channel, "Done", sizeof(a->snap.channel));
                rosie_strlcpy(a->snap.status_line, msg, sizeof(a->snap.status_line));
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                if (a->host.notify_user) {
                    a->host.notify_user(a->host_ctx, "Rosie Finished", msg, false, false);
                }
                free(scene);
                return NULL;
            }

            case ROSIE_AG_ABORT: {
                const char *msg = act.arg1[0] ? act.arg1 : "Aborted.";
                ag_mutex_lock(&a->mu);
                rosie_cu_queue_absorb_ledger(&a->queue, &a->ledger);
                RosieSubTask *pt = rosie_cu_queue_current(&a->queue);
                if (a->queue.n_tasks > 1u && pt && pt->retries < pt->max_retries) {
                    rosie_cu_queue_retry_current(&a->queue);
                    snprintf(a->recovery_hint, sizeof(a->recovery_hint),
                             "Previous phase attempt aborted (%.100s) — retry with a fresh approach!", msg);
                    agent_persist_queue_locked(a);
                    agent_push_trail_locked(a, cur_step, "Queue", "Retrying aborted phase", "retry", false);
                    agent_emit_snapshot_locked(a);
                    ag_mutex_unlock(&a->mu);
                    goto exit_phase_inner;
                }
                rosie_cu_queue_fail_current(&a->queue, msg, phase_steps_taken);
                agent_persist_queue_locked(a);
                agent_push_trail_locked(a, cur_step, "Abort", msg, "aborted", false);
                a->snap.state = ROSIE_AGENT_FAILED;
                rosie_strlcpy(a->snap.status_line, msg, sizeof(a->snap.status_line));
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                free(scene);
                return NULL;
            }

            case ROSIE_AG_NOTIFY: {
                chan = "Notify";
                const char *msg = act.arg1[0] ? act.arg1 : act.thought;
                snprintf(step_desc, sizeof(step_desc), "%.110s", msg);
                ag_mutex_lock(&a->mu);
                char nsig[128];
                snprintf(nsig, sizeof(nsig), "NF:%.80s", msg);
                bool same_nf = (strcmp(nsig, a->last_act_sig) == 0);
                rosie_strlcpy(a->last_act_sig, nsig, sizeof(a->last_act_sig));
                rosie_strlcpy(a->snap.last_notice, msg, sizeof(a->snap.last_notice));
                rosie_strlcpy(a->snap.status_line, msg, sizeof(a->snap.status_line));
                if (!same_nf) {
                    if (a->plan_idx < a->n_plan_steps) a->plan_idx++;
                    /* If the previous substep was a pure thinking/summarize step, advance past both! */
                    if (a->plan_idx < a->n_plan_steps) {
                        char low_p[128];
                        rosie_strlcpy(low_p, a->plan_steps[a->plan_idx], sizeof(low_p));
                        for (char *q = low_p; *q; q++) *q = (char)tolower((unsigned char)*q);
                        if (strstr(low_p, "notify") || strstr(low_p, "inform") || strstr(low_p, "report")) {
                            a->plan_idx++;
                        }
                    }
                    a->unchanged_streak = 0u;
                } else {
                    a->unchanged_streak++;
                    agent_ban_sig_locked(a, nsig);
                }
                agent_push_trail_locked(a, cur_step, chan, step_desc, "sent", true);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                if (!same_nf && a->host.notify_user) {
                    a->host.notify_user(a->host_ctx, "Rosie Update", msg, false, false);
                }
                continue;
            }

            case ROSIE_AG_ASK: {
                const char *q = act.arg1[0] ? act.arg1 : "How would you like me to proceed?";
                ag_mutex_lock(&a->mu);
                a->reply_pending = false;
                a->reply_buf[0] = '\0';
                a->snap.state = ROSIE_AGENT_ASKING;
                rosie_strlcpy(a->snap.channel, "Ask", sizeof(a->snap.channel));
                rosie_strlcpy(a->snap.prompt_text, q, sizeof(a->snap.prompt_text));
                rosie_strlcpy(a->snap.status_line, q, sizeof(a->snap.status_line));
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);

                if (a->host.notify_user) {
                    a->host.notify_user(a->host_ctx, "Rosie Asks", q, true, false);
                }

                ag_mutex_lock(&a->mu);
                while (!a->reply_pending && !atomic_load(&a->stop_req)) {
                    ag_cond_wait(&a->cv, &a->mu);
                }
                if (!atomic_load(&a->stop_req) && a->reply_buf[0]) {
                    rosie_strlcpy(a->steer_notes, a->reply_buf, sizeof(a->steer_notes));
                    a->asked_once = true;
                    if (a->plan_idx < a->n_plan_steps) a->plan_idx++;
                    snprintf(step_desc, sizeof(step_desc), "User replied: %.90s", a->reply_buf);
                    agent_push_trail_locked(a, cur_step, "Ask", step_desc, "replied", true);
                    a->unchanged_streak = 0u;
                    a->n_banned_sigs = 0u;
                    a->ledger.n_dead_pairs = 0u;
                    a->recovery_hint[0] = '\0';
                }
                a->reply_pending = false;
                a->snap.prompt_text[0] = '\0';
                a->snap.state = ROSIE_AGENT_RUNNING;
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                agent_sleep(a, 160u); /* let Wayland return focus from Rosie HUD */
                continue;
            }

            case ROSIE_AG_WATCH: {
                /* Prevent infinite WATCH loops when nothing new is arriving! */
                if (a->watch_streak >= 2u) {
                    ag_mutex_lock(&a->mu);
                    rosie_strlcpy(
                        a->recovery_hint,
                        "You ALREADY watched twice in a row with no new reply! Do NOT call WATCH again — call LOOK to inspect the screen, BACKSTEP if a previous step failed, or DONE to tell the user.",
                        sizeof(a->recovery_hint)
                    );
                    agent_push_trail_locked(a, cur_step, "Watch", "Finished waiting", "capped", true);
                    rosie_strlcpy(a->snap.status_line, "Checking screen", sizeof(a->snap.status_line));
                    agent_emit_snapshot_locked(a);
                    ag_mutex_unlock(&a->mu);
                    continue;
                }
                a->watch_streak++;
                /* Drop A: Real 32-frame Cycle-Filtered Watcher + Sleep Inhibit + WeaveMem Delta! */
                chan = "Watch";
                uint32_t secs = act.watch_secs > 0u ? act.watch_secs : 8u;
                ag_mutex_lock(&a->mu);
                a->snap.state = ROSIE_AGENT_WATCHING;
                a->snap.phase = ROSIE_APHASE_WATCHING;
                rosie_strlcpy(a->snap.channel, chan, sizeof(a->snap.channel));
                rosie_strlcpy(a->snap.status_line, "Waiting for a reply", sizeof(a->snap.status_line));
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);

                if (a->host.inhibit_sleep) a->host.inhibit_sleep(a->host_ctx, true, "Rosie watching task");
                char delta_txt[512] = "";
                RosieWatchCalmResult wres;
                memset(&wres, 0, sizeof(wres));
                if (a->host.watch_until_calm) {
                    (void)a->host.watch_until_calm(a->host_ctx, secs, &wres, delta_txt, sizeof(delta_txt));
                } else {
                    uint32_t total_delta = 0u;
                    for (uint32_t s = 0; s < secs && !atomic_load(&a->stop_req); s++) {
                        agent_sleep(a, 1000u);
                        if (a->host.capture_scene) {
                            uint32_t d = 0u;
                            RosieSceneGraph tmp;
                            memset(&tmp, 0, sizeof(tmp));
                            a->host.capture_scene(a->host_ctx, &tmp, &d);
                            total_delta += d;
                        }
                    }
                    wres.settled = (total_delta == 0u);
                    wres.semantic_events = total_delta;
                    wres.elapsed_ms = secs * 1000u;
                }
                if (a->host.inhibit_sleep) a->host.inhibit_sleep(a->host_ctx, false, NULL);

                uint64_t wts = (uint64_t)rosie_time_monotonic_us();
                if (wres.settled) {
                    rosie_strlcpy(step_desc, "Output settled", sizeof(step_desc));
                } else {
                    rosie_strlcpy(step_desc, "Still updating", sizeof(step_desc));
                }

                ag_mutex_lock(&a->mu);
                a->snap.tool_hits++;
                a->last_watch_roi = wres.changed_roi;
                if (delta_txt[0]) {
                    rosie_strlcpy(a->last_read_text, delta_txt, sizeof(a->last_read_text));
                    rosie_cu_mem_record_interval(&a->mem, scene->win_id, delta_txt, wts);
                    rosie_cu_mem_set_reg(&a->mem, "watch_delta", delta_txt, ROSIE_REG_NEEDED_NOW,
                                         scene->win_id, wres.changed_roi, wts);
                    rosie_strlcpy(a->snap.last_notice, delta_txt, sizeof(a->snap.last_notice));
                    (void)rosie_cu_ledger_ingest_text(&a->ledger, "watch", delta_txt);
                    a->snap.ledger_facts = a->ledger.n_facts;
                }
                agent_push_trail_locked(a, cur_step, chan, step_desc,
                                        wres.settled ? "settled" : "busy", true);
                if (!wres.settled) {
                    rosie_strlcpy(
                        a->recovery_hint,
                        "The screen is still updating. Your previous text/action was ALREADY sent — do NOT repeat TYPE! Call WATCH again to keep waiting, LOOK \"<question>\" to read what appeared, or DONE if finished.",
                        sizeof(a->recovery_hint)
                    );
                }
                a->unchanged_streak = 0u;
                if (wres.settled && a->plan_idx < a->n_plan_steps) {
                    a->plan_idx++;
                    rosie_cu_ledger_complete_active(&a->ledger, delta_txt[0] ? delta_txt : "settled", scene);
                }
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);

                if (delta_txt[0] && a->host.notify_user) {
                    a->host.notify_user(a->host_ctx, "Rosie Watch Update", delta_txt, false, false);
                }
                continue;
            }

            case ROSIE_AG_LOOK: {
                /* Universal Resident-Vision Comprehension (`0 MB` extra VRAM):
                 * sees live screen pixels to describe images/thumbnails/charts/replies naturally!
                 */
                chan = "Vision";
                const char *q = act.arg1[0] ? act.arg1 : (a->snap.goal[0] ? a->snap.goal : "Describe what is currently shown on screen.");
                ag_mutex_lock(&a->mu);
                a->snap.phase = ROSIE_APHASE_LOOKING;
                rosie_strlcpy(a->snap.channel, chan, sizeof(a->snap.channel));
                rosie_strlcpy(a->snap.status_line, "Looking at the screen", sizeof(a->snap.status_line));
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);

                char ans[512] = "";
                bool looked = a->host.look_screen &&
                              a->host.look_screen(a->host_ctx, q, NULL, ans, sizeof(ans)) && ans[0];
                if (!looked) {
                    /* Graceful text/DOM fallback when pixel vision is unavailable or not needed */
                    if (a->host.bridge_available && a->host.bridge_available(a->host_ctx) &&
                        a->host.bridge_read && a->host.bridge_read(a->host_ctx, ans, sizeof(ans)) && ans[0]) {
                        chan = "Bridge";
                        looked = true;
                    } else if (a->host.read_terminal && a->host.read_terminal(a->host_ctx, ans, sizeof(ans)) && ans[0]) {
                        chan = "Term";
                        looked = true;
                    } else if (scene && scene->n_nodes > 0u) {
                        rosie_scene_format_compact(scene, ans, sizeof(ans));
                        chan = "A11y";
                        looked = (ans[0] != '\0');
                    }
                }
                uint64_t lts = (uint64_t)rosie_time_monotonic_us();
                ag_mutex_lock(&a->mu);
                if (looked) {
                    rosie_strlcpy(a->last_look_answer, ans, sizeof(a->last_look_answer));
                    rosie_strlcpy(a->last_read_text, ans, sizeof(a->last_read_text));
                    rosie_strlcpy(a->last_look_url, scene->url, sizeof(a->last_look_url));
                    a->last_look_hash = scene->structural_hash;
                    a->last_look_win  = scene->win_id;
                    rosie_cu_mem_set_reg(&a->mem, "visual_answer", ans, ROSIE_REG_NEEDED_NOW,
                                         scene->win_id, (RosieCuRect){ 0, 0, 0, 0 }, lts);
                    rosie_cu_mem_record_interval(&a->mem, scene->win_id, ans, lts);
                    (void)rosie_cu_ledger_ingest_text(&a->ledger, "vision", ans);
                    a->snap.ledger_facts = a->ledger.n_facts;
                    a->snap.vision_hits++;
                    a->unchanged_streak = 0u;
                    if (a->plan_idx < a->n_plan_steps) {
                        a->plan_idx++;
                        rosie_cu_ledger_complete_active(&a->ledger, ans, scene);
                    }
                    snprintf(step_desc, sizeof(step_desc), "%.110s", ans);
                    agent_push_trail_locked(a, cur_step, chan, step_desc, "seen", true);
                    rosie_strlcpy(a->snap.status_line, ans, sizeof(a->snap.status_line));
                    rosie_strlcpy(a->recovery_hint,
                                  "You now have the visual answer in LAST_READ_TEXT / visual_answer! Put that exact plain-English answer in DONE's \"arg\" field so Rosie speaks it to the user.",
                                  sizeof(a->recovery_hint));
                } else {
                    rosie_strlcpy(step_desc, "Could not see screen", sizeof(step_desc));
                    agent_push_trail_locked(a, cur_step, chan, step_desc, "no-op", false);
                    a->unchanged_streak++;
                }
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                continue;
            }

            case ROSIE_AG_READ_SCREEN: {
                /* If the model passed a visual/semantic question to READ_SCREEN (e.g. "describe thumbnail"),
                 * automatically use resident Vision `look_screen` so visual queries never return raw OCR!
                 */
                if (act.arg1[0] && a->host.look_screen) {
                    char ans[512] = "";
                    if (a->host.look_screen(a->host_ctx, act.arg1, NULL, ans, sizeof(ans)) && ans[0]) {
                        uint64_t lts = (uint64_t)rosie_time_monotonic_us();
                        ag_mutex_lock(&a->mu);
                        rosie_strlcpy(a->last_look_answer, ans, sizeof(a->last_look_answer));
                        rosie_strlcpy(a->last_read_text, ans, sizeof(a->last_read_text));
                        rosie_cu_mem_set_reg(&a->mem, "visual_answer", ans, ROSIE_REG_NEEDED_NOW,
                                             scene->win_id, (RosieCuRect){ 0, 0, 0, 0 }, lts);
                        a->snap.vision_hits++;
                        a->unchanged_streak = 0u;
                        if (a->plan_idx < a->n_plan_steps) a->plan_idx++;
                        snprintf(step_desc, sizeof(step_desc), "%.110s", ans);
                        agent_push_trail_locked(a, cur_step, "Vision", step_desc, "seen", true);
                        rosie_strlcpy(a->snap.status_line, ans, sizeof(a->snap.status_line));
                        rosie_strlcpy(
                            a->recovery_hint,
                            "You now have the visual answer in SCREEN_OR_TERMINAL_TEXT above! Put the exact concise facts directly in DONE's \"arg\".",
                            sizeof(a->recovery_hint)
                        );
                        agent_emit_snapshot_locked(a);
                        ag_mutex_unlock(&a->mu);
                        continue;
                    }
                }
                /* Drop A / M17: Lossless Terminal -> Universal Bridge DOM Read -> PP-OCRv4 + A11y! */
                chan = "Read";
                char rbuf[2048] = "";
                bool got_term = a->host.read_terminal && a->host.read_terminal(a->host_ctx, rbuf, sizeof(rbuf));
                if (got_term && rbuf[0]) {
                    chan = "Term";
                    snprintf(step_desc, sizeof(step_desc), "Read terminal (%zu chars)", strlen(rbuf));
                    ok = true;
                } else if (!rosie_cu_app_is_terminal(scene->app_id) &&
                           a->host.bridge_available && a->host.bridge_available(a->host_ctx) &&
                           a->host.bridge_read && a->host.bridge_read(a->host_ctx, rbuf, sizeof(rbuf)) &&
                           rbuf[0]) {
                    chan = "Bridge";
                    snprintf(step_desc, sizeof(step_desc), "Read page (%zu chars)", strlen(rbuf));
                    ag_mutex_lock(&a->mu);
                    a->snap.bridge_hits++;
                    ag_mutex_unlock(&a->mu);
                    ok = true;
                } else {
                    RosieSceneGraph rsc = *scene;
                    uint32_t on = a->host.ocr_scene ? a->host.ocr_scene(a->host_ctx, &rsc) : 0u;
                    rosie_scene_format_compact(&rsc, rbuf, sizeof(rbuf));
                    chan = (on > 0u) ? "OCR" : "A11y";
                    snprintf(step_desc, sizeof(step_desc), "Read screen (%u OCR, %u total nodes)", on, rsc.n_nodes);
                    ok = (rbuf[0] != '\0');
                }
                uint64_t rts = (uint64_t)rosie_time_monotonic_us();
                ag_mutex_lock(&a->mu);
                char rs_sig[128];
                snprintf(rs_sig, sizeof(rs_sig), "RS:%.48s:%.48s", scene->app_id, scene->url);
                bool same_rs = (strcmp(rs_sig, a->last_act_sig) == 0);
                rosie_strlcpy(a->last_act_sig, rs_sig, sizeof(a->last_act_sig));
                a->snap.tool_hits++;
                if (ok) {
                    rosie_strlcpy(a->last_read_text, rbuf, sizeof(a->last_read_text));
                    rosie_cu_mem_record_anchor(&a->mem, scene->win_id, scene->app_id,
                                               node_hash_before, rbuf, NULL, rts);
                    rosie_cu_mem_set_reg(&a->mem, "screen_read", rbuf, ROSIE_REG_NEEDED_NOW,
                                         scene->win_id, (RosieCuRect){ 0, 0, 0, 0 }, rts);
                    (void)rosie_cu_ledger_ingest_text(&a->ledger, chan, rbuf);
                    a->snap.ledger_facts = a->ledger.n_facts;
                    if (!same_rs) {
                        if (a->plan_idx < a->n_plan_steps) {
                            a->plan_idx++;
                            rosie_cu_ledger_complete_active(&a->ledger, step_desc, scene);
                        }
                        a->unchanged_streak = 0u;
                        rosie_strlcpy(
                            a->recovery_hint,
                            "You now have the text in SCREEN_OR_TERMINAL_TEXT above! Put the exact extracted facts/numbers directly in DONE's \"arg\" (or click a specific result if more detail is needed).",
                            sizeof(a->recovery_hint)
                        );
                    } else {
                        a->unchanged_streak++;
                        agent_ban_sig_locked(a, pre_sig);
                        rosie_strlcpy(
                            a->recovery_hint,
                            "You ALREADY read this screen/terminal text into SCREEN_OR_TERMINAL_TEXT above! Do NOT call READ_SCREEN again — use the text, SCROLL down for more, OPEN_URL/CLICK a result, or emit DONE now.",
                            sizeof(a->recovery_hint)
                        );
                    }
                } else {
                    a->unchanged_streak++;
                }
                agent_push_trail_locked(a, cur_step, chan, step_desc, ok ? (same_rs ? "already-read" : "ok") : "empty", ok);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                continue;
            }

            case ROSIE_AG_REMEMBER: {
                chan = "Mem";
                const char *k = act.arg1[0] ? act.arg1 : "note";
                const char *v = act.arg2[0] ? act.arg2 : act.thought;
                snprintf(step_desc, sizeof(step_desc), "Remember %.32s = %.64s", k, v);
                ag_mutex_lock(&a->mu);
                ok = rosie_cu_mem_set_reg(&a->mem, k, v, ROSIE_REG_NEEDED_NOW, scene->win_id,
                                          (RosieCuRect){ 0, 0, 0, 0 }, (uint64_t)rosie_time_monotonic_us());
                rosie_cu_ledger_set_fact(&a->ledger, k, v, "remember");
                a->snap.ledger_facts = a->ledger.n_facts;
                a->snap.tool_hits++;
                if (ok && a->plan_idx < a->n_plan_steps) {
                    a->plan_idx++;
                    rosie_cu_ledger_complete_active(&a->ledger, step_desc, scene);
                }
                agent_push_trail_locked(a, cur_step, chan, step_desc, ok ? "saved" : "full", ok);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                continue;
            }

            case ROSIE_AG_SCHEDULE: {
                chan = "Sched";
                const char *when = act.arg1[0] ? act.arg1 : "+5min";
                const char *cmd = act.arg2[0] ? act.arg2 : "rosie notice 'Scheduled check' 'Reminder ready'";
                char jid[32];
                snprintf(jid, sizeof(jid), "ag-%u", cur_step);
                snprintf(step_desc, sizeof(step_desc), "Schedule [%.24s] %.72s", when, cmd);
                ok = a->host.schedule_task && a->host.schedule_task(a->host_ctx, jid, when, cmd);
                ag_mutex_lock(&a->mu);
                a->snap.tool_hits++;
                if (ok && a->plan_idx < a->n_plan_steps) a->plan_idx++;
                agent_push_trail_locked(a, cur_step, chan, step_desc, ok ? "armed" : "err", ok);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                continue;
            }

            case ROSIE_AG_SCROLL_UNTIL: {
                chan = "Tool";
                RosieScrollUntilResult sres;
                memset(&sres, 0, sizeof(sres));
                int32_t dy = act.scroll_dy != 0 ? act.scroll_dy : 4;
                if (a->host.scroll_until &&
                    a->host.scroll_until(a->host_ctx, act.arg1, dy, 8u, &sres)) {
                    ok = sres.found;
                    snprintf(step_desc, sizeof(step_desc), "ScrollUntil \"%.50s\" (%u steps)",
                             act.arg1, sres.steps_taken);
                    if (sres.found) {
                        ag_mutex_lock(&a->mu);
                        snprintf(a->last_read_text, sizeof(a->last_read_text),
                                 "FOUND \"%s\" at (%d,%d %dx%d)", sres.matched_text,
                                 sres.target_rect.x, sres.target_rect.y,
                                 sres.target_rect.w, sres.target_rect.h);
                        a->snap.tool_hits++;
                        ag_mutex_unlock(&a->mu);
                        mutates_ui = true;
                    }
                } else {
                    snprintf(step_desc, sizeof(step_desc), "ScrollUntil \"%.50s\" (unavail)", act.arg1);
                }
                break;
            }

            case ROSIE_AG_HOVER_PROBE: {
                chan = "Tool";
                int32_t hx = 0, hy = 0;
                const char *comma = strchr(act.arg1, ',');
                if (comma) {
                    hx = (int32_t)strtol(act.arg1, NULL, 10);
                    hy = (int32_t)strtol(comma + 1, NULL, 10);
                }
                RosieHoverProbeResult hres;
                memset(&hres, 0, sizeof(hres));
                if (a->host.hover_probe && hx > 0 && hy > 0 &&
                    a->host.hover_probe(a->host_ctx, scene->app_id, hx, hy, &hres)) {
                    ok = hres.found;
                    snprintf(step_desc, sizeof(step_desc), "Hover (%d,%d) -> \"%.60s\"%s",
                             hx, hy, hres.tooltip, hres.from_atlas_cache ? " [atlas]" : "");
                    if (hres.found) {
                        ag_mutex_lock(&a->mu);
                        snprintf(a->last_read_text, sizeof(a->last_read_text),
                                 "TOOLTIP@(%d,%d): %s", hx, hy, hres.tooltip);
                        rosie_cu_mem_set_reg(&a->mem, "last_tooltip", hres.tooltip,
                                             ROSIE_REG_NEEDED_NOW, scene->win_id, hres.popup_rect,
                                             (uint64_t)rosie_time_monotonic_us());
                        a->snap.tool_hits++;
                        ag_mutex_unlock(&a->mu);
                    }
                } else {
                    snprintf(step_desc, sizeof(step_desc), "HoverProbe (%d,%d)", hx, hy);
                }
                break;
            }

            case ROSIE_AG_WORKSPACE:
                chan = "WM";
                if (rosie_str_ieq(act.arg1, "next"))      rosie_strlcpy(step_desc, "Next workspace", sizeof(step_desc));
                else if (rosie_str_ieq(act.arg1, "prev")) rosie_strlcpy(step_desc, "Previous workspace", sizeof(step_desc));
                else snprintf(step_desc, sizeof(step_desc), "Switching to workspace %.24s", act.arg1);
                ag_mutex_lock(&a->mu);
                a->snap.phase = ROSIE_APHASE_ACTING;
                rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                agent_invalidate_page_perception_locked(a);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                ok = a->host.switch_workspace && a->host.switch_workspace(a->host_ctx, act.arg1);
                if (ok) {
                    ag_mutex_lock(&a->mu);
                    a->snap.wm_hits++;
                    ag_mutex_unlock(&a->mu);
                    mutates_ui = true;
                }
                break;

            case ROSIE_AG_FOCUS_WIN:
                chan = "WM";
                snprintf(step_desc, sizeof(step_desc), "Switching to %.64s", act.arg1);
                ag_mutex_lock(&a->mu);
                a->snap.phase = ROSIE_APHASE_ACTING;
                rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                agent_invalidate_page_perception_locked(a);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                ok = a->host.focus_window && a->host.focus_window(a->host_ctx, act.arg1);
                if (ok) {
                    ag_mutex_lock(&a->mu);
                    a->snap.wm_hits++;
                    ag_mutex_unlock(&a->mu);
                    mutates_ui = true;
                }
                break;

            case ROSIE_AG_OPEN_APP:
                chan = "WM";
                snprintf(step_desc, sizeof(step_desc), "Opening %.64s", act.arg1);
                ag_mutex_lock(&a->mu);
                a->snap.phase = ROSIE_APHASE_ACTING;
                rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                agent_invalidate_page_perception_locked(a);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                ok = a->host.open_app && a->host.open_app(a->host_ctx, act.arg1);
                if (ok) {
                    ag_mutex_lock(&a->mu);
                    a->snap.wm_hits++;
                    ag_mutex_unlock(&a->mu);
                    mutates_ui = true;
                    agent_sleep(a, 500u);
                }
                break;

            case ROSIE_AG_SWITCH_TAB: {
                chan = "Bridge";
                snprintf(step_desc, sizeof(step_desc), "Switching tab to %.56s", act.arg1);
                ag_mutex_lock(&a->mu);
                a->snap.phase = ROSIE_APHASE_ACTING;
                rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                agent_invalidate_page_perception_locked(a);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                if (a->host.bridge_switch_tab && a->host.bridge_switch_tab(a->host_ctx, act.arg1)) {
                    ok = true;
                    ag_mutex_lock(&a->mu);
                    a->snap.bridge_hits++;
                    ag_mutex_unlock(&a->mu);
                    mutates_ui = true;
                    agent_sleep(a, 280u);
                }
                break;
            }

            case ROSIE_AG_NEW_TAB: {
                chan = "Bridge";
                snprintf(step_desc, sizeof(step_desc), "Opening new tab %.52s", act.arg1);
                ag_mutex_lock(&a->mu);
                a->snap.phase = ROSIE_APHASE_ACTING;
                rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                agent_invalidate_page_perception_locked(a);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                if (a->host.bridge_new_tab && a->host.bridge_new_tab(a->host_ctx, act.arg1)) {
                    ok = true;
                    ag_mutex_lock(&a->mu);
                    a->snap.bridge_hits++;
                    ag_mutex_unlock(&a->mu);
                    mutates_ui = true;
                    agent_sleep(a, act.arg1[0] ? 1200u : 250u);
                } else if (act.arg1[0] && a->host.open_url && a->host.open_url(a->host_ctx, act.arg1)) {
                    chan = "URL";
                    ok = true;
                    mutates_ui = true;
                    agent_sleep(a, 1800u);
                }
                break;
            }

            case ROSIE_AG_CLOSE_TAB: {
                /* Non-Destructive Tab Invariant: NEVER close a user's existing tab unless the goal
                 * explicitly asked to close/shut/exit a tab! */
                const char *eff_g = (a->queue.n_tasks > 1u && a->active_phase_goal[0])
                                    ? a->active_phase_goal : a->snap.goal;
                char *glow = rosie_utf8_tolower(eff_g ? eff_g : "");
                bool close_ok = (glow && (strstr(glow, "close") != NULL || strstr(glow, "kapat") != NULL ||
                                          strstr(glow, "shut") != NULL || strstr(glow, "remove tab") != NULL));
                free(glow);
                if (!close_ok) {
                    chan = "Guard";
                    snprintf(step_desc, sizeof(step_desc), "Blocked unrequested CLOSE_TAB");
                    ag_mutex_lock(&a->mu);
                    a->unchanged_streak++;
                    rosie_strlcpy(
                        a->recovery_hint,
                        "The user did NOT ask to close any tab! Keep existing tabs open and use NEW_TAB, SWITCH_TAB, or OPEN_URL instead.",
                        sizeof(a->recovery_hint)
                    );
                    agent_push_trail_locked(a, cur_step, chan, step_desc, "blocked", false);
                    agent_emit_snapshot_locked(a);
                    ag_mutex_unlock(&a->mu);
                    continue;
                }
                chan = "Bridge";
                snprintf(step_desc, sizeof(step_desc), "Closing tab %.56s", act.arg1);
                ag_mutex_lock(&a->mu);
                a->snap.phase = ROSIE_APHASE_ACTING;
                rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                agent_invalidate_page_perception_locked(a);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                if (a->host.bridge_close_tab && a->host.bridge_close_tab(a->host_ctx, act.arg1)) {
                    ok = true;
                    ag_mutex_lock(&a->mu);
                    a->snap.bridge_hits++;
                    ag_mutex_unlock(&a->mu);
                    mutates_ui = true;
                    agent_sleep(a, 220u);
                } else if (a->host.input && a->host.input->key_combo && a->host.input->key_combo("Ctrl+w")) {
                    chan = "Key";
                    ok = true;
                    mutates_ui = true;
                    agent_sleep(a, 220u);
                }
                break;
            }

            case ROSIE_AG_DOUBLE_CLICK:
            case ROSIE_AG_RIGHT_CLICK: {
                bool is_right = (act.kind == ROSIE_AG_RIGHT_CLICK);
                chan = "Pointer";
                int32_t tx = -1, ty = -1;
                if (act.a11y_id >= 1u && act.a11y_id <= scene->n_nodes) {
                    const RosieSceneNode *n = &scene->nodes[act.a11y_id - 1u];
                    tx = n->rect.x + n->rect.w / 2;
                    ty = n->rect.y + n->rect.h / 2;
                    snprintf(step_desc, sizeof(step_desc), "%s %.56s",
                             is_right ? "Right-clicking" : "Double-clicking",
                             n->label[0] ? n->label : "element");
                } else if (act.arg1[0]) {
                    snprintf(step_desc, sizeof(step_desc), "%s %.56s",
                             is_right ? "Right-clicking" : "Double-clicking", act.arg1);
                    if (resolve_point_or_vision(a, scene, act.arg1, &tx, &ty)) {
                        chan = "Vision";
                    }
                }
                if (tx >= 0 && ty >= 0 && a->host.input && a->host.input->click) {
                    if (a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, tx, ty);
                    ok = a->host.input->click(tx, ty, is_right ? 3 : 1, !is_right);
                    if (ok && a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, tx, ty);
                    if (ok) {
                        ag_mutex_lock(&a->mu);
                        if (strcmp(chan, "Vision") == 0) a->snap.vision_hits++;
                        else a->snap.a11y_hits++;
                        a->snap.phase = ROSIE_APHASE_ACTING;
                        a->snap.last_click_x = tx;
                        a->snap.last_click_y = ty;
                        a->snap.last_click_os_pointer = true;
                        a->snap.click_seq++;
                        rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                        agent_emit_snapshot_locked(a);
                        ag_mutex_unlock(&a->mu);
                        mutates_ui = true;
                    }
                }
                break;
            }

            case ROSIE_AG_DRAG: {
                chan = "Pointer";
                char dmod[16] = "";
                char from_spec[256] = "";
                int dbtn = 1;
                rosie_cu_parse_drag_spec(act.arg1, dmod, sizeof(dmod), &dbtn, from_spec, sizeof(from_spec));
                snprintf(step_desc, sizeof(step_desc), "Dragging %.32s -> %.32s", from_spec, act.arg2);
                int32_t x1 = -1, y1 = -1, x2 = -1, y2 = -1;
                if (resolve_point_or_vision(a, scene, from_spec, &x1, &y1) &&
                    resolve_point_or_vision(a, scene, act.arg2, &x2, &y2) &&
                    a->host.input && (a->host.input->drag_ex || a->host.input->drag)) {
                    if (a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, x1, y1);
                    if (a->host.input->drag_ex && (dbtn != 1 || dmod[0] != '\0')) {
                        ok = a->host.input->drag_ex(x1, y1, x2, y2, dbtn, dmod[0] ? dmod : NULL, 280u);
                    } else if (a->host.input->drag) {
                        ok = a->host.input->drag(x1, y1, x2, y2, 260u);
                    } else {
                        ok = a->host.input->drag_ex(x1, y1, x2, y2, dbtn, dmod[0] ? dmod : NULL, 260u);
                    }
                    if (ok && a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, x2, y2);
                    if (ok) {
                        ag_mutex_lock(&a->mu);
                        a->snap.vision_hits++;
                        a->snap.phase = ROSIE_APHASE_ACTING;
                        a->snap.last_click_x = x2;
                        a->snap.last_click_y = y2;
                        a->snap.last_click_os_pointer = true;
                        a->snap.click_seq++;
                        rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                        agent_emit_snapshot_locked(a);
                        ag_mutex_unlock(&a->mu);
                        mutates_ui = true;
                    }
                }
                break;
            }

            case ROSIE_AG_OPEN_URL: {
                chan = "URL";
                const char *host_p = act.arg1;
                if (strncmp(host_p, "https://", 8) == 0) host_p += 8;
                else if (strncmp(host_p, "http://", 7) == 0) host_p += 7;
                if (strncmp(host_p, "www.", 4) == 0) host_p += 4;
                char clean_u[64];
                size_t ul = 0;
                while (host_p[ul] && host_p[ul] != '/' && host_p[ul] != '?' && ul + 1 < sizeof(clean_u)) {
                    clean_u[ul] = host_p[ul];
                    ul++;
                }
                clean_u[ul] = '\0';
                snprintf(step_desc, sizeof(step_desc), "Opening %.56s", clean_u[0] ? clean_u : act.arg1);
                ag_mutex_lock(&a->mu);
                a->snap.phase = ROSIE_APHASE_ACTING;
                rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                agent_invalidate_page_perception_locked(a);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                if (a->host.bridge_available && a->host.bridge_available(a->host_ctx) &&
                    a->host.bridge_navigate && a->host.bridge_navigate(a->host_ctx, act.arg1)) {
                    chan = "Bridge";
                    ok = true;
                    ag_mutex_lock(&a->mu);
                    a->snap.bridge_hits++;
                    ag_mutex_unlock(&a->mu);
                    mutates_ui = true;
                    /* Wait up to 2.0s (in 250ms polls) for browser navigation URL to actually change
                     * so slow sites like Instagram/Reddit never fail post-verification & open 3 tabs! */
                    char prev_url[256];
                    rosie_strlcpy(prev_url, scene ? scene->url : "", sizeof(prev_url));
                    for (int wi = 0; wi < 8 && !atomic_load(&a->stop_req); wi++) {
                        agent_sleep(a, 250u);
                        if (a->host.capture_scene && prev_url[0]) {
                            RosieSceneGraph *chk = (RosieSceneGraph *)calloc(1u, sizeof(RosieSceneGraph));
                            if (chk) {
                                uint32_t ct = 0u;
                                bool got_c = a->host.capture_scene(a->host_ctx, chk, &ct);
                                bool changed = got_c && chk->url[0] && strcmp(chk->url, prev_url) != 0;
                                free(chk);
                                if (changed) break;
                            }
                        }
                    }
                } else {
                    ok = a->host.open_url && a->host.open_url(a->host_ctx, act.arg1);
                    if (ok) {
                        ag_mutex_lock(&a->mu);
                        a->snap.wm_hits++;
                        ag_mutex_unlock(&a->mu);
                        mutates_ui = true;
                        agent_sleep(a, 2200u);
                    }
                }
                break;
            }

            case ROSIE_AG_SHELL: {
                chan = "Shell";
                snprintf(step_desc, sizeof(step_desc), "$ %.100s", act.arg1);
                char sout[960] = "";
                int rc = -1;
                ok = a->host.run_shell && a->host.run_shell(a->host_ctx, act.arg1, sout, sizeof(sout), &rc);
                ag_mutex_lock(&a->mu);
                char sh_sig[128];
                snprintf(sh_sig, sizeof(sh_sig), "SH:%.120s", act.arg1);
                bool same_sh = (strcmp(sh_sig, a->last_act_sig) == 0);
                rosie_strlcpy(a->last_act_sig, sh_sig, sizeof(a->last_act_sig));
                if (ok) {
                    a->snap.shell_hits++;
                    snprintf(a->last_shell_out, sizeof(a->last_shell_out), "(rc=%d) %.940s", rc, sout);
                    if (sout[0]) {
                        (void)rosie_cu_ledger_ingest_text(&a->ledger, "shell", sout);
                        a->snap.ledger_facts = a->ledger.n_facts;
                    }
                    a->unchanged_streak = same_sh ? (a->unchanged_streak + 1u) : 1u;
                    if (!same_sh && a->plan_idx < a->n_plan_steps) {
                        a->plan_idx++;
                        rosie_cu_ledger_complete_active(&a->ledger, sout[0] ? sout : step_desc, scene);
                    }
                } else {
                    snprintf(a->last_shell_out, sizeof(a->last_shell_out), "(failed rc=%d)", rc);
                    a->unchanged_streak++;
                }
                agent_push_trail_locked(a, cur_step, chan, step_desc, ok ? "ok" : "err", ok);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                continue;
            }

            case ROSIE_AG_CLICK_A11Y:
                chan = "A11y";
                if (act.a11y_id >= 1u && act.a11y_id <= scene->n_nodes) {
                    const RosieSceneNode *n = &scene->nodes[act.a11y_id - 1u];
                    int32_t cx = n->rect.x + n->rect.w / 2;
                    int32_t cy = n->rect.y + n->rect.h / 2;
                    snprintf(step_desc, sizeof(step_desc), "Clicking %.64s", n->label[0] ? n->label : "button");
                    bool via_bridge = ((n->source_mask & ROSIE_SRC_BRIDGE) != 0u &&
                                       n->bridge_elem_id > 0u &&
                                       a->host.bridge_click != NULL &&
                                       a->host.bridge_click(a->host_ctx, n->bridge_elem_id, n->label));
                    bool via_os_ptr = false;
                    if (via_bridge) {
                        chan = "Bridge";
                        ok = true;
                    } else if ((n->source_mask & ROSIE_SRC_A11Y) != 0u &&
                               a->host.a11y_invoke != NULL &&
                               a->host.a11y_invoke(a->host_ctx, n->label, n->rect)) {
                        chan = "A11y";
                        ok = true;
                    } else if (a->host.input && a->host.input->click) {
                        if (a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, cx, cy);
                        ok = a->host.input->click(cx, cy, 1, false);
                        if (ok && a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, cx, cy);
                        via_os_ptr = ok;
                    }
                    if (ok) {
                        ag_mutex_lock(&a->mu);
                        if (via_bridge) a->snap.bridge_hits++;
                        else            a->snap.a11y_hits++;
                        a->snap.phase = ROSIE_APHASE_ACTING;
                        a->snap.last_click_x = cx;
                        a->snap.last_click_y = cy;
                        a->snap.last_click_os_pointer = via_os_ptr;
                        a->snap.click_seq++;
                        rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                        agent_emit_snapshot_locked(a);
                        ag_mutex_unlock(&a->mu);
                        mutates_ui = true;
                    }
                } else if (rosie_agent_is_terminal_focus_click(scene->app_id, act.arg1)) {
                    chan = "Term";
                    rosie_strlcpy(step_desc, "Terminal already focused", sizeof(step_desc));
                    ag_mutex_lock(&a->mu);
                    a->snap.wm_hits++;
                    a->unchanged_streak = 0u;
                    if (a->plan_idx < a->n_plan_steps) a->plan_idx++;
                    rosie_strlcpy(
                        a->recovery_hint,
                        "The terminal window is ALREADY focused and ready for keyboard input — emit TYPE or KEY \"Ctrl+Shift+V\" directly without clicking!",
                        sizeof(a->recovery_hint)
                    );
                    agent_push_trail_locked(a, cur_step, chan, step_desc, "focused", true);
                    agent_emit_snapshot_locked(a);
                    ag_mutex_unlock(&a->mu);
                    continue;
                } else {
                    snprintf(step_desc, sizeof(step_desc), "Could not find element");
                }
                break;

            case ROSIE_AG_FIND_CLICK: {
                if (rosie_agent_is_terminal_focus_click(scene->app_id, act.arg1)) {
                    chan = "Term";
                    rosie_strlcpy(step_desc, "Terminal already focused", sizeof(step_desc));
                    ag_mutex_lock(&a->mu);
                    a->snap.wm_hits++;
                    a->unchanged_streak = 0u;
                    if (a->plan_idx < a->n_plan_steps) a->plan_idx++;
                    rosie_strlcpy(
                        a->recovery_hint,
                        "The terminal window is ALREADY focused and ready for keyboard input — emit TYPE or KEY \"Ctrl+Shift+V\" directly without clicking!",
                        sizeof(a->recovery_hint)
                    );
                    agent_push_trail_locked(a, cur_step, chan, step_desc, "focused", true);
                    agent_emit_snapshot_locked(a);
                    ag_mutex_unlock(&a->mu);
                    continue;
                }
                chan = "Vision";
                snprintf(step_desc, sizeof(step_desc), "Clicking %.64s", act.arg1);

                /* Semantic-First Fast Path: if `scene` ALREADY contains a matching Bridge/A11y
                 * element (e.g. FIND_CLICK "Create Release button" -> [3] button "Create Release"),
                 * click it deterministically in 0 ms without burning a slow visual grounding pass!
                 */
                const RosieSceneNode *sem_hit = rosie_scene_find_label(scene, act.arg1, ROSIE_ROLE_UNKNOWN);
                if (!sem_hit && act.arg1[0]) {
                    char trimmed_q[128];
                    rosie_strlcpy(trimmed_q, act.arg1, sizeof(trimmed_q));
                    rosie_str_trim_inplace(trimmed_q);
                    static const char *const k_suffixes[] = {
                        " button", " btn", " link", " input", " field", " box", " tab", " icon"
                    };
                    for (size_t si = 0u; si < ROSIE_ARRAY_LEN(k_suffixes); si++) {
                        size_t qlen = strlen(trimmed_q);
                        size_t slen = strlen(k_suffixes[si]);
                        if (qlen > slen && rosie_str_ieq(trimmed_q + qlen - slen, k_suffixes[si])) {
                            trimmed_q[qlen - slen] = '\0';
                            rosie_str_trim_inplace(trimmed_q);
                            break;
                        }
                    }
                    if (trimmed_q[0]) {
                        sem_hit = rosie_scene_find_label(scene, trimmed_q, ROSIE_ROLE_UNKNOWN);
                    }
                }
                if (sem_hit) {
                    int32_t cx = sem_hit->rect.x + sem_hit->rect.w / 2;
                    int32_t cy = sem_hit->rect.y + sem_hit->rect.h / 2;
                    bool via_br = ((sem_hit->source_mask & ROSIE_SRC_BRIDGE) != 0u &&
                                   sem_hit->bridge_elem_id > 0u &&
                                   a->host.bridge_click != NULL &&
                                   a->host.bridge_click(a->host_ctx, sem_hit->bridge_elem_id, sem_hit->label));
                    bool via_os_ptr = false;
                    if (via_br) {
                        chan = "Bridge";
                        ok = true;
                    } else if (a->host.input && a->host.input->click) {
                        chan = "A11y";
                        if (a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, cx, cy);
                        ok = a->host.input->click(cx, cy, 1, false);
                        if (ok && a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, cx, cy);
                        via_os_ptr = ok;
                    }
                    if (ok) {
                        ag_mutex_lock(&a->mu);
                        if (via_br) a->snap.bridge_hits++;
                        else        a->snap.a11y_hits++;
                        a->snap.phase = ROSIE_APHASE_ACTING;
                        a->snap.last_click_x = cx;
                        a->snap.last_click_y = cy;
                        a->snap.last_click_os_pointer = via_os_ptr;
                        a->snap.click_seq++;
                        rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                        agent_emit_snapshot_locked(a);
                        ag_mutex_unlock(&a->mu);
                        mutates_ui = true;
                        break;
                    }
                }

                /* Do NOT mirror literal query text on screen during capture (avoids self-OCR!). */
                ag_mutex_lock(&a->mu);
                a->snap.phase = ROSIE_APHASE_LOOKING;
                rosie_strlcpy(a->snap.channel, chan, sizeof(a->snap.channel));
                rosie_strlcpy(a->snap.status_line, "Looking on screen", sizeof(a->snap.status_line));
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);

                int32_t vx = -1, vy = -1;
                if (a->host.visual_ground && a->host.visual_ground(a->host_ctx, act.arg1, &vx, &vy) &&
                    vx >= 0 && vy >= 0 && a->host.input && a->host.input->click) {
                    if (a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, vx, vy);
                    ok = a->host.input->click(vx, vy, 1, false);
                    if (ok && a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, vx, vy);
                    /* Milestone 25: Live post-click visual effect check + safe single runner-up retry */
                    if (ok && a->host.verify_visual_click && tier == ROSIE_TIER_1_AUTO) {
                        int32_t rx = -1, ry = -1;
                        if (!a->host.verify_visual_click(a->host_ctx, vx, vy, &rx, &ry) &&
                            rx >= 0 && ry >= 0 && (rx != vx || ry != vy)) {
                            if (a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, rx, ry);
                            if (a->host.input->click(rx, ry, 1, false)) {
                                vx = rx;
                                vy = ry;
                                if (a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, vx, vy);
                            }
                        }
                    }
                    if (ok) {
                        ag_mutex_lock(&a->mu);
                        a->snap.vision_hits++;
                        a->snap.phase = ROSIE_APHASE_ACTING;
                        a->snap.last_click_x = vx;
                        a->snap.last_click_y = vy;
                        a->snap.last_click_os_pointer = true;
                        a->snap.click_seq++;
                        rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                        agent_emit_snapshot_locked(a);
                        ag_mutex_unlock(&a->mu);
                        mutates_ui = true;
                    }
                }
                break;
            }

            case ROSIE_AG_TYPE: {
                chan = act.a11y_id > 0u ? "A11y" : "Key";
                const char *txt = act.arg1[0] ? act.arg1 : act.arg2;
                if (act.arg2[0] && act.arg1[0] && isdigit((unsigned char)act.arg1[0]) && atoi(act.arg1) > 0) {
                    txt = act.arg2;
                }
                /* Non-idempotent fuzzy duplicate TYPE guard: prevent re-sending exact OR rephrased
                 * versions of a message already sent into this window!
                 */
                bool only_ws = true;
                for (const char *q = txt; *q; q++) {
                    if (!isspace((unsigned char)*q)) { only_ws = false; break; }
                }
                if (only_ws || (txt[0] && a->last_typed_text[0] &&
                    a->last_typed_win == scene->win_id &&
                    cur_step > a->last_typed_step && (cur_step - a->last_typed_step) <= 6u &&
                    type_payloads_similar(txt, a->last_typed_text))) {
                    ag_mutex_lock(&a->mu);
                    rosie_strlcpy(
                        a->recovery_hint,
                        "That message was ALREADY typed and submitted into this window! Do NOT call TYPE again — call WATCH to wait for a reply, LOOK to read what appeared, or DONE.",
                        sizeof(a->recovery_hint)
                    );
                    if (a->plan_idx < a->n_plan_steps) a->plan_idx++;
                    agent_push_trail_locked(a, cur_step, "Guard", "Already sent", "skipped", true);
                    rosie_strlcpy(a->snap.status_line, "Waiting for a reply", sizeof(a->snap.status_line));
                    agent_emit_snapshot_locked(a);
                    ag_mutex_unlock(&a->mu);
                    continue;
                }
                /* Contract 1 (Pre-Type Focus Guard): never blind-type into thin air! */
                {
                    RosieContractVerdict ptv = rosie_cu_contract_pre_type(scene, act.a11y_id);
                    if (ptv.status == ROSIE_CONTRACT_REJECT) {
                        ag_mutex_lock(&a->mu);
                        a->snap.contract_blocks++;
                        a->unchanged_streak++;
                        a->had_mutating_action = true;
                        a->last_mutating_ok = false;
                        rosie_strlcpy(a->recovery_hint, ptv.hint, sizeof(a->recovery_hint));
                        agent_push_trail_locked(a, cur_step, "Contract", ptv.reason, "focus-block", false);
                        rosie_strlcpy(a->snap.channel, "Contract", sizeof(a->snap.channel));
                        rosie_strlcpy(a->snap.status_line, "Focusing input first", sizeof(a->snap.status_line));
                        agent_emit_snapshot_locked(a);
                        ag_mutex_unlock(&a->mu);
                        continue;
                    }
                    if (ptv.status == ROSIE_CONTRACT_AUTO_FIX && act.a11y_id == 0u) {
                        act.a11y_id = ptv.auto_focus_som_id;
                    }
                }

                if (strlen(txt) > 36u) rosie_strlcpy(step_desc, "Typing your message", sizeof(step_desc));
                else                   snprintf(step_desc, sizeof(step_desc), "Typing %.36s", txt);
                ag_mutex_lock(&a->mu);
                a->snap.phase = ROSIE_APHASE_ACTING;
                rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                agent_invalidate_page_perception_locked(a);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);

                bool typed_via_bridge = false;
                if (a->host.bridge_type) {
                    if (act.a11y_id >= 1u && act.a11y_id <= scene->n_nodes) {
                        const RosieSceneNode *tn = &scene->nodes[act.a11y_id - 1u];
                        if ((tn->source_mask & ROSIE_SRC_BRIDGE) && tn->bridge_elem_id > 0u) {
                            typed_via_bridge = a->host.bridge_type(a->host_ctx, tn->bridge_elem_id, txt, act.submit);
                        }
                    } else if (scene->url[0] && scene->active_editable) {
                        typed_via_bridge = a->host.bridge_type(a->host_ctx, 0u, txt, act.submit);
                    }
                }
                if (typed_via_bridge) {
                    chan = "Bridge";
                    ok = true;
                    ag_mutex_lock(&a->mu);
                    a->snap.bridge_hits++;
                    ag_mutex_unlock(&a->mu);
                } else {
                    bool typed_via_a11y = false;
                    if (!act.submit && act.a11y_id >= 1u && act.a11y_id <= scene->n_nodes &&
                        a->host.a11y_set_text != NULL) {
                        const RosieSceneNode *an = &scene->nodes[act.a11y_id - 1u];
                        if ((an->source_mask & ROSIE_SRC_A11Y) != 0u) {
                            typed_via_a11y = a->host.a11y_set_text(a->host_ctx, an->label, an->rect, txt);
                        }
                    }
                    if (typed_via_a11y) {
                        chan = "A11y";
                        ok = true;
                    } else {
                        if (act.a11y_id >= 1u && act.a11y_id <= scene->n_nodes && a->host.input && a->host.input->click) {
                            const RosieSceneNode *n = &scene->nodes[act.a11y_id - 1u];
                            int32_t tx_c = n->rect.x + n->rect.w / 2;
                            int32_t ty_c = n->rect.y + n->rect.h / 2;
                            if (a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, tx_c, ty_c);
                            a->host.input->click(tx_c, ty_c, 1, false);
                            if (a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, tx_c, ty_c);
                            agent_sleep(a, 80u);
                        }
                        ok = a->host.input && a->host.input->type_utf8 && a->host.input->type_utf8(txt);
                        if (ok && act.submit && a->host.input && a->host.input->key_combo) {
                            agent_sleep(a, 60u);
                            a->host.input->key_combo("Return");
                        }
                    }
                }
                if (ok) {
                    rosie_strlcpy(a->last_typed_text, txt, sizeof(a->last_typed_text));
                    a->last_typed_step = cur_step;
                    a->last_typed_win  = scene->win_id;
                    mutates_ui = true;
                }
                break;
            }

            case ROSIE_AG_KEY:
                chan = "Key";
                snprintf(step_desc, sizeof(step_desc), "Key %.110s", act.arg1);
                ok = a->host.input && a->host.input->key_combo && a->host.input->key_combo(act.arg1);
                if (ok) mutates_ui = true;
                break;

            case ROSIE_AG_SCROLL:
                chan = "Scroll";
                snprintf(step_desc, sizeof(step_desc), "Scroll %s (%d)", act.scroll_dy < 0 ? "up" : "down",
                         act.scroll_dy < 0 ? -act.scroll_dy : act.scroll_dy);
                if (scene->url[0] && a->host.bridge_scroll && a->host.bridge_scroll(a->host_ctx, act.scroll_dy)) {
                    chan = "Bridge";
                    ok = true;
                    ag_mutex_lock(&a->mu);
                    a->snap.bridge_hits++;
                    ag_mutex_unlock(&a->mu);
                } else {
                    if (a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, 640, 400);
                    ok = a->host.input && a->host.input->scroll && a->host.input->scroll(640, 400, 0, act.scroll_dy);
                    if (ok && a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, 640, 400);
                }
                if (ok) mutates_ui = true;
                break;

            case ROSIE_AG_SCROLL_AT: {
                chan = "Scroll";
                int32_t sx = -1, sy = -1;
                int32_t dy = act.scroll_dy != 0 ? act.scroll_dy : 4;
                if (act.a11y_id >= 1u && act.a11y_id <= scene->n_nodes) {
                    const RosieSceneNode *n = &scene->nodes[act.a11y_id - 1u];
                    sx = n->rect.x + n->rect.w / 2;
                    sy = n->rect.y + n->rect.h / 2;
                } else if (act.arg1[0]) {
                    if (resolve_point_or_vision(a, scene, act.arg1, &sx, &sy)) {
                        chan = "Vision";
                    }
                }
                snprintf(step_desc, sizeof(step_desc), "Scroll %s at %.44s (%d,%d)",
                         dy < 0 ? "up" : "down", act.arg1[0] ? act.arg1 : "pane", sx, sy);
                if (sx >= 0 && sy >= 0 && a->host.input && a->host.input->scroll) {
                    if (a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, sx, sy);
                    ok = a->host.input->scroll(sx, sy, 0, dy);
                    if (ok && a->host.note_synthetic_pointer) a->host.note_synthetic_pointer(a->host_ctx, sx, sy);
                    if (ok) {
                        ag_mutex_lock(&a->mu);
                        if (strcmp(chan, "Vision") == 0) a->snap.vision_hits++;
                        a->snap.last_click_x = sx;
                        a->snap.last_click_y = sy;
                        ag_mutex_unlock(&a->mu);
                        mutates_ui = true;
                    }
                }
                break;
            }

            case ROSIE_AG_GO_BACK: {
                chan = "Nav";
                rosie_strlcpy(step_desc, "Going back", sizeof(step_desc));
                ag_mutex_lock(&a->mu);
                a->snap.phase = ROSIE_APHASE_ACTING;
                rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                agent_invalidate_page_perception_locked(a);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                if ((scene->url[0] || (a->host.bridge_available && a->host.bridge_available(a->host_ctx))) &&
                    a->host.bridge_back && a->host.bridge_back(a->host_ctx)) {
                    chan = "Bridge";
                    ok = true;
                    ag_mutex_lock(&a->mu);
                    a->snap.bridge_hits++;
                    ag_mutex_unlock(&a->mu);
                } else if (a->host.input && a->host.input->key_combo) {
                    chan = "Key";
                    ok = a->host.input->key_combo("Alt+Left");
                }
                if (ok) mutates_ui = true;
                break;
            }

            case ROSIE_AG_WAIT_TEXT: {
                chan = "Wait";
                snprintf(step_desc, sizeof(step_desc), "Waiting for \"%.64s\"", act.arg1);
                ag_mutex_lock(&a->mu);
                a->snap.phase = ROSIE_APHASE_WATCHING;
                rosie_strlcpy(a->snap.channel, chan, sizeof(a->snap.channel));
                rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                if (a->host.bridge_wait_text && a->host.bridge_wait_text(a->host_ctx, act.arg1, 4000)) {
                    chan = "Bridge";
                    ok = true;
                    ag_mutex_lock(&a->mu);
                    a->snap.bridge_hits++;
                    ag_mutex_unlock(&a->mu);
                } else {
                    agent_sleep(a, 450u);
                    char rbuf[512] = "";
                    if (a->host.bridge_read && a->host.bridge_read(a->host_ctx, rbuf, sizeof(rbuf)) &&
                        (!act.arg1[0] || strstr(rbuf, act.arg1) != NULL)) {
                        chan = "Bridge";
                        ok = true;
                    } else if (a->host.read_terminal && a->host.read_terminal(a->host_ctx, rbuf, sizeof(rbuf)) &&
                               (!act.arg1[0] || strstr(rbuf, act.arg1) != NULL)) {
                        chan = "Term";
                        ok = true;
                    }
                }
                ag_mutex_lock(&a->mu);
                a->snap.tool_hits++;
                if (ok) {
                    if (act.arg1[0]) {
                        snprintf(a->last_read_text, sizeof(a->last_read_text), "APPEARED: %s", act.arg1);
                        rosie_cu_ledger_set_fact(&a->ledger, "waited_text", act.arg1, "wait");
                        a->snap.ledger_facts = a->ledger.n_facts;
                    }
                    a->unchanged_streak = 0u;
                    a->recovery_hint[0] = '\0';
                    if (a->plan_idx < a->n_plan_steps) {
                        a->plan_idx++;
                        rosie_cu_ledger_complete_active(&a->ledger, step_desc, scene);
                    }
                } else {
                    a->unchanged_streak++;
                    snprintf(a->recovery_hint, sizeof(a->recovery_hint),
                             "WAIT_TEXT \"%.60s\" timed out — call READ_SCREEN or try another action.", act.arg1);
                }
                agent_push_trail_locked(a, cur_step, chan, step_desc, ok ? "appeared" : "timeout", ok);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                continue;
            }

            case ROSIE_AG_TOOL: {
                chan = "Tool";
                const char *tname = act.arg1[0] ? act.arg1 : "";
                const char *targs = act.arg2[0] ? act.arg2 : "{}";
                snprintf(step_desc, sizeof(step_desc), "Tool %.64s", tname);
                ag_mutex_lock(&a->mu);
                a->snap.phase = ROSIE_APHASE_ACTING;
                rosie_strlcpy(a->snap.channel, chan, sizeof(a->snap.channel));
                rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);

                char tout[960] = "";
                ok = a->host.bridges && tname[0] &&
                     rosie_bridges_call_tool(a->host.bridges, tname, targs, tout, sizeof(tout), 6000);
                ag_mutex_lock(&a->mu);
                if (ok) {
                    a->snap.tool_hits++;
                    a->snap.bridge_hits++;
                    snprintf(a->last_read_text, sizeof(a->last_read_text), "TOOL(%.48s): %.920s", tname, tout);
                    if (tout[0]) {
                        (void)rosie_cu_ledger_ingest_text(&a->ledger, tname, tout);
                        a->snap.ledger_facts = a->ledger.n_facts;
                    }
                    a->unchanged_streak = 0u;
                    a->recovery_hint[0] = '\0';
                    if (a->plan_idx < a->n_plan_steps) {
                        a->plan_idx++;
                        rosie_cu_ledger_complete_active(&a->ledger, tout[0] ? tout : step_desc, scene);
                    }
                } else {
                    a->unchanged_streak++;
                    snprintf(a->recovery_hint, sizeof(a->recovery_hint),
                             "Bridge tool \"%.48s\" failed — verify tool name & JSON args or try another channel.", tname);
                }
                agent_push_trail_locked(a, cur_step, chan, step_desc, ok ? "ok" : "err", ok);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                continue;
            }

            case ROSIE_AG_GUIDE: {
                chan = "Guide";
                RosieCuRect grect = { 0, 0, 0, 0 };
                char glabel[96] = "";
                const RosieSceneNode *gn = NULL;
                if (act.a11y_id >= 1u && act.a11y_id <= scene->n_nodes) {
                    gn = &scene->nodes[act.a11y_id - 1u];
                } else if (act.arg1[0]) {
                    gn = rosie_scene_find_label(scene, act.arg1, ROSIE_ROLE_UNKNOWN);
                }
                if (gn && gn->rect.w > 2 && gn->rect.h > 2) {
                    grect = gn->rect;
                    rosie_strlcpy(glabel, act.arg2[0] ? act.arg2 : (act.arg1[0] ? act.arg1 : gn->label),
                                  sizeof(glabel));
                    ok = true;
                } else if (act.arg1[0] && a->host.visual_ground) {
                    int32_t vx = -1, vy = -1;
                    if (a->host.visual_ground(a->host_ctx, act.arg1, &vx, &vy) && vx >= 0 && vy >= 0) {
                        grect = (RosieCuRect){ vx > 44 ? vx - 44 : 0, vy > 22 ? vy - 22 : 0, 88, 44 };
                        rosie_strlcpy(glabel, act.arg2[0] ? act.arg2 : act.arg1, sizeof(glabel));
                        ok = true;
                    }
                }
                if (!glabel[0]) rosie_strlcpy(glabel, "Right here", sizeof(glabel));
                snprintf(step_desc, sizeof(step_desc), "Highlighted %.64s", glabel);
                if (ok) {
                    if (a->host.show_guide) {
                        a->host.show_guide(a->host_ctx, grect, glabel, ROSIE_GUIDE_DEFAULT_MS);
                    }
                    ag_mutex_lock(&a->mu);
                    a->snap.guide_rect        = grect;
                    rosie_strlcpy(a->snap.guide_label, glabel, sizeof(a->snap.guide_label));
                    a->snap.guide_duration_ms = ROSIE_GUIDE_DEFAULT_MS;
                    a->snap.guide_seq++;
                    a->snap.tool_hits++;
                    a->snap.state = ROSIE_AGENT_DONE;
                    a->snap.phase = ROSIE_APHASE_DONE;
                    rosie_strlcpy(a->snap.channel, chan, sizeof(a->snap.channel));
                    rosie_strlcpy(a->snap.status_line, step_desc, sizeof(a->snap.status_line));
                    agent_push_trail_locked(a, cur_step, chan, step_desc, "guided", true);
                    agent_snapshot_completed_mission_locked(a);
                    agent_emit_snapshot_locked(a);
                    ag_mutex_unlock(&a->mu);
                    if (a->host.notify_user) {
                        a->host.notify_user(a->host_ctx, "Rosie Guide", step_desc, false, false);
                    }
                    free(scene);
                    return NULL;
                }
                ag_mutex_lock(&a->mu);
                a->unchanged_streak++;
                rosie_strlcpy(a->recovery_hint, "Could not locate element to highlight — pick an exact A11Y_ELEMENTS id.",
                              sizeof(a->recovery_hint));
                agent_push_trail_locked(a, cur_step, chan, step_desc, "not-found", false);
                agent_emit_snapshot_locked(a);
                ag_mutex_unlock(&a->mu);
                continue;
            }

            default:
                break;
        }

        /* 5) Deterministic Perceptual Verification + Drop B `diff_after_action` + Bank-4 & UI-JIT */
        uint32_t post_changed = 1u;
        RosieSceneGraph post_sc;
        memset(&post_sc, 0, sizeof(post_sc));
        char diff_summary[256] = "";
        if (mutates_ui) {
            agent_sleep(a, strcmp(chan, "Bridge") == 0 ? 50u : 240u);
            if (a->host.diff_after_action) {
                RosieDiffResult dres;
                memset(&dres, 0, sizeof(dres));
                char new_txt[160] = "";
                if (a->host.diff_after_action(a->host_ctx, &dres, new_txt, sizeof(new_txt))) {
                    post_changed = dres.changed ? (dres.dirty_tiles > 0u ? dres.dirty_tiles : 1u) : 0u;
                    if (dres.changed) {
                        snprintf(diff_summary, sizeof(diff_summary),
                                 "%.40s @(%d,%d) -> changed bbox=(%d,%d %dx%d) tiles=%u%s%.100s",
                                 step_desc, a->snap.last_click_x, a->snap.last_click_y,
                                 dres.changed_bbox.x, dres.changed_bbox.y,
                                 dres.changed_bbox.w, dres.changed_bbox.h,
                                 dres.dirty_tiles, new_txt[0] ? " text=" : "", new_txt);
                    } else if (act.kind == ROSIE_AG_CLICK_A11Y || act.kind == ROSIE_AG_FIND_CLICK ||
                               act.kind == ROSIE_AG_DOUBLE_CLICK || act.kind == ROSIE_AG_RIGHT_CLICK ||
                               act.kind == ROSIE_AG_DRAG || act.kind == ROSIE_AG_SCROLL_AT) {
                        snprintf(diff_summary, sizeof(diff_summary),
                                 "NO_VISUAL_CHANGE after %.40s @(%d,%d) — target may be disabled, unfocused, or slightly missed; try another element/channel.",
                                 step_desc, a->snap.last_click_x, a->snap.last_click_y);
                    }
                }
            }
            if (a->host.capture_scene) {
                uint32_t cap_chg = 0u;
                a->host.capture_scene(a->host_ctx, &post_sc, &cap_chg);
                if (!a->host.diff_after_action) post_changed = cap_chg;
                else if (cap_chg > post_changed) post_changed = cap_chg;
            }
        }
        uint64_t node_hash_after = post_sc.app_id[0] ? rosie_uijit_fingerprint_node(&post_sc) : node_hash_before;
        uint64_t post_us = (uint64_t)rosie_time_monotonic_us();

        ag_mutex_lock(&a->mu);
        char sig[128];
        snprintf(sig, sizeof(sig), "%d:%u:%.48s", (int)act.kind, act.a11y_id, act.arg1);
        rosie_strlcpy(a->last_act_sig, sig, sizeof(a->last_act_sig));
        rosie_strlcpy(a->last_diff_text, diff_summary, sizeof(a->last_diff_text));

        const char *outcome = ok ? (from_uijit ? "ok (jit)" : "ok") : "failed";
        bool step_ok = ok;
        RosieContractVerdict post_v = { .status = ROSIE_CONTRACT_PASS };
        if (ok && mutates_ui) {
            post_v = rosie_cu_contract_post_action(
                act.kind,
                (act.kind == ROSIE_AG_TYPE) ? a->last_typed_text : NULL,
                scene, &post_sc, post_changed, NULL
            );
        }
        bool drift_rolled_back = false;
        if (!ok) {
            a->unchanged_streak++;
            agent_ban_sig_locked(a, sig);
            step_ok = false;
            if (!a->recovery_hint[0]) {
                snprintf(a->recovery_hint, sizeof(a->recovery_hint),
                         "Previous step '%.72s' FAILED — do NOT repeat it! Use a different action (e.g. FOCUS_WIN, WORKSPACE, OPEN_URL, FIND_CLICK, READ_SCREEN, or SHELL).",
                         step_desc);
            }
        } else if (mutates_ui && post_v.status == ROSIE_CONTRACT_REJECT) {
            a->unchanged_streak++;
            a->snap.contract_blocks++;
            agent_ban_sig_locked(a, sig);
            outcome = "no-op (contract)";
            step_ok = false;
            if (post_v.hint[0]) {
                rosie_strlcpy(a->recovery_hint, post_v.hint, sizeof(a->recovery_hint));
            }
        } else {
            /* Milestone 18 Semantic Drift Guard: catch accidental cross-domain click derailment! */
            bool is_click = (act.kind == ROSIE_AG_CLICK_A11Y || act.kind == ROSIE_AG_FIND_CLICK);
            const char *cur_sub = (a->plan_idx < a->n_plan_steps) ? a->plan_steps[a->plan_idx] : a->snap.goal;
            RosieDriftVerdict dv = rosie_cu_ledger_check_drift(&a->ledger, is_click, cur_sub, scene, &post_sc);
            if (dv.drifted) {
                /* Double-check the overall goal does not intentionally target the new domain */
                RosieDriftVerdict gv = rosie_cu_ledger_check_drift(&a->ledger, is_click, a->snap.goal, scene, &post_sc);
                dv.drifted = gv.drifted;
            }
            if (dv.drifted) {
                a->ledger.drift_recoveries++;
                a->snap.drift_recoveries = a->ledger.drift_recoveries;
                agent_ban_sig_locked(a, sig);
                step_ok = false;
                outcome = "drift-recovered";
                drift_rolled_back = true;
                ag_mutex_unlock(&a->mu);
                bool went_back = false;
                if (a->host.bridge_back) {
                    went_back = a->host.bridge_back(a->host_ctx);
                } else if (a->host.input && a->host.input->key_combo) {
                    went_back = a->host.input->key_combo("Alt+Left");
                }
                if (went_back) agent_sleep(a, 50u);
                ag_mutex_lock(&a->mu);
                if (went_back) {
                    snprintf(a->recovery_hint, sizeof(a->recovery_hint),
                             "DRIFT GUARD: %.110s — automatically navigated back! Do NOT click that link again; pick the right element on this page.",
                             dv.reason);
                } else {
                    rosie_strlcpy(a->recovery_hint, dv.recovery_hint, sizeof(a->recovery_hint));
                }
            } else {
                a->unchanged_streak = 0u;
                a->escalated_last_step = false;
                a->cycle_triggered = false;
                a->n_banned_sigs = 0u;
                a->recovery_hint[0] = '\0';
                if (a->plan_idx < a->n_plan_steps) {
                    a->plan_idx++;
                    rosie_cu_ledger_complete_active(&a->ledger, step_desc, &post_sc);
                }
                if (act.kind == ROSIE_AG_TYPE && act.submit && a->plan_idx < a->n_plan_steps) {
                    char low_next[160];
                    rosie_strlcpy(low_next, a->plan_steps[a->plan_idx], sizeof(low_next));
                    for (char *q = low_next; *q; q++) *q = (char)tolower((unsigned char)*q);
                    bool nav_triggered = (scene->url[0] && post_sc.url[0] && strcmp(scene->url, post_sc.url) != 0);
                    if (nav_triggered ||
                        strstr(low_next, "enter") || strstr(low_next, "return") ||
                        strstr(low_next, "send")  || strstr(low_next, "submit")) {
                        a->plan_idx++;
                        rosie_cu_ledger_complete_active(&a->ledger, post_sc.url[0] ? post_sc.url : "submitted", &post_sc);
                    }
                }
            }
        }
        if (mutates_ui) {
            a->had_mutating_action = true;
            a->last_mutating_ok    = step_ok;
        }

        /* Milestone 18 Full-Mission Ledger Transition + 2/3-Step Oscillation Anti-Cycle Guard */
        rosie_cu_ledger_record_step(&a->ledger, node_hash_before, node_hash_after, sig, step_ok, &post_sc);
        a->snap.ledger_facts = a->ledger.n_facts;
        if (!drift_rolled_back) {
            char cyc_reason[160] = "";
            if (rosie_cu_ledger_detect_cycle(&a->ledger, cyc_reason, sizeof(cyc_reason))) {
                a->ledger.cycle_breaks++;
                a->snap.cycle_breaks = a->ledger.cycle_breaks;
                a->cycle_triggered = true;
                agent_ban_sig_locked(a, sig);
                if (step_ok && a->plan_idx > 0u) {
                    a->plan_idx--;
                    rosie_cu_ledger_rewind(&a->ledger, 1u);
                }
                snprintf(a->recovery_hint, sizeof(a->recovery_hint),
                         "ANTI-CYCLE GUARD: %.120s! Do NOT repeat oscillating actions — pick a completely different element or channel.",
                         cyc_reason);
                outcome = "cycle-break";
            }
        }

        if (mutates_ui && !step_ok && a->unchanged_streak >= 4u) {
            /* Hard circuit-breaker: never bash the exact same dead button 12 times like a zombie! */
            rosie_strlcpy(a->snap.status_line,
                          "Stopped: repeated actions had no visible effect.",
                          sizeof(a->snap.status_line));
            a->snap.state = ROSIE_AGENT_FAILED;
            a->snap.phase = ROSIE_APHASE_DONE;
            agent_emit_snapshot_locked(a);
            ag_mutex_unlock(&a->mu);
            break;
        }

        /* Bank-4 Causal Episode + O(1) Dead-End Table */
        const char *inv_hint = (act.kind == ROSIE_AG_TYPE) ? "Ctrl+Z" : "Escape";
        (void)rosie_cu_mem_record_episode(
            &a->mem, a->plan_idx, node_hash_before, node_hash_after, step_desc,
            inv_hint,
            step_ok ? ROSIE_EP_VERIFIED : ROSIE_EP_NOOP_FAILED, post_us
        );

        /* Drop C: Record UI-JIT transition (never record raw unparameterized TYPE text!) */
        RosieCuActionKind cu_k;
        bool allow_jit_rec = (act.kind != ROSIE_AG_TYPE || a->n_jit_slots > 0u);
        if (step_ok && allow_jit_rec && a->workflow_key[0] && map_ag_to_cu_kind(act.kind, &cu_k)) {
            const char *t_lbl = act.arg1;
            RosieUiRole t_role = ROSIE_ROLE_UNKNOWN;
            if (act.kind == ROSIE_AG_CLICK_A11Y && act.a11y_id >= 1u && act.a11y_id <= scene->n_nodes) {
                t_lbl = scene->nodes[act.a11y_id - 1u].label;
                t_role = scene->nodes[act.a11y_id - 1u].role;
            }
            const char *payload = (act.kind == ROSIE_AG_TYPE) ? (act.arg2[0] ? act.arg2 : act.arg1) : act.arg1;
            if (a->deopt_edge_id > 0u) {
                (void)rosie_uijit_patch_edge(&a->uijit, a->deopt_edge_id, t_lbl, 0u, node_hash_after);
                a->deopt_edge_id = 0u;
            } else {
                (void)rosie_uijit_observe_transition(
                    &a->uijit, a->workflow_key, a->jit_step_ord,
                    node_hash_before, node_hash_after, scene->app_id,
                    cu_k, t_role, t_lbl, 0u, payload, 240u, true
                );
                if (act.kind == ROSIE_AG_TYPE && payload && *payload) {
                    (void)rosie_uijit_anti_unify(&a->uijit, a->workflow_key, a->jit_step_ord, payload);
                }
            }
            a->jit_step_ord++;
        }

        a->last_act_ok = step_ok;
        rosie_strlcpy(a->snap.channel, from_uijit ? "JIT" : chan, sizeof(a->snap.channel));
        rosie_strlcpy(a->snap.status_line, act.thought[0] ? act.thought : step_desc, sizeof(a->snap.status_line));
        agent_push_trail_locked(a, cur_step, from_uijit ? "JIT" : chan, step_desc, outcome, step_ok);
        agent_emit_snapshot_locked(a);
        ag_mutex_unlock(&a->mu);
        } /* end inner phase step loop */

    exit_phase_inner:
        if (mission_finished_or_aborted) break;
    } /* end outer hierarchical phase loop */

    free(scene);
    return NULL;
}

/* ---------- Lifecycle & Public Control API ---------- */

RosieAgent *rosie_agent_new(const RosieAgentHost *host, void *host_ctx) {
    if (!host) return NULL;
    RosieAgent *a = (RosieAgent *)calloc(1u, sizeof(RosieAgent));
    if (!a) return NULL;
    a->host = *host;
    a->host_ctx = host_ctx;
    rosie_cu_mem_init(&a->mem);
    rosie_cu_ledger_init(&a->ledger);
    rosie_cu_queue_init(&a->queue, "", host->task_checkpoint_mode);
    rosie_cu_exec_init(&a->exec, host->input);
    rosie_aapt_init(&a->aapt);
    rosie_uijit_init(&a->uijit);
    if (host->uijit_path && host->uijit_path[0]) {
        rosie_strlcpy(a->uijit_path, host->uijit_path, sizeof(a->uijit_path));
        (void)rosie_uijit_load(&a->uijit, a->uijit_path);
    }
    if (host->skills_dir && host->skills_dir[0]) {
        rosie_strlcpy(a->skills_dir, host->skills_dir, sizeof(a->skills_dir));
    }
    if (host->queue_path && host->queue_path[0]) {
        rosie_strlcpy(a->queue_path, host->queue_path, sizeof(a->queue_path));
    }
    ag_mutex_init(&a->mu);
    ag_cond_init(&a->cv);
    a->snap.state = ROSIE_AGENT_IDLE;
    return a;
}

void rosie_agent_free(RosieAgent *a) {
    if (!a) return;
    rosie_agent_stop(a);
    ag_mutex_lock(&a->mu);
    bool alive = a->thread_alive;
    AgThread th = a->thread;
    a->thread_alive = false;
    ag_mutex_unlock(&a->mu);
    if (alive) ag_thread_join(th);
    ag_cond_destroy(&a->cv);
    ag_mutex_destroy(&a->mu);
    free(a);
}

bool rosie_agent_start_managed(RosieAgent *a, const char *goal, uint32_t max_steps,
                               bool force_split, bool checkpoint_mode) {
    if (!a || !goal || !*goal) return false;
    /* Cleanly join any previously finished or abandoned (PAUSED / ASKING / CONFIRMING) mission
     * before starting a brand-new user goal — serialized via `a->starting` to prevent TOCTOU double-spawn! */
    ag_mutex_lock(&a->mu);
    if (a->starting || a->snap.state == ROSIE_AGENT_RUNNING || a->snap.state == ROSIE_AGENT_WATCHING) {
        ag_mutex_unlock(&a->mu);
        return false;
    }
    a->starting = true;
    if (a->snap.state == ROSIE_AGENT_PAUSED || a->snap.state == ROSIE_AGENT_ASKING ||
        a->snap.state == ROSIE_AGENT_CONFIRMING) {
        atomic_store(&a->stop_req, true);
        a->pause_req = false;
        a->confirm_answered = true;
        a->confirm_approved = false;
        ag_cond_broadcast(&a->cv);
    }
    bool old_alive = a->thread_alive;
    AgThread old_th = a->thread;
    a->thread_alive = false;
    ag_mutex_unlock(&a->mu);
    if (old_alive) ag_thread_join(old_th);

    ag_mutex_lock(&a->mu);
    memset(&a->snap, 0, sizeof(a->snap));
    a->snap.state = ROSIE_AGENT_RUNNING;
    a->snap.max_steps = (max_steps > 0u && max_steps <= ROSIE_AGENT_MAX_STEPS) ? max_steps : 12u;
    rosie_strlcpy(a->snap.goal, goal, sizeof(a->snap.goal));
    rosie_strlcpy(a->snap.channel, "Start", sizeof(a->snap.channel));
    snprintf(a->snap.status_line, sizeof(a->snap.status_line), "Starting: %.160s", goal);
    a->job_kind            = 0;
    a->force_split_req     = force_split;
    a->checkpoint_mode_req = checkpoint_mode;
    a->phase_skip_req      = false;
    a->phase_retry_req     = false;
    a->active_phase_goal[0] = '\0';
    a->skill_req_arg[0] = '\0';
    a->active_skill_playbook[0] = '\0';
    a->pause_req = false;
    a->confirm_answered = false;
    a->confirm_approved = false;
    a->reply_pending = false;
    a->asked_once = false;
    a->steer_pending = false;
    a->reply_buf[0] = '\0';
    a->steer_notes[0] = '\0';
    a->pending_steer_msg[0] = '\0';
    a->recovery_hint[0] = '\0';
    a->last_shell_out[0] = '\0';
    a->last_read_text[0] = '\0';
    a->last_look_answer[0] = '\0';
    memset(&a->last_watch_roi, 0, sizeof(a->last_watch_roi));
    a->last_diff_text[0] = '\0';
    a->last_act_sig[0] = '\0';
    a->last_act_ok = false;
    a->had_mutating_action = false;
    a->last_mutating_ok = false;
    a->read_nudge_sent = false;
    a->done_reject_count = 0u;
    a->escalated_last_step = false;
    a->cycle_triggered = false;
    a->last_typed_text[0] = '\0';
    a->last_typed_step = 0u;
    a->last_typed_win  = 0u;
    a->unchanged_streak = 0u;
    a->backstep_count = 0u;
    a->watch_streak = 0u;
    a->n_banned_sigs = 0u;
    a->n_plan_steps = 0u;
    a->plan_idx = 0u;
    a->jit_step_ord = 0u;
    a->deopt_edge_id = 0u;
    derive_workflow_key_and_slots(goal, a->workflow_key, sizeof(a->workflow_key),
                                  a->jit_slots, &a->n_jit_slots);
    atomic_store(&a->stop_req, false);
    rosie_cu_exec_clear_kill(&a->exec);
    rosie_cu_mem_init(&a->mem);
    rosie_cu_ledger_init(&a->ledger);
    rosie_cu_mem_set_reg(&a->mem, "goal", goal, ROSIE_REG_NEEDED_NOW, 0u,
                         (RosieCuRect){ 0, 0, 0, 0 }, (uint64_t)rosie_time_monotonic_us());

    if (ag_thread_create(&a->thread, agent_worker_main, a)) {
        a->thread_alive = true;
        a->starting = false;
        agent_emit_snapshot_locked(a);
        ag_mutex_unlock(&a->mu);
        return true;
    }
    a->snap.state = ROSIE_AGENT_FAILED;
    a->starting = false;
    ag_mutex_unlock(&a->mu);
    return false;
}

bool rosie_agent_start(RosieAgent *a, const char *goal, uint32_t max_steps) {
    if (!a) return false;
    return rosie_agent_start_managed(a, goal, max_steps, false, a->host.task_checkpoint_mode);
}

bool rosie_agent_resume_queue(RosieAgent *a) {
    if (!a || !a->queue_path[0]) return false;
    ag_mutex_lock(&a->mu);
    if (a->starting || a->snap.state == ROSIE_AGENT_RUNNING || a->snap.state == ROSIE_AGENT_WATCHING ||
        a->snap.state == ROSIE_AGENT_CONFIRMING || a->snap.state == ROSIE_AGENT_ASKING ||
        a->snap.state == ROSIE_AGENT_PAUSED) {
        ag_mutex_unlock(&a->mu);
        return false;
    }
    a->starting = true;
    bool old_alive = a->thread_alive;
    AgThread old_th = a->thread;
    a->thread_alive = false;
    ag_mutex_unlock(&a->mu);
    if (old_alive) ag_thread_join(old_th);

    RosieTaskQueue loaded;
    if (!rosie_cu_queue_load(&loaded, a->queue_path) || !rosie_cu_queue_has_remaining(&loaded)) {
        ag_mutex_lock(&a->mu);
        a->starting = false;
        ag_mutex_unlock(&a->mu);
        return false;
    }

    ag_mutex_lock(&a->mu);
    a->queue = loaded;
    memset(&a->snap, 0, sizeof(a->snap));
    a->snap.state = ROSIE_AGENT_RUNNING;
    a->snap.max_steps = ROSIE_AGENT_MAX_STEPS;
    rosie_strlcpy(a->snap.goal, a->queue.mission_goal, sizeof(a->snap.goal));
    rosie_strlcpy(a->snap.channel, "Resume", sizeof(a->snap.channel));
    snprintf(a->snap.status_line, sizeof(a->snap.status_line),
             "Resuming phase %u/%u", a->queue.active_idx + 1u, a->queue.n_tasks);
    a->job_kind            = 3;
    a->force_split_req     = false;
    a->checkpoint_mode_req = a->queue.checkpoint_mode;
    a->phase_skip_req      = false;
    a->phase_retry_req     = false;
    a->pause_req           = false;
    a->confirm_answered    = false;
    a->confirm_approved    = false;
    a->reply_pending       = false;
    a->asked_once          = false;
    a->steer_pending       = false;
    a->steer_notes[0]      = '\0';
    a->pending_steer_msg[0] = '\0';
    a->recovery_hint[0]    = '\0';
    atomic_store(&a->stop_req, false);
    rosie_cu_exec_clear_kill(&a->exec);
    rosie_cu_mem_init(&a->mem);
    rosie_cu_ledger_init(&a->ledger);
    rosie_cu_queue_seed_ledger(&a->queue, &a->ledger);
    agent_sync_queue_snap_locked(a);

    if (ag_thread_create(&a->thread, agent_worker_main, a)) {
        a->thread_alive = true;
        a->starting = false;
        agent_emit_snapshot_locked(a);
        ag_mutex_unlock(&a->mu);
        return true;
    }
    a->snap.state = ROSIE_AGENT_FAILED;
    a->starting = false;
    ag_mutex_unlock(&a->mu);
    return false;
}

bool rosie_agent_skip_phase(RosieAgent *a) {
    if (!a) return false;
    ag_mutex_lock(&a->mu);
    if (a->snap.state == ROSIE_AGENT_RUNNING || a->snap.state == ROSIE_AGENT_WATCHING ||
        a->snap.state == ROSIE_AGENT_CONFIRMING || a->snap.state == ROSIE_AGENT_PAUSED) {
        a->phase_skip_req = true;
        a->pause_req      = false;
        ag_cond_broadcast(&a->cv);
        ag_mutex_unlock(&a->mu);
        return true;
    }
    ag_mutex_unlock(&a->mu);
    return false;
}

bool rosie_agent_retry_phase(RosieAgent *a) {
    if (!a) return false;
    ag_mutex_lock(&a->mu);
    if (a->snap.state == ROSIE_AGENT_RUNNING || a->snap.state == ROSIE_AGENT_WATCHING ||
        a->snap.state == ROSIE_AGENT_CONFIRMING || a->snap.state == ROSIE_AGENT_PAUSED) {
        a->phase_retry_req = true;
        a->pause_req       = false;
        ag_cond_broadcast(&a->cv);
        ag_mutex_unlock(&a->mu);
        return true;
    }
    ag_mutex_unlock(&a->mu);
    return false;
}

bool rosie_agent_add_subtask(RosieAgent *a, const char *title, const char *goal) {
    if (!a || !goal || !*goal) return false;
    ag_mutex_lock(&a->mu);
    bool ok = rosie_cu_queue_add_task(&a->queue, title, goal, NULL, ROSIE_QUEUE_DEFAULT_BUDGET);
    if (ok) {
        a->snap.phase_total = a->queue.n_tasks;
        uint32_t grown = a->snap.max_steps + ROSIE_QUEUE_DEFAULT_BUDGET;
        if (grown > ROSIE_AGENT_MAX_STEPS) grown = ROSIE_AGENT_MAX_STEPS;
        if (grown > a->snap.max_steps) a->snap.max_steps = grown;
        agent_persist_queue_locked(a);
        agent_emit_snapshot_locked(a);
    }
    ag_mutex_unlock(&a->mu);
    return ok;
}

static bool agent_start_skill_job(RosieAgent *a, int kind, const char *arg) {
    if (!a) return false;
    ag_mutex_lock(&a->mu);
    if (a->starting || a->snap.state == ROSIE_AGENT_RUNNING || a->snap.state == ROSIE_AGENT_WATCHING ||
        a->snap.state == ROSIE_AGENT_CONFIRMING || a->snap.state == ROSIE_AGENT_ASKING ||
        a->snap.state == ROSIE_AGENT_PAUSED) {
        ag_mutex_unlock(&a->mu);
        return false;
    }
    a->starting = true;
    bool old_alive = a->thread_alive;
    AgThread old_th = a->thread;
    a->thread_alive = false;
    ag_mutex_unlock(&a->mu);
    if (old_alive) ag_thread_join(old_th);

    ag_mutex_lock(&a->mu);
    memset(&a->snap, 0, sizeof(a->snap));
    a->job_kind = kind;
    rosie_strlcpy(a->skill_req_arg, arg ? arg : "", sizeof(a->skill_req_arg));
    a->snap.state = ROSIE_AGENT_RUNNING;
    a->snap.phase = ROSIE_APHASE_ASKING;
    a->snap.max_steps = 4u;
    rosie_strlcpy(a->snap.goal, kind == 2 ? "Refine skill" : "Save skill", sizeof(a->snap.goal));
    rosie_strlcpy(a->snap.channel, "Skills", sizeof(a->snap.channel));
    a->reply_pending = false;
    a->reply_buf[0] = '\0';
    atomic_store(&a->stop_req, false);

    if (ag_thread_create(&a->thread, agent_worker_main, a)) {
        a->thread_alive = true;
        a->starting = false;
        agent_emit_snapshot_locked(a);
        ag_mutex_unlock(&a->mu);
        return true;
    }
    a->snap.state = ROSIE_AGENT_FAILED;
    a->starting = false;
    ag_mutex_unlock(&a->mu);
    return false;
}

bool rosie_agent_start_skill_save(RosieAgent *a, const char *hint) {
    return agent_start_skill_job(a, 1, hint);
}

bool rosie_agent_start_skill_refine(RosieAgent *a, const char *skill_query) {
    return agent_start_skill_job(a, 2, skill_query);
}

void rosie_agent_stop(RosieAgent *a) {
    if (!a) return;
    atomic_store(&a->stop_req, true);
    rosie_cu_exec_kill(&a->exec);
    if (a->host.input && a->host.input->release_all) {
        a->host.input->release_all();
    }
    ag_mutex_lock(&a->mu);
    a->pause_req = false;
    a->confirm_answered = true;
    a->confirm_approved = false;
    a->reply_pending = true;
    ag_cond_broadcast(&a->cv);
    ag_mutex_unlock(&a->mu);
}

void rosie_agent_pause(RosieAgent *a) {
    if (!a) return;
    ag_mutex_lock(&a->mu);
    a->pause_req = true;
    ag_cond_broadcast(&a->cv);
    ag_mutex_unlock(&a->mu);
}

void rosie_agent_resume(RosieAgent *a) {
    if (!a) return;
    ag_mutex_lock(&a->mu);
    a->pause_req = false;
    a->snap.yielded_to_user = false;
    ag_cond_broadcast(&a->cv);
    ag_mutex_unlock(&a->mu);
}

bool rosie_agent_approve(RosieAgent *a) {
    if (!a) return false;
    ag_mutex_lock(&a->mu);
    bool waiting = (a->snap.state == ROSIE_AGENT_CONFIRMING);
    if (waiting) {
        a->confirm_approved = true;
        a->confirm_answered = true;
        ag_cond_broadcast(&a->cv);
    }
    ag_mutex_unlock(&a->mu);
    return waiting;
}

bool rosie_agent_deny(RosieAgent *a) {
    if (!a) return false;
    ag_mutex_lock(&a->mu);
    bool waiting = (a->snap.state == ROSIE_AGENT_CONFIRMING);
    if (waiting) {
        a->confirm_approved = false;
        a->confirm_answered = true;
        ag_cond_broadcast(&a->cv);
    }
    ag_mutex_unlock(&a->mu);
    return waiting;
}

bool rosie_agent_steer(RosieAgent *a, const char *note) {
    if (!a || !note || !*note) return false;
    ag_mutex_lock(&a->mu);
    if (a->snap.state == ROSIE_AGENT_RUNNING || a->snap.state == ROSIE_AGENT_WATCHING ||
        a->snap.state == ROSIE_AGENT_PAUSED  || a->snap.state == ROSIE_AGENT_CONFIRMING) {
        rosie_strlcpy(a->steer_notes, note, sizeof(a->steer_notes));
        rosie_strlcpy(a->pending_steer_msg, note, sizeof(a->pending_steer_msg));
        a->steer_pending       = true;
        a->unchanged_streak    = 0u;
        a->n_banned_sigs       = 0u;
        a->ledger.n_dead_pairs = 0u;
        a->recovery_hint[0]    = '\0';
        snprintf(a->snap.last_notice, sizeof(a->snap.last_notice), "Steering: %.160s", note);
        agent_emit_snapshot_locked(a);
        ag_cond_broadcast(&a->cv);
        ag_mutex_unlock(&a->mu);
        return true;
    }
    ag_mutex_unlock(&a->mu);
    return false;
}

bool rosie_agent_reply(RosieAgent *a, const char *text) {
    if (!a || !text || !*text) return false;
    ag_mutex_lock(&a->mu);
    if (a->snap.state == ROSIE_AGENT_ASKING) {
        rosie_strlcpy(a->reply_buf, text, sizeof(a->reply_buf));
        a->reply_pending = true;
        ag_cond_broadcast(&a->cv);
        ag_mutex_unlock(&a->mu);
        return true;
    }
    ag_mutex_unlock(&a->mu);
    /* Mid-flight live steering while RUNNING / WATCHING / PAUSED! */
    return rosie_agent_steer(a, text);
}

static bool question_wants_pointer_crop(const char *q) {
    if (!q || !*q) return true;
    char low[256];
    size_t n = 0;
    for (; q[n] && n + 1 < sizeof(low); n++) {
        low[n] = (char)tolower((unsigned char)q[n]);
    }
    low[n] = '\0';
    /* Explicit pointer-local phrases use a generous crop around the cursor;
     * general screen/panel/code/error questions inspect the full screen + full-res OCR! */
    return (strstr(low, "cursor") != NULL || strstr(low, "mouse") != NULL ||
            strstr(low, "pointer") != NULL || strstr(low, "pointing") != NULL ||
            strstr(low, "imle") != NULL || strstr(low, "fare") != NULL);
}

bool rosie_agent_look_cursor(RosieAgent *a, const char *question,
                             char *answer_out, size_t answer_cap) {
    if (!a || !a->host.look_screen || !answer_out || answer_cap == 0) return false;
    answer_out[0] = '\0';

    RosieCuRect roi = { 0, 0, 0, 0 };
    const RosieCuRect *roi_ptr = NULL;
    int32_t cx = -1, cy = -1;
    if (question_wants_pointer_crop(question) &&
        a->host.get_cursor_pos && a->host.get_cursor_pos(a->host_ctx, &cx, &cy) &&
        cx >= 0 && cy >= 0) {
        int32_t rx = cx - 320;
        int32_t ry = cy - 240;
        if (rx < 0) rx = 0;
        if (ry < 0) ry = 0;
        roi.x = rx;
        roi.y = ry;
        roi.w = 640;
        roi.h = 480;
        roi_ptr = &roi;
    }
    const char *q = (question && *question)
        ? question
        : "Briefly describe what is right under the user's cursor in 1-2 natural spoken sentences.";
    return a->host.look_screen(a->host_ctx, q, roi_ptr, answer_out, answer_cap) && answer_out[0] != '\0';
}

void rosie_agent_get_snapshot(RosieAgent *a, RosieAgentSnapshot *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!a) return;
    ag_mutex_lock(&a->mu);
    *out = a->snap;
    ag_mutex_unlock(&a->mu);
}

bool rosie_agent_get_last_perception(RosieAgent *a, char *out, size_t cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    if (!a) return false;
    ag_mutex_lock(&a->mu);
    RosieStr s;
    rosie_str_init(&s, 256u);
    if (a->last_look_answer[0]) {
        rosie_str_append_fmt(&s, "Last look: %.200s", a->last_look_answer);
    } else if (a->last_read_text[0]) {
        rosie_str_append_fmt(&s, "Last read: %.200s", a->last_read_text);
    }
    if (a->snap.trail_count > 0u) {
        const RosieAgentTrailItem *last = &a->snap.trail[a->snap.trail_count - 1u];
        rosie_str_append_fmt(&s, "%sLast step #%u [%s] %.80s -> %s",
                             s.len > 0u ? " | " : "",
                             last->step_num, last->channel, last->summary, last->outcome);
    }
    ag_mutex_unlock(&a->mu);
    if (s.len == 0u) {
        rosie_str_clear(&s);
        return false;
    }
    rosie_strlcpy(out, s.data, cap);
    rosie_str_clear(&s);
    return out[0] != '\0';
}

RosieAgentState rosie_agent_get_state(RosieAgent *a) {
    if (!a) return ROSIE_AGENT_IDLE;
    ag_mutex_lock(&a->mu);
    RosieAgentState st = a->snap.state;
    ag_mutex_unlock(&a->mu);
    return st;
}

const RosieUiJitGraph *rosie_agent_get_uijit(const RosieAgent *a) {
    return a ? &a->uijit : NULL;
}

const RosieCuLedger *rosie_agent_get_ledger(const RosieAgent *a) {
    return a ? &a->ledger : NULL;
}

const RosieTaskQueue *rosie_agent_get_queue(const RosieAgent *a) {
    return a ? &a->queue : NULL;
}

void rosie_agent_copy_queue(RosieAgent *a, RosieTaskQueue *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!a) return;
    ag_mutex_lock(&a->mu);
    *out = a->queue;
    ag_mutex_unlock(&a->mu);
}

bool rosie_agent_add_aapt_rules(RosieAgent *a, const char *spec_text) {
    if (!a || !spec_text || !*spec_text) return false;
    ag_mutex_lock(&a->mu);
    uint32_t added = rosie_aapt_compile_text(&a->aapt, spec_text,
                                             (uint64_t)rosie_time_monotonic_us(), 300000u);
    ag_mutex_unlock(&a->mu);
    return added > 0u;
}
