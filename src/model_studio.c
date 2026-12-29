/* Native GTK4 Model Studio (`src/model_studio.c`).
 *
 * Clean, lean, borderless dark surface matching Rosie's aesthetic:
 *   - Tab 1: Bindings  — plug any compatible model (+ fallback + thinking override) into
 *                        Chat, Agent, Vision, Escalation, Dictation, and Meetings.
 *   - Tab 2: Models    — add/edit/delete models, re-bind between providers, run live Probe,
 *                        and edit adaptive atomic controls from `rosie_model_build_controls()`.
 *   - Tab 3: Providers — add via templates (Cerebras, Groq, xAI, OpenRouter, OpenAI,
 *                        Anthropic, Gemini, Ollama, Custom), set URL/token/privacy, and
 *                        fetch live model catalogs from `/models`.
 */
#include "model_studio.h"

#include "core/rosie_infer.h"
#include "core/rosie_model_registry.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    GtkWindow        *win;
    GtkWidget        *stack;
    GtkWidget        *status_lbl;
    GtkWidget        *tab_btns[3];

    /* Bindings page */
    GtkWidget        *bind_box;

    /* Models page */
    GtkWidget        *models_list;
    GtkWidget        *model_detail;
    char              sel_model_id[64];
    bool              show_advanced;

    /* Providers page */
    GtkWidget        *provs_list;
    GtkWidget        *prov_detail;
    char              sel_prov_id[48];

    RosieInferRouter        rt;
    VoxConfig               cfg;
    bool                    rebuilding;
    bool                    busy_net;
    RosieModelStudioCloseCb on_close;
    void                   *on_close_ud;
    gint                    ref_cnt;
    bool                    destroyed;
} ModelStudio;

static ModelStudio *studio_ref(ModelStudio *st) {
    if (st) g_atomic_int_inc(&st->ref_cnt);
    return st;
}

static void studio_unref(ModelStudio *st) {
    if (!st) return;
    if (g_atomic_int_dec_and_test(&st->ref_cnt)) {
        rosie_infer_router_clear(&st->rt);
        vox_config_clear(&st->cfg);
        g_free(st);
    }
}

static void studio_rebuild_all(ModelStudio *st);
static void studio_rebuild_models(ModelStudio *st);
static void studio_rebuild_providers(ModelStudio *st);
static void studio_rebuild_bindings(ModelStudio *st);

static void studio_set_status(ModelStudio *st, const char *msg) {
    if (!st || !st->status_lbl) return;
    gtk_label_set_text(GTK_LABEL(st->status_lbl), msg ? msg : "");
}

static void studio_save(ModelStudio *st, const char *msg) {
    if (!st) return;
    if (rosie_model_registry_save(&st->rt.reg, NULL)) {
        studio_set_status(st, msg ? msg : "Saved.");
    } else {
        studio_set_status(st, "Failed to write ~/.config/rosie/models.json");
    }
}

static void clear_box(GtkWidget *box) {
    if (!box) return;
    GtkWidget *child = gtk_widget_get_first_child(box);
    while (child) {
        GtkWidget *next = gtk_widget_get_next_sibling(child);
        gtk_box_remove(GTK_BOX(box), child);
        child = next;
    }
}

static GtkWidget *make_row_label(const char *text, const char *css_cls) {
    GtkWidget *l = gtk_label_new(text ? text : "");
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    if (css_cls && *css_cls) gtk_widget_add_css_class(l, css_cls);
    return l;
}

static GtkWidget *make_field_row(const char *label, const char *hint, GtkWidget *control) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_widget_add_css_class(row, "ms-row");

    GtkWidget *left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand(left, TRUE);
    gtk_widget_set_valign(left, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(left), make_row_label(label, "ms-row-title"));
    if (hint && *hint) {
        GtkWidget *hl = make_row_label(hint, "ms-row-hint");
        gtk_label_set_wrap(GTK_LABEL(hl), TRUE);
        gtk_box_append(GTK_BOX(left), hl);
    }
    gtk_box_append(GTK_BOX(row), left);
    gtk_widget_set_valign(control, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(row), control);
    return row;
}

/* =========================================================================
 * 1. Bindings Tab (6 Roles: Primary + Fallback + Thinking Override)
 * ========================================================================= */

typedef struct {
    ModelStudio    *st;
    RosieModelRole  role;
    GtkWidget      *primary_dd;
    GtkWidget      *fallback_dd;
    GtkWidget      *think_dd;
    char            ids[ROSIE_MAX_MODELS + 1][64];
    size_t          id_count;
} RoleRowCtx;

static void on_role_row_changed(GObject *obj, GParamSpec *pspec, gpointer ud) {
    (void)obj; (void)pspec;
    RoleRowCtx *rc = (RoleRowCtx *)ud;
    if (!rc || !rc->st || rc->st->rebuilding) return;

    guint pi = gtk_drop_down_get_selected(GTK_DROP_DOWN(rc->primary_dd));
    guint fi = gtk_drop_down_get_selected(GTK_DROP_DOWN(rc->fallback_dd));
    guint ti = gtk_drop_down_get_selected(GTK_DROP_DOWN(rc->think_dd));

    RosieRoleBinding rb;
    memset(&rb, 0, sizeof(rb));
    rb.override_thinking = -1;
    rb.override_temp     = -1.0f;

    if (pi < rc->id_count && rc->ids[pi][0]) {
        rosie_strlcpy(rb.primary_model_id, rc->ids[pi], sizeof(rb.primary_model_id));
    }
    if (fi > 0u && fi < rc->id_count && rc->ids[fi][0] &&
        !rosie_str_ieq(rc->ids[fi], rb.primary_model_id)) {
        rosie_strlcpy(rb.fallback_ids[0], rc->ids[fi], sizeof(rb.fallback_ids[0]));
        rb.fallback_count = 1u;
    }
    if (ti > 0u && ti <= 5u) {
        rb.override_thinking = (int)(ti - 1u);
    }

    char err[128] = "";
    if (rosie_model_registry_set_binding(&rc->st->rt.reg, rc->role, &rb, err, sizeof(err))) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Updated %s binding.", rosie_model_role_name(rc->role));
        studio_save(rc->st, msg);
    } else {
        studio_set_status(rc->st, err[0] ? err : "Incompatible model for this role.");
    }
}

