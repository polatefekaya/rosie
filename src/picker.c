/* Native GTK4 + gtk4-layer-shell frosted-obsidian History Picker UI for voxglow.
 *
 * Designed as a seamless extension of the voice pill:
 *  - Anchors to the EXACT same screen position as the HUD (`cfg->position`), rising smoothly
 *    out of the bezel-welded 3-color ambient glow + dark contrast scrim at 144 Hz VSync.
 *  - Ultra-minimal borderless smoked-obsidian glass card: clean borderless search at top,
 *    crisp single-line dictations with quiet right-aligned timestamps, zero chrome/footer clutter.
 */
#include "picker.h"

#include "physics.h"
#include "render.h"
#include "theme.h"

#include <cairo.h>
#include <glib.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define PICKER_SURF_W 1160
#define PICKER_SURF_H 440
#define PICKER_CARD_W 476
#define PICKER_CARD_H 310

typedef struct {
    const VoxConfig *cfg;
    const GPtrArray *entries; /* borrowed GPtrArray of VoxHistoryEntry* (newest-first) */
    VoxTheme         theme;

    GtkApplication  *app;
    GtkWidget       *win;
    GtkWidget       *overlay;
    GtkWidget       *glow_area;
    GtkWidget       *wrapper;
    GtkWidget       *card;
    GtkWidget       *search_entry;
    GtkWidget       *list_box;
    GtkWidget       *count_label;
    GtkCssProvider  *css_provider;

    guint            tick_id;
    gint64           last_frame_us;
    double           anim_time;
    VoxSpring        enter_spring;
    int              last_edge_margin;

    char            *selected_text;
    bool             copy_only;
} PickerApp;

static char *format_entry_time(int64_t ts) {
    if (ts <= 0) return g_strdup("");
    g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local(ts);
    if (!dt) return g_strdup("");
    return g_date_time_format(dt, "%H:%M");
}

static char *make_single_line(const char *text, size_t max_chars) {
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

static bool entry_matches_query(const VoxHistoryEntry *e, const char *query) {
    if (!query || !*query) return true;
    g_autofree char *qlow = g_utf8_strdown(query, -1);
    g_autofree char *tlow = g_utf8_strdown(e->text ? e->text : "", -1);
    g_autofree char *plow = g_utf8_strdown(e->profile ? e->profile : "", -1);

    g_auto(GStrv) words = g_strsplit_set(qlow, " \t", -1);
    for (size_t i = 0; words && words[i]; i++) {
        if (!*words[i]) continue;
        if (!strstr(tlow, words[i]) && !strstr(plow, words[i])) return false;
    }
    return true;
}

static void picker_apply_edge_margin(PickerApp *p, int margin_px) {
    if (margin_px == p->last_edge_margin) return;
    p->last_edge_margin = margin_px;
    VoxPosition pos = p->cfg->position;
    if (pos == VOX_POS_BOTTOM_CENTER || pos == VOX_POS_BOTTOM_LEFT || pos == VOX_POS_BOTTOM_RIGHT) {
        gtk_widget_set_margin_bottom(p->wrapper, margin_px);
    } else if (pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT) {
        gtk_widget_set_margin_top(p->wrapper, margin_px);
    }
}

static void picker_apply_position(PickerApp *p) {
    GtkWindow *win = GTK_WINDOW(p->win);
    VoxPosition pos = p->cfg->position;
    int sm = p->cfg->side_margin_px;

    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP,    FALSE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, FALSE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,   FALSE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT,  FALSE);

    gtk_widget_set_size_request(p->overlay, PICKER_SURF_W, PICKER_SURF_H);
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(p->glow_area), PICKER_SURF_W);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(p->glow_area), PICKER_SURF_H);
    gtk_window_set_default_size(win, PICKER_SURF_W, PICKER_SURF_H);

    if (pos == VOX_POS_BOTTOM_CENTER || pos == VOX_POS_BOTTOM_LEFT || pos == VOX_POS_BOTTOM_RIGHT) {
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
        if (pos == VOX_POS_BOTTOM_LEFT)  gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,  TRUE);
        if (pos == VOX_POS_BOTTOM_RIGHT) gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_widget_set_valign(p->wrapper, GTK_ALIGN_END);
        if (pos == VOX_POS_BOTTOM_LEFT) {
            gtk_widget_set_halign(p->wrapper, GTK_ALIGN_START);
            gtk_widget_set_margin_start(p->wrapper, sm);
        } else if (pos == VOX_POS_BOTTOM_RIGHT) {
            gtk_widget_set_halign(p->wrapper, GTK_ALIGN_END);
            gtk_widget_set_margin_end(p->wrapper, sm);
        } else {
            gtk_widget_set_halign(p->wrapper, GTK_ALIGN_CENTER);
        }
    } else if (pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT) {
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
        if (pos == VOX_POS_TOP_LEFT)  gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,  TRUE);
        if (pos == VOX_POS_TOP_RIGHT) gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_widget_set_valign(p->wrapper, GTK_ALIGN_START);
        if (pos == VOX_POS_TOP_LEFT) {
            gtk_widget_set_halign(p->wrapper, GTK_ALIGN_START);
            gtk_widget_set_margin_start(p->wrapper, sm);
        } else if (pos == VOX_POS_TOP_RIGHT) {
            gtk_widget_set_halign(p->wrapper, GTK_ALIGN_END);
            gtk_widget_set_margin_end(p->wrapper, sm);
        } else {
            gtk_widget_set_halign(p->wrapper, GTK_ALIGN_CENTER);
        }
    } else {
        gtk_widget_set_halign(p->wrapper, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(p->wrapper, GTK_ALIGN_CENTER);
    }

    p->last_edge_margin = -1;
    picker_apply_edge_margin(p, MAX(4, p->cfg->edge_margin_px - 22));
}

