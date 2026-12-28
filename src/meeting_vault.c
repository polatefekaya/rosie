/* Unified Rosie Meeting Vault — built directly on the shared `ui_pill` + `rosie_dock`
 * component used by Quick Settings (`settings.c`) and Meeting Hub (`meeting_hud.c`).
 *
 * ZERO separate visual design:
 *   - Identical 1440x440 Vulkan 144 Hz GPU-upscaled 3-color ambient glow (`vox_dock_snapshot_glow`)
 *   - Identical 46px frosted smoked-obsidian pill (`vox_dock_build_pill_css`, `rosie-hud` blur)
 *   - Identical macOS Dock magnification + clipped in-place bottom glow (`vox_dock_draw_rail`)
 *   - Floating open-space Depth-of-Field meeting wheel + floating open-space reader above the pill
 */
#include "meeting_vault.h"
#include "ui_overlay.h"

#include "core/rosie_base.h"
#include "core/rosie_dock.h"
#include "core/rosie_meeting.h"
#include "core/rosie_meeting_ui.h"
#include "core/rosie_speaker.h"
#include "core/rosie_synth.h"
#include "meeting.h"
#include "physics.h"
#include "render.h"
#include "theme.h"
#include "ui_pill.h"

#include <cairo.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VAULT_SEARCH_W 480.0
#define VAULT_ASK_W    520.0

typedef struct _VaultGlowCanvas {
    GtkWidget          parent_instance;
    struct VaultState *vs;
} VaultGlowCanvas;

typedef struct _VaultGlowCanvasClass {
    GtkWidgetClass parent_class;
} VaultGlowCanvasClass;

G_DEFINE_TYPE(VaultGlowCanvas, vault_glow_canvas, GTK_TYPE_WIDGET)

typedef struct VaultState {
    const VoxConfig *cfg;
    VoxTheme         theme;
    VoxDockRenderer *dock_r;
    RosieDockState   dock;
    RosieDockLayout  last_layout;
    RosieVaultUi     ui;

    char            *vault_dir;
    RosieVec         all_recs;
    RosieVec         filtered;
    int              wheel_idx;

    char            *summary_txt;
    char            *notes_txt;
    char            *transcript_txt;
    char            *actions_txt;
    char            *qa_answer;
    char            *status_msg;
    double           scroll_y;
    double           scroll_target;
    int              focus_line;      /* focused segment (Transcript) or task index (Action Items) */
    VoxSpring        wheel_spring;

    atomic_bool      audio_cancel;
    atomic_bool      audio_playing;
    atomic_bool      shutting_down;

    GMutex           mu;
    bool             busy;
    char            *pending_answer;
    char            *pending_status;
    bool             need_reload;
    GThread         *busy_thread;   /* joined on teardown (never detached) */
    GThread         *audio_thread;  /* joined on teardown (never detached) */
    GCancellable    *dialog_cancel; /* cancelled on teardown so portal cb never UAFs */

    GtkApplication  *app;
    GtkWidget       *win;
    GtkWidget       *overlay;
    GtkWidget       *bg_area;
    GtkWidget       *wrapper;
    GtkWidget       *pill_box;
    GtkWidget       *pill_area;
    GtkWidget       *entry;
    GtkCssProvider  *css_provider;

    int              last_pill_w;
    int              last_edge_margin;
    guint            tick_id;
    int64_t          last_tick_us;

    VoxVaultResult   result;
    char            *copied_text;
} VaultState;

static void free_record_ptr(void *p) {
    RosieMeetingRecord *r = (RosieMeetingRecord *)p;
    if (!r) return;
    rosie_meeting_record_clear(r);
    free(r);
}

static void vault_play_sfx(const VaultState *v, RosieSfxKind kind) {
    if (v && v->cfg && v->cfg->audio_sound_effects) {
        rosie_synth_play(kind, v->cfg->audio_sound_volume);
    }
}

static const RosieMeetingRecord *vault_selected_rec(const VaultState *v) {
    if (!v || v->filtered.len == 0) return NULL;
    int idx = CLAMP(v->wheel_idx, 0, (int)v->filtered.len - 1);
    return (const RosieMeetingRecord *)v->filtered.items[idx];
}

static void vault_filter_list(VaultState *v, const char *query) {
    v->filtered.len = 0;
    for (size_t i = 0; i < v->all_recs.len; i++) {
        RosieMeetingRecord *r = (RosieMeetingRecord *)v->all_recs.items[i];
        if (!query || !*query || rosie_meeting_matches_query(r, query)) {
            rosie_vec_push(&v->filtered, r);
        }
    }
    if (v->wheel_idx >= (int)v->filtered.len) {
        v->wheel_idx = (v->filtered.len > 0) ? (int)v->filtered.len - 1 : 0;
    }
}

static void vault_reload_list(VaultState *v, const char *query) {
    rosie_vec_clear(&v->all_recs);
    rosie_vec_init(&v->all_recs, free_record_ptr);
    rosie_meeting_vault_list(v->vault_dir, &v->all_recs);
    vault_filter_list(v, query);
}

static void vault_rebuild_focus_views(VaultState *v) {
    g_clear_pointer(&v->transcript_txt, g_free);
    g_clear_pointer(&v->actions_txt, g_free);
    const RosieMeetingRecord *r = vault_selected_rec(v);
    if (!r) return;

    RosieStr tr;
    rosie_str_init(&tr, 1024);
    for (size_t i = 0; i < r->segments.len; i++) {
        const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
        char ts[24];
        rosie_meeting_fmt_time(seg->offset_ms, ts, sizeof(ts));
        const char *mark = (v->ui.tab == ROSIE_VTAB_TRANSCRIPT && (int)i == v->focus_line) ? "▸ " : "  ";
        rosie_str_append_fmt(&tr, "%s[%s] %s: %s\n",
                             mark, ts,
                             seg->speaker ? seg->speaker : "Speaker",
                             seg->text ? seg->text : "");
    }
    if (tr.len > 0) v->transcript_txt = g_strdup(tr.data);
    rosie_str_clear(&tr);

    RosieMeetingTask tasks[32];
    size_t nt = rosie_meeting_parse_actions(r, tasks, 32u);
    if (nt > 0u) {
        RosieStr ac;
        rosie_str_init(&ac, 512);
        for (size_t i = 0u; i < nt; i++) {
            const char *mark = (v->ui.tab == ROSIE_VTAB_ACTIONS && (int)i == v->focus_line) ? "▸ " : "  ";
            if (tasks[i].owner[0]) {
                rosie_str_append_fmt(&ac, "%s[%c] %s: %s\n",
                                     mark, tasks[i].done ? 'x' : ' ', tasks[i].owner, tasks[i].text);
            } else {
                rosie_str_append_fmt(&ac, "%s[%c] %s\n",
                                     mark, tasks[i].done ? 'x' : ' ', tasks[i].text);
            }
        }
        v->actions_txt = g_strdup(ac.data);
        rosie_str_clear(&ac);
    } else if (r->action_items_md && r->action_items_md[0]) {
        v->actions_txt = g_strdup(r->action_items_md);
    }
}