static void studio_rebuild_bindings(ModelStudio *st) {
    clear_box(st->bind_box);
    st->rebuilding = true;

    static const char *k_role_titles[ROSIE_MROLE_COUNT] = {
        "Chat brain", "Agent planner", "Vision & grounder",
        "Stuck escalation", "Dictation cleanup", "Meetings"
    };
    static const char *k_role_hints[ROSIE_MROLE_COUNT] = {
        "Voice chat & companion replies (streaming)",
        "Desktop multi-step planning & tool decisions",
        "Screen Q&A and UI element coordinate grounding",
        "Optional frontier model invoked only when stuck",
        "Post-processing & Voice Edit polish",
        "Meeting summaries, action items & live Q&A"
    };
    static const char *const k_think_opts[] = { "Inherit", "Off", "Low", "Medium", "High", "Auto", NULL };

    for (size_t r = 0u; r < ROSIE_MROLE_COUNT; r++) {
        RoleRowCtx *rc = g_new0(RoleRowCtx, 1);
        rc->st   = st;
        rc->role = (RosieModelRole)r;

        const char *labels[ROSIE_MAX_MODELS + 2];
        size_t n = 0u;
        labels[n] = "None";
        rc->ids[n][0] = '\0';
        n++;

        const RosieRoleBinding *cur = &st->rt.reg.bindings[r];
        guint sel_p = 0u, sel_f = 0u;
        for (size_t i = 0u; i < st->rt.reg.model_count && n <= ROSIE_MAX_MODELS; i++) {
            const RosieModelSpec *m = &st->rt.reg.models[i];
            if (r == ROSIE_MROLE_VISION && (rosie_model_effective_caps(m) & ROSIE_MCAP_VISION) == 0u) {
                continue; /* Only compatible Vision models appear in Vision binding! */
            }
            const RosieProvider *pr = rosie_model_registry_find_provider_c(&st->rt.reg, m->provider_id);
            char *lbl = g_strdup_printf("%s  (%s)", m->display_name, pr ? pr->name : m->provider_id);
            labels[n] = lbl;
            rosie_strlcpy(rc->ids[n], m->id, sizeof(rc->ids[n]));
            if (cur->primary_model_id[0] && rosie_str_ieq(m->id, cur->primary_model_id)) sel_p = (guint)n;
            if (cur->fallback_count > 0u && rosie_str_ieq(m->id, cur->fallback_ids[0]))  sel_f = (guint)n;
            n++;
        }
        labels[n] = NULL;
        rc->id_count = n;

        GtkWidget *ctrl_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        rc->primary_dd  = gtk_drop_down_new_from_strings(labels);
        rc->fallback_dd = gtk_drop_down_new_from_strings(labels);
        rc->think_dd    = gtk_drop_down_new_from_strings(k_think_opts);

        for (size_t i = 1u; i < n; i++) g_free((gpointer)labels[i]);

        gtk_drop_down_set_selected(GTK_DROP_DOWN(rc->primary_dd), sel_p);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(rc->fallback_dd), sel_f);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(rc->think_dd),
                                   cur->override_thinking >= 0 ? (guint)(cur->override_thinking + 1) : 0u);
        gtk_widget_set_tooltip_text(rc->primary_dd, "Primary model");
        gtk_widget_set_tooltip_text(rc->fallback_dd, "Automatic fallback model");
        gtk_widget_set_tooltip_text(rc->think_dd, "Per-role thinking override");

        g_signal_connect(rc->primary_dd,  "notify::selected", G_CALLBACK(on_role_row_changed), rc);
        g_signal_connect(rc->fallback_dd, "notify::selected", G_CALLBACK(on_role_row_changed), rc);
        g_signal_connect(rc->think_dd,    "notify::selected", G_CALLBACK(on_role_row_changed), rc);

        gtk_box_append(GTK_BOX(ctrl_box), rc->primary_dd);
        gtk_box_append(GTK_BOX(ctrl_box), rc->fallback_dd);
        gtk_box_append(GTK_BOX(ctrl_box), rc->think_dd);

        GtkWidget *row = make_field_row(k_role_titles[r], k_role_hints[r], ctrl_box);
        g_object_set_data_full(G_OBJECT(row), "role-ctx", rc, g_free);
        gtk_box_append(GTK_BOX(st->bind_box), row);
    }
    st->rebuilding = false;
}

/* =========================================================================
 * 2. Models Tab (Adaptive Controls — ZERO "Text" button!)
 * ========================================================================= */

typedef struct {
    ModelStudio *st;
    char         model_id[64];
    char         key[40];
    char         options[160];
} ModelCtrlCtx;

static void on_ctrl_toggle(GtkSwitch *sw, GParamSpec *pspec, gpointer ud) {
    (void)pspec;
    ModelCtrlCtx *cc = (ModelCtrlCtx *)ud;
    if (!cc || !cc->st || cc->st->rebuilding) return;
    RosieModelSpec *m = rosie_model_registry_find_model(&cc->st->rt.reg, cc->model_id);
    if (!m) return;
    if (rosie_model_apply_control(m, cc->key, gtk_switch_get_active(sw) ? "true" : "false")) {
        studio_save(cc->st, "Updated model setting.");
        studio_rebuild_models(cc->st);
        studio_rebuild_bindings(cc->st);
    }
}

static void on_ctrl_enum(GObject *obj, GParamSpec *pspec, gpointer ud) {
    (void)pspec;
    ModelCtrlCtx *cc = (ModelCtrlCtx *)ud;
    if (!cc || !cc->st || cc->st->rebuilding) return;
    RosieModelSpec *m = rosie_model_registry_find_model(&cc->st->rt.reg, cc->model_id);
    if (!m) return;
    guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(obj));
    gchar **parts = g_strsplit(cc->options, "|", -1);
    if (parts && parts[sel]) {
        if (rosie_model_apply_control(m, cc->key, parts[sel])) {
            studio_save(cc->st, "Updated model setting.");
            if (strcmp(cc->key, "thinking_mode") == 0 || strcmp(cc->key, "thinking_wire") == 0) {
                studio_rebuild_models(cc->st);
            }
        }
    }
    g_strfreev(parts);
}

