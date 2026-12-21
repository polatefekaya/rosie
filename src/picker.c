/* Native GTK4 + gtk4-layer-shell frosted-obsidian History Picker UI for voxglow. */
#include "picker.h"

#include "render.h"
#include "theme.h"

#include <cairo.h>
#include <glib.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define PICKER_CANVAS_W 780
#define PICKER_CANVAS_H 560
#define PICKER_CARD_W   580
#define PICKER_CARD_H   420

typedef struct {
    const VoxConfig *cfg;
    const GPtrArray *entries; /* borrowed GPtrArray of VoxHistoryEntry* (newest-first) */
    VoxTheme         theme;

    GtkApplication  *app;
    GtkWidget       *win;
    GtkWidget       *glow_area;
    GtkWidget       *card;
    GtkWidget       *search_entry;
    GtkWidget       *list_box;
    GtkWidget       *count_label;
    GtkCssProvider  *css_provider;

    char            *selected_text;
    bool             copy_only;
} PickerApp;

static char *format_entry_time(int64_t ts) {
    if (ts <= 0) return g_strdup("--:--");
    g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local(ts);
    if (!dt) return g_strdup("--:--");
    return g_date_time_format(dt, "%H:%M");
}

/* Collapse newlines for crisp two-line list previews while keeping original text intact. */
static char *make_preview_snippet(const char *text, size_t max_chars) {
    g_autoptr(GString) out = g_string_new(NULL);
    size_t nchars = 0;
    bool prev_sp = false;
    for (const char *p = text; p && *p; p = g_utf8_next_char(p)) {
        gunichar ch = g_utf8_get_char(p);
        if (ch == '\n' || ch == '\r' || ch == '\t' || ch == ' ') {
            if (!prev_sp && out->len > 0) {
                g_string_append_c(out, ' ');
                nchars++;
            }
            prev_sp = true;
        } else {
            g_string_append_unichar(out, ch);
            nchars++;
            prev_sp = false;
        }
        if (nchars >= max_chars) {
            g_string_append(out, "…");
            break;
        }
    }
    return g_string_free(g_steal_pointer(&out), FALSE);
}

/* Case-insensitive multi-word substring matcher (every space-separated token must match). */
static bool entry_matches_query(const VoxHistoryEntry *e, const char *query) {
    if (!query || !*query) return true;
    g_autofree char *qlow = g_utf8_strdown(query, -1);
    g_autofree char *tlow = g_utf8_strdown(e->text ? e->text : "", -1);
    g_autofree char *plow = g_utf8_strdown(e->profile ? e->profile : "", -1);

    g_auto(GStrv) words = g_strsplit_set(qlow, " \t", -1);
    for (size_t i = 0; words && words[i]; i++) {
        if (!*words[i]) continue;
        if (!strstr(tlow, words[i]) && !strstr(plow, words[i])) {
            return false;
        }
    }
    return true;
}

static void picker_confirm_row(PickerApp *p, GtkListBoxRow *row, bool copy_only) {
    if (!row) return;
    gpointer idx_ptr = g_object_get_data(G_OBJECT(row), "entry-idx");
    guint idx = GPOINTER_TO_UINT(idx_ptr);
    if (idx >= p->entries->len) return;

    const VoxHistoryEntry *e = (const VoxHistoryEntry *)g_ptr_array_index(p->entries, idx);
    g_free(p->selected_text);
    p->selected_text = g_strdup(e->text);
    p->copy_only     = copy_only;
    g_application_quit(G_APPLICATION(p->app));
}