static void vault_load_detail(VaultState *v) {
    g_clear_pointer(&v->summary_txt, g_free);
    g_clear_pointer(&v->notes_txt, g_free);
    g_clear_pointer(&v->transcript_txt, g_free);
    g_clear_pointer(&v->actions_txt, g_free);
    g_clear_pointer(&v->qa_answer, g_free);
    v->scroll_y = 0.0;
    v->scroll_target = 0.0;
    v->focus_line = 0;

    const RosieMeetingRecord *r = vault_selected_rec(v);
    if (!r) return;

    if (r->summary_md && r->summary_md[0]) {
        v->summary_txt = g_strdup(r->summary_md);
    }

    /* Tab 2: Quick Notes + ★ Visual Highlights (Bookmarks) + Persisted Mid-Call Q&As */
    RosieStr nt;
    rosie_str_init(&nt, 512);
    if (r->notes.len > 0) {
        rosie_str_append(&nt, "Quick Notes & Key Moments\n");
        for (size_t i = 0; i < r->notes.len; i++) {
            const RosieMeetingNote *n = (const RosieMeetingNote *)r->notes.items[i];
            char ts[24];
            rosie_meeting_fmt_time(n->offset_ms, ts, sizeof(ts));
            rosie_str_append_fmt(&nt, "  [%s] %s\n", ts, n->text ? n->text : "");
        }
    }
    if (r->bookmarks.len > 0) {
        if (nt.len > 0) rosie_str_append(&nt, "\n");
        rosie_str_append(&nt, "★ Visual Highlights\n");
        for (size_t i = 0; i < r->bookmarks.len; i++) {
            const RosieMeetingBookmark *b = (const RosieMeetingBookmark *)r->bookmarks.items[i];
            char ts[24];
            rosie_meeting_fmt_time(b->offset_ms, ts, sizeof(ts));
            rosie_str_append_fmt(&nt, "  [%s] %s\n", ts,
                                 (b->caption && b->caption[0]) ? b->caption : "(Slide captured)");
            if (b->image_rel && b->image_rel[0]) {
                rosie_str_append_fmt(&nt, "         Slide: %s\n", b->image_rel);
            }
        }
    }
    if (r->qas.len > 0) {
        if (nt.len > 0) rosie_str_append(&nt, "\n");
        rosie_str_append(&nt, "Live Q&A History\n");
        for (size_t i = 0; i < r->qas.len; i++) {
            const RosieMeetingQa *q = (const RosieMeetingQa *)r->qas.items[i];
            char ts[24];
            rosie_meeting_fmt_time(q->offset_ms, ts, sizeof(ts));
            rosie_str_append_fmt(&nt, "  [%s] Q: %s\n         A: %s\n",
                                 ts, q->question ? q->question : "", q->answer ? q->answer : "");
        }
    }
    if (nt.len > 0) v->notes_txt = g_strdup(nt.data);
    rosie_str_clear(&nt);

    vault_rebuild_focus_views(v);
}

static void vault_sync_pill_widgets(VaultState *v) {
    bool use_entry = (v->ui.mode == ROSIE_VUI_WHEEL ||
                      v->ui.mode == ROSIE_VUI_ASK ||
                      v->ui.mode == ROSIE_VUI_RENAME);
    gtk_widget_set_visible(v->entry,     use_entry);
    gtk_widget_set_visible(v->pill_area, !use_entry);

    if (v->ui.mode == ROSIE_VUI_WHEEL) {
        gtk_entry_set_placeholder_text(GTK_ENTRY(v->entry), "Search meetings...");
        gtk_widget_grab_focus(v->entry);
        rosie_dock_set_items(&v->dock, 0, 0);
    } else if (v->ui.mode == ROSIE_VUI_ASK) {
        gtk_editable_set_text(GTK_EDITABLE(v->entry), "");
        gtk_entry_set_placeholder_text(GTK_ENTRY(v->entry), "Ask anything about this meeting...");
        gtk_widget_grab_focus(v->entry);
        rosie_dock_set_items(&v->dock, 0, 0);
    } else if (v->ui.mode == ROSIE_VUI_RENAME) {
        gtk_editable_set_text(GTK_EDITABLE(v->entry), "");
        gtk_entry_set_placeholder_text(GTK_ENTRY(v->entry), "Rename speaker (e.g. Speaker 2 = Alex)");
        gtk_widget_grab_focus(v->entry);
        rosie_dock_set_items(&v->dock, 0, 0);
    } else if (v->ui.mode == ROSIE_VUI_INSPECT) {
        rosie_dock_set_items(&v->dock, rosie_vault_ui_dock_count(&v->ui), v->ui.action_idx);
    } else if (v->ui.mode == ROSIE_VUI_TEMPLATE) {
        rosie_dock_set_items(&v->dock, (int)rosie_meeting_builtin_template_count(), v->ui.template_idx);
    }
}

static double vault_target_pill_width(VaultState *v) {
    if (v->ui.mode == ROSIE_VUI_WHEEL)  return VAULT_SEARCH_W;
    if (v->ui.mode == ROSIE_VUI_ASK)    return VAULT_ASK_W;
    if (v->ui.mode == ROSIE_VUI_RENAME) return VAULT_ASK_W;
    if (v->ui.mode == ROSIE_VUI_INSPECT) {
        const char *labels[ROSIE_DOCK_MAX_ITEMS];
        int n = rosie_vault_ui_dock_count(&v->ui);
        for (int i = 0; i < n && i < ROSIE_DOCK_MAX_ITEMS; i++) {
            labels[i] = rosie_vault_ui_dock_label(&v->ui, i);
        }
        return vox_dock_measure_ideal_width(v->dock_r, labels, n, 680.0, 920.0);
    }
    if (v->ui.mode == ROSIE_VUI_TEMPLATE) {
        const char *labels[ROSIE_DOCK_MAX_ITEMS];
        int n = (int)rosie_meeting_builtin_template_count();
        if (n > ROSIE_DOCK_MAX_ITEMS) n = ROSIE_DOCK_MAX_ITEMS;
        for (int i = 0; i < n; i++) {
            labels[i] = rosie_meeting_builtin_template_label((size_t)i);
        }
        return vox_dock_measure_ideal_width(v->dock_r, labels, n, 480.0, 680.0);
    }
    return VAULT_SEARCH_W;
}

static void vault_begin_close(VaultState *v, VoxVaultResult res) {
    if (!v || v->dock.closing) return;
    atomic_store(&v->audio_cancel, true);
    v->result = res;
    if (res == VOX_VAULT_CLOSED) vault_play_sfx(v, ROSIE_SFX_HIDE);
    rosie_dock_close(&v->dock);
}

typedef struct {
    VaultState *v;
    int         kind; /* 0 = Ask, 1 = Re-summarize, 2 = Import file, 3 = Play audio */
    char       *arg;
    char       *rec_id;
    char       *vault_dir;
    VoxConfig   cfg_snap;
    int64_t     start_ms;
} VaultJob;

