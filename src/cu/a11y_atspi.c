/* Native Linux AT-SPI2 Accessibility Backend (Block 3a — 30% Semantic Layer).
 *
 * Queries the live desktop's active window tree over `at-spi2` (GTK, Qt, Firefox,
 * Chromium/Electron) with strict depth & node caps so inspection stays < 15 ms.
 */
#include "core/rosie_cu_scene.h"

#ifdef ROSIE_HAS_ATSPI
#include <atspi/atspi.h>
#endif

#include <stdio.h>
#include <string.h>

#ifndef ROSIE_HAS_ATSPI

static bool stub_a11y_snapshot(RosieSceneGraph *g, uint32_t max_nodes) {
    (void)g; (void)max_nodes;
    return false;
}

#else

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

                gchar *name = atspi_accessible_get_name(acc, &err);
                if (err) { g_error_free(err); err = NULL; }
                if (name) {
                    snprintf(node.label, sizeof(node.label), "%s", name);
                    g_free(name);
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

static bool atspi_snapshot_focused(RosieSceneGraph *g, uint32_t max_nodes) {
    if (!g) return false;
    static bool inited = false;
    if (!inited) {
        if (atspi_init() < 0) return false;
        inited = true;
    }

    AtspiAccessible *desktop = atspi_get_desktop(0);
    if (!desktop) return false;

    GError *err = NULL;
    gint n_apps = atspi_accessible_get_child_count(desktop, &err);
    if (err) { g_error_free(err); err = NULL; g_object_unref(desktop); return false; }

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

#endif /* ROSIE_HAS_ATSPI */

static const RosieCuA11yBackend k_atspi_backend = {
    .name =
#ifdef ROSIE_HAS_ATSPI
        "linux-atspi2",
    .snapshot_focused = atspi_snapshot_focused,
#else
        "none",
    .snapshot_focused = stub_a11y_snapshot,
#endif
};

const RosieCuA11yBackend *rosie_cu_a11y_backend(void) {
    return &k_atspi_backend;
}
