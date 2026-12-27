/* Compile-time gated Hyprland / Sway / Niri active-window & cross-distro shortcut adapter. */
#include "compositor.h"

#include "core/rosie_base.h"
#include "core/rosie_platform_parse.h"
#include "core/rosie_shortcuts.h"
#include "shortcut_portal.h"

#include <glib.h>
#include <json-glib/json-glib.h>
#include <string.h>

static bool contains_ci(const char *haystack, const char *needle) {
    if (!haystack || !needle) return false;
    g_autofree char *h = g_ascii_strdown(haystack, -1);
    g_autofree char *n = g_ascii_strdown(needle, -1);
    return strstr(h, n) != NULL;
}

static const char *classify_profile(const char *app_class, const char *title) {
    static const char *const kTerminals[] = {
        "kitty", "alacritty", "ghostty", "wezterm", "foot", "konsole", "gnome-terminal", "tilix"
    };
    static const char *const kEditors[] = {
        "code", "codium", "zed", "nvim", "neovim", "cursor", "antigravity", "jetbrains", "emacs", "helix"
    };
    static const char *const kChats[] = {
        "discord", "vesktop", "slack", "telegram", "signal", "whatsapp", "element", "teams"
    };

    for (size_t i = 0; i < G_N_ELEMENTS(kTerminals); i++) {
        if (contains_ci(app_class, kTerminals[i])) return "terminal";
    }
    for (size_t i = 0; i < G_N_ELEMENTS(kEditors); i++) {
        if (contains_ci(app_class, kEditors[i]) || contains_ci(title, kEditors[i])) return "code";
    }
    for (size_t i = 0; i < G_N_ELEMENTS(kChats); i++) {
        if (contains_ci(app_class, kChats[i]) || contains_ci(title, kChats[i])) return "chat";
    }
    return "prose";
}

bool vox_compositor_is_x11(void) {
    const char *wl = g_getenv("WAYLAND_DISPLAY");
    const char *x11 = g_getenv("DISPLAY");
    return (!wl || !*wl) && (x11 && *x11);
}

const char *vox_compositor_name(void) {
#if ROSIE_ENABLE_HYPRLAND
    if (g_getenv("HYPRLAND_INSTANCE_SIGNATURE")) return "hyprland";
#endif
#if ROSIE_ENABLE_SWAY
    if (g_getenv("SWAYSOCK")) return "sway";
#endif
#if ROSIE_ENABLE_NIRI
    if (g_getenv("NIRI_SOCKET")) return "niri";
#endif
    if (vox_compositor_is_x11()) return "x11";
    return "wayland";
}

#if ROSIE_ENABLE_HYPRLAND
static bool hyprland_ensure_sig(void) {
    if (g_getenv("HYPRLAND_INSTANCE_SIGNATURE")) return true;
    const char *rt = g_get_user_runtime_dir();
    if (!rt || !*rt) return false;
    g_autofree char *hdir = g_build_filename(rt, "hypr", NULL);
    GDir *d = g_dir_open(hdir, 0, NULL);
    if (!d) return false;
    const char *ent = NULL;
    bool found = false;
    while ((ent = g_dir_read_name(d)) != NULL) {
        if (ent[0] == '.') continue;
        g_autofree char *sock = g_build_filename(hdir, ent, ".socket.sock", NULL);
        if (g_file_test(sock, G_FILE_TEST_EXISTS)) {
            g_setenv("HYPRLAND_INSTANCE_SIGNATURE", ent, FALSE);
            found = true;
            break;
        }
    }
    g_dir_close(d);
    return found;
}