static gpointer vault_worker_fn(gpointer data) {
    VaultJob *j = (VaultJob *)data;
    VaultState *v = j->v;

    if (atomic_load(&v->shutting_down)) {
        if (j->kind == 3) {
            atomic_store(&v->audio_playing, false);
        } else {
            g_mutex_lock(&v->mu);
            v->busy = false;
            g_mutex_unlock(&v->mu);
        }
        goto done;
    }

    if (j->kind == 0) {
        /* Prefer warm Daemon RPC (0 duplicate VRAM, ~1 s!); fall back to standalone if daemon offline */
        char *ans = j->rec_id ? vox_meeting_rpc_vault_ask_via_daemon(j->rec_id, j->arg) : NULL;
        if (!ans && j->rec_id && !atomic_load(&v->shutting_down)) {
            RosieMeetingRecord rec;
            rosie_meeting_record_init(&rec);
            if (rosie_meeting_load(j->vault_dir, j->rec_id, &rec)) {
                ans = vox_meeting_vault_ask(&j->cfg_snap, &rec, j->arg);
            }
            rosie_meeting_record_clear(&rec);
        }
        g_mutex_lock(&v->mu);
        g_free(v->pending_answer);
        v->pending_answer = g_strdup(ans ? ans : "No answer from local Rosie.");
        v->busy = false;
        g_mutex_unlock(&v->mu);
        free(ans);
    } else if (j->kind == 1) {
        bool ok = j->rec_id ? vox_meeting_rpc_vault_resummarize_via_daemon(j->rec_id, j->arg) : false;
        if (!ok && j->rec_id && !atomic_load(&v->shutting_down)) {
            RosieMeetingRecord rec;
            rosie_meeting_record_init(&rec);
            if (rosie_meeting_load(j->vault_dir, j->rec_id, &rec)) {
                ok = vox_meeting_vault_resummarize(&j->cfg_snap, j->vault_dir, &rec, j->arg);
            }
            rosie_meeting_record_clear(&rec);
        }
        g_mutex_lock(&v->mu);
        g_free(v->pending_status);
        v->pending_status = g_strdup(ok ? "Summary updated" : "Summary failed");
        v->need_reload = true;
        v->busy = false;
        g_mutex_unlock(&v->mu);
    } else if (j->kind == 2) {
        char rpc_out[256] = "";
        int rrc = vox_meeting_rpc_transcribe_via_daemon(j->arg, NULL, rpc_out, sizeof(rpc_out));
        int rc = (rrc > 0) ? 0
               : ((rrc < 0 || atomic_load(&v->shutting_down)) ? 1 : vox_meeting_transcribe_file(&j->cfg_snap, j->arg, NULL));
        g_mutex_lock(&v->mu);
        g_free(v->pending_status);
        v->pending_status = g_strdup(rc == 0 ? "File imported to Vault" : "Import failed");
        v->need_reload = true;
        v->busy = false;
        g_mutex_unlock(&v->mu);
    } else if (j->kind == 3) {
        RosieMeetingRecord rec;
        rosie_meeting_record_init(&rec);
        bool ok = false;
        if (j->rec_id && rosie_meeting_load(j->vault_dir, j->rec_id, &rec)) {
            ok = vox_meeting_vault_play_slice_cancellable(j->vault_dir, &rec, j->start_ms, 0, &v->audio_cancel);
        }
        rosie_meeting_record_clear(&rec);
        atomic_store(&v->audio_playing, false);
        if (!ok && !atomic_load(&v->audio_cancel) && !atomic_load(&v->shutting_down)) {
            g_mutex_lock(&v->mu);
            g_free(v->pending_status);
            v->pending_status = g_strdup("Text-only meeting (no audio file)");
            g_mutex_unlock(&v->mu);
        }
    }

done:
    vox_config_clear(&j->cfg_snap);
    g_free(j->vault_dir);
    g_free(j->arg);
    g_free(j->rec_id);
    g_free(j);
    return NULL;
}

static bool vault_spawn_worker(VaultState *v, const char *tname, VaultJob *j, bool is_audio) {
    if (!v || !j || atomic_load(&v->shutting_down)) {
        if (j) {
            vox_config_clear(&j->cfg_snap);
            g_free(j->vault_dir);
            g_free(j->arg);
            g_free(j->rec_id);
            g_free(j);
        }
        return false;
    }
    j->vault_dir = g_strdup(v->vault_dir);
    if (v->cfg) vox_config_clone(&j->cfg_snap, v->cfg);

    GThread **slot = is_audio ? &v->audio_thread : &v->busy_thread;
    if (*slot) {
        GThread *old = *slot;
        *slot = NULL;
        g_thread_join(old);
    }
    *slot = g_thread_new(tname, vault_worker_fn, j);
    return (*slot != NULL);
}

static void on_import_picked(GObject *src, GAsyncResult *res, gpointer ud) {
    VaultState *v = (VaultState *)ud;
    g_autoptr(GError) err = NULL;
    g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, &err);
    if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) return;
    if (!file || !v || atomic_load(&v->shutting_down)) return;
    g_autofree char *path = g_file_get_path(file);
    if (!path || !*path) return;

    g_mutex_lock(&v->mu);
    if (v->busy) { g_mutex_unlock(&v->mu); return; }
    v->busy = true;
    g_free(v->status_msg);
    v->status_msg = g_strdup("Transcribing file...");
    g_mutex_unlock(&v->mu);

    VaultJob *j = g_new0(VaultJob, 1);
    j->v = v;
    j->kind = 2;
    j->arg = g_strdup(path);
    if (!vault_spawn_worker(v, "rosie-vault-import", j, false)) {
        g_mutex_lock(&v->mu);
        v->busy = false;
        g_mutex_unlock(&v->mu);
    }
}