static void picker_rebuild_list(PickerApp *p, const char *query) {
    GtkWidget *child = gtk_widget_get_first_child(p->list_box);
    while (child) {
        GtkWidget *next = gtk_widget_get_next_sibling(child);
        gtk_list_box_remove(GTK_LIST_BOX(p->list_box), child);
        child = next;
    }

    guint shown = 0;
    GtkListBoxRow *first_row = NULL;

    for (guint i = 0; i < p->entries->len; i++) {
        const VoxHistoryEntry *e = (const VoxHistoryEntry *)g_ptr_array_index(p->entries, i);
        if (!entry_matches_query(e, query)) continue;

        GtkWidget *row = gtk_list_box_row_new();
        gtk_widget_add_css_class(row, "picker-row");
        g_object_set_data(G_OBJECT(row), "entry-idx", GUINT_TO_POINTER(i));

        GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        gtk_widget_set_margin_top(vbox, 8);
        gtk_widget_set_margin_bottom(vbox, 8);
        gtk_widget_set_margin_start(vbox, 12);
        gtk_widget_set_margin_end(vbox, 12);

        GtkWidget *meta = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        g_autofree char *hm = format_entry_time(e->ts);
        GtkWidget *time_lbl = gtk_label_new(hm);
        gtk_widget_add_css_class(time_lbl, "picker-time");
        gtk_widget_set_halign(time_lbl, GTK_ALIGN_START);

        GtkWidget *prof_lbl = gtk_label_new(e->profile ? e->profile : "prose");
        gtk_widget_add_css_class(prof_lbl, "picker-badge");
        if (g_strcmp0(e->profile, "edit") == 0) {
            gtk_widget_add_css_class(prof_lbl, "edit");
        }
        gtk_widget_set_halign(prof_lbl, GTK_ALIGN_START);

        gtk_box_append(GTK_BOX(meta), time_lbl);
        gtk_box_append(GTK_BOX(meta), prof_lbl);

        g_autofree char *snip = make_preview_snippet(e->text, 160);
        GtkWidget *text_lbl = gtk_label_new(snip);
        gtk_widget_add_css_class(text_lbl, "picker-text");
        gtk_label_set_xalign(GTK_LABEL(text_lbl), 0.0f);
        gtk_label_set_wrap(GTK_LABEL(text_lbl), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(text_lbl), PANGO_WRAP_WORD_CHAR);
        gtk_label_set_lines(GTK_LABEL(text_lbl), 2);
        gtk_label_set_ellipsize(GTK_LABEL(text_lbl), PANGO_ELLIPSIZE_END);

        gtk_box_append(GTK_BOX(vbox), meta);
        gtk_box_append(GTK_BOX(vbox), text_lbl);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), vbox);
        gtk_list_box_append(GTK_LIST_BOX(p->list_box), row);

        if (!first_row) first_row = GTK_LIST_BOX_ROW(row);
        shown++;
    }

    if (first_row) {
        gtk_list_box_select_row(GTK_LIST_BOX(p->list_box), first_row);
    }

    char cbuf[48];
    snprintf(cbuf, sizeof(cbuf), "%u / %u", shown, p->entries->len);
    gtk_label_set_text(GTK_LABEL(p->count_label), cbuf);
}

static void on_search_changed(GtkEditable *editable, gpointer userdata) {
    PickerApp *p = (PickerApp *)userdata;
    picker_rebuild_list(p, gtk_editable_get_text(editable));
}

static void on_row_activated(GtkListBox *box, GtkListBoxRow *row, gpointer userdata) {
    (void)box;
    PickerApp *p = (PickerApp *)userdata;
    picker_confirm_row(p, row, false);
}

static void move_selection(PickerApp *p, int delta) {
    GtkListBoxRow *cur = gtk_list_box_get_selected_row(GTK_LIST_BOX(p->list_box));
    if (!cur) return;
    int idx = gtk_list_box_row_get_index(cur);
    int next_idx = idx + delta;
    if (next_idx < 0) next_idx = 0;
    GtkListBoxRow *next = gtk_list_box_get_row_at_index(GTK_LIST_BOX(p->list_box), next_idx);
    if (next) {
        gtk_list_box_select_row(GTK_LIST_BOX(p->list_box), next);
        gtk_widget_grab_focus(GTK_WIDGET(p->search_entry));
    }
}

static gboolean on_key_pressed(
    GtkEventControllerKey *ctrl,
    guint                  keyval,
    guint                  keycode,
    GdkModifierType        state,
    gpointer               userdata
) {
    (void)ctrl;
    (void)keycode;
    PickerApp *p = (PickerApp *)userdata;

    bool ctrl_held  = (state & GDK_CONTROL_MASK) != 0;
    bool shift_held = (state & GDK_SHIFT_MASK)   != 0;

    if (keyval == GDK_KEY_Escape) {
        g_application_quit(G_APPLICATION(p->app));
        return TRUE;
    }
    if (keyval == GDK_KEY_Down || (ctrl_held && (keyval == GDK_KEY_n || keyval == GDK_KEY_j))) {
        move_selection(p, +1);
        return TRUE;
    }
    if (keyval == GDK_KEY_Up || (ctrl_held && (keyval == GDK_KEY_p || keyval == GDK_KEY_k))) {
        move_selection(p, -1);
        return TRUE;
    }
    if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
        GtkListBoxRow *cur = gtk_list_box_get_selected_row(GTK_LIST_BOX(p->list_box));
        picker_confirm_row(p, cur, shift_held);
        return TRUE;
    }
    if (ctrl_held && keyval == GDK_KEY_c) {
        GtkListBoxRow *cur = gtk_list_box_get_selected_row(GTK_LIST_BOX(p->list_box));
        picker_confirm_row(p, cur, true);
        return TRUE;
    }
    return FALSE;
}