static bool query_hyprland(VoxWindowContext *ctx) {
    if (!hyprland_ensure_sig()) return false;
    const char *argv[] = {"hyprctl", "activewindow", "-j", NULL};
    g_autofree char *out = NULL;
    int status = 0;
    if (!g_spawn_sync(NULL, (char **)argv, NULL,
                      G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, &out, NULL, &status, NULL) || status != 0 || !out) {
        return false;
    }
    g_autoptr(JsonParser) parser = json_parser_new();
    if (!json_parser_load_from_data(parser, out, -1, NULL)) return false;
    JsonNode *root = json_parser_get_root(parser);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) return false;
    JsonObject *obj = json_node_get_object(root);
    if (json_object_has_member(obj, "class")) {
        ctx->app_class = g_strdup(json_object_get_string_member(obj, "class"));
    }
    if (json_object_has_member(obj, "title")) {
        ctx->title = g_strdup(json_object_get_string_member(obj, "title"));
    }
    if (json_object_has_member(obj, "at") && json_object_has_member(obj, "size")) {
        JsonArray *at = json_object_get_array_member(obj, "at");
        JsonArray *sz = json_object_get_array_member(obj, "size");
        if (at && sz && json_array_get_length(at) >= 2u && json_array_get_length(sz) >= 2u) {
            int32_t x = (int32_t)json_array_get_int_element(at, 0u);
            int32_t y = (int32_t)json_array_get_int_element(at, 1u);
            int32_t w = (int32_t)json_array_get_int_element(sz, 0u);
            int32_t h = (int32_t)json_array_get_int_element(sz, 1u);
            if (w > 0 && h > 0) {
                ctx->has_rect = true;
                ctx->x = x; ctx->y = y; ctx->w = w; ctx->h = h;
            }
        }
    }
    if (json_object_has_member(obj, "fullscreen")) {
        JsonNode *fn = json_object_get_member(obj, "fullscreen");
        if (JSON_NODE_HOLDS_VALUE(fn)) {
            GType gt = json_node_get_value_type(fn);
            if (gt == G_TYPE_BOOLEAN) ctx->fullscreen = json_node_get_boolean(fn);
            else if (gt == G_TYPE_INT64 || gt == G_TYPE_INT) ctx->fullscreen = (json_node_get_int(fn) != 0);
        }
    }
    return true;
}
#endif

#if ROSIE_ENABLE_SWAY
static JsonObject *sway_find_focused(JsonNode *node) {
    if (!node || !JSON_NODE_HOLDS_OBJECT(node)) return NULL;
    JsonObject *obj = json_node_get_object(node);
    if (json_object_has_member(obj, "focused") && json_object_get_boolean_member(obj, "focused")) {
        return obj;
    }
    static const char *const k_kids[2] = { "nodes", "floating_nodes" };
    for (int k = 0; k < 2; k++) {
        if (!json_object_has_member(obj, k_kids[k])) continue;
        JsonArray *arr = json_object_get_array_member(obj, k_kids[k]);
        if (!arr) continue;
        guint n = json_array_get_length(arr);
        for (guint i = 0u; i < n; i++) {
            JsonObject *hit = sway_find_focused(json_array_get_element(arr, i));
            if (hit) return hit;
        }
    }
    return NULL;
}

static bool query_sway(VoxWindowContext *ctx) {
    const char *argv[] = {"swaymsg", "-t", "get_tree", NULL};
    g_autofree char *out = NULL;
    int status = 0;
    if (!g_spawn_sync(NULL, (char **)argv, NULL,
                      G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, &out, NULL, &status, NULL) || status != 0 || !out) {
        return false;
    }
    g_autoptr(JsonParser) parser = json_parser_new();
    if (!json_parser_load_from_data(parser, out, -1, NULL)) return false;
    JsonObject *obj = sway_find_focused(json_parser_get_root(parser));
    if (!obj) return false;
    if (json_object_has_member(obj, "app_id") && !json_object_get_null_member(obj, "app_id")) {
        ctx->app_class = g_strdup(json_object_get_string_member(obj, "app_id"));
    } else if (json_object_has_member(obj, "window_properties")) {
        JsonObject *wp = json_object_get_object_member(obj, "window_properties");
        if (wp && json_object_has_member(wp, "class")) {
            ctx->app_class = g_strdup(json_object_get_string_member(wp, "class"));
        }
    }
    if (json_object_has_member(obj, "name") && !json_object_get_null_member(obj, "name")) {
        ctx->title = g_strdup(json_object_get_string_member(obj, "name"));
    }
    if (json_object_has_member(obj, "rect")) {
        JsonObject *rc = json_object_get_object_member(obj, "rect");
        if (rc) {
            int32_t x = (int32_t)json_object_get_int_member_with_default(rc, "x", 0);
            int32_t y = (int32_t)json_object_get_int_member_with_default(rc, "y", 0);
            int32_t w = (int32_t)json_object_get_int_member_with_default(rc, "width", 0);
            int32_t h = (int32_t)json_object_get_int_member_with_default(rc, "height", 0);
            if (w > 0 && h > 0) {
                ctx->has_rect = true;
                ctx->x = x; ctx->y = y; ctx->w = w; ctx->h = h;
            }
        }
    }
    if (json_object_has_member(obj, "fullscreen_mode")) {
        ctx->fullscreen = (json_object_get_int_member(obj, "fullscreen_mode") != 0);
    }
    return true;
}
#endif