static void vault_execute_dock_action(VaultState *v, int idx) {
    const RosieMeetingRecord *r = vault_selected_rec(v);
    if (!r && idx != ROSIE_VACT_IMPORT_FILE) return;

    switch (idx) {
        case ROSIE_VACT_COPY_SUMMARY: {
            const char *src = v->summary_txt ? v->summary_txt : (v->transcript_txt ? v->transcript_txt : "");
            if (*src) {
                g_free(v->copied_text);
                v->copied_text = g_strdup(src);
                vault_play_sfx(v, ROSIE_SFX_SENT);
                vault_begin_close(v, VOX_VAULT_COPIED);
            }
            break;
        }
        case ROSIE_VACT_COPY_ACTIONS: {
            const char *src = (r->action_items_md && r->action_items_md[0]) ? r->action_items_md : (v->summary_txt ? v->summary_txt : "");
            if (*src) {
                g_free(v->copied_text);
                v->copied_text = g_strdup(src);
                vault_play_sfx(v, ROSIE_SFX_SENT);
                vault_begin_close(v, VOX_VAULT_COPIED);
            }
            break;
        }
        case ROSIE_VACT_ASK:
            v->ui.mode = ROSIE_VUI_ASK;
            vault_play_sfx(v, ROSIE_SFX_START);
            vault_sync_pill_widgets(v);
            break;
        case ROSIE_VACT_TEMPLATE:
            v->ui.mode = ROSIE_VUI_TEMPLATE;
            v->ui.template_idx = 0;
            if (r->template_name) {
                for (size_t i = 0; i < rosie_meeting_builtin_template_count(); i++) {
                    if (rosie_str_ieq(rosie_meeting_builtin_template_name(i), r->template_name)) {
                        v->ui.template_idx = (int)i;
                        break;
                    }
                }
            }
            vault_play_sfx(v, ROSIE_SFX_PAUSE);
            vault_sync_pill_widgets(v);
            break;
        case ROSIE_VACT_TOGGLE_TRANSCRIPT:
            rosie_vault_ui_cycle_tab(&v->ui);
            v->scroll_y = 0.0;
            v->scroll_target = 0.0;
            v->focus_line = 0;
            vault_rebuild_focus_views(v);
            vault_play_sfx(v, ROSIE_SFX_PAUSE);
            break;
        case ROSIE_VACT_RENAME_SPEAKER:
            v->ui.delete_armed = false;
            v->ui.mode = ROSIE_VUI_RENAME;
            vault_play_sfx(v, ROSIE_SFX_START);
            vault_sync_pill_widgets(v);
            break;
        case ROSIE_VACT_PLAY_AUDIO:
            if (atomic_load(&v->audio_playing)) {
                atomic_store(&v->audio_cancel, true);
                vault_play_sfx(v, ROSIE_SFX_PAUSE);
            } else if (r->id) {
                int64_t seek_ms = 0;
                if (v->ui.tab == ROSIE_VTAB_TRANSCRIPT && v->focus_line >= 0 &&
                    (size_t)v->focus_line < r->segments.len) {
                    const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[(size_t)v->focus_line];
                    if (seg) seek_ms = seg->offset_ms;
                }
                atomic_store(&v->audio_cancel, false);
                atomic_store(&v->audio_playing, true);
                v->ui.playing_audio = true;
                VaultJob *j = g_new0(VaultJob, 1);
                j->v = v;
                j->kind = 3;
                j->rec_id = g_strdup(r->id);
                j->start_ms = seek_ms;
                if (seek_ms > 0) {
                    char tb[24];
                    rosie_meeting_fmt_time(seek_ms, tb, sizeof(tb));
                    g_free(v->status_msg);
                    v->status_msg = g_strdup_printf("Playing from %s", tb);
                }
                if (!vault_spawn_worker(v, "rosie-vault-play", j, true)) {
                    atomic_store(&v->audio_playing, false);
                    v->ui.playing_audio = false;
                } else {
                    vault_play_sfx(v, ROSIE_SFX_START);
                }
            }
            break;
        case ROSIE_VACT_OPEN_MD: {
            char *mp = rosie_meeting_md_path(v->vault_dir, r->id);
            if (mp && rosie_fs_exists(mp)) {
                const char *argv[] = {"xdg-open", mp, NULL};
                g_spawn_async(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
                vault_play_sfx(v, ROSIE_SFX_START);
            }
            free(mp);
            break;
        }
        case ROSIE_VACT_IMPORT_FILE: {
            GtkFileDialog *dlg = gtk_file_dialog_new();
            gtk_file_dialog_set_title(dlg, "Rosie — Import Audio or Video to Vault");
            gtk_file_dialog_open(dlg, GTK_WINDOW(v->win), v->dialog_cancel, on_import_picked, v);
            g_object_unref(dlg);
            break;
        }
        case ROSIE_VACT_DELETE:
            if (!v->ui.delete_armed) {
                v->ui.delete_armed = true;
                g_free(v->status_msg);
                v->status_msg = g_strdup("Press Delete again to permanently remove this meeting");
                vault_play_sfx(v, ROSIE_SFX_PAUSE);
                break;
            }
            v->ui.delete_armed = false;
            if (r->id) {
                atomic_store(&v->audio_cancel, true);
                rosie_meeting_delete(v->vault_dir, r->id);
                vault_play_sfx(v, ROSIE_SFX_CANCEL);
                v->ui.mode = ROSIE_VUI_WHEEL;
                vault_reload_list(v, "");
                vault_sync_pill_widgets(v);
            }
            break;
        default:
            break;
    }
}

static void draw_vault_floating_layer(
    VaultState *v,
    cairo_t    *cr,
    int         w,
    int         h,
    double      pill_cx,
    double      pill_cy,
    double      pill_h,
    double      ep
) {
    (void)h;
    if (ep <= 0.01 || !v->cfg) return;

    VoxRgb cols[3];
    vox_render_resolve_palette_for_lang(v->cfg, &v->theme, v->cfg->primary_language, cols);
    VoxRgb ac = {
        CLAMP(cols[2].r * 0.72 + 0.28, 0.0, 1.0),
        CLAMP(cols[2].g * 0.72 + 0.28, 0.0, 1.0),
        CLAMP(cols[2].b * 0.72 + 0.28, 0.0, 1.0),
    };
    bool above = vox_dock_places_above(v->cfg->position);
    double dir      = above ? -1.0 : 1.0;
    double opt_cx   = CLAMP(pill_cx, 280.0, (double)w - 280.0);
    double anchor_y = pill_cy + dir * 56.0;

    /* Verbatim `settings.c` 4-stop readability mist (<= 0.66 alpha -> Hyprland blurs ONLY pill!) */
    vox_dock_paint_soft_mist(v->dock_r, cr, opt_cx, pill_cy + dir * 124.0, 520.0, 130.0, 0.92 * ep);

    if (v->ui.mode == ROSIE_VUI_WHEEL) {
        if (v->filtered.len == 0) {
            vox_dock_draw_text_smooth(v->dock_r, cr, "No meetings yet", opt_cx, anchor_y + dir * 24.0, 0,
                                      14, 500, 1.0, 0.86, 0.90, 0.96, 0.65 * ep, true, false);
            return;
        }
        double center_y = anchor_y + dir * 92.0;
        double sel_pos  = v->wheel_spring.value;
        bool wheel_mov  = fabs(v->wheel_spring.velocity) > 0.02;
        int n = (int)v->filtered.len;
        for (int i = 0; i < n; i++) {
            double delta = (double)i - sel_pos;
            if (fabs(delta) > 3.2) continue;
            const RosieMeetingRecord *r = (const RosieMeetingRecord *)v->filtered.items[i];
            double ad = fabs(delta);
            double focus_w  = exp(-ad * ad * 2.0);
            double blur_mix = CLAMP((ad - 0.65) / 1.15, 0.0, 1.0);
            double a  = exp(-ad * 0.48) * ep;
            double sc = 0.86 + 0.16 * focus_w;
            double y  = center_y + delta * 36.0;

            char dur[24], line[220];
            rosie_meeting_fmt_time(r->duration_ms, dur, sizeof(dur));
            snprintf(line, sizeof(line), "%s   ·   %s",
                     r->title ? r->title : r->id, dur);

            if (focus_w > 0.35) {
                vox_dock_paint_soft_aura(v->dock_r, cr, opt_cx, y, 120.0, 22.0, ac, ep * focus_w * 0.72);
            }
            vox_dock_draw_text_dof(v->dock_r, cr, line, opt_cx, y, 0, 14, 600, sc, blur_mix,
                                   0.90 + 0.09 * focus_w, 0.93 + 0.06 * focus_w, 0.97 + 0.03 * focus_w,
                                   a, true, wheel_mov);
        }
        if (v->status_msg && v->status_msg[0]) {
            vox_dock_draw_text_smooth(v->dock_r, cr, v->status_msg, opt_cx, anchor_y, 0, 11, 600, 1.0,
                                      ac.r, ac.g, ac.b, 0.88 * ep, true, false);
        }
        return;
    }

    const RosieMeetingRecord *r = vault_selected_rec(v);
    if (!r) return;

    double box_w = fmin((double)w - 140.0, 820.0);
    double box_h = 260.0;
    double box_x = opt_cx - box_w * 0.5;
    double box_y = above ? fmax(16.0, pill_cy - pill_h * 0.5 - 24.0 - box_h)
                         : (pill_cy + pill_h * 0.5 + 24.0);

    char dur[24], hdr[220];
    rosie_meeting_fmt_time(r->duration_ms, dur, sizeof(dur));
    snprintf(hdr, sizeof(hdr), "%s  ·  %s  ·  %s",
             r->title ? r->title : r->id,
             dur,
             v->qa_answer ? "Ask Rosie" : rosie_vault_ui_tab_name(v->ui.tab));
    vox_dock_draw_text_smooth(v->dock_r, cr, hdr, opt_cx, box_y + 12.0, 0, 13, 600, 1.0,
                              ac.r, ac.g, ac.b, 0.96 * ep, true, false);

    const char *body = v->qa_answer;
    if (!body) {
        switch (v->ui.tab) {
            case ROSIE_VTAB_NOTES:
                body = v->notes_txt ? v->notes_txt : "No notes, visual highlights, or Q&As recorded.";
                break;
            case ROSIE_VTAB_TRANSCRIPT:
                body = v->transcript_txt ? v->transcript_txt : "No transcript saved.";
                break;
            case ROSIE_VTAB_ACTIONS:
                body = v->actions_txt ? v->actions_txt : "No action items extracted.";
                break;
            case ROSIE_VTAB_SUMMARY:
            default:
                body = v->summary_txt ? v->summary_txt : (v->transcript_txt ? v->transcript_txt : "Empty meeting.");
                break;
        }
    }

    cairo_save(cr);
    cairo_rectangle(cr, box_x, box_y + 28.0, box_w, box_h - 32.0);
    cairo_clip(cr);

    PangoLayout *pl = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_from_string("Adwaita Sans, Fira Sans, Noto Sans");
    pango_font_description_set_size(fd, 11 * PANGO_SCALE);
    pango_layout_set_font_description(pl, fd);
    pango_layout_set_width(pl, (int)(box_w * PANGO_SCALE));
    pango_layout_set_wrap(pl, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_line_spacing(pl, 1.25f);
    pango_layout_set_text(pl, body, -1);

    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.68 * ep);
    cairo_move_to(cr, box_x, box_y + 30.0 - v->scroll_y + 1.4);
    pango_cairo_show_layout(cr, pl);

    cairo_set_source_rgba(cr, 0.96, 0.97, 1.0, 0.94 * ep);
    cairo_move_to(cr, box_x, box_y + 30.0 - v->scroll_y);
    pango_cairo_show_layout(cr, pl);

    pango_font_description_free(fd);
    g_object_unref(pl);
    cairo_restore(cr);

    if (v->status_msg && v->status_msg[0]) {
        vox_dock_draw_text_smooth(v->dock_r, cr, v->status_msg, opt_cx, box_y + box_h + 6.0, 0, 11, 600, 1.0,
                                  ac.r, ac.g, ac.b, 0.88 * ep, true, false);
    }
}

static void vault_glow_canvas_snapshot(GtkWidget *widget, GtkSnapshot *snap) {
    VaultGlowCanvas *self = (VaultGlowCanvas *)widget;
    VaultState *v = self->vs;
    if (!v || !v->dock_r || !v->cfg) return;

    int w = gtk_widget_get_width(widget);
    int h = gtk_widget_get_height(widget);
    if (w <= 4 || h <= 4) return;
    double ep = CLAMP(v->dock.enter_spring.value, 0.0, 1.0);
    if (ep <= 0.005) return;

    graphene_rect_t pb;
    bool above = vox_dock_places_above(v->cfg->position);
    double pill_cx = (double)w * 0.5;
    double pill_cy = above ? ((double)h - (double)v->cfg->edge_margin_px - VOX_DOCK_PILL_H * 0.5)
                           : ((double)v->cfg->edge_margin_px + VOX_DOCK_PILL_H * 0.5);
    double pill_w  = v->dock.pill_w_spring.value;
    double pill_h  = (double)VOX_DOCK_PILL_H;
    if (gtk_widget_compute_bounds(v->pill_box, widget, &pb)) {
        pill_cx = pb.origin.x + pb.size.width  * 0.5;
        pill_cy = pb.origin.y + pb.size.height * 0.5;
        pill_w  = pb.size.width;
        pill_h  = pb.size.height;
    }

    vox_dock_snapshot_glow(
        v->dock_r, snap, w, h, pill_cx, pill_cy, pill_w, pill_h,
        v->cfg, &v->theme, v->cfg->primary_language, ep, 0.22, v->dock.anim_time
    );

    graphene_rect_t full = GRAPHENE_RECT_INIT(0.0f, 0.0f, (float)w, (float)h);
    cairo_t *cr = gtk_snapshot_append_cairo(snap, &full);
    draw_vault_floating_layer(v, cr, w, h, pill_cx, pill_cy, pill_h, ep);
    cairo_destroy(cr);
}

static void vault_glow_canvas_class_init(VaultGlowCanvasClass *klass) {
    GTK_WIDGET_CLASS(klass)->snapshot = vault_glow_canvas_snapshot;
}

static void vault_glow_canvas_init(VaultGlowCanvas *self) {
    self->vs = NULL;
    gtk_widget_set_can_target(GTK_WIDGET(self), FALSE);
}

static GtkWidget *vault_glow_canvas_new(VaultState *vs) {
    VaultGlowCanvas *c = (VaultGlowCanvas *)g_object_new(vault_glow_canvas_get_type(), NULL);
    c->vs = vs;
    return GTK_WIDGET(c);
}

static void on_draw_vault_pill(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer ud) {
    (void)area;
    VaultState *v = (VaultState *)ud;
    if (!v || !v->dock_r || !v->cfg || width <= 4 || height <= 4) return;
    double ep = CLAMP(v->dock.enter_spring.value, 0.0, 1.0);
    if (ep <= 0.01) return;

    VoxRgb cols[3];
    vox_render_resolve_palette_for_lang(v->cfg, &v->theme, v->cfg->primary_language, cols);

    if (v->ui.mode == ROSIE_VUI_INSPECT) {
        const char *labels[ROSIE_DOCK_MAX_ITEMS];
        int n = rosie_vault_ui_dock_count(&v->ui);
        for (int i = 0; i < n && i < ROSIE_DOCK_MAX_ITEMS; i++) {
            labels[i] = rosie_vault_ui_dock_label(&v->ui, i);
        }
        vox_dock_draw_rail(v->dock_r, cr, width, height, &v->dock, labels, n, cols, ep, 1.0, &v->last_layout);
    } else if (v->ui.mode == ROSIE_VUI_TEMPLATE) {
        const char *labels[ROSIE_DOCK_MAX_ITEMS];
        int n = (int)rosie_meeting_builtin_template_count();
        if (n > ROSIE_DOCK_MAX_ITEMS) n = ROSIE_DOCK_MAX_ITEMS;
        for (int i = 0; i < n; i++) {
            labels[i] = rosie_meeting_builtin_template_label((size_t)i);
        }
        vox_dock_draw_rail(v->dock_r, cr, width, height, &v->dock, labels, n, cols, ep, 1.0, &v->last_layout);
    }
}

static void on_entry_changed(GtkEditable *ed, gpointer ud) {
    VaultState *v = (VaultState *)ud;
    if (!v || v->ui.mode != ROSIE_VUI_WHEEL) return;
    vault_filter_list(v, gtk_editable_get_text(ed));
}

static void on_entry_activate(GtkEntry *entry, gpointer ud) {
    VaultState *v = (VaultState *)ud;
    if (!v) return;
    if (v->ui.mode == ROSIE_VUI_WHEEL) {
        if (v->filtered.len > 0) {
            v->ui.mode = ROSIE_VUI_INSPECT;
            v->ui.action_idx = 0;
            v->ui.tab = ROSIE_VTAB_SUMMARY;
            v->ui.show_transcript = false;
            v->ui.delete_armed = false;
            vault_load_detail(v);
            vault_play_sfx(v, ROSIE_SFX_START);
            vault_sync_pill_widgets(v);
        }
    } else if (v->ui.mode == ROSIE_VUI_ASK) {
        const char *q = gtk_editable_get_text(GTK_EDITABLE(entry));
        const RosieMeetingRecord *r = vault_selected_rec(v);
        if (q && *q && r && r->id) {
            VaultJob *j = NULL;
            g_mutex_lock(&v->mu);
            if (!v->busy) {
                v->busy = true;
                g_free(v->status_msg);
                v->status_msg = g_strdup("Thinking...");
                j = g_new0(VaultJob, 1);
                j->v = v;
                j->kind = 0;
                j->arg = g_strdup(q);
                j->rec_id = g_strdup(r->id);
            }
            g_mutex_unlock(&v->mu);
            if (j && !vault_spawn_worker(v, "rosie-vault-ask", j, false)) {
                g_mutex_lock(&v->mu);
                v->busy = false;
                g_mutex_unlock(&v->mu);
            }
        }
        v->ui.mode = ROSIE_VUI_INSPECT;
        vault_sync_pill_widgets(v);
    } else if (v->ui.mode == ROSIE_VUI_RENAME) {
        const char *line = gtk_editable_get_text(GTK_EDITABLE(entry));
        const RosieMeetingRecord *r = vault_selected_rec(v);
        if (line && *line && r && r->id) {
            const char *sep = strchr(line, '=');
            if (!sep) sep = strstr(line, "->");
            if (!sep) sep = strchr(line, '|');
            if (sep) {
                char old_n[64] = "", new_n[64] = "";
                size_t olen = (size_t)(sep - line);
                if (olen >= sizeof(old_n)) olen = sizeof(old_n) - 1u;
                memcpy(old_n, line, olen);
                old_n[olen] = '\0';
                rosie_strlcpy(new_n, sep + (*sep == '-' ? 2 : 1), sizeof(new_n));
                rosie_str_trim_inplace(old_n);
                rosie_str_trim_inplace(new_n);
                if (old_n[0] && new_n[0]) {
                    RosieMeetingRecord rec;
                    rosie_meeting_record_init(&rec);
                    if (rosie_meeting_load(v->vault_dir, r->id, &rec)) {
                        size_t nchg = rosie_meeting_rename_speaker(v->vault_dir, &rec, old_n, new_n);
                        /* Also rename matching speaker voiceprint in global vault if present */
                        char *sp_path = rosie_spk_vault_default_path();
                        if (sp_path) {
                            RosieSpeakerVault sv;
                            rosie_spk_vault_init(&sv);
                            if (rosie_spk_vault_load(&sv, sp_path) &&
                                rosie_spk_vault_rename(&sv, old_n, new_n)) {
                                rosie_spk_vault_save(&sv, sp_path);
                            }
                            rosie_spk_vault_clear(&sv);
                            free(sp_path);
                        }
                        g_free(v->status_msg);
                        v->status_msg = g_strdup_printf("Renamed '%s' -> '%s' (%zu segments)", old_n, new_n, nchg);
                        vault_reload_list(v, "");
                        vault_load_detail(v);
                        vault_play_sfx(v, ROSIE_SFX_SENT);
                    }
                    rosie_meeting_record_clear(&rec);
                }
            }
        }
        v->ui.mode = ROSIE_VUI_INSPECT;
        vault_sync_pill_widgets(v);
    }
}

static gboolean on_key_pressed(
    GtkEventControllerKey *ctrl,
    guint                  keyval,
    guint                  keycode,
    GdkModifierType        state,
    gpointer               ud
) {
    (void)ctrl; (void)keycode; (void)state;
    VaultState *v = (VaultState *)ud;
    if (!v) return FALSE;

    if (keyval == GDK_KEY_Escape) {
        if (v->qa_answer) {
            g_clear_pointer(&v->qa_answer, g_free);
            vault_play_sfx(v, ROSIE_SFX_HIDE);
            return TRUE;
        }
        if (v->ui.mode == ROSIE_VUI_ASK || v->ui.mode == ROSIE_VUI_TEMPLATE || v->ui.mode == ROSIE_VUI_RENAME) {
            v->ui.mode = ROSIE_VUI_INSPECT;
            vault_play_sfx(v, ROSIE_SFX_HIDE);
            vault_sync_pill_widgets(v);
            return TRUE;
        }
        if (v->ui.mode == ROSIE_VUI_INSPECT) {
            atomic_store(&v->audio_cancel, true);
            v->ui.delete_armed = false;
            v->ui.mode = ROSIE_VUI_WHEEL;
            vault_play_sfx(v, ROSIE_SFX_HIDE);
            vault_sync_pill_widgets(v);
            return TRUE;
        }
        vault_begin_close(v, VOX_VAULT_CLOSED);
        return TRUE;
    }

    if (v->ui.mode == ROSIE_VUI_WHEEL) {
        if (keyval == GDK_KEY_Tab) {
            vault_play_sfx(v, ROSIE_SFX_PAUSE);
            vault_begin_close(v, VOX_VAULT_SWITCH_DICTATIONS);
            return TRUE;
        }
        if (keyval == GDK_KEY_Up && v->filtered.len > 0) {
            v->wheel_idx = (v->wheel_idx - 1 + (int)v->filtered.len) % (int)v->filtered.len;
            vault_play_sfx(v, ROSIE_SFX_PAUSE);
            return TRUE;
        }
        if (keyval == GDK_KEY_Down && v->filtered.len > 0) {
            v->wheel_idx = (v->wheel_idx + 1) % (int)v->filtered.len;
            vault_play_sfx(v, ROSIE_SFX_PAUSE);
            return TRUE;
        }
        return FALSE;
    }

    if (v->ui.mode == ROSIE_VUI_ASK || v->ui.mode == ROSIE_VUI_RENAME) return FALSE;

    if (v->ui.mode == ROSIE_VUI_INSPECT) {
        int n = rosie_vault_ui_dock_count(&v->ui);
        if (keyval == GDK_KEY_Left || keyval == GDK_KEY_h) {
            rosie_vault_ui_dock_step(&v->ui, -1);
            rosie_dock_set_items(&v->dock, n, v->ui.action_idx);
            vault_play_sfx(v, ROSIE_SFX_PAUSE);
            return TRUE;
        }
        if (keyval == GDK_KEY_Right || keyval == GDK_KEY_l || keyval == GDK_KEY_Tab) {
            rosie_vault_ui_dock_step(&v->ui, +1);
            rosie_dock_set_items(&v->dock, n, v->ui.action_idx);
            vault_play_sfx(v, ROSIE_SFX_PAUSE);
            return TRUE;
        }
        if (keyval == GDK_KEY_Up || keyval == GDK_KEY_Down) {
            const RosieMeetingRecord *r = vault_selected_rec(v);
            int dir = (keyval == GDK_KEY_Down) ? +1 : -1;
            if (r && v->ui.tab == ROSIE_VTAB_TRANSCRIPT && r->segments.len > 0u) {
                v->focus_line = CLAMP(v->focus_line + dir, 0, (int)r->segments.len - 1);
                v->scroll_target = fmax(0.0, (double)v->focus_line * 26.0 - 60.0);
                vault_rebuild_focus_views(v);
                return TRUE;
            }
            if (r && v->ui.tab == ROSIE_VTAB_ACTIONS) {
                RosieMeetingTask tmp[32];
                size_t nt = rosie_meeting_parse_actions(r, tmp, 32u);
                if (nt > 0u) {
                    v->focus_line = CLAMP(v->focus_line + dir, 0, (int)nt - 1);
                    vault_rebuild_focus_views(v);
                    return TRUE;
                }
            }
            v->scroll_target = fmax(0.0, v->scroll_target + (double)dir * 54.0);
            return TRUE;
        }
        /* In Action Items tab: Space toggles checkbox live (- [ ] <-> - [x]) with ZERO extra buttons! */
        if (keyval == GDK_KEY_space && v->ui.tab == ROSIE_VTAB_ACTIONS) {
            const RosieMeetingRecord *r = vault_selected_rec(v);
            if (r && r->id) {
                RosieMeetingRecord rec;
                rosie_meeting_record_init(&rec);
                bool now_done = false;
                if (rosie_meeting_load(v->vault_dir, r->id, &rec) &&
                    rosie_meeting_toggle_action(v->vault_dir, &rec, (size_t)v->focus_line, &now_done)) {
                    int keep_focus = v->focus_line;
                    vault_reload_list(v, "");
                    vault_load_detail(v);
                    v->focus_line = keep_focus;
                    vault_rebuild_focus_views(v);
                    g_free(v->status_msg);
                    v->status_msg = g_strdup(now_done ? "Task marked done" : "Task reopened");
                    vault_play_sfx(v, ROSIE_SFX_SENT);
                }
                rosie_meeting_record_clear(&rec);
            }
            return TRUE;
        }
        /* In Transcript tab: P jumps audio playback directly to the focused [MM:SS] segment! */
        if ((keyval == GDK_KEY_p || keyval == GDK_KEY_P) && v->ui.tab == ROSIE_VTAB_TRANSCRIPT) {
            vault_execute_dock_action(v, ROSIE_VACT_PLAY_AUDIO);
            return TRUE;
        }
        if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter || keyval == GDK_KEY_space) {
            vault_execute_dock_action(v, v->ui.action_idx);
            return TRUE;
        }
        return TRUE;
    }

    if (v->ui.mode == ROSIE_VUI_TEMPLATE) {
        int tn = (int)rosie_meeting_builtin_template_count();
        if (keyval == GDK_KEY_Left || keyval == GDK_KEY_h) {
            v->ui.template_idx = (v->ui.template_idx - 1 + tn) % tn;
            rosie_dock_set_items(&v->dock, tn, v->ui.template_idx);
            vault_play_sfx(v, ROSIE_SFX_PAUSE);
            return TRUE;
        }
        if (keyval == GDK_KEY_Right || keyval == GDK_KEY_l || keyval == GDK_KEY_Tab) {
            v->ui.template_idx = (v->ui.template_idx + 1) % tn;
            rosie_dock_set_items(&v->dock, tn, v->ui.template_idx);
            vault_play_sfx(v, ROSIE_SFX_PAUSE);
            return TRUE;
        }
        if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
            const RosieMeetingRecord *r = vault_selected_rec(v);
            if (r && r->id) {
                VaultJob *j = NULL;
                g_mutex_lock(&v->mu);
                if (!v->busy) {
                    v->busy = true;
                    g_free(v->status_msg);
                    v->status_msg = g_strdup("Re-summarizing...");
                    j = g_new0(VaultJob, 1);
                    j->v = v;
                    j->kind = 1;
                    j->arg = g_strdup(rosie_meeting_builtin_template_name((size_t)v->ui.template_idx));
                    j->rec_id = g_strdup(r->id);
                }
                g_mutex_unlock(&v->mu);
                if (j && !vault_spawn_worker(v, "rosie-vault-tpl", j, false)) {
                    g_mutex_lock(&v->mu);
                    v->busy = false;
                    g_mutex_unlock(&v->mu);
                }
            }
            v->ui.mode = ROSIE_VUI_INSPECT;
            vault_sync_pill_widgets(v);
            return TRUE;
        }
        return TRUE;
    }
    return FALSE;
}