static void picker_confirm_row(PickerApp *p, GtkListBoxRow *row, bool copy_only) {
    if (!row) return;
    guint idx = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(row), "entry-idx"));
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

        GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_widget_set_margin_top(hbox, 9);
        gtk_widget_set_margin_bottom(hbox, 9);
        gtk_widget_set_margin_start(hbox, 12);
        gtk_widget_set_margin_end(hbox, 12);

        g_autofree char *snip = make_single_line(e->text, 92);
        GtkWidget *text_lbl = gtk_label_new(snip);
        gtk_widget_add_css_class(text_lbl, "picker-text");
        gtk_widget_set_hexpand(text_lbl, TRUE);
        gtk_label_set_xalign(GTK_LABEL(text_lbl), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(text_lbl), PANGO_ELLIPSIZE_END);
        gtk_label_set_single_line_mode(GTK_LABEL(text_lbl), TRUE);

        g_autofree char *hm = format_entry_time(e->ts);
        GtkWidget *time_lbl = gtk_label_new(hm);
        gtk_widget_add_css_class(time_lbl, "picker-time");
        gtk_widget_set_valign(time_lbl, GTK_ALIGN_CENTER);

        gtk_box_append(GTK_BOX(hbox), text_lbl);
        gtk_box_append(GTK_BOX(hbox), time_lbl);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), hbox);
        gtk_list_box_append(GTK_LIST_BOX(p->list_box), row);

        if (!first_row) first_row = GTK_LIST_BOX_ROW(row);
        shown++;
    }

    if (first_row) {
        gtk_list_box_select_row(GTK_LIST_BOX(p->list_box), first_row);
    }

    char cbuf[32];
    snprintf(cbuf, sizeof(cbuf), "%u", shown);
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
    int next_idx = MAX(0, gtk_list_box_row_get_index(cur) + delta);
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

static gboolean on_picker_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer userdata) {
    (void)widget;
    PickerApp *p = (PickerApp *)userdata;

    gint64 frame_us = clock ? gdk_frame_clock_get_frame_time(clock) : g_get_monotonic_time();
    double dt = 0.016;
    if (p->last_frame_us > 0 && frame_us > p->last_frame_us) {
        dt = CLAMP((double)(frame_us - p->last_frame_us) / 1e6, 0.001, 0.05);
    }
    p->last_frame_us = frame_us;
    p->anim_time += dt;

    double enter = CLAMP(vox_spring_step(&p->enter_spring, 1.0, dt), 0.0, 1.0);
    if (fabs(1.0 - enter) < 0.003 && fabs(p->enter_spring.velocity) < 0.05) {
        vox_spring_reset(&p->enter_spring, 1.0);
        enter = 1.0;
    }

    int m = (int)lrint((double)p->cfg->edge_margin_px - 22.0 * (1.0 - enter));
    picker_apply_edge_margin(p, MAX(4, m));
    gtk_widget_set_opacity(p->win, enter);
    gtk_widget_queue_draw(p->glow_area);
    return G_SOURCE_CONTINUE;
}