static void on_ctrl_entry_activate(GtkEntry *e, gpointer ud) {
    ModelCtrlCtx *cc = (ModelCtrlCtx *)ud;
    if (!cc || !cc->st || cc->st->rebuilding) return;
    RosieModelSpec *m = rosie_model_registry_find_model(&cc->st->rt.reg, cc->model_id);
    if (!m) return;
    const char *txt = gtk_editable_get_text(GTK_EDITABLE(e));
    if (rosie_model_apply_control(m, cc->key, txt ? txt : "")) {
        studio_save(cc->st, "Updated model parameter.");
    } else {
        studio_set_status(cc->st, "Invalid value (Extra Params must be a JSON object {...}).");
    }
}

typedef struct {
    ModelStudio *st;
    GtkWidget   *name_entry;
    GtkWidget   *wire_entry;
    GtkWidget   *prov_dd;
    char         prov_ids[ROSIE_MAX_PROVIDERS][48];
    size_t       prov_count;
} ModelHeaderCtx;

static void on_model_header_save(GtkButton *btn, gpointer ud) {
    (void)btn;
    ModelHeaderCtx *hc = (ModelHeaderCtx *)ud;
    if (!hc || !hc->st) return;
    RosieModelSpec *m = rosie_model_registry_find_model(&hc->st->rt.reg, hc->st->sel_model_id);
    if (!m) return;
    const char *dn = gtk_editable_get_text(GTK_EDITABLE(hc->name_entry));
    const char *wi = gtk_editable_get_text(GTK_EDITABLE(hc->wire_entry));
    if (dn && *dn) rosie_strlcpy(m->display_name, dn, sizeof(m->display_name));
    if (wi && *wi) rosie_strlcpy(m->model_id, wi, sizeof(m->model_id));

    guint ps = gtk_drop_down_get_selected(GTK_DROP_DOWN(hc->prov_dd));
    if (ps < hc->prov_count && !rosie_str_ieq(m->provider_id, hc->prov_ids[ps])) {
        (void)rosie_model_registry_rebind_model_provider(&hc->st->rt.reg, m->id, hc->prov_ids[ps]);
    } else {
        const RosieProvider *pr = rosie_model_registry_find_provider_c(&hc->st->rt.reg, m->provider_id);
        rosie_model_apply_family_defaults(m, pr);
    }
    studio_save(hc->st, "Saved model.");
    studio_rebuild_all(hc->st);
}

typedef struct {
    ModelStudio     *st;
    char             model_id[64];
    bool             ok;
    RosieProbeResult pr;
    RosieModelRegistry snap_reg;
} StudioProbeJob;

static gboolean on_probe_done_main(gpointer ud) {
    StudioProbeJob *job = (StudioProbeJob *)ud;
    ModelStudio *st = job->st;
    if (st && !st->destroyed) {
        st->busy_net = false;
        RosieModelSpec *m = rosie_model_registry_find_model(&st->rt.reg, job->model_id);
        const RosieModelSpec *sm = rosie_model_registry_find_model_c(&job->snap_reg, job->model_id);
        if (m && sm) {
            m->probed             = sm->probed;
            m->last_probe_ok      = sm->last_probe_ok;
            m->last_ttft_ms       = sm->last_ttft_ms;
            m->unsupported_params = sm->unsupported_params;
            rosie_strlcpy(m->last_probe_note, sm->last_probe_note, sizeof(m->last_probe_note));
        }
        studio_save(st, job->ok ? job->pr.note : (job->pr.note[0] ? job->pr.note : "Probe failed."));
        studio_rebuild_models(st);
    }
    studio_unref(st);
    g_free(job);
    return G_SOURCE_REMOVE;
}

static gpointer probe_worker_thread(gpointer ud) {
    StudioProbeJob *job = (StudioProbeJob *)ud;
    RosieInferRouter tmp;
    rosie_infer_router_init(&tmp, NULL, NULL, NULL);
    tmp.reg = job->snap_reg;
    job->ok = rosie_infer_probe_model(&tmp, job->model_id, false, &job->pr);
    job->snap_reg = tmp.reg;
    rosie_infer_router_clear(&tmp);
    g_idle_add(on_probe_done_main, job);
    return NULL;
}

static void on_model_probe_clicked(GtkButton *btn, gpointer ud) {
    (void)btn;
    ModelStudio *st = (ModelStudio *)ud;
    if (!st || !st->sel_model_id[0] || st->busy_net) return;
    st->busy_net = true;
    studio_set_status(st, "Probing model…");
    StudioProbeJob *job = g_new0(StudioProbeJob, 1);
    job->st = studio_ref(st);
    rosie_strlcpy(job->model_id, st->sel_model_id, sizeof(job->model_id));
    job->snap_reg = st->rt.reg;
    GThread *th = g_thread_new("rosie-ms-probe", probe_worker_thread, job);
    if (th) g_thread_unref(th);
}

static void on_model_delete_clicked(GtkButton *btn, gpointer ud) {
    (void)btn;
    ModelStudio *st = (ModelStudio *)ud;
    if (!st || !st->sel_model_id[0]) return;
    if (rosie_model_registry_delete_model(&st->rt.reg, st->sel_model_id)) {
        st->sel_model_id[0] = '\0';
        studio_save(st, "Deleted model.");
        studio_rebuild_all(st);
    } else {
        studio_set_status(st, "Built-in local fallback models cannot be deleted.");
    }
}