static void on_pill_click(GtkGestureClick *g, int n_press, double x, double y, gpointer ud) {
    (void)g; (void)n_press; (void)y;
    VaultState *v = (VaultState *)ud;
    if (!v) return;
    if (v->ui.mode == ROSIE_VUI_INSPECT) {
        int n = rosie_vault_ui_dock_count(&v->ui);
        int idx = rosie_dock_hit_test(&v->last_layout, n, x);
        if (idx >= 0) {
            v->ui.action_idx = idx;
            rosie_dock_set_items(&v->dock, n, idx);
            vault_execute_dock_action(v, idx);
        }
    }
}

static gboolean on_scroll(GtkEventControllerScroll *s, double dx, double dy, gpointer ud) {
    (void)s; (void)dx;
    VaultState *v = (VaultState *)ud;
    if (!v) return FALSE;
    if (v->ui.mode == ROSIE_VUI_WHEEL && v->filtered.len > 0) {
        int step = (dy > 0.0) ? +1 : -1;
        v->wheel_idx = (v->wheel_idx + step + (int)v->filtered.len) % (int)v->filtered.len;
        return TRUE;
    }
    if (v->ui.mode == ROSIE_VUI_INSPECT) {
        v->scroll_target = fmax(0.0, v->scroll_target + dy * 40.0);
        return TRUE;
    }
    return FALSE;
}