#if ROSIE_ENABLE_NIRI
static bool query_niri(VoxWindowContext *ctx) {
    const char *argv[] = {"niri", "msg", "-j", "focused-window", NULL};
    g_autofree char *out = NULL;
    int status = 0;
    if (!g_spawn_sync(NULL, (char **)argv, NULL,
                      G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, &out, NULL, &status, NULL) || status != 0 || !out) {
        return false;
    }
    g_autoptr(JsonParser) parser = json_parser_new();
    if (!json_parser_load_from_data(parser, out, -1, NULL)) return false;
    JsonNode *root = json_parser_get_root(parser);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) return false;
    JsonObject *obj = json_node_get_object(root);
    if (json_object_has_member(obj, "app_id")) {
        ctx->app_class = g_strdup(json_object_get_string_member(obj, "app_id"));
    }
    if (json_object_has_member(obj, "title")) {
        ctx->title = g_strdup(json_object_get_string_member(obj, "title"));
    }
    if (json_object_has_member(obj, "is_fullscreen")) {
        ctx->fullscreen = json_object_get_boolean_member(obj, "is_fullscreen");
    }
    if (json_object_has_member(obj, "layout")) {
        JsonObject *lay = json_object_get_object_member(obj, "layout");
        if (lay && json_object_has_member(lay, "window_size") &&
            json_object_has_member(lay, "tile_pos_in_workspace_view")) {
            JsonNode *posn = json_object_get_member(lay, "tile_pos_in_workspace_view");
            JsonArray *sz  = json_object_get_array_member(lay, "window_size");
            if (posn && JSON_NODE_HOLDS_ARRAY(posn) && sz && json_array_get_length(sz) >= 2u) {
                JsonArray *pos = json_node_get_array(posn);
                if (pos && json_array_get_length(pos) >= 2u) {
                    int32_t x = (int32_t)json_array_get_double_element(pos, 0u);
                    int32_t y = (int32_t)json_array_get_double_element(pos, 1u);
                    int32_t w = (int32_t)json_array_get_int_element(sz, 0u);
                    int32_t h = (int32_t)json_array_get_int_element(sz, 1u);
                    if (w > 0 && h > 0) {
                        ctx->has_rect = true;
                        ctx->x = x; ctx->y = y; ctx->w = w; ctx->h = h;
                    }
                }
            }
        }
    }
    return true;
}
#endif