static void on_model_add_clicked(GtkButton *btn, gpointer ud) {
    (void)btn;
    ModelStudio *st = (ModelStudio *)ud;
    if (!st || st->rt.reg.provider_count == 0u) return;
    /* Pick first non-local provider if available, else local */
    const char *pid = st->rt.reg.providers[0].id;
    for (size_t i = 0u; i < st->rt.reg.provider_count; i++) {
        if (!st->rt.reg.providers[i].builtin) { pid = st->rt.reg.providers[i].id; break; }
    }
    RosieModelSpec m;
    rosie_model_spec_init_defaults(&m);
    snprintf(m.id, sizeof(m.id), "model-%zu", st->rt.reg.model_count + 1u);
    snprintf(m.display_name, sizeof(m.display_name), "New Model %zu", st->rt.reg.model_count + 1u);
    rosie_strlcpy(m.provider_id, pid, sizeof(m.provider_id));
    rosie_strlcpy(m.model_id, "qwen-3-235b-a22b-instruct-2507", sizeof(m.model_id));
    if (rosie_model_registry_upsert_model(&st->rt.reg, &m)) {
        rosie_strlcpy(st->sel_model_id, m.id, sizeof(st->sel_model_id));
        studio_save(st, "Added new model.");
        studio_rebuild_all(st);
    }
}

static void on_model_select_clicked(GtkButton *btn, gpointer ud) {
    ModelStudio *st = (ModelStudio *)ud;
    const char *mid = (const char *)g_object_get_data(G_OBJECT(btn), "model-id");
    if (!st || !mid) return;
    rosie_strlcpy(st->sel_model_id, mid, sizeof(st->sel_model_id));
    studio_rebuild_models(st);
}

static void on_toggle_advanced(GtkToggleButton *tb, gpointer ud) {
    ModelStudio *st = (ModelStudio *)ud;
    if (!st || st->rebuilding) return;
    st->show_advanced = gtk_toggle_button_get_active(tb);
    studio_rebuild_models(st);
}

static void studio_rebuild_models(ModelStudio *st) {
    clear_box(st->models_list);
    clear_box(st->model_detail);
    st->rebuilding = true;

    if (!st->sel_model_id[0] && st->rt.reg.model_count > 0u) {
        rosie_strlcpy(st->sel_model_id, st->rt.reg.models[0].id, sizeof(st->sel_model_id));
    }

    GtkWidget *add_btn = gtk_button_new_with_label("+ Add model");
    gtk_widget_add_css_class(add_btn, "ms-accent-btn");
    g_signal_connect(add_btn, "clicked", G_CALLBACK(on_model_add_clicked), st);
    gtk_box_append(GTK_BOX(st->models_list), add_btn);

    for (size_t i = 0u; i < st->rt.reg.model_count; i++) {
        const RosieModelSpec *m = &st->rt.reg.models[i];
        const RosieProvider *pr = rosie_model_registry_find_provider_c(&st->rt.reg, m->provider_id);
        uint32_t caps = rosie_model_effective_caps(m);
        char sub[128];
        snprintf(sub, sizeof(sub), "%s%s%s",
                 pr ? pr->name : m->provider_id,
                 (caps & ROSIE_MCAP_VISION) ? " · Vision" : "",
                 (caps & ROSIE_MCAP_THINKING) ? " · Thinking" : "");
        GtkWidget *btn = gtk_button_new();
        gtk_widget_add_css_class(btn, "ms-list-item");
        if (rosie_str_ieq(m->id, st->sel_model_id)) gtk_widget_add_css_class(btn, "ms-selected");
        GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_box_append(GTK_BOX(vb), make_row_label(m->display_name, "ms-row-title"));
        gtk_box_append(GTK_BOX(vb), make_row_label(sub, "ms-row-hint"));
        gtk_button_set_child(GTK_BUTTON(btn), vb);
        g_object_set_data_full(G_OBJECT(btn), "model-id", g_strdup(m->id), g_free);
        g_signal_connect(btn, "clicked", G_CALLBACK(on_model_select_clicked), st);
        gtk_box_append(GTK_BOX(st->models_list), btn);
    }

    RosieModelSpec *sel = rosie_model_registry_find_model(&st->rt.reg, st->sel_model_id);
    if (!sel) { st->rebuilding = false; return; }

    /* Header fields: Name, Wire ID, Provider re-bind dropdown */
    ModelHeaderCtx *hc = g_new0(ModelHeaderCtx, 1);
    hc->st = st;
    hc->name_entry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(hc->name_entry), sel->display_name);
    hc->wire_entry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(hc->wire_entry), sel->model_id);

    const char *plabels[ROSIE_MAX_PROVIDERS + 1];
    guint psel = 0u;
    for (size_t i = 0u; i < st->rt.reg.provider_count; i++) {
        plabels[i] = st->rt.reg.providers[i].name;
        rosie_strlcpy(hc->prov_ids[i], st->rt.reg.providers[i].id, sizeof(hc->prov_ids[i]));
        if (rosie_str_ieq(st->rt.reg.providers[i].id, sel->provider_id)) psel = (guint)i;
    }
    plabels[st->rt.reg.provider_count] = NULL;
    hc->prov_count = st->rt.reg.provider_count;
    hc->prov_dd = gtk_drop_down_new_from_strings(plabels);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(hc->prov_dd), psel);
    if (sel->builtin) gtk_widget_set_sensitive(hc->prov_dd, FALSE);

    gtk_box_append(GTK_BOX(st->model_detail), make_field_row("Model name", "Display alias shown in bindings", hc->name_entry));
    gtk_box_append(GTK_BOX(st->model_detail), make_field_row("Provider", "Re-bind this model to any configured provider", hc->prov_dd));
    gtk_box_append(GTK_BOX(st->model_detail), make_field_row("Wire model ID", "API model slug or local GGUF path", hc->wire_entry));

    GtkWidget *act_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *save_b  = gtk_button_new_with_label("Save");
    GtkWidget *probe_b = gtk_button_new_with_label("Test / Probe");
    GtkWidget *adv_b   = gtk_toggle_button_new_with_label("Advanced");
    gtk_widget_add_css_class(save_b, "ms-accent-btn");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(adv_b), st->show_advanced);
    g_signal_connect(save_b,  "clicked", G_CALLBACK(on_model_header_save), hc);
    g_signal_connect(probe_b, "clicked", G_CALLBACK(on_model_probe_clicked), st);
    g_signal_connect(adv_b,   "toggled", G_CALLBACK(on_toggle_advanced), st);
    gtk_box_append(GTK_BOX(act_row), save_b);
    gtk_box_append(GTK_BOX(act_row), probe_b);
    gtk_box_append(GTK_BOX(act_row), adv_b);
    if (!sel->builtin) {
        GtkWidget *del_b = gtk_button_new_with_label("Delete");
        gtk_widget_add_css_class(del_b, "ms-danger-btn");
        g_signal_connect(del_b, "clicked", G_CALLBACK(on_model_delete_clicked), st);
        gtk_box_append(GTK_BOX(act_row), del_b);
    }
    g_object_set_data_full(G_OBJECT(act_row), "hdr-ctx", hc, g_free);
    gtk_box_append(GTK_BOX(st->model_detail), act_row);

    if (sel->probed && sel->last_probe_note[0]) {
        gtk_box_append(GTK_BOX(st->model_detail), make_row_label(sel->last_probe_note, "ms-probe-note"));
    }

    /* Declarative adaptive controls from core (NEVER emits a "Text" capability toggle!) */
    RosieModelControl ctrls[ROSIE_MAX_MODEL_CONTROLS];
    size_t nc = rosie_model_build_controls(&st->rt.reg, sel, st->show_advanced, ctrls, ROSIE_MAX_MODEL_CONTROLS);
    for (size_t i = 0u; i < nc; i++) {
        const RosieModelControl *c = &ctrls[i];
        ModelCtrlCtx *cc = g_new0(ModelCtrlCtx, 1);
        cc->st = st;
        rosie_strlcpy(cc->model_id, sel->id, sizeof(cc->model_id));
        rosie_strlcpy(cc->key, c->key, sizeof(cc->key));
        rosie_strlcpy(cc->options, c->options, sizeof(cc->options));

        GtkWidget *w = NULL;
        if (c->widget == ROSIE_CTRL_TOGGLE) {
            w = gtk_switch_new();
            gtk_switch_set_active(GTK_SWITCH(w), rosie_str_ieq(c->value, "true"));
            g_signal_connect(w, "notify::active", G_CALLBACK(on_ctrl_toggle), cc);
        } else if (c->widget == ROSIE_CTRL_ENUM) {
            gchar **parts = g_strsplit(c->options, "|", -1);
            w = gtk_drop_down_new_from_strings((const char *const *)parts);
            guint idx = 0u;
            for (guint k = 0u; parts && parts[k]; k++) {
                if (rosie_str_ieq(parts[k], c->value)) { idx = k; break; }
            }
            gtk_drop_down_set_selected(GTK_DROP_DOWN(w), idx);
            g_strfreev(parts);
            g_signal_connect(w, "notify::selected", G_CALLBACK(on_ctrl_enum), cc);
        } else {
            w = gtk_entry_new();
            gtk_editable_set_text(GTK_EDITABLE(w), c->value);
            gtk_widget_set_size_request(w, 170, -1);
            g_signal_connect(w, "activate", G_CALLBACK(on_ctrl_entry_activate), cc);
        }
        GtkWidget *row = make_field_row(c->label, c->hint, w);
        g_object_set_data_full(G_OBJECT(row), "ctrl-ctx", cc, g_free);
        gtk_box_append(GTK_BOX(st->model_detail), row);
    }

    st->rebuilding = false;
}

