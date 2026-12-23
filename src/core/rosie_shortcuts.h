/* Pure C17 Portable Keyboard Shortcut Registry, Parser & Compositor Formatter.
 *
 * ZERO GLib, ZERO GTK, ZERO OS headers — shared across Linux (Hyprland/Sway/Niri),
 * Windows (RegisterHotKey), and macOS!
 *
 * Canonical string format stored in `[shortcuts]` of config.toml:
 *   "Ctrl+Alt+M", "Ctrl+Alt+S", "Ctrl+Alt+F", "Ctrl+Alt+,", "Super+Shift+T", or "" (unbound).
 */
#ifndef ROSIE_CORE_SHORTCUTS_H
#define ROSIE_CORE_SHORTCUTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ROSIE_MOD_NONE        = 0,
    ROSIE_MOD_CTRL        = 1u << 0,
    ROSIE_MOD_ALT         = 1u << 1,
    ROSIE_MOD_SHIFT       = 1u << 2,
    ROSIE_MOD_SUPER       = 1u << 3,
    ROSIE_MOD_RCTRL_HINT  = 1u << 4, /* Display as "RCtrl" (Right Ctrl preference) */
    ROSIE_MOD_RALT_HINT   = 1u << 5, /* Display as "RAlt"  (Right Alt preference) */
    ROSIE_MOD_RSHIFT_HINT = 1u << 6, /* Display as "RShift" */
} RosieModMask;

typedef enum {
    ROSIE_SC_MEETING_HUB = 0,
    ROSIE_SC_MEETING_SUBTITLES,
    ROSIE_SC_MEETING_TRANSCRIBE,
    ROSIE_SC_MEETING_VAULT,
    ROSIE_SC_TRANSLATE,
    ROSIE_SC_EDIT,
    ROSIE_SC_HISTORY,
    ROSIE_SC_SETTINGS,
    ROSIE_SC_PASTE_LAST,
    ROSIE_SC_COUNT
} RosieShortcutId;

typedef struct {
    RosieShortcutId id;
    const char     *config_key;      /* TOML key under [shortcuts] */
    const char     *label;           /* Crisp UI label in Quick Settings */
    const char     *default_combo;   /* Default canonical combo (e.g. "Ctrl+Alt+M") */
    const char     *cli_command;     /* Command executed by compositor (e.g. "rosie meeting hub") */
} RosieShortcutMeta;

typedef struct {
    uint32_t mods;      /* RosieModMask bitmask */
    char     key[32];   /* Canonical key token: "A".."Z", "0".."9", "comma", "period", "F1".."F12", "Space", ... */
    bool     valid;
} RosieShortcutSpec;

/* Metadata table for all configurable Rosie shortcuts. */
const RosieShortcutMeta *rosie_shortcut_meta(RosieShortcutId id);
bool                     rosie_shortcut_id_from_key(const char *config_key, RosieShortcutId *out);

/* Parse a human/config combo string (e.g. "Ctrl+Alt+M", "CTRL + ALT + comma") into `out`.
 * Empty string returns false with `out->valid = false` (represents intentionally unbound).
 */
bool rosie_shortcut_parse(const char *combo, RosieShortcutSpec *out);

/* Format `spec` into canonical display/config string (e.g. "Ctrl+Alt+M" or "Ctrl+Alt+,"). */
void rosie_shortcut_format(const RosieShortcutSpec *spec, char *out, size_t cap);

/* Format `spec` into Hyprland `bind` modifier + keysym strings (e.g. mods="CTRL ALT", key="M").
 * If `altgr_variant == true` and `ROSIE_MOD_ALT` is set, emits `MOD5` instead of `ALT` so Turkish
 * AltGr keyboards work identically!
 */
bool rosie_shortcut_to_hypr(
    const RosieShortcutSpec *spec,
    bool                     altgr_variant,
    char                    *mods_out,
    size_t                   mods_cap,
    char                    *key_out,
    size_t                   key_cap
);

/* Format `spec` into XDG Desktop Portal GlobalShortcuts preferred_trigger (e.g. "<Control><Alt>m"). */
bool rosie_shortcut_to_xdg(const RosieShortcutSpec *spec, char *out, size_t cap);

/* Format `spec` into Sway `bindsym` combo (e.g. "Control+Mod1+m"). */
bool rosie_shortcut_to_sway(const RosieShortcutSpec *spec, char *out, size_t cap);

/* Format `spec` into Niri KDL keybind combo (e.g. "Ctrl+Alt+M"). */
bool rosie_shortcut_to_niri(const RosieShortcutSpec *spec, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_SHORTCUTS_H */