static bool query_x11(VoxWindowContext *ctx) {
    const char *id_argv[] = { "xdotool", "getactivewindow", NULL };
    g_autofree char *wid_raw = NULL;
    int status = 0;
    if (!g_spawn_sync(NULL, (char **)id_argv, NULL,
                      G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, &wid_raw, NULL, &status, NULL) || status != 0 || !wid_raw) {
        return false;
    }
    g_strstrip(wid_raw);
    if (!*wid_raw) return false;

    RosiePlatformWindowInfo wi;
    memset(&wi, 0, sizeof(wi));

    const char *xp_argv[] = {
        "xprop", "-id", wid_raw, "WM_CLASS", "_NET_WM_NAME", "WM_NAME", "_NET_WM_STATE", NULL
    };
    g_autofree char *xp_out = NULL;
    if (g_spawn_sync(NULL, (char **)xp_argv, NULL,
                     G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                     NULL, NULL, &xp_out, NULL, &status, NULL) && status == 0 && xp_out) {
        (void)rosie_platform_parse_x11_xprop(xp_out, &wi);
    }

    const char *geo_argv[] = { "xdotool", "getwindowgeometry", "--shell", wid_raw, NULL };
    g_autofree char *geo_out = NULL;
    if (g_spawn_sync(NULL, (char **)geo_argv, NULL,
                     G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                     NULL, NULL, &geo_out, NULL, &status, NULL) && status == 0 && geo_out) {
        if (rosie_platform_parse_x11_geometry(geo_out, &wi.x, &wi.y, &wi.w, &wi.h)) {
            wi.has_rect = true;
        }
    }

    if (!wi.app_class[0] && !wi.title[0] && !wi.has_rect) return false;
    if (wi.app_class[0]) ctx->app_class = g_strdup(wi.app_class);
    if (wi.title[0])     ctx->title     = g_strdup(wi.title);
    ctx->has_rect   = wi.has_rect;
    ctx->x          = wi.x;
    ctx->y          = wi.y;
    ctx->w          = wi.w;
    ctx->h          = wi.h;
    ctx->fullscreen = wi.fullscreen;
    return true;
}

void vox_compositor_query_active(VoxWindowContext *ctx) {
    *ctx = (VoxWindowContext){ .profile = "prose" };
#if ROSIE_ENABLE_HYPRLAND
    if (!vox_compositor_is_x11() && query_hyprland(ctx)) {
        ctx->profile = classify_profile(ctx->app_class, ctx->title);
        return;
    }
#endif
#if ROSIE_ENABLE_SWAY
    if (g_getenv("SWAYSOCK") && query_sway(ctx)) {
        ctx->profile = classify_profile(ctx->app_class, ctx->title);
        return;
    }
#endif
#if ROSIE_ENABLE_NIRI
    if (g_getenv("NIRI_SOCKET") && query_niri(ctx)) {
        ctx->profile = classify_profile(ctx->app_class, ctx->title);
        return;
    }
#endif
    if (vox_compositor_is_x11() && query_x11(ctx)) {
        ctx->profile = classify_profile(ctx->app_class, ctx->title);
        return;
    }
}

void vox_compositor_clear(VoxWindowContext *ctx) {
    if (!ctx) return;
    g_clear_pointer(&ctx->app_class, g_free);
    g_clear_pointer(&ctx->title, g_free);
    ctx->profile    = "prose";
    ctx->has_rect   = false;
    ctx->x = ctx->y = ctx->w = ctx->h = 0;
    ctx->fullscreen = false;
}

void vox_compositor_set_submap(const char *submap) {
#if ROSIE_ENABLE_HYPRLAND
    if (!submap || !*submap || !g_getenv("HYPRLAND_INSTANCE_SIGNATURE")) return;
    g_autofree char *expr = g_strdup_printf("hl.dsp.submap(\"%s\")", submap);
    const char *argv[] = {"hyprctl", "dispatch", expr, NULL};
    g_spawn_sync(NULL, (char **)argv, NULL,
                 G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                 NULL, NULL, NULL, NULL, NULL, NULL);
#else
    (void)submap;
#endif
}

void vox_compositor_reset_submap(void) {
    vox_compositor_set_submap("reset");
}

/* ============================================================================
 * Cross-Distro Global Shortcut Backend Vtable
 *   1. Hyprland (Hyprlua `rosie-shortcuts.lua` or classic `rosie-shortcuts.conf`)
 *   2. Sway     (`~/.config/sway/rosie-shortcuts.conf` + `swaymsg reload`)
 *   3. Niri     (`~/.config/niri/rosie-shortcuts.kdl`)
 *   4. XDG Desktop Portal `GlobalShortcuts` over GDBus (Ubuntu/GNOME, Fedora/KDE, COSMIC)
 * ============================================================================ */