/* =========================================================================
 * 3. Providers Tab (Templates + URL / Token / Privacy + Live `/models` Fetch)
 * ========================================================================= */

typedef struct {
    ModelStudio *st;
    GtkWidget   *name_e;
    GtkWidget   *drv_dd;
    GtkWidget   *url_e;
    GtkWidget   *key_e;
    GtkWidget   *priv_dd;
    GtkWidget   *vault_sw;
} ProvEditCtx;

static void on_prov_save_clicked(GtkButton *btn, gpointer ud) {
    (void)btn;
    ProvEditCtx *pc = (ProvEditCtx *)ud;
    if (!pc || !pc->st) return;
    RosieProvider *cur = rosie_model_registry_find_provider(&pc->st->rt.reg, pc->st->sel_prov_id);
    if (!cur || cur->builtin) return;

    RosieProvider np = *cur;
    const char *nm = gtk_editable_get_text(GTK_EDITABLE(pc->name_e));
    const char *ur = gtk_editable_get_text(GTK_EDITABLE(pc->url_e));
    const char *ky = gtk_editable_get_text(GTK_EDITABLE(pc->key_e));
    if (nm && *nm) rosie_strlcpy(np.name, nm, sizeof(np.name));
    if (ur)        rosie_strlcpy(np.base_url, ur, sizeof(np.base_url));
    if (ky)        rosie_strlcpy(np.api_key, ky, sizeof(np.api_key));

    guint di = gtk_drop_down_get_selected(GTK_DROP_DOWN(pc->drv_dd));
    np.driver = (di == 1u) ? ROSIE_DRV_ANTHROPIC : (di == 2u ? ROSIE_DRV_GEMINI : ROSIE_DRV_OPENAI_COMPAT);
    guint pi = gtk_drop_down_get_selected(GTK_DROP_DOWN(pc->priv_dd));
    np.privacy_zone = (pi == 0u) ? ROSIE_PRIV_LOCAL : (pi == 1u ? ROSIE_PRIV_LAN : ROSIE_PRIV_CLOUD);
    np.allow_vault_to_cloud = gtk_switch_get_active(GTK_SWITCH(pc->vault_sw));

    if (rosie_model_registry_upsert_provider(&pc->st->rt.reg, &np)) {
        studio_save(pc->st, "Saved provider.");
        studio_rebuild_all(pc->st);
    }
}

typedef struct {
    ModelStudio        *st;
    char                prov_id[48];
    RosieModelRegistry  snap_reg;
    RosieModelSpec      found[16];
    size_t              count;
    char                err[128];
} StudioFetchJob;

