/* Compile-time gated Hyprland / Sway / Niri active-window adapter. */
#include "compositor.h"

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

const char *vox_compositor_name(void) {
#if VOLLY_ENABLE_HYPRLAND
    if (g_getenv("HYPRLAND_INSTANCE_SIGNATURE")) return "hyprland";
#endif
#if VOLLY_ENABLE_SWAY
    if (g_getenv("SWAYSOCK")) return "sway";
#endif
#if VOLLY_ENABLE_NIRI
    if (g_getenv("NIRI_SOCKET")) return "niri";
#endif
    return "wayland";
}

#if VOLLY_ENABLE_HYPRLAND
static bool query_hyprland(VoxWindowContext *ctx) {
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
    return true;
}
#endif

#if VOLLY_ENABLE_NIRI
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
    return true;
}
#endif

void vox_compositor_query_active(VoxWindowContext *ctx) {
    *ctx = (VoxWindowContext){ .profile = "prose" };
#if VOLLY_ENABLE_HYPRLAND
    if (g_getenv("HYPRLAND_INSTANCE_SIGNATURE") && query_hyprland(ctx)) {
        ctx->profile = classify_profile(ctx->app_class, ctx->title);
        return;
    }
#endif
#if VOLLY_ENABLE_NIRI
    if (g_getenv("NIRI_SOCKET") && query_niri(ctx)) {
        ctx->profile = classify_profile(ctx->app_class, ctx->title);
        return;
    }
#endif
}

void vox_compositor_clear(VoxWindowContext *ctx) {
    if (!ctx) return;
    g_clear_pointer(&ctx->app_class, g_free);
    g_clear_pointer(&ctx->title, g_free);
    ctx->profile = "prose";
}

void vox_compositor_set_submap(const char *submap) {
#if VOLLY_ENABLE_HYPRLAND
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