typedef struct {
    const char *name;
    bool (*probe)(void);
    void (*sync)(const VoxConfig *cfg);
    void (*start_daemon)(const VoxConfig *cfg);
    void (*stop_daemon)(void);
} RosieShortcutBackend;

static bool write_if_changed(const char *path, const char *content) {
    char *old = rosie_fs_read_file(path, NULL);
    bool same = (old && strcmp(old, content) == 0);
    free(old);
    if (same) return false;
    g_autofree char *dir = g_path_get_dirname(path);
    if (dir && *dir) g_mkdir_with_parents(dir, 0755);
    return rosie_fs_write_atomic(path, content, strlen(content));
}

#if ROSIE_ENABLE_HYPRLAND
static void format_hyprlua_combo(const RosieShortcutSpec *spec, bool altgr, char *out, size_t cap) {
    char buf[96] = "";
    if (spec->mods & ROSIE_MOD_SUPER) strncat(buf, "SUPER + ", sizeof(buf) - strlen(buf) - 1);
    if (spec->mods & ROSIE_MOD_CTRL)  strncat(buf, "CTRL + ",  sizeof(buf) - strlen(buf) - 1);
    if (spec->mods & ROSIE_MOD_ALT)   strncat(buf, altgr ? "MOD5 + " : "ALT + ", sizeof(buf) - strlen(buf) - 1);
    if (spec->mods & ROSIE_MOD_SHIFT) strncat(buf, "SHIFT + ", sizeof(buf) - strlen(buf) - 1);
    strncat(buf, spec->key, sizeof(buf) - strlen(buf) - 1);
    rosie_strlcpy(out, buf, cap);
}

static bool hypr_sc_probe(void) {
    return g_getenv("HYPRLAND_INSTANCE_SIGNATURE") != NULL;
}

static void hypr_sc_sync(const VoxConfig *cfg) {
    const char *home = g_get_home_dir();
    if (!home || !*home) return;

    g_autofree char *lua_main  = g_build_filename(home, ".config", "hypr", "hyprland.lua", NULL);
    g_autofree char *lua_file  = g_build_filename(home, ".config", "hypr", "rosie-shortcuts.lua", NULL);
    g_autofree char *conf_file = g_build_filename(home, ".config", "hypr", "rosie-shortcuts.conf", NULL);

    bool use_lua = g_file_test(lua_main, G_FILE_TEST_EXISTS);
    RosieStr buf;
    rosie_str_init(&buf, 2048);

    if (use_lua) {
        rosie_str_append(&buf, "-- Auto-managed by Rosie (`rosie settings` -> Keys). Do not hand-edit.\n");
        for (int i = 0; i < ROSIE_SC_COUNT; i++) {
            const RosieShortcutMeta *meta = rosie_shortcut_meta((RosieShortcutId)i);
            const char *cur = cfg->shortcuts[i] ? cfg->shortcuts[i] : "";
            RosieShortcutSpec sp;
            if (!rosie_shortcut_parse(cur, &sp)) continue;
            int variants = (sp.mods & ROSIE_MOD_ALT) ? 2 : 1;
            for (int v = 0; v < variants; v++) {
                char lcombo[96];
                format_hyprlua_combo(&sp, v == 1, lcombo, sizeof(lcombo));
                /* Use Lua closures (`function() ... hl.exec_cmd(...) end`) — immune to Hyprlua 0.57+
                 * HL.Dispatcher registry expiration across reloads, and notifies `_G.rosie_mark_chord`
                 * so Right Ctrl + Right Alt + <Key> works without triggering RCtrl+RAlt tap-to-toggle!
                 */
                rosie_str_append_fmt(
                    &buf,
                    "hl.bind(\"%s\", function() if _G.rosie_mark_chord then _G.rosie_mark_chord() end; hl.exec_cmd(\"%s\") end, { desc = \"Rosie %s\" })\n",
                    lcombo, meta->cli_command, meta->label
                );
            }
        }
        write_if_changed(lua_file, buf.data ? buf.data : "");
        rosie_str_clear(&buf);
        /* Do NOT auto-run `hyprctl reload` on Hyprland 0.57+ Lua — it can desync in-memory
         * Lua callback refs while the compositor is running. `rosie-shortcuts.lua` is written
         * atomically and picked up cleanly on user-triggered reload or next session.
         */
    } else {
        rosie_str_append(&buf, "# Auto-managed by Rosie (`rosie settings` -> Keys). Source from hyprland.conf.\n");
        for (int i = 0; i < ROSIE_SC_COUNT; i++) {
            const RosieShortcutMeta *meta = rosie_shortcut_meta((RosieShortcutId)i);
            const char *cur = cfg->shortcuts[i] ? cfg->shortcuts[i] : "";
            RosieShortcutSpec sp;
            if (!rosie_shortcut_parse(cur, &sp)) continue;
            int variants = (sp.mods & ROSIE_MOD_ALT) ? 2 : 1;
            for (int v = 0; v < variants; v++) {
                char mods[64], key[32];
                if (rosie_shortcut_to_hypr(&sp, v == 1, mods, sizeof(mods), key, sizeof(key))) {
                    rosie_str_append_fmt(&buf, "bindd = %s, %s, Rosie %s, exec, %s\n",
                                         mods, key, meta->label, meta->cli_command);
                }
            }
        }
        bool changed = write_if_changed(conf_file, buf.data ? buf.data : "");
        rosie_str_clear(&buf);
        if (changed) {
            const char *argv[] = { "hyprctl", "reload", NULL };
            g_spawn_sync(NULL, (char **)argv, NULL,
                         G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                         NULL, NULL, NULL, NULL, NULL, NULL);
        }
    }
}
#endif