/* Paint the EXACT same bezel-welded dark contrast scrim + flowing 3-color ambient glow! */
static void on_draw_picker_glow(GtkDrawingArea *area, cairo_t *cr, int w, int h_px, gpointer userdata) {
    (void)area;
    PickerApp *p = (PickerApp *)userdata;

    double cx = (double)w * 0.5;
    double cy = (double)h_px * 0.5;
    double pw = (double)PICKER_CARD_W;
    double ph = (double)PICKER_CARD_H;
    graphene_rect_t bounds;
    if (gtk_widget_compute_bounds(p->card, p->glow_area, &bounds) && bounds.size.width > 1.0f) {
        cx = (double)bounds.origin.x + (double)bounds.size.width * 0.5;
        cy = (double)bounds.origin.y + (double)bounds.size.height * 0.5;
        pw = (double)bounds.size.width;
        ph = (double)bounds.size.height;
    }

    VoxGlowFrame frame = {
        .width          = (double)w,
        .height         = (double)h_px,
        .pill_w         = pw,
        .pill_h         = fmin(ph, 120.0),
        .pill_cx        = cx,
        .pill_cy        = cy,
        .anim_time      = p->anim_time,
        .voice_level    = 0.25,
        .enter_progress = CLAMP(p->enter_spring.value, 0.0, 1.0),
        .edit_mode      = false,
        .mode           = VOX_MODE_RECORDING,
    };
    vox_render_ambient_glow(cr, &frame, p->cfg, &p->theme);
}