/* Paint the signature dark contrast scrim + soft 3-color ambient glow behind the glass card. */
static void on_draw_picker_glow(GtkDrawingArea *area, cairo_t *cr, int w, int h_px, gpointer userdata) {
    (void)area;
    PickerApp *p = (PickerApp *)userdata;

    VoxConfig centered_cfg = *p->cfg;
    centered_cfg.position = VOX_POS_CENTER;
    VoxGlowFrame frame = {
        .width          = (double)w,
        .height         = (double)h_px,
        .pill_w         = (double)PICKER_CARD_W * 0.72,
        .pill_h         = (double)PICKER_CARD_H * 0.34,
        .pill_cx        = (double)w * 0.5,
        .pill_cy        = (double)h_px * 0.5,
        .anim_time      = 0.6,
        .voice_level    = 0.35,
        .enter_progress = 1.0,
        .edit_mode      = false,
        .mode           = VOX_MODE_RECORDING,
    };
    vox_render_ambient_glow(cr, &frame, &centered_cfg, &p->theme);
}

static char *build_picker_css(const VoxTheme *t) {
    const char *sans = "\"Adwaita Sans\", \"Fira Sans\", \"Noto Sans\", sans-serif";
    int bg_r = (int)(t->surface_container_high.r * 255.0 * 0.26 + 5.0);
    int bg_g = (int)(t->surface_container_high.g * 255.0 * 0.26 + 6.0);
    int bg_b = (int)(t->surface_container_high.b * 255.0 * 0.26 + 9.0);

    return g_strdup_printf(
        "window { background-color: transparent; }\n"
        ".picker-card {\n"
        "  background-color: rgba(%d, %d, %d, 0.88);\n"
        "  background-image: linear-gradient(180deg, rgba(255,255,255,0.055) 0%%, rgba(255,255,255,0.01) 36%%, rgba(0,0,0,0.18) 100%%);\n"
        "  border: none;\n"
        "  border-radius: 26px;\n"
        "  padding: 16px 16px 12px 16px;\n"
        "  box-shadow: 0 18px 48px rgba(0, 0, 0, 0.56);\n"
        "}\n"
        ".picker-search {\n"
        "  background-color: rgba(255, 255, 255, 0.06);\n"
        "  color: %s;\n"
        "  caret-color: %s;\n"
        "  border: none;\n"
        "  outline: none;\n"
        "  box-shadow: none;\n"
        "  border-radius: 14px;\n"
        "  padding: 10px 14px;\n"
        "  font-family: %s;\n"
        "  font-size: 14.5px;\n"
        "  font-weight: 500;\n"
        "}\n"
        ".picker-search:focus { background-color: rgba(255, 255, 255, 0.09); }\n"
        ".picker-count {\n"
        "  color: %s;\n"
        "  font-family: %s;\n"
        "  font-size: 11.5px;\n"
        "  font-weight: 500;\n"
        "  opacity: 0.72;\n"
        "}\n"
        ".picker-list, listview { background: transparent; }\n"
        ".picker-row {\n"
        "  background: transparent;\n"
        "  border: none;\n"
        "  border-radius: 14px;\n"
        "  margin: 2px 0;\n"
        "  transition: background-color 120ms ease;\n"
        "}\n"
        ".picker-row:hover { background-color: rgba(255, 255, 255, 0.055); }\n"
        ".picker-row:selected {\n"
        "  background-color: rgba(130, 213, 202, 0.16);\n"
        "}\n"
        ".picker-time {\n"
        "  color: %s;\n"
        "  font-family: %s;\n"
        "  font-size: 11.5px;\n"
        "  font-weight: 500;\n"
        "  font-feature-settings: \"tnum\";\n"
        "  opacity: 0.65;\n"
        "}\n"
        ".picker-badge {\n"
        "  color: %s;\n"
        "  background-color: rgba(255, 255, 255, 0.08);\n"
        "  border-radius: 999px;\n"
        "  padding: 1px 8px;\n"
        "  font-family: %s;\n"
        "  font-size: 10.5px;\n"
        "  font-weight: 600;\n"
        "}\n"
        ".picker-badge.edit {\n"
        "  color: #ffd685;\n"
        "  background-color: rgba(255, 190, 70, 0.16);\n"
        "}\n"
        ".picker-text {\n"
        "  color: %s;\n"
        "  font-family: %s;\n"
        "  font-size: 13.5px;\n"
        "  font-weight: 400;\n"
        "}\n"
        ".picker-hint {\n"
        "  color: %s;\n"
        "  font-family: %s;\n"
        "  font-size: 11px;\n"
        "  font-weight: 500;\n"
        "  opacity: 0.55;\n"
        "  margin-top: 8px;\n"
        "}\n",
        bg_r, bg_g, bg_b,
        t->hex_on_surface, t->hex_primary, sans,
        t->hex_on_surface_variant, sans,
        t->hex_on_surface_variant, sans,
        t->hex_primary, sans,
        t->hex_on_surface, sans,
        t->hex_on_surface_variant, sans
    );
}