#if ROSIE_ENABLE_SWAY
static bool sway_sc_probe(void) {
    return g_getenv("SWAYSOCK") != NULL;
}

static void sway_sc_sync(const VoxConfig *cfg) {
    const char *home = g_get_home_dir();
    if (!home || !*home) return;
    g_autofree char *path = g_build_filename(home, ".config", "sway", "rosie-shortcuts.conf", NULL);
    RosieStr buf;
    rosie_str_init(&buf, 1024);
    rosie_str_append(&buf, "# Auto-managed by Rosie (`rosie settings` -> Keys). Include from ~/.config/sway/config.\n");
    for (int i = 0; i < ROSIE_SC_COUNT; i++) {
        const RosieShortcutMeta *meta = rosie_shortcut_meta((RosieShortcutId)i);
        const char *cur = cfg->shortcuts[i] ? cfg->shortcuts[i] : "";
        RosieShortcutSpec sp;
        char combo[96];
        if (rosie_shortcut_parse(cur, &sp) && rosie_shortcut_to_sway(&sp, combo, sizeof(combo))) {
            rosie_str_append_fmt(&buf, "bindsym %s exec %s\n", combo, meta->cli_command);
        }
    }
    bool changed = write_if_changed(path, buf.data ? buf.data : "");
    rosie_str_clear(&buf);
    if (changed) {
        const char *argv[] = { "swaymsg", "reload", NULL };
        g_spawn_sync(NULL, (char **)argv, NULL,
                     G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                     NULL, NULL, NULL, NULL, NULL, NULL);
    }
}
#endif

#if ROSIE_ENABLE_NIRI
static bool niri_sc_probe(void) {
    return g_getenv("NIRI_SOCKET") != NULL;
}

