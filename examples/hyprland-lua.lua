-- Hyprland 0.57+ native Lua snippet (~/.config/hypr/hyprland.lua)
-- Dual-mode dictation:
--   Hold-to-talk: Right Ctrl + Right Shift (evdev code:105 + code:62)
--   Tap-to-toggle: Right Ctrl + Right Alt / AltGr (evdev code:108)
--   Re-paste last: Ctrl + Alt + V
--   Cancel: ESC (Escape)

local vox_ptt_active = false
local rosie_ra_pending = false
local rosie_chord_used = false

function _G.rosie_mark_chord()
    rosie_chord_used = true
    rosie_ra_pending = false
end

local function rosie_ra_arm()
    if not vox_ptt_active then
        rosie_ra_pending = true
        rosie_chord_used = false
    end
end

local function rosie_ra_release()
    if rosie_ra_pending and not rosie_chord_used and not vox_ptt_active then
        rosie_ra_pending = false
        hl.exec_cmd("rosie pause toggle")
    end
    rosie_ra_pending = false
end

local function vox_ptt_start()
    rosie_ra_pending = false
    if not vox_ptt_active then
        vox_ptt_active = true
        hl.exec_cmd("rosie pause ptt-start")
    end
end

local function vox_ptt_stop()
    if vox_ptt_active then
        vox_ptt_active = false
        hl.exec_cmd("rosie pause ptt-stop")
    end
end

local function vox_lang_switch()
    vox_ptt_active = false
    _G.rosie_mark_chord()
    hl.exec_cmd("rosie lang toggle")
end

-- Switch primary <-> secondary spoken language (Right Ctrl + Right Alt + Right Shift, any order)
hl.bind("CTRL + ALT + SHIFT + code:62",   vox_lang_switch, { submap_universal = true, desc = "Rosie switch language" })
hl.bind("CTRL + ALT + SHIFT + code:108",  vox_lang_switch, { submap_universal = true, desc = "Rosie switch language" })
hl.bind("CTRL + ALT + SHIFT + code:105",  vox_lang_switch, { submap_universal = true, desc = "Rosie switch language" })
hl.bind("CTRL + MOD5 + SHIFT + code:62",  vox_lang_switch, { submap_universal = true, desc = "Rosie switch language (AltGr)" })
hl.bind("CTRL + MOD5 + SHIFT + code:108", vox_lang_switch, { submap_universal = true, desc = "Rosie switch language (AltGr)" })
hl.bind("CTRL + MOD5 + SHIFT + code:105", vox_lang_switch, { submap_universal = true, desc = "Rosie switch language (AltGr)" })

hl.bind("CTRL + SHIFT + code:62",  vox_ptt_start, { desc = "Rosie push-to-talk start" })
hl.bind("CTRL + SHIFT + code:105", vox_ptt_start, { desc = "Rosie push-to-talk start (Shift first)" })
hl.bind("code:62",  vox_ptt_stop, { release = true, ignore_mods = true, submap_universal = true, non_consuming = true, desc = "Rosie push-to-talk stop" })
hl.bind("code:105", function() vox_ptt_stop(); rosie_ra_release() end, { release = true, ignore_mods = true, submap_universal = true, non_consuming = true, desc = "Rosie RCtrl release (PTT/toggle)" })
hl.bind("code:108", rosie_ra_release, { release = true, ignore_mods = true, submap_universal = true, non_consuming = true, desc = "Rosie RAlt release (tap-to-toggle)" })

-- Tap-to-toggle (Right Ctrl + Right Alt / AltGr): arms on press, fires on release ONLY if no 3rd shortcut key was pressed!
hl.bind("CTRL + ALT + code:108",  rosie_ra_arm, { submap_universal = true, non_consuming = true, desc = "Rosie toggle arm (RAlt US)" })
hl.bind("CTRL + MOD5 + code:108", rosie_ra_arm, { submap_universal = true, non_consuming = true, desc = "Rosie toggle arm (RAlt TR/AltGr)" })
hl.bind("CTRL + ALT + code:105",  rosie_ra_arm, { submap_universal = true, non_consuming = true, desc = "Rosie toggle arm (RCtrl US)" })
hl.bind("CTRL + MOD5 + code:105", rosie_ra_arm, { submap_universal = true, non_consuming = true, desc = "Rosie toggle arm (RCtrl TR/AltGr)" })
hl.bind("CTRL + code:105",        function() hl.exec_cmd("rosie pause rctrl-tap") end, { submap_universal = true, non_consuming = true, desc = "Rosie double-tap Right Ctrl pause/resume" })

-- Dynamic Rosie shortcuts (managed live from `rosie settings` -> Keys; sourced BEFORE submaps!)
pcall(dofile, (os.getenv("HOME") or "") .. "/.config/hypr/rosie-shortcuts.lua")

hl.define_submap("rosie_recording", function()
    hl.bind("CTRL + ALT + E",         function() _G.rosie_mark_chord(); hl.exec_cmd("rosie edit toggle") end)
    hl.bind("CTRL + MOD5 + E",        function() _G.rosie_mark_chord(); hl.exec_cmd("rosie edit toggle") end)
    hl.bind("Return", function()
        if not vox_ptt_active then
            hl.exec_cmd("rosie pause submit")
        end
    end)
    hl.bind("Escape", function()
        vox_ptt_active = false
        rosie_ra_pending = false
        hl.exec_cmd("rosie pause cancel")
        hl.dispatch(hl.dsp.submap("reset"))
    end)
end)

hl.define_submap("rosie_suppress", function()
    for _, mod in ipairs({ "SUPER_L", "SUPER_R", "Control_L", "Control_R", "Alt_L", "Alt_R", "Shift_L", "Shift_R" }) do
        hl.bind(mod, hl.dsp.exec_cmd("true"))
    end
    hl.bind("Escape", hl.dsp.submap("reset"))
end)

hl.layer_rule({
    name         = "rosie-hud",
    match        = { namespace = "rosie-hud" },
    blur         = true,
    ignore_alpha = 0.83,
    no_anim      = true,
})