static gboolean on_fetch_done_main(gpointer ud) {
    StudioFetchJob *job = (StudioFetchJob *)ud;
    ModelStudio *st = job->st;
    if (st && !st->destroyed) {
        st->busy_net = false;
        if (job->count == 0u) {
            studio_set_status(st, job->err[0] ? job->err : "No models returned by provider.");
        } else {
            size_t added = 0u;
            for (size_t i = 0u; i < job->count && added < 8u; i++) {
                if (!rosie_model_registry_find_model(&st->rt.reg, job->found[i].id)) {
                    if (rosie_model_registry_upsert_model(&st->rt.reg, &job->found[i])) added++;
                }
            }
            char msg[128];
            snprintf(msg, sizeof(msg), "Fetched %zu models (%zu imported).", job->count, added);
            studio_save(st, msg);
            studio_rebuild_all(st);
        }
    }
    studio_unref(st);
    g_free(job);
    return G_SOURCE_REMOVE;
}

static gpointer fetch_worker_thread(gpointer ud) {
    StudioFetchJob *job = (StudioFetchJob *)ud;
    RosieInferRouter tmp;
    rosie_infer_router_init(&tmp, NULL, NULL, NULL);
    tmp.reg = job->snap_reg;
    job->count = rosie_infer_list_provider_models(&tmp, job->prov_id, job->found, 16u, job->err, sizeof(job->err));
    rosie_infer_router_clear(&tmp);
    g_idle_add(on_fetch_done_main, job);
    return NULL;
}

static void on_prov_fetch_clicked(GtkButton *btn, gpointer ud) {
    (void)btn;
    ModelStudio *st = (ModelStudio *)ud;
    if (!st || !st->sel_prov_id[0] || st->busy_net) return;
    st->busy_net = true;
    studio_set_status(st, "Fetching models from provider…");
    StudioFetchJob *job = g_new0(StudioFetchJob, 1);
    job->st = studio_ref(st);
    rosie_strlcpy(job->prov_id, st->sel_prov_id, sizeof(job->prov_id));
    job->snap_reg = st->rt.reg;
    GThread *th = g_thread_new("rosie-ms-fetch", fetch_worker_thread, job);
    if (th) g_thread_unref(th);
}

static void on_prov_delete_clicked(GtkButton *btn, gpointer ud) {
    (void)btn;
    ModelStudio *st = (ModelStudio *)ud;
    if (!st || !st->sel_prov_id[0]) return;
    if (rosie_model_registry_delete_provider(&st->rt.reg, st->sel_prov_id)) {
        st->sel_prov_id[0] = '\0';
        studio_save(st, "Deleted provider.");
        studio_rebuild_all(st);
    }
}

static void on_prov_template_clicked(GtkButton *btn, gpointer ud) {
    ModelStudio *st = (ModelStudio *)ud;
    const char *tpl = (const char *)g_object_get_data(G_OBJECT(btn), "tpl-id");
    if (!st || !tpl) return;
    RosieProvider p;
    if (!rosie_provider_template_apply(&p, tpl)) return;
    /* Make ID unique if user adds a second instance of same template */
    if (rosie_model_registry_find_provider(&st->rt.reg, p.id)) {
        snprintf(p.id, sizeof(p.id), "%s-%zu", tpl, st->rt.reg.provider_count + 1u);
    }
    if (rosie_model_registry_upsert_provider(&st->rt.reg, &p)) {
        rosie_strlcpy(st->sel_prov_id, p.id, sizeof(st->sel_prov_id));
        studio_save(st, "Added provider from template.");
        studio_rebuild_all(st);
    }
}

static void on_prov_select_clicked(GtkButton *btn, gpointer ud) {
    ModelStudio *st = (ModelStudio *)ud;
    const char *pid = (const char *)g_object_get_data(G_OBJECT(btn), "prov-id");
    if (!st || !pid) return;
    rosie_strlcpy(st->sel_prov_id, pid, sizeof(st->sel_prov_id));
    studio_rebuild_providers(st);
}