static gboolean on_vault_tick(GtkWidget *w, GdkFrameClock *clk, gpointer ud) {
    (void)w; (void)clk;
    VaultState *v = (VaultState *)ud;
    if (!v) return G_SOURCE_REMOVE;

    int64_t now = g_get_monotonic_time();
    double dt = (v->last_tick_us > 0) ? (double)(now - v->last_tick_us) / 1e6 : (1.0 / 60.0);
    v->last_tick_us = now;

    g_mutex_lock(&v->mu);
    if (v->pending_answer) {
        g_free(v->qa_answer);
        v->qa_answer = v->pending_answer;
        v->pending_answer = NULL;
        g_clear_pointer(&v->status_msg, g_free);
    }
    if (v->pending_status) {
        g_free(v->status_msg);
        v->status_msg = v->pending_status;
        v->pending_status = NULL;
    }
    bool reload = v->need_reload;
    v->need_reload = false;
    g_mutex_unlock(&v->mu);
    if (reload) {
        vault_reload_list(v, "");
        if (v->ui.mode != ROSIE_VUI_WHEEL) vault_load_detail(v);
    }

    v->ui.playing_audio = atomic_load(&v->audio_playing);
    vox_spring_step(&v->wheel_spring, (double)v->wheel_idx, dt);
    v->scroll_y += (v->scroll_target - v->scroll_y) * fmin(1.0, dt * 14.0);

    double target_w = vault_target_pill_width(v);
    if (rosie_dock_step(&v->dock, dt, target_w)) {
        g_application_quit(G_APPLICATION(v->app));
        return G_SOURCE_REMOVE;
    }

    int req_w = (((int)lrint(v->dock.pill_w_spring.value + v->dock.pill_kick.value)) / 2) * 2;
    if (req_w < 320) req_w = 320;
    if (req_w != v->last_pill_w) {
        v->last_pill_w = req_w;
        gtk_widget_set_size_request(v->pill_box, req_w, VOX_DOCK_PILL_H);
    }

    double ep = CLAMP(v->dock.enter_spring.value, 0.0, 1.0);
    gtk_widget_set_opacity(v->pill_box, ep);
    vox_dock_apply_edge_margin(v->wrapper, v->cfg, ep, &v->last_edge_margin);
    gtk_widget_queue_draw(v->bg_area);
    gtk_widget_queue_draw(v->pill_area);
    return G_SOURCE_CONTINUE;
}

