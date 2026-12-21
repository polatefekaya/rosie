-- Hyprland 0.57+ native Lua snippet (~/.config/hypr/hyprland.lua)
-- Dual-mode dictation:
--   Hold-to-talk: Right Ctrl + Right Shift (evdev code:105 + code:62)
--   Tap-to-toggle: Right Ctrl + Right Alt / AltGr (evdev code:108)
--   Re-paste last: Ctrl + Alt + V
--   Cancel: ESC (Escape)

local vox_ptt_active = false

local function vox_ptt_start()
    if not vox_ptt_active then
        vox_ptt_active = true
        hl.exec_cmd("volly pause ptt-start")
    end
end

local function vox_ptt_stop()
    if vox_ptt_active then
        vox_ptt_active = false
        hl.exec_cmd("volly pause ptt-stop")
    end
end

local function vox_lang_switch()
    vox_ptt_active = false
    hl.exec_cmd("volly lang toggle")
end

-- Switch primary <-> secondary spoken language (Right Ctrl + Right Alt + Right Shift, any order)
hl.bind("CTRL + ALT + SHIFT + code:62",   vox_lang_switch, { submap_universal = true, desc = "Volly switch language" })
hl.bind("CTRL + ALT + SHIFT + code:108",  vox_lang_switch, { submap_universal = true, desc = "Volly switch language" })
hl.bind("CTRL + ALT + SHIFT + code:105",  vox_lang_switch, { submap_universal = true, desc = "Volly switch language" })
hl.bind("CTRL + MOD5 + SHIFT + code:62",  vox_lang_switch, { submap_universal = true, desc = "Volly switch language (AltGr)" })
hl.bind("CTRL + MOD5 + SHIFT + code:108", vox_lang_switch, { submap_universal = true, desc = "Volly switch language (AltGr)" })
hl.bind("CTRL + MOD5 + SHIFT + code:105", vox_lang_switch, { submap_universal = true, desc = "Volly switch language (AltGr)" })

hl.bind("CTRL + SHIFT + code:62",  vox_ptt_start, { desc = "Voxtype push-to-talk start" })
hl.bind("CTRL + SHIFT + code:105", vox_ptt_start, { desc = "Voxtype push-to-talk start (Shift first)" })
hl.bind("code:62",  vox_ptt_stop, { release = true, ignore_mods = true, submap_universal = true, non_consuming = true, desc = "Voxtype push-to-talk stop" })
hl.bind("code:105", vox_ptt_stop, { release = true, ignore_mods = true, submap_universal = true, non_consuming = true, desc = "Voxtype push-to-talk stop" })

hl.bind("CTRL + ALT + code:108",  hl.dsp.exec_cmd("volly pause toggle"),    { desc = "Voxtype toggle recording (US)" })
hl.bind("CTRL + MOD5 + code:108", hl.dsp.exec_cmd("volly pause toggle"),    { desc = "Voxtype toggle recording (AltGr / TR)" })
hl.bind("CTRL + code:105",        hl.dsp.exec_cmd("volly pause rctrl-tap"), { submap_universal = true, non_consuming = true, desc = "Voxtype double-tap Right Ctrl pause/resume" })
hl.bind("CTRL + ALT + E",         hl.dsp.exec_cmd("volly edit toggle"),     { desc = "Volly Voice Edit (transform selection)" })
hl.bind("CTRL + ALT + V",         hl.dsp.exec_cmd("voxtype paste-last"),      { desc = "Voxtype paste last dictation" })
hl.bind("CTRL + ALT + H",         hl.dsp.exec_cmd("volly history pick"),    { desc = "Volly interactive history picker" })

hl.define_submap("voxtype_recording", function()
    hl.bind("CTRL + ALT + code:108",  hl.dsp.exec_cmd("volly pause toggle"))
    hl.bind("CTRL + MOD5 + code:108", hl.dsp.exec_cmd("volly pause toggle"))
    hl.bind("CTRL + ALT + E",         hl.dsp.exec_cmd("volly edit toggle"))
    hl.bind("Return", function()
        if not vox_ptt_active then
            hl.exec_cmd("volly pause submit")
        end
    end)
    hl.bind("Escape", function()
        vox_ptt_active = false
        hl.exec_cmd("volly pause cancel")
        hl.dispatch(hl.dsp.submap("reset"))
    end)
end)

hl.define_submap("voxtype_suppress", function()
    for _, mod in ipairs({ "SUPER_L", "SUPER_R", "Control_L", "Control_R", "Alt_L", "Alt_R", "Shift_L", "Shift_R" }) do
        hl.bind(mod, hl.dsp.exec_cmd("true"))
    end
    hl.bind("Escape", hl.dsp.submap("reset"))
end)

hl.layer_rule({
    name         = "voxtype-hud",
    match        = { namespace = "voxtype-hud" },
    blur         = true,
    ignore_alpha = 0.83,
    no_anim      = true,
})
