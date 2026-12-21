"""GTK4 + gtk4-layer-shell floating ambient-glow overlay HUD."""

import json
import math
import re
import time

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
gi.require_version("Gtk4LayerShell", "1.0")
from gi.repository import Gdk, GLib, Gtk, Gtk4LayerShell, Pango  # noqa: E402

from .physics import Spring
from .render import (
    draw_ambient_glow,
    draw_glyph,
    draw_volume_bar,
    draw_waveform,
    draw_wavy_progress,
)
from .streams import (
    LAST_NOTICE_PATH,
    LAST_TEXT_PATH,
    AudioStreamState,
    file_mtime,
    load_max_duration_secs,
    read_text_file,
    start_audio_follower,
    start_status_follower,
)
from .theme import COLORS_CONF_PATH, build_css, load_m3_tokens

NUM_BARS = 26


class VoxglowHud(Gtk.Application):
    """Borderless floating Wayland overlay with ambient glow painted behind the pill."""

    def __init__(self):
        super().__init__(application_id="io.github.voxglow.Hud")
        self.tokens, self.rgb = load_m3_tokens()
        self.colors_mtime = file_mtime(COLORS_CONF_PATH)
        self.max_duration_secs = load_max_duration_secs()

        self.css_provider = None
        self.win = None
        self.glow_area = None
        self.shell = None
        self.glyph_area = None
        self.timer_label = None
        self.status_label = None
        self.wave_area = None
        self.vol_area = None
        self.chip_label = None
        self.msg_label = None
        self.warn_label = None
        self.progress_area = None

        self.daemon_state = "idle"
        self.display_mode = "hidden"  # hidden | recording | transcribing | done | warning
        self.mode_started_at = 0.0
        self.record_started_at = 0.0
        self.auto_hide_duration = 0.0
        self.transcribe_start_mtime = 0.0
        self.last_notice_mtime = file_mtime(LAST_NOTICE_PATH)

        self.opacity_spring = Spring(0.0, stiffness=210.0, damping=24.0)
        self.target_opacity = 0.0
        self.anim_time = 0.0

        self.audio = AudioStreamState(num_bars=NUM_BARS)
        self.bar_springs = [Spring(0.08, stiffness=330.0, damping=22.0) for _ in range(NUM_BARS)]
        self.vol_spring = Spring(0.0, stiffness=250.0, damping=21.0)
        self.peak_vol = 0.0

    def _reload_colors_if_changed(self) -> None:
        mt = file_mtime(COLORS_CONF_PATH)
        if mt > self.colors_mtime and self.css_provider is not None:
            self.colors_mtime = mt
            self.tokens, self.rgb = load_m3_tokens()
            self.css_provider.load_from_string(build_css(self.tokens, self.rgb))

    def do_activate(self) -> None:
        self.css_provider = Gtk.CssProvider()
        self.css_provider.load_from_string(build_css(self.tokens, self.rgb))
        Gtk.StyleContext.add_provider_for_display(
            Gdk.Display.get_default(),
            self.css_provider,
            Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION,
        )

        self.win = Gtk.ApplicationWindow(application=self)
        self.win.set_decorated(False)
        self.win.set_resizable(False)
        self.win.set_focusable(False)

        Gtk4LayerShell.init_for_window(self.win)
        Gtk4LayerShell.set_namespace(self.win, "voxtype-hud")
        Gtk4LayerShell.set_layer(self.win, Gtk4LayerShell.Layer.OVERLAY)
        Gtk4LayerShell.set_anchor(self.win, Gtk4LayerShell.Edge.BOTTOM, True)
        Gtk4LayerShell.set_margin(self.win, Gtk4LayerShell.Edge.BOTTOM, 6)
        Gtk4LayerShell.set_keyboard_mode(self.win, Gtk4LayerShell.KeyboardMode.NONE)
        Gtk4LayerShell.set_exclusive_zone(self.win, -1)

        # Gtk.Overlay lets the ambient glow canvas paint literally BEHIND the floating pill
        overlay = Gtk.Overlay()

        self.glow_area = Gtk.DrawingArea()
        self.glow_area.set_hexpand(True)
        self.glow_area.set_vexpand(True)
        self.glow_area.set_draw_func(self._on_draw_glow)
        overlay.set_child(self.glow_area)

        # Padding wrapper gives the diffused ambient aura room to breathe around the pill
        wrapper = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        wrapper.set_margin_top(26)
        wrapper.set_margin_bottom(22)
        wrapper.set_margin_start(36)
        wrapper.set_margin_end(36)
        wrapper.set_halign(Gtk.Align.CENTER)
        wrapper.set_valign(Gtk.Align.CENTER)

        self.shell = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0)
        self.shell.add_css_class("hud-shell")

        top_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=12)
        top_row.set_valign(Gtk.Align.CENTER)

        self.glyph_area = Gtk.DrawingArea()
        self.glyph_area.set_content_width(24)
        self.glyph_area.set_content_height(24)
        self.glyph_area.set_valign(Gtk.Align.CENTER)
        self.glyph_area.set_draw_func(self._on_draw_glyph)

        self.timer_label = Gtk.Label(label="0:00")
        self.timer_label.add_css_class("hud-timer")
        self.timer_label.set_valign(Gtk.Align.CENTER)

        self.status_label = Gtk.Label(label="")
        self.status_label.add_css_class("hud-status")
        self.status_label.set_valign(Gtk.Align.CENTER)
        self.status_label.set_visible(False)

        self.wave_area = Gtk.DrawingArea()
        self.wave_area.set_content_width(184)
        self.wave_area.set_content_height(30)
        self.wave_area.set_valign(Gtk.Align.CENTER)
        self.wave_area.set_draw_func(self._on_draw_waveform)

        self.vol_area = Gtk.DrawingArea()
        self.vol_area.set_content_width(52)
        self.vol_area.set_content_height(10)
        self.vol_area.set_valign(Gtk.Align.CENTER)
        self.vol_area.set_draw_func(self._on_draw_volume)

        self.chip_label = Gtk.Label(label="F12")
        self.chip_label.add_css_class("hud-chip")
        self.chip_label.set_valign(Gtk.Align.CENTER)

        top_row.append(self.glyph_area)
        top_row.append(self.timer_label)
        top_row.append(self.status_label)
        top_row.append(self.wave_area)
        top_row.append(self.vol_area)
        top_row.append(self.chip_label)

        self.msg_label = Gtk.Label(label="")
        self.msg_label.add_css_class("hud-message")
        self.msg_label.set_wrap(True)
        self.msg_label.set_wrap_mode(Pango.WrapMode.WORD_CHAR)
        self.msg_label.set_max_width_chars(60)
        self.msg_label.set_lines(4)
        self.msg_label.set_ellipsize(Pango.EllipsizeMode.END)
        self.msg_label.set_xalign(0.0)
        self.msg_label.set_visible(False)

        self.warn_label = Gtk.Label(label="")
        self.warn_label.add_css_class("hud-warning-banner")
        self.warn_label.set_wrap(True)
        self.warn_label.set_wrap_mode(Pango.WrapMode.WORD_CHAR)
        self.warn_label.set_max_width_chars(56)
        self.warn_label.set_xalign(0.0)
        self.warn_label.set_visible(False)

        self.progress_area = Gtk.DrawingArea()
        self.progress_area.set_content_height(8)
        self.progress_area.set_hexpand(True)
        self.progress_area.set_margin_top(8)
        self.progress_area.set_draw_func(self._on_draw_progress)
        self.progress_area.set_visible(False)

        self.shell.append(top_row)
        self.shell.append(self.msg_label)
        self.shell.append(self.warn_label)
        self.shell.append(self.progress_area)

        wrapper.append(self.shell)
        overlay.add_overlay(wrapper)
        overlay.set_measure_overlay(wrapper, True)
        overlay.set_clip_overlay(wrapper, False)

        self.win.set_child(overlay)
        self.win.set_opacity(0.0)
        self.win.set_visible(False)

        start_status_follower(lambda s: GLib.idle_add(self._on_daemon_state, s))
        start_audio_follower(self.audio)
        GLib.timeout_add(16, self._frame_tick)

    def _set_mode_css(self, mode: str) -> None:
        for cls in ("recording", "transcribing", "done", "warning"):
            self.shell.remove_css_class(cls)
            self.status_label.remove_css_class(cls)
        if mode in ("recording", "transcribing", "done", "warning"):
            self.shell.add_css_class(mode)
            self.status_label.add_css_class(mode)

    def _show_warning(self, title: str, detail: str, duration: float = 4.2) -> None:
        self.display_mode = "warning"
        self.mode_started_at = time.monotonic()
        self.auto_hide_duration = duration
        self._set_mode_css("warning")
        self.timer_label.set_visible(False)
        self.status_label.set_text(title or "Notice")
        self.status_label.set_visible(True)
        self.wave_area.set_visible(False)
        self.vol_area.set_visible(False)
        self.chip_label.set_visible(False)
        self.msg_label.set_visible(False)
        if detail:
            self.warn_label.set_text(detail)
            self.warn_label.set_visible(True)
        else:
            self.warn_label.set_visible(False)
        self.progress_area.set_visible(True)
        self.target_opacity = 1.0
        self.win.set_visible(True)

    def _poll_routed_notice(self) -> None:
        mtime = file_mtime(LAST_NOTICE_PATH)
        if mtime <= self.last_notice_mtime:
            return
        self.last_notice_mtime = mtime
        raw = read_text_file(LAST_NOTICE_PATH)
        if not raw:
            return
        try:
            notice = json.loads(raw)
        except json.JSONDecodeError:
            return
        summary = (notice.get("summary") or "").strip()
        body = (notice.get("body") or "").strip()
        if not summary and not body:
            return
        body_clean = re.sub(r"\s*To record longer:.*$", "", body).strip()
        if self.display_mode in ("recording", "transcribing"):
            self.warn_label.set_text(body_clean or summary)
            self.warn_label.set_visible(True)
        else:
            self._show_warning(summary or "Notice", body_clean, duration=4.2)

    def _on_daemon_state(self, new_state: str) -> bool:
        prev = self.daemon_state
        self.daemon_state = new_state
        now = time.monotonic()
        self._reload_colors_if_changed()

        if new_state == "recording":
            self.max_duration_secs = load_max_duration_secs()
            self.display_mode = "recording"
            self.record_started_at = now
            self.mode_started_at = now
            self.auto_hide_duration = 0.0
            self.transcribe_start_mtime = file_mtime(LAST_TEXT_PATH)
            self.audio.reset()
            for sp in self.bar_springs:
                sp.reset(0.08)
            self.vol_spring.reset(0.0)
            self.peak_vol = 0.0

            self._set_mode_css("recording")
            self.timer_label.set_text("0:00")
            self.timer_label.remove_css_class("warn-near")
            self.timer_label.set_visible(True)
            self.status_label.set_visible(False)
            self.wave_area.set_visible(True)
            self.vol_area.set_visible(True)
            self.chip_label.set_visible(True)
            self.msg_label.set_visible(False)
            self.warn_label.set_visible(False)
            self.progress_area.set_visible(False)
            self.target_opacity = 1.0
            self.win.set_visible(True)

        elif new_state == "transcribing":
            self.display_mode = "transcribing"
            self.mode_started_at = now
            self.auto_hide_duration = 0.0
            self._set_mode_css("transcribing")
            self.timer_label.set_visible(False)
            self.status_label.set_text("Transcribing")
            self.status_label.set_visible(True)
            self.wave_area.set_visible(True)
            self.vol_area.set_visible(False)
            self.chip_label.set_visible(False)
            self.msg_label.set_visible(False)
            self.progress_area.set_visible(False)
            self.target_opacity = 1.0
            self.win.set_visible(True)

        elif new_state == "idle":
            if prev == "transcribing":
                mtime = file_mtime(LAST_TEXT_PATH)
                text = read_text_file(LAST_TEXT_PATH) if mtime > self.transcribe_start_mtime else ""
                if text:
                    self.display_mode = "done"
                    self.mode_started_at = now
                    self.auto_hide_duration = 4.0
                    self._set_mode_css("done")
                    self.timer_label.set_visible(False)
                    self.status_label.set_text("Dictated")
                    self.status_label.set_visible(True)
                    self.wave_area.set_visible(False)
                    self.vol_area.set_visible(False)
                    self.chip_label.set_visible(False)
                    self.warn_label.set_visible(False)
                    self.msg_label.set_text(text)
                    self.msg_label.set_visible(True)
                    self.progress_area.set_visible(True)
                    self.target_opacity = 1.0
                    self.win.set_visible(True)
                elif self.display_mode != "warning":
                    self.target_opacity = 0.0
            elif self.display_mode not in ("done", "warning"):
                self.target_opacity = 0.0
        else:
            self.target_opacity = 0.0

        return False

    def _frame_tick(self) -> bool:
        dt = 0.016
        self.anim_time += dt
        now = time.monotonic()

        self._poll_routed_notice()

        if self.display_mode in ("done", "warning") and self.auto_hide_duration > 0:
            if (now - self.mode_started_at) >= self.auto_hide_duration:
                self.target_opacity = 0.0

        op = self.opacity_spring.step(self.target_opacity, dt)
        clamped = max(0.0, min(1.0, op))
        if self.target_opacity == 0.0 and clamped <= 0.015 and abs(self.opacity_spring.velocity) < 0.2:
            self.opacity_spring.reset(0.0)
            if self.win.get_visible():
                self.win.set_opacity(0.0)
                self.win.set_visible(False)
                self.display_mode = "hidden"
            return True

        if not self.win.get_visible():
            return True

        self.win.set_opacity(clamped)
        self.glow_area.queue_draw()

        if self.display_mode == "recording":
            elapsed = max(0.0, now - self.record_started_at)
            mins = int(elapsed) // 60
            secs = int(elapsed) % 60
            self.timer_label.set_text(f"{mins}:{secs:02d}")

            remaining = self.max_duration_secs - elapsed
            if 0 < remaining <= 15:
                self.timer_label.add_css_class("warn-near")
                self.warn_label.set_text(f"Recording limit in {int(math.ceil(remaining))}s")
                self.warn_label.set_visible(True)
            elif remaining <= 0:
                self.timer_label.add_css_class("warn-near")
                self.warn_label.set_text("Recording limit reached — transcribing")
                self.warn_label.set_visible(True)

            samples, db = self.audio.snapshot()
            for i in range(NUM_BARS):
                pos = (i / (NUM_BARS - 1)) * 2.0 - 1.0
                envelope = 0.58 + 0.42 * math.cos(pos * math.pi * 0.48)
                target = max(0.08, min(1.0, samples[i] * envelope))
                val = self.bar_springs[i].step(target, dt)
                self.bar_springs[i].value = max(0.06, min(1.05, val))

            vol_target = max(0.0, min(1.0, (db + 58.0) / 50.0))
            v = max(0.0, min(1.0, self.vol_spring.step(vol_target, dt)))
            self.vol_spring.value = v
            self.peak_vol = v if v > self.peak_vol else max(v, self.peak_vol - 0.009)

            self.glyph_area.queue_draw()
            self.wave_area.queue_draw()
            self.vol_area.queue_draw()

        elif self.display_mode == "transcribing":
            self.glyph_area.queue_draw()
            self.wave_area.queue_draw()

        elif self.display_mode in ("done", "warning"):
            self.glyph_area.queue_draw()
            self.progress_area.queue_draw()

        return True

    def _on_draw_glow(self, _area, cr, w, h):
        draw_ambient_glow(cr, w, h, self.display_mode, self.anim_time, self.vol_spring.value, self.rgb)

    def _on_draw_glyph(self, _area, cr, w, h):
        draw_glyph(cr, w, h, self.display_mode, self.anim_time, self.vol_spring.value, self.rgb)

    def _on_draw_waveform(self, _area, cr, w, h):
        draw_waveform(
            cr,
            w,
            h,
            self.display_mode,
            self.anim_time,
            [sp.value for sp in self.bar_springs],
            self.rgb,
        )

    def _on_draw_volume(self, _area, cr, w, h):
        draw_volume_bar(cr, w, h, self.vol_spring.value, self.peak_vol, self.rgb)

    def _on_draw_progress(self, _area, cr, w, h):
        if self.auto_hide_duration <= 0:
            return
        frac = 1.0 - (time.monotonic() - self.mode_started_at) / self.auto_hide_duration
        draw_wavy_progress(cr, w, h, frac, self.anim_time, self.display_mode, self.rgb)


def main() -> int:
    app = VoxglowHud()
    return app.run(None)
