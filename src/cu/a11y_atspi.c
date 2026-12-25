/* Native Linux Actionable AT-SPI2 Accessibility Backend (Block 3a — Semantic Layer).
 *
 * Queries & directly operates on the live desktop's active window tree over `at-spi2`
 * (GTK, Qt, Firefox, Chromium/Electron):
 *   - `snapshot_focused`: walks active window tree into `RosieSceneGraph` (< 15 ms)
 *   - `invoke_action`   : calls `AtspiAction::do_action` (clicks native controls without moving pointer!)
 *   - `set_text`        : calls `AtspiEditableText::set_text_contents` (direct background text fill!)
 */
#include "core/rosie_cu_scene.h"

#ifdef ROSIE_HAS_ATSPI
#include <atspi/atspi.h>
#endif

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef ROSIE_HAS_ATSPI

static bool stub_a11y_snapshot(RosieSceneGraph *g, uint32_t max_nodes) {
    (void)g; (void)max_nodes;
    return false;
}
static bool stub_a11y_invoke(const char *label_hint, RosieCuRect rect_hint) {
    (void)label_hint; (void)rect_hint;
    return false;
}
static bool stub_a11y_set_text(const char *label_hint, RosieCuRect rect_hint, const char *text) {
    (void)label_hint; (void)rect_hint; (void)text;
    return false;
}

#else

static bool atspi_ensure_init(void) {
    static bool inited = false;
    if (!inited) {
        if (atspi_init() < 0) return false;
        inited = true;
    }
    return true;
}