static void on_picker_activate(GtkApplication *app, gpointer userdata) {
    PickerApp *p = (PickerApp *)userdata;

    p->css_provider = gtk_css_provider_new();
    g_autofree char *css = build_picker_css(&p->theme);
    gtk_css_provider_load_from_string(p->css_provider, css);
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(),
        GTK_STYLE_PROVIDER(p->css_provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );

    p->win = gtk_application_window_new(app);
    gtk_window_set_decorated(GTK_WINDOW(p->win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(p->win), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(p->win), PICKER_CANVAS_W, PICKER_CANVAS_H);

    /* Use the same voxtype-hud layer namespace so compositor frosted-glass blur works out of the box! */
    gtk_layer_init_for_window(GTK_WINDOW(p->win));
    gtk_layer_set_namespace(GTK_WINDOW(p->win), "voxtype-hud");
    gtk_layer_set_layer(GTK_WINDOW(p->win), GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_keyboard_mode(GTK_WINDOW(p->win), GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
    gtk_layer_set_exclusive_zone(GTK_WINDOW(p->win), -1);

    GtkEventController *key_ctrl = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key_ctrl, GTK_PHASE_CAPTURE);
    g_signal_connect(key_ctrl, "key-pressed", G_CALLBACK(on_key_pressed), p);
    gtk_widget_add_controller(p->win, key_ctrl);

    GtkWidget *overlay = gtk_overlay_new();
    gtk_widget_set_size_request(overlay, PICKER_CANVAS_W, PICKER_CANVAS_H);

    p->glow_area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(p->glow_area), PICKER_CANVAS_W);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(p->glow_area), PICKER_CANVAS_H);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(p->glow_area), on_draw_picker_glow, p, NULL);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), p->glow_area);

    p->card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_add_css_class(p->card, "picker-card");
    gtk_widget_set_halign(p->card, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(p->card, GTK_ALIGN_CENTER);
    gtk_widget_set_size_request(p->card, PICKER_CARD_W, PICKER_CARD_H);

    /* Top search row */
    GtkWidget *search_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    p->search_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(p->search_entry), "Search dictations…");
    gtk_widget_add_css_class(p->search_entry, "picker-search");
    gtk_widget_set_hexpand(p->search_entry, TRUE);
    g_signal_connect(p->search_entry, "changed", G_CALLBACK(on_search_changed), p);

    p->count_label = gtk_label_new("");
    gtk_widget_add_css_class(p->count_label, "picker-count");
    gtk_widget_set_valign(p->count_label, GTK_ALIGN_CENTER);

    gtk_box_append(GTK_BOX(search_row), p->search_entry);
    gtk_box_append(GTK_BOX(search_row), p->count_label);

    /* Scrollable list */
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);

    p->list_box = gtk_list_box_new();
    gtk_widget_add_css_class(p->list_box, "picker-list");
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(p->list_box), GTK_SELECTION_SINGLE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(p->list_box), TRUE);
    g_signal_connect(p->list_box, "row-activated", G_CALLBACK(on_row_activated), p);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), p->list_box);

    /* Quiet keyboard legend at bottom */
    GtkWidget *hint = gtk_label_new("Enter paste   ·   Shift+Enter copy   ·   ↑↓ navigate   ·   Esc close");
    gtk_widget_add_css_class(hint, "picker-hint");
    gtk_widget_set_halign(hint, GTK_ALIGN_CENTER);

    gtk_box_append(GTK_BOX(p->card), search_row);
    gtk_box_append(GTK_BOX(p->card), scroll);
    gtk_box_append(GTK_BOX(p->card), hint);

    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), p->card);
    gtk_window_set_child(GTK_WINDOW(p->win), overlay);

    picker_rebuild_list(p, "");
    gtk_window_present(GTK_WINDOW(p->win));
    gtk_widget_grab_focus(p->search_entry);
}

char *vox_picker_select(
    const VoxConfig *cfg,
    const GPtrArray *entries,
    bool            *copy_only_out
) {
    if (!cfg || !entries || entries->len == 0) return NULL;

    PickerApp p = {
        .cfg     = cfg,
        .entries = entries,
    };
    g_autofree char *colors_path = vox_theme_colors_path();
    vox_theme_load(&p.theme, colors_path);

    p.app = gtk_application_new("io.github.voxglow.Picker", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(p.app, "activate", G_CALLBACK(on_picker_activate), &p);
    g_application_run(G_APPLICATION(p.app), 0, NULL);

    g_clear_object(&p.css_provider);
    g_object_unref(p.app);

    if (copy_only_out) *copy_only_out = p.copy_only;
    return p.selected_text;
}