static void on_activate(GtkApplication *app, gpointer ud) {
    VaultState *v = (VaultState *)ud;
    v->app = app;

    g_autofree char *pill_css = vox_dock_build_pill_css(&v->theme, "rosie-vault-pill");
    g_autofree char *css = g_strdup_printf(
        "%s\n"
        ".rosie-vault-entry {\n"
        "  background: transparent;\n"
        "  border: none;\n"
        "  box-shadow: none;\n"
        "  outline: none;\n"
        "  color: rgba(245, 248, 255, 0.96);\n"
        "  caret-color: rgba(245, 160, 180, 0.95);\n"
        "  font-family: Sans;\n"
        "  font-size: 13px;\n"
        "  font-weight: 500;\n"
        "  padding: 0 22px;\n"
        "}\n",
        pill_css
    );
    v->css_provider = gtk_css_provider_new();
    gtk_css_provider_load_from_string(v->css_provider, css);
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(), GTK_STYLE_PROVIDER(v->css_provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );

    v->win = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(v->win), "rosie-vault");
    gtk_window_set_decorated(GTK_WINDOW(v->win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(v->win), FALSE);

    rosie_overlay_init(GTK_WINDOW(v->win), "rosie-hud", true);

    v->overlay = gtk_overlay_new();
    v->bg_area = vault_glow_canvas_new(v);
    gtk_overlay_set_child(GTK_OVERLAY(v->overlay), v->bg_area);

    v->wrapper  = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    v->pill_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(v->pill_box, "rosie-vault-pill");
    gtk_widget_set_size_request(v->pill_box, (int)VAULT_SEARCH_W, VOX_DOCK_PILL_H);

    v->pill_area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(v->pill_area, TRUE);
    gtk_widget_set_vexpand(v->pill_area, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(v->pill_area), on_draw_vault_pill, v, NULL);

    GtkGesture *click = gtk_gesture_click_new();
    g_signal_connect(click, "pressed", G_CALLBACK(on_pill_click), v);
    gtk_widget_add_controller(v->pill_area, GTK_EVENT_CONTROLLER(click));

    v->entry = gtk_entry_new();
    gtk_widget_add_css_class(v->entry, "rosie-vault-entry");
    gtk_widget_set_hexpand(v->entry, TRUE);
    g_signal_connect(v->entry, "changed",  G_CALLBACK(on_entry_changed),  v);
    g_signal_connect(v->entry, "activate", G_CALLBACK(on_entry_activate), v);

    gtk_box_append(GTK_BOX(v->pill_box), v->pill_area);
    gtk_box_append(GTK_BOX(v->pill_box), v->entry);
    gtk_box_append(GTK_BOX(v->wrapper), v->pill_box);
    gtk_overlay_add_overlay(GTK_OVERLAY(v->overlay), v->wrapper);
    gtk_window_set_child(GTK_WINDOW(v->win), v->overlay);

    GtkEventController *key = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
    g_signal_connect(key, "key-pressed", G_CALLBACK(on_key_pressed), v);
    gtk_widget_add_controller(v->win, key);

    GtkEventController *scr = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
    g_signal_connect(scr, "scroll", G_CALLBACK(on_scroll), v);
    gtk_widget_add_controller(v->win, scr);

    if (v->cfg) {
        vox_dock_apply_position(GTK_WINDOW(v->win), v->overlay, v->bg_area, v->wrapper, v->cfg);
    }
    vault_sync_pill_widgets(v);
    v->tick_id = gtk_widget_add_tick_callback(v->win, on_vault_tick, v, NULL);
    gtk_window_present(GTK_WINDOW(v->win));
}