static bool ci_contains(const char *hay, const char *needle) {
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

static RosieUiRole map_atspi_role(AtspiRole r) {
    switch (r) {
        case ATSPI_ROLE_FRAME:
        case ATSPI_ROLE_WINDOW:
        case ATSPI_ROLE_DIALOG:          return ROSIE_ROLE_WINDOW;
        case ATSPI_ROLE_PUSH_BUTTON:
        case ATSPI_ROLE_TOGGLE_BUTTON:   return ROSIE_ROLE_BUTTON;
        case ATSPI_ROLE_ENTRY:
        case ATSPI_ROLE_PASSWORD_TEXT:
        case ATSPI_ROLE_TEXT:
        case ATSPI_ROLE_TERMINAL:        return ROSIE_ROLE_TEXT_INPUT;
        case ATSPI_ROLE_LABEL:
        case ATSPI_ROLE_PARAGRAPH:
        case ATSPI_ROLE_STATIC:          return ROSIE_ROLE_TEXT_BLOCK;
        case ATSPI_ROLE_LIST_ITEM:
        case ATSPI_ROLE_TREE_ITEM:       return ROSIE_ROLE_LIST_ITEM;
        case ATSPI_ROLE_MENU_ITEM:       return ROSIE_ROLE_MENU_ITEM;
        case ATSPI_ROLE_PAGE_TAB:        return ROSIE_ROLE_TAB;
        case ATSPI_ROLE_CHECK_BOX:
        case ATSPI_ROLE_RADIO_BUTTON:    return ROSIE_ROLE_CHECKBOX;
        case ATSPI_ROLE_LINK:            return ROSIE_ROLE_LINK;
        case ATSPI_ROLE_IMAGE:           return ROSIE_ROLE_IMAGE;
        default:                         return ROSIE_ROLE_UNKNOWN;
    }
}

static void walk_atspi_node(AtspiAccessible *acc, RosieSceneGraph *g,
                            uint32_t max_nodes, int depth) {
    if (!acc || !g || depth > 9 || g->n_nodes >= max_nodes) return;

    GError *err = NULL;
    AtspiStateSet *st = atspi_accessible_get_state_set(acc);
    bool visible = st && atspi_state_set_contains(st, ATSPI_STATE_SHOWING);
    bool enabled = st && atspi_state_set_contains(st, ATSPI_STATE_ENABLED);
    bool focused = st && atspi_state_set_contains(st, ATSPI_STATE_FOCUSED);
    bool selected = st && atspi_state_set_contains(st, ATSPI_STATE_SELECTED);
    bool checked = st && atspi_state_set_contains(st, ATSPI_STATE_CHECKED);
    bool editable = st && atspi_state_set_contains(st, ATSPI_STATE_EDITABLE);
    if (st) g_object_unref(st);

    if (!visible && depth > 1) return;

    AtspiRole arole = atspi_accessible_get_role(acc, &err);
    if (err) { g_error_free(err); err = NULL; return; }
    RosieUiRole role = map_atspi_role(arole);

    if (role != ROSIE_ROLE_UNKNOWN && role != ROSIE_ROLE_WINDOW) {
        AtspiComponent *comp = atspi_accessible_get_component_iface(acc);
        if (comp) {
            AtspiRect *rect = atspi_component_get_extents(comp, ATSPI_COORD_TYPE_SCREEN, &err);
            if (err) { g_error_free(err); err = NULL; }
            if (rect && rect->width > 2 && rect->height > 2) {
                RosieSceneNode node;
                memset(&node, 0, sizeof(node));
                node.role = role;
                node.rect = (RosieCuRect){ rect->x, rect->y, rect->width, rect->height };
                node.source_mask = ROSIE_SRC_A11Y;
                node.confidence = 0.98f;
                if (visible)  node.state_flags |= ROSIE_UI_STATE_VISIBLE;
                if (enabled)  node.state_flags |= ROSIE_UI_STATE_ENABLED;
                if (focused)  node.state_flags |= ROSIE_UI_STATE_FOCUSED;
                if (selected) node.state_flags |= ROSIE_UI_STATE_SELECTED;
                if (checked)  node.state_flags |= ROSIE_UI_STATE_CHECKED;
                if (editable) node.state_flags |= ROSIE_UI_STATE_EDITABLE;
                if (focused && editable) g->active_editable = true;

                gchar *name = atspi_accessible_get_name(acc, &err);
                if (err) { g_error_free(err); err = NULL; }
                if (name) {
                    snprintf(node.label, sizeof(node.label), "%s", name);
                    g_free(name);
                }
                if (editable) {
                    AtspiText *ti = atspi_accessible_get_text_iface(acc);
                    if (ti) {
                        gint cc = atspi_text_get_character_count(ti, &err);
                        if (err) { g_error_free(err); err = NULL; cc = 0; }
                        if (cc > 0) {
                            gint take = cc > 120 ? 120 : cc;
                            gchar *txt = atspi_text_get_text(ti, 0, take, &err);
                            if (err) { g_error_free(err); err = NULL; }
                            if (txt) {
                                snprintf(node.value, sizeof(node.value), "%s", txt);
                                g_free(txt);
                            }
                        }
                        g_object_unref(ti);
                    }
                }
                rosie_scene_upsert_node(g, &node, 0.65f);
            }
            if (rect) g_free(rect);
            g_object_unref(comp);
        }
    }

    gint n_children = atspi_accessible_get_child_count(acc, &err);
    if (err) { g_error_free(err); err = NULL; return; }
    if (n_children > 48) n_children = 48;
    for (gint i = 0; i < n_children && g->n_nodes < max_nodes; i++) {
        AtspiAccessible *child = atspi_accessible_get_child_at_index(acc, i, &err);
        if (err) { g_error_free(err); err = NULL; continue; }
        if (child) {
            walk_atspi_node(child, g, max_nodes, depth + 1);
            g_object_unref(child);
        }
    }
}

static AtspiAccessible *atspi_find_active_window(void) {
    if (!atspi_ensure_init()) return NULL;
    AtspiAccessible *desktop = atspi_get_desktop(0);
    if (!desktop) return NULL;
    GError *err = NULL;
    gint n_apps = atspi_accessible_get_child_count(desktop, &err);
    if (err) { g_error_free(err); g_object_unref(desktop); return NULL; }

    AtspiAccessible *found_win = NULL;
    for (gint a = 0; a < n_apps && !found_win; a++) {
        AtspiAccessible *app = atspi_accessible_get_child_at_index(desktop, a, &err);
        if (err) { g_error_free(err); err = NULL; continue; }
        if (!app) continue;
        gint n_wins = atspi_accessible_get_child_count(app, &err);
        if (err) { g_error_free(err); err = NULL; g_object_unref(app); continue; }
        for (gint w = 0; w < n_wins && !found_win; w++) {
            AtspiAccessible *win = atspi_accessible_get_child_at_index(app, w, &err);
            if (err) { g_error_free(err); err = NULL; continue; }
            if (!win) continue;
            AtspiStateSet *st = atspi_accessible_get_state_set(win);
            bool active = st && atspi_state_set_contains(st, ATSPI_STATE_ACTIVE);
            if (st) g_object_unref(st);
            if (active) found_win = win;
            else        g_object_unref(win);
        }
        g_object_unref(app);
    }
    g_object_unref(desktop);
    return found_win;
}

static bool atspi_snapshot_focused(RosieSceneGraph *g, uint32_t max_nodes) {
    if (!g || !atspi_ensure_init()) return false;
    AtspiAccessible *desktop = atspi_get_desktop(0);
    if (!desktop) return false;

    GError *err = NULL;
    gint n_apps = atspi_accessible_get_child_count(desktop, &err);
    if (err) { g_error_free(err); g_object_unref(desktop); return false; }

    bool found = false;
    for (gint a = 0; a < n_apps && !found; a++) {
        AtspiAccessible *app = atspi_accessible_get_child_at_index(desktop, a, &err);
        if (err) { g_error_free(err); err = NULL; continue; }
        if (!app) continue;

        gint n_wins = atspi_accessible_get_child_count(app, &err);
        if (err) { g_error_free(err); err = NULL; g_object_unref(app); continue; }
        for (gint w = 0; w < n_wins && !found; w++) {
            AtspiAccessible *win = atspi_accessible_get_child_at_index(app, w, &err);
            if (err) { g_error_free(err); err = NULL; continue; }
            if (!win) continue;
            AtspiStateSet *st = atspi_accessible_get_state_set(win);
            bool active = st && atspi_state_set_contains(st, ATSPI_STATE_ACTIVE);
            if (st) g_object_unref(st);
            if (active) {
                gchar *aname = atspi_accessible_get_name(app, NULL);
                gchar *wname = atspi_accessible_get_name(win, NULL);
                if (aname) { snprintf(g->app_id, sizeof(g->app_id), "%s", aname); g_free(aname); }
                if (wname) { snprintf(g->title, sizeof(g->title), "%s", wname); g_free(wname); }
                walk_atspi_node(win, g, max_nodes ? max_nodes : 128u, 0);
                found = true;
            }
            g_object_unref(win);
        }
        g_object_unref(app);
    }

    g_object_unref(desktop);
    return found;
}

static bool atspi_node_matches(AtspiAccessible *acc, const char *label_hint, RosieCuRect rect_hint) {
    GError *err = NULL;
    if (rect_hint.w > 2 && rect_hint.h > 2) {
        AtspiComponent *comp = atspi_accessible_get_component_iface(acc);
        if (comp) {
            AtspiRect *r = atspi_component_get_extents(comp, ATSPI_COORD_TYPE_SCREEN, &err);
            if (err) { g_error_free(err); err = NULL; }
            bool rmatch = false;
            if (r && r->width > 2 && r->height > 2) {
                int dx = abs((r->x + r->width / 2) - (rect_hint.x + rect_hint.w / 2));
                int dy = abs((r->y + r->height / 2) - (rect_hint.y + rect_hint.h / 2));
                if (dx <= 8 && dy <= 8) rmatch = true;
            }
            if (r) g_free(r);
            g_object_unref(comp);
            if (rmatch) return true;
        }
    }
    if (label_hint && *label_hint) {
        gchar *name = atspi_accessible_get_name(acc, &err);
        if (err) { g_error_free(err); err = NULL; }
        bool lm = name && ci_contains(name, label_hint);
        if (name) g_free(name);
        if (lm) return true;
    }
    return false;
}

static bool atspi_walk_and_act(AtspiAccessible *acc, const char *label_hint,
                               RosieCuRect rect_hint, const char *set_text_val,
                               int depth, int *visited) {
    if (!acc || depth > 9 || *visited > 256) return false;
    (*visited)++;

    GError *err = NULL;
    AtspiStateSet *st = atspi_accessible_get_state_set(acc);
    bool visible = st && atspi_state_set_contains(st, ATSPI_STATE_SHOWING);
    bool enabled = st && atspi_state_set_contains(st, ATSPI_STATE_ENABLED);
    if (st) g_object_unref(st);
    if (!visible && depth > 1) return false;

    if (enabled && atspi_node_matches(acc, label_hint, rect_hint)) {
        if (set_text_val) {
            AtspiEditableText *ed = atspi_accessible_get_editable_text_iface(acc);
            if (ed) {
                gboolean ok = atspi_editable_text_set_text_contents(ed, set_text_val, &err);
                if (err) { g_error_free(err); err = NULL; ok = FALSE; }
                g_object_unref(ed);
                if (ok) return true;
            }
        } else {
            AtspiAction *act = atspi_accessible_get_action_iface(acc);
            if (act) {
                gint n_act = atspi_action_get_n_actions(act, &err);
                if (err) { g_error_free(err); err = NULL; n_act = 0; }
                if (n_act > 0) {
                    gboolean ok = atspi_action_do_action(act, 0, &err);
                    if (err) { g_error_free(err); err = NULL; ok = FALSE; }
                    g_object_unref(act);
                    if (ok) return true;
                } else {
                    g_object_unref(act);
                }
            }
        }
    }

    gint n_children = atspi_accessible_get_child_count(acc, &err);
    if (err) { g_error_free(err); err = NULL; return false; }
    if (n_children > 48) n_children = 48;
    for (gint i = 0; i < n_children; i++) {
        AtspiAccessible *child = atspi_accessible_get_child_at_index(acc, i, &err);
        if (err) { g_error_free(err); err = NULL; continue; }
        if (child) {
            bool done = atspi_walk_and_act(child, label_hint, rect_hint, set_text_val, depth + 1, visited);
            g_object_unref(child);
            if (done) return true;
        }
    }
    return false;
}

static bool atspi_invoke_action(const char *label_hint, RosieCuRect rect_hint) {
    AtspiAccessible *win = atspi_find_active_window();
    if (!win) return false;
    int visited = 0;
    bool ok = atspi_walk_and_act(win, label_hint, rect_hint, NULL, 0, &visited);
    g_object_unref(win);
    return ok;
}

static bool atspi_set_text(const char *label_hint, RosieCuRect rect_hint, const char *text) {
    if (!text) return false;
    AtspiAccessible *win = atspi_find_active_window();
    if (!win) return false;
    int visited = 0;
    bool ok = atspi_walk_and_act(win, label_hint, rect_hint, text, 0, &visited);
    g_object_unref(win);
    return ok;
}

#endif /* ROSIE_HAS_ATSPI */

static const RosieCuA11yBackend k_atspi_backend = {
    .name =
#ifdef ROSIE_HAS_ATSPI
        "linux-atspi2-actionable",
    .snapshot_focused = atspi_snapshot_focused,
    .invoke_action    = atspi_invoke_action,
    .set_text         = atspi_set_text,
#else
        "none",
    .snapshot_focused = stub_a11y_snapshot,
    .invoke_action    = stub_a11y_invoke,
    .set_text         = stub_a11y_set_text,
#endif
};

const RosieCuA11yBackend *rosie_cu_a11y_backend(void) {
    return &k_atspi_backend;
}