static void studio_rebuild_providers(ModelStudio *st) {
    clear_box(st->provs_list);
    clear_box(st->prov_detail);
    st->rebuilding = true;

    if (!st->sel_prov_id[0] && st->rt.reg.provider_count > 0u) {
        rosie_strlcpy(st->sel_prov_id, st->rt.reg.providers[0].id, sizeof(st->sel_prov_id));
    }

    static const char *k_tpls[][2] = {
        { "cerebras", "+ Cerebras" }, { "groq", "+ Groq" }, { "xai", "+ xAI" },
        { "openrouter", "+ OpenRouter" }, { "openai", "+ OpenAI" },
        { "anthropic", "+ Anthropic" }, { "gemini", "+ Gemini" },
        { "ollama", "+ Ollama" }, { "custom", "+ Custom" }
    };
    GtkWidget *tpl_flow = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(tpl_flow), GTK_SELECTION_NONE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(tpl_flow), 3);
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_tpls); i++) {
        GtkWidget *tb = gtk_button_new_with_label(k_tpls[i][1]);
        gtk_widget_add_css_class(tb, "ms-chip-btn");
        g_object_set_data(G_OBJECT(tb), "tpl-id", (gpointer)k_tpls[i][0]);
        g_signal_connect(tb, "clicked", G_CALLBACK(on_prov_template_clicked), st);
        gtk_flow_box_append(GTK_FLOW_BOX(tpl_flow), tb);
    }
    gtk_box_append(GTK_BOX(st->provs_list), tpl_flow);

    for (size_t i = 0u; i < st->rt.reg.provider_count; i++) {
        const RosieProvider *p = &st->rt.reg.providers[i];
        GtkWidget *btn = gtk_button_new();
        gtk_widget_add_css_class(btn, "ms-list-item");
        if (rosie_str_ieq(p->id, st->sel_prov_id)) gtk_widget_add_css_class(btn, "ms-selected");
        GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_box_append(GTK_BOX(vb), make_row_label(p->name, "ms-row-title"));
        char sub[128];
        snprintf(sub, sizeof(sub), "%s · %s", rosie_provider_driver_name(p->driver), rosie_privacy_zone_name(p->privacy_zone));
        gtk_box_append(GTK_BOX(vb), make_row_label(sub, "ms-row-hint"));
        gtk_button_set_child(GTK_BUTTON(btn), vb);
        g_object_set_data_full(G_OBJECT(btn), "prov-id", g_strdup(p->id), g_free);
        g_signal_connect(btn, "clicked", G_CALLBACK(on_prov_select_clicked), st);
        gtk_box_append(GTK_BOX(st->provs_list), btn);
    }

    const RosieProvider *sel = rosie_model_registry_find_provider_c(&st->rt.reg, st->sel_prov_id);
    if (!sel) { st->rebuilding = false; return; }

    if (sel->builtin) {
        gtk_box_append(GTK_BOX(st->prov_detail),
                       make_row_label("Local (llama.cpp) is Rosie's built-in on-device engine. It stays available offline and during Incognito / Auto-Hush.", "ms-row-hint"));
        st->rebuilding = false;
        return;
    }

    ProvEditCtx *pc = g_new0(ProvEditCtx, 1);
    pc->st = st;
    pc->name_e = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(pc->name_e), sel->name);

    static const char *const k_drvs[] = { "OpenAI-compatible", "Anthropic", "Google Gemini", NULL };
    pc->drv_dd = gtk_drop_down_new_from_strings(k_drvs);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(pc->drv_dd),
                               sel->driver == ROSIE_DRV_ANTHROPIC ? 1u : (sel->driver == ROSIE_DRV_GEMINI ? 2u : 0u));

    pc->url_e = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(pc->url_e), sel->base_url);

    pc->key_e = gtk_entry_new();
    char masked[64] = "";
    rosie_provider_mask_api_key(sel->api_key, masked, sizeof(masked));
    gtk_editable_set_text(GTK_EDITABLE(pc->key_e), masked);

    static const char *const k_privs[] = { "Local", "LAN", "Cloud", NULL };
    pc->priv_dd = gtk_drop_down_new_from_strings(k_privs);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(pc->priv_dd), (guint)sel->privacy_zone);

    pc->vault_sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(pc->vault_sw), sel->allow_vault_to_cloud);

    gtk_box_append(GTK_BOX(st->prov_detail), make_field_row("Name", "Friendly provider label", pc->name_e));
    gtk_box_append(GTK_BOX(st->prov_detail), make_field_row("Protocol", "Wire format adapter", pc->drv_dd));
    gtk_box_append(GTK_BOX(st->prov_detail), make_field_row("Base URL", "API root endpoint", pc->url_e));
    gtk_box_append(GTK_BOX(st->prov_detail), make_field_row("API Token", "Paste token or env:VAR_NAME", pc->key_e));
    gtk_box_append(GTK_BOX(st->prov_detail), make_field_row("Privacy zone", "Cloud providers are blocked in Incognito", pc->priv_dd));
    gtk_box_append(GTK_BOX(st->prov_detail), make_field_row("Allow vault context", "Permit personal Drop-Vault notes to reach this provider", pc->vault_sw));

    GtkWidget *act = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *sv = gtk_button_new_with_label("Save");
    GtkWidget *ft = gtk_button_new_with_label("Fetch models");
    GtkWidget *dl = gtk_button_new_with_label("Delete");
    gtk_widget_add_css_class(sv, "ms-accent-btn");
    gtk_widget_add_css_class(dl, "ms-danger-btn");
    g_signal_connect(sv, "clicked", G_CALLBACK(on_prov_save_clicked), pc);
    g_signal_connect(ft, "clicked", G_CALLBACK(on_prov_fetch_clicked), st);
    g_signal_connect(dl, "clicked", G_CALLBACK(on_prov_delete_clicked), st);
    gtk_box_append(GTK_BOX(act), sv);
    gtk_box_append(GTK_BOX(act), ft);
    gtk_box_append(GTK_BOX(act), dl);
    g_object_set_data_full(G_OBJECT(act), "prov-ctx", pc, g_free);
    gtk_box_append(GTK_BOX(st->prov_detail), act);

    st->rebuilding = false;
}

static void studio_rebuild_all(ModelStudio *st) {
    studio_rebuild_bindings(st);
    studio_rebuild_models(st);
    studio_rebuild_providers(st);
}

static void on_tab_clicked(GtkButton *btn, gpointer ud) {
    ModelStudio *st = (ModelStudio *)ud;
    const char *name = (const char *)g_object_get_data(G_OBJECT(btn), "tab-name");
    if (!st || !name) return;
    gtk_stack_set_visible_child_name(GTK_STACK(st->stack), name);
    for (int i = 0; i < 3; i++) {
        if (st->tab_btns[i] == GTK_WIDGET(btn)) gtk_widget_add_css_class(st->tab_btns[i], "ms-tab-active");
        else gtk_widget_remove_css_class(st->tab_btns[i], "ms-tab-active");
    }
}

static gboolean on_studio_key(GtkEventControllerKey *ctrl, guint keyval, guint keycode,
                              GdkModifierType state, gpointer ud) {
    (void)ctrl; (void)keycode; (void)state;
    ModelStudio *st = (ModelStudio *)ud;
    if (keyval == GDK_KEY_Escape && st && st->win) {
        gtk_window_destroy(st->win);
        return TRUE;
    }
    return FALSE;
}

static void on_studio_destroy(GtkWidget *w, gpointer ud) {
    (void)w;
    ModelStudio *st = (ModelStudio *)ud;
    if (!st) return;
    st->destroyed = true;
    st->win = NULL;
    RosieModelStudioCloseCb cb = st->on_close;
    void *cud = st->on_close_ud;
    st->on_close = NULL;
    studio_unref(st);
    if (cb) cb(cud);
}