static char *build_picker_css(const VoxTheme *t) {
    const char *sans = "\"Adwaita Sans\", \"Fira Sans\", \"Noto Sans\", sans-serif";
    int bg_r = (int)(t->surface_container_high.r * 255.0 * 0.28 + 5.0);
    int bg_g = (int)(t->surface_container_high.g * 255.0 * 0.28 + 6.0);
    int bg_b = (int)(t->surface_container_high.b * 255.0 * 0.28 + 8.0);

    return g_strdup_printf(
        "window { background-color: transparent; }\n"
        ".picker-card {\n"
        "  background-color: rgba(%d, %d, %d, 0.87);\n"
        "  background-image: linear-gradient(180deg, rgba(255,255,255,0.055) 0%%, rgba(255,255,255,0.01) 38%%, rgba(0,0,0,0.16) 100%%);\n"
        "  border: none;\n"
        "  border-radius: 24px;\n"
        "  padding: 10px 10px 10px 10px;\n"
        "  box-shadow: 0 12px 36px rgba(0, 0, 0, 0.48);\n"
        "}\n"
        ".picker-search-row {\n"
        "  padding: 2px 6px 8px 6px;\n"
        "  border-bottom: 1px solid rgba(255, 255, 255, 0.06);\n"
        "}\n"
        ".picker-search {\n"
        "  background: transparent;\n"
        "  color: %s;\n"
        "  caret-color: %s;\n"
        "  border: none;\n"
        "  outline: none;\n"
        "  box-shadow: none;\n"
        "  padding: 4px 6px;\n"
        "  font-family: %s;\n"
        "  font-size: 14px;\n"
        "  font-weight: 500;\n"
        "}\n"
        ".picker-search placeholder { color: rgba(225, 232, 229, 0.42); }\n"
        ".picker-count {\n"
        "  color: rgba(225, 232, 229, 0.38);\n"
        "  font-family: %s;\n"
        "  font-size: 11.5px;\n"
        "  font-weight: 500;\n"
        "  font-feature-settings: \"tnum\";\n"
        "  padding-right: 6px;\n"
        "}\n"
        ".picker-list, listview, scrolledwindow, viewport { background: transparent; border: none; }\n"
        ".picker-row {\n"
        "  background: transparent;\n"
        "  border: none;\n"
        "  border-radius: 14px;\n"
        "  margin: 1px 0;\n"
        "  transition: background-color 110ms ease;\n"
        "}\n"
        ".picker-row:hover { background-color: rgba(255, 255, 255, 0.045); }\n"
        ".picker-row:selected { background-color: rgba(255, 255, 255, 0.095); }\n"
        ".picker-text {\n"
        "  color: rgba(244, 247, 246, 0.92);\n"
        "  font-family: %s;\n"
        "  font-size: 13.5px;\n"
        "  font-weight: 400;\n"
        "}\n"
        ".picker-row:selected .picker-text { color: rgba(255, 255, 255, 0.99); font-weight: 500; }\n"
        ".picker-time {\n"
        "  color: rgba(225, 232, 229, 0.38);\n"
        "  font-family: %s;\n"
        "  font-size: 11px;\n"
        "  font-weight: 500;\n"
        "  font-feature-settings: \"tnum\";\n"
        "}\n",
        bg_r, bg_g, bg_b,
        t->hex_on_surface, t->hex_primary, sans,
        sans,
        sans,
        sans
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

    gtk_layer_init_for_window(GTK_WINDOW(p->win));
    gtk_layer_set_namespace(GTK_WINDOW(p->win), "voxtype-hud");
    gtk_layer_set_layer(GTK_WINDOW(p->win), GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_keyboard_mode(GTK_WINDOW(p->win), GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
    gtk_layer_set_exclusive_zone(GTK_WINDOW(p->win), -1);

    GtkEventController *key_ctrl = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key_ctrl, GTK_PHASE_CAPTURE);
    g_signal_connect(key_ctrl, "key-pressed", G_CALLBACK(on_key_pressed), p);
    gtk_widget_add_controller(p->win, key_ctrl);

    p->overlay = gtk_overlay_new();

    p->glow_area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(p->glow_area, TRUE);
    gtk_widget_set_vexpand(p->glow_area, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(p->glow_area), on_draw_picker_glow, p, NULL);
    gtk_overlay_set_child(GTK_OVERLAY(p->overlay), p->glow_area);

    p->wrapper = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    p->card    = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(p->card, "picker-card");
    gtk_widget_set_size_request(p->card, PICKER_CARD_W, PICKER_CARD_H);

    /* Minimal borderless search header */
    GtkWidget *search_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(search_row, "picker-search-row");

    p->search_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(p->search_entry), "Search history…");
    gtk_widget_add_css_class(p->search_entry, "picker-search");
    gtk_widget_set_hexpand(p->search_entry, TRUE);
    g_signal_connect(p->search_entry, "changed", G_CALLBACK(on_search_changed), p);

    p->count_label = gtk_label_new("");
    gtk_widget_add_css_class(p->count_label, "picker-count");
    gtk_widget_set_valign(p->count_label, GTK_ALIGN_CENTER);

    gtk_box_append(GTK_BOX(search_row), p->search_entry);
    gtk_box_append(GTK_BOX(search_row), p->count_label);

    /* Scrollable single-line list */
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);

    p->list_box = gtk_list_box_new();
    gtk_widget_add_css_class(p->list_box, "picker-list");
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(p->list_box), GTK_SELECTION_SINGLE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(p->list_box), TRUE);
    g_signal_connect(p->list_box, "row-activated", G_CALLBACK(on_row_activated), p);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), p->list_box);

    gtk_box_append(GTK_BOX(p->card), search_row);
    gtk_box_append(GTK_BOX(p->card), scroll);

    gtk_box_append(GTK_BOX(p->wrapper), p->card);
    gtk_overlay_add_overlay(GTK_OVERLAY(p->overlay), p->wrapper);
    gtk_overlay_set_clip_overlay(GTK_OVERLAY(p->overlay), p->wrapper, FALSE);

    picker_apply_position(p);

    gtk_window_set_child(GTK_WINDOW(p->win), p->overlay);
    gtk_widget_set_opacity(p->win, 0.0);

    picker_rebuild_list(p, "");
    gtk_window_present(GTK_WINDOW(p->win));
    gtk_widget_grab_focus(p->search_entry);

    vox_spring_init(&p->enter_spring, 0.0, 220.0, 31.0);
    p->tick_id = gtk_widget_add_tick_callback(p->win, on_picker_tick, p, NULL);
}

char *vox_picker_select(
    const VoxConfig *cfg,
    const GPtrArray *entries,
    bool            *copy_only_out
) {
    if (!cfg || !entries || entries->len == 0) return NULL;

    PickerApp p = {
        .cfg              = cfg,
        .entries          = entries,
        .last_edge_margin = -1,
    };
    g_autofree char *colors_path = vox_theme_colors_path();
    vox_theme_load(&p.theme, colors_path);

    p.app = gtk_application_new("io.github.voxglow.Picker", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(p.app, "activate", G_CALLBACK(on_picker_activate), &p);
    g_application_run(G_APPLICATION(p.app), 0, NULL);

    if (p.tick_id && p.win) {
        gtk_widget_remove_tick_callback(p.win, p.tick_id);
        p.tick_id = 0;
    }
    g_clear_object(&p.css_provider);
    g_object_unref(p.app);

    if (copy_only_out) *copy_only_out = p.copy_only;
    return p.selected_text;
}