static void niri_sc_sync(const VoxConfig *cfg) {
    const char *home = g_get_home_dir();
    if (!home || !*home) return;
    g_autofree char *path = g_build_filename(home, ".config", "niri", "rosie-shortcuts.kdl", NULL);
    RosieStr buf;
    rosie_str_init(&buf, 1024);
    rosie_str_append(&buf, "// Auto-managed by Rosie (`rosie settings` -> Keys). Include inside binds { }.\n");
    for (int i = 0; i < ROSIE_SC_COUNT; i++) {
        const RosieShortcutMeta *meta = rosie_shortcut_meta((RosieShortcutId)i);
        const char *cur = cfg->shortcuts[i] ? cfg->shortcuts[i] : "";
        RosieShortcutSpec sp;
        char combo[96];
        if (rosie_shortcut_parse(cur, &sp) && rosie_shortcut_to_niri(&sp, combo, sizeof(combo))) {
            /* Split CLI command tokens cleanly into KDL `spawn "a" "b" ...;` */
            g_auto(GStrv) toks = g_strsplit(meta->cli_command, " ", -1);
            rosie_str_append_fmt(&buf, "%s { spawn", combo);
            for (int t = 0; toks && toks[t]; t++) {
                if (toks[t][0]) rosie_str_append_fmt(&buf, " \"%s\"", toks[t]);
            }
            rosie_str_append(&buf, "; }\n");
        }
    }
    write_if_changed(path, buf.data ? buf.data : "");
    rosie_str_clear(&buf);
}
#endif

static bool portal_sc_probe(void) {
    return rosie_shortcut_portal_available();
}

static void portal_sc_sync(const VoxConfig *cfg) {
    /* Live daemon binds & refreshes portal shortcuts via its persistent D-Bus session. */
    rosie_shortcut_portal_start(cfg);
}

static const RosieShortcutBackend kShortcutBackends[] = {
#if ROSIE_ENABLE_HYPRLAND
    { .name = "hyprland",   .probe = hypr_sc_probe,   .sync = hypr_sc_sync,   .start_daemon = hypr_sc_sync,   .stop_daemon = NULL },
#endif
#if ROSIE_ENABLE_SWAY
    { .name = "sway",       .probe = sway_sc_probe,   .sync = sway_sc_sync,   .start_daemon = sway_sc_sync,   .stop_daemon = NULL },
#endif
#if ROSIE_ENABLE_NIRI
    { .name = "niri",       .probe = niri_sc_probe,   .sync = niri_sc_sync,   .start_daemon = niri_sc_sync,   .stop_daemon = NULL },
#endif
    { .name = "xdg-portal", .probe = portal_sc_probe, .sync = portal_sc_sync, .start_daemon = portal_sc_sync, .stop_daemon = rosie_shortcut_portal_stop },
};

static const RosieShortcutBackend *pick_shortcut_backend(void) {
    for (size_t i = 0; i < G_N_ELEMENTS(kShortcutBackends); i++) {
        if (kShortcutBackends[i].probe && kShortcutBackends[i].probe()) {
            return &kShortcutBackends[i];
        }
    }
    return NULL;
}

const char *vox_compositor_shortcuts_backend(void) {
    const RosieShortcutBackend *b = pick_shortcut_backend();
    if (!b) return "none";
#if ROSIE_ENABLE_HYPRLAND
    if (strcmp(b->name, "hyprland") == 0) {
        const char *home = g_get_home_dir();
        if (home && *home) {
            g_autofree char *lua_main = g_build_filename(home, ".config", "hypr", "hyprland.lua", NULL);
            return g_file_test(lua_main, G_FILE_TEST_EXISTS) ? "hyprland-lua" : "hyprland-conf";
        }
    }
#endif
    return b->name;
}

void vox_compositor_sync_shortcuts(const VoxConfig *cfg) {
    if (!cfg) return;
    const RosieShortcutBackend *b = pick_shortcut_backend();
    if (b && b->sync) b->sync(cfg);
}

void vox_compositor_shortcuts_daemon_start(const VoxConfig *cfg) {
    if (!cfg) return;
    const RosieShortcutBackend *b = pick_shortcut_backend();
    if (b && b->start_daemon) b->start_daemon(cfg);
}

void vox_compositor_shortcuts_daemon_stop(void) {
    rosie_shortcut_portal_stop();
}