VoxVaultResult vox_meeting_vault_open(const VoxConfig *cfg, char **copied_text_out) {
    if (copied_text_out) *copied_text_out = NULL;
    VaultState v;
    memset(&v, 0, sizeof(v));
    g_mutex_init(&v.mu);
    v.dialog_cancel = g_cancellable_new();
    v.cfg = cfg;

    g_autofree char *colors = vox_theme_colors_path();
    vox_theme_load(&v.theme, colors);
    v.dock_r = vox_dock_renderer_new();
    rosie_vault_ui_init(&v.ui);
    rosie_dock_init(&v.dock, VAULT_SEARCH_W, 0, 0);
    rosie_dock_open(&v.dock);
    vox_spring_init(&v.wheel_spring, 0.0, 180.0, 24.0);

    v.vault_dir = rosie_meeting_vault_dir(v.cfg);
    rosie_vec_init(&v.all_recs, free_record_ptr);
    rosie_vec_init(&v.filtered, NULL);
    vault_reload_list(&v, "");

    GtkApplication *app = gtk_application_new("io.github.rosie.Vault", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), &v);
    g_application_run(G_APPLICATION(app), 0, NULL);
    g_object_unref(app);

    /* Cancel portal dialogs and join ALL worker threads before freeing VaultState or unwinding stack! */
    atomic_store(&v.shutting_down, true);
    atomic_store(&v.audio_cancel, true);
    if (v.dialog_cancel) {
        g_cancellable_cancel(v.dialog_cancel);
        g_clear_object(&v.dialog_cancel);
    }
    if (v.audio_thread) {
        g_thread_join(v.audio_thread);
        v.audio_thread = NULL;
    }
    if (v.busy_thread) {
        g_thread_join(v.busy_thread);
        v.busy_thread = NULL;
    }

    if (copied_text_out && v.result == VOX_VAULT_COPIED && v.copied_text) {
        *copied_text_out = v.copied_text;
        v.copied_text = NULL;
    }

    if (v.css_provider) {
        GdkDisplay *disp = gdk_display_get_default();
        if (disp) {
            gtk_style_context_remove_provider_for_display(disp, GTK_STYLE_PROVIDER(v.css_provider));
        }
        g_clear_object(&v.css_provider);
    }

    rosie_vec_clear(&v.all_recs);
    rosie_vec_clear(&v.filtered);
    free(v.vault_dir);
    g_free(v.summary_txt);
    g_free(v.notes_txt);
    g_free(v.transcript_txt);
    g_free(v.actions_txt);
    g_free(v.qa_answer);
    g_free(v.status_msg);
    g_free(v.pending_answer);
    g_free(v.pending_status);
    g_free(v.copied_text);
    vox_dock_renderer_free(v.dock_r);
    g_mutex_clear(&v.mu);
    return v.result;
}