void rosie_model_studio_open(GtkApplication *app, const VoxConfig *cfg,
                             RosieModelStudioCloseCb on_close, void *on_close_ud) {
    static bool css_loaded = false;
    if (!css_loaded) {
        css_loaded = true;
        GtkCssProvider *css = gtk_css_provider_new();
        gtk_css_provider_load_from_string(css,
            "window.ms-win { background: #0C0E14; color: #F2F5FA; }"
            ".ms-header { padding: 14px 20px 10px 20px; border-bottom: 1px solid rgba(255,255,255,0.08); }"
            ".ms-tab { background: transparent; border: none; color: rgba(242,245,250,0.62); padding: 6px 14px; font-weight: 500; }"
            ".ms-tab-active { color: #F2F5FA; border-bottom: 2px solid #E3576E; border-radius: 0; }"
            ".ms-row { padding: 10px 4px; border-bottom: 1px solid rgba(255,255,255,0.06); }"
            ".ms-row-title { font-size: 13px; font-weight: 500; color: #F2F5FA; }"
            ".ms-row-hint { font-size: 11px; color: rgba(242,245,250,0.56); }"
            ".ms-list-item { background: transparent; border: none; padding: 8px 10px; border-radius: 8px; }"
            ".ms-selected { background: rgba(227,87,110,0.16); }"
            ".ms-accent-btn { background: #E3576E; color: #FFFFFF; border: none; border-radius: 8px; padding: 6px 14px; }"
            ".ms-danger-btn { background: rgba(227,87,110,0.18); color: #FF8A9E; border: none; border-radius: 8px; padding: 6px 14px; }"
            ".ms-chip-btn { background: rgba(255,255,255,0.06); color: #F2F5FA; border: none; border-radius: 8px; padding: 5px 8px; font-size: 11px; }"
            ".ms-probe-note { font-size: 12px; color: #8AE8B6; padding: 4px 2px; }"
            ".ms-status { font-size: 12px; color: rgba(242,245,250,0.66); padding: 8px 20px; border-top: 1px solid rgba(255,255,255,0.08); }"
        );
        gtk_style_context_add_provider_for_display(
            gdk_display_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(css);
    }

    ModelStudio *st = g_new0(ModelStudio, 1);
    st->ref_cnt     = 1;
    st->on_close    = on_close;
    st->on_close_ud = on_close_ud;
    if (cfg) vox_config_clone(&st->cfg, cfg);
    rosie_infer_router_init(&st->rt, NULL, NULL, NULL);
    (void)rosie_model_registry_load(&st->rt.reg, NULL);
    rosie_model_registry_sync_from_config(&st->rt.reg, cfg ? &st->cfg : NULL);
    if (!rosie_fs_exists(st->rt.reg.file_path)) {
        (void)rosie_model_registry_save(&st->rt.reg, NULL);
    }

    GtkWidget *win = app ? gtk_application_window_new(app) : gtk_window_new();
    st->win = GTK_WINDOW(win);
    gtk_window_set_title(st->win, "Rosie Models");
    gtk_window_set_default_size(st->win, 820, 560);
    gtk_widget_add_css_class(win, "ms-win");

    GtkEventController *kc = gtk_event_controller_key_new();
    g_signal_connect(kc, "key-pressed", G_CALLBACK(on_studio_key), st);
    gtk_widget_add_controller(win, kc);
    g_signal_connect(win, "destroy", G_CALLBACK(on_studio_destroy), st);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_window_set_child(st->win, root);

    /* Top borderless tab strip */
    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(hdr, "ms-header");
    static const char *k_tabs[3][2] = {
        { "bindings", "Bindings" }, { "models", "Models" }, { "providers", "Providers" }
    };
    for (int i = 0; i < 3; i++) {
        GtkWidget *tb = gtk_button_new_with_label(k_tabs[i][1]);
        gtk_widget_add_css_class(tb, "ms-tab");
        if (i == 0) gtk_widget_add_css_class(tb, "ms-tab-active");
        g_object_set_data(G_OBJECT(tb), "tab-name", (gpointer)k_tabs[i][0]);
        g_signal_connect(tb, "clicked", G_CALLBACK(on_tab_clicked), st);
        st->tab_btns[i] = tb;
        gtk_box_append(GTK_BOX(hdr), tb);
    }
    gtk_box_append(GTK_BOX(root), hdr);

    st->stack = gtk_stack_new();
    gtk_widget_set_vexpand(st->stack, TRUE);
    gtk_box_append(GTK_BOX(root), st->stack);

    /* Page 1: Bindings */
    GtkWidget *bscroll = gtk_scrolled_window_new();
    st->bind_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_margin_start(st->bind_box, 20);
    gtk_widget_set_margin_end(st->bind_box, 20);
    gtk_widget_set_margin_top(st->bind_box, 10);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(bscroll), st->bind_box);
    gtk_stack_add_named(GTK_STACK(st->stack), bscroll, "bindings");

    /* Page 2: Models (split list + adaptive detail) */
    GtkWidget *mpane = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    gtk_widget_set_margin_start(mpane, 16);
    gtk_widget_set_margin_end(mpane, 16);
    gtk_widget_set_margin_top(mpane, 12);
    GtkWidget *ml_scr = gtk_scrolled_window_new();
    gtk_widget_set_size_request(ml_scr, 230, -1);
    st->models_list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(ml_scr), st->models_list);
    GtkWidget *md_scr = gtk_scrolled_window_new();
    gtk_widget_set_hexpand(md_scr, TRUE);
    st->model_detail = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(md_scr), st->model_detail);
    gtk_box_append(GTK_BOX(mpane), ml_scr);
    gtk_box_append(GTK_BOX(mpane), md_scr);
    gtk_stack_add_named(GTK_STACK(st->stack), mpane, "models");

    /* Page 3: Providers (split list + detail) */
    GtkWidget *ppane = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    gtk_widget_set_margin_start(ppane, 16);
    gtk_widget_set_margin_end(ppane, 16);
    gtk_widget_set_margin_top(ppane, 12);
    GtkWidget *pl_scr = gtk_scrolled_window_new();
    gtk_widget_set_size_request(pl_scr, 260, -1);
    st->provs_list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(pl_scr), st->provs_list);
    GtkWidget *pd_scr = gtk_scrolled_window_new();
    gtk_widget_set_hexpand(pd_scr, TRUE);
    st->prov_detail = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(pd_scr), st->prov_detail);
    gtk_box_append(GTK_BOX(ppane), pl_scr);
    gtk_box_append(GTK_BOX(ppane), pd_scr);
    gtk_stack_add_named(GTK_STACK(st->stack), ppane, "providers");

    st->status_lbl = make_row_label("Changes hot-reload immediately into Rosie daemon.", "ms-status");
    gtk_box_append(GTK_BOX(root), st->status_lbl);

    studio_rebuild_all(st);
    gtk_window_present(st->win);
}
