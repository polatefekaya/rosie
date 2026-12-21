"""GTK4 + gtk4-layer-shell 9-position ambient-glow overlay HUD."""

import argparse
import json
import math
import re
import sys
import time

import cairo
import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
gi.require_version("Gtk4LayerShell", "1.0")
from gi.repository import Gdk, GLib, Gtk, Gtk4LayerShell, Pango  # noqa: E402

from .config import CONFIG_PATH, VALID_PALETTES, VALID_POSITIONS, load_config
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
    PAUSE_BUFFER_PATH,
    AudioStreamState,
    file_mtime,
    is_paused,
    load_max_duration_secs,
    read_text_file,
    start_audio_follower,
    start_status_follower,
)
from .theme import COLORS_CONF_PATH, build_css, load_m3_tokens

NUM_BARS = 26
HORIZ_STRIP_HEIGHT_PX = 190
VERT_STRIP_WIDTH_PX = 560


class VoxglowHud(Gtk.Application):
    """9-position anchorable Wayland overlay with vibrant edge-aware multi-color glow."""

    def __init__(
        self,
        config_path: str = CONFIG_PATH,
        position_override: str | None = None,
        palette_override: str | None = None,
    ):
        super().__init__(application_id="io.github.voxglow.Hud")
        self.config_path = config_path
        self.position_override = position_override
        self.palette_override = palette_override

        self.cfg = load_config(config_path, position_override, palette_override)
        self.config_mtime = file_mtime(config_path)
        self.tokens, self.rgb = load_m3_tokens()
        self.colors_mtime = file_mtime(COLORS_CONF_PATH)
        self.max_duration_secs = load_max_duration_secs()

        self.css_provider = None
        self.win = None
        self.overlay = None
        self.glow_area = None
        self.wrapper = None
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
        self.display_mode = "hidden"  # hidden | recording | paused | transcribing | done | warning
        self.mode_started_at = 0.0
        self.record_started_at = 0.0
        self.accumulated_secs = 0.0
        self.auto_hide_duration = 0.0
        self.transcribe_start_mtime = 0.0
        self.last_notice_mtime = file_mtime(LAST_NOTICE_PATH)
        self.last_pause_buf_mtime = file_mtime(PAUSE_BUFFER_PATH)

        self.opacity_spring = Spring(0.0, stiffness=210.0, damping=24.0)
        self.target_opacity = 0.0
        self.anim_time = 0.0

        self.audio = AudioStreamState(num_bars=NUM_BARS)
        self.bar_springs = [Spring(0.08, stiffness=330.0, damping=22.0) for _ in range(NUM_BARS)]
        self.vol_spring = Spring(0.0, stiffness=250.0, damping=21.0)
        self.peak_vol = 0.0

    def _reload_runtime_configs(self) -> None:
        mt_colors = file_mtime(COLORS_CONF_PATH)
        if mt_colors > self.colors_mtime and self.css_provider is not None:
            self.colors_mtime = mt_colors
            self.tokens, self.rgb = load_m3_tokens()
            self.css_provider.load_from_string(build_css(self.tokens, self.rgb))

        mt_cfg = file_mtime(self.config_path)
        if mt_cfg > self.config_mtime:
            self.config_mtime = mt_cfg
            old_pos = self.cfg.position
            self.cfg = load_config(self.config_path, self.position_override, self.palette_override)
            if self.win is not None and self.cfg.position != old_pos:
                self._apply_position_layout()

    def _apply_click_through(self, *_args) -> None:
        if self.win is None:
            return
        surface = self.win.get_surface()
        if surface is not None:
            surface.set_input_region(cairo.Region())

    def _apply_position_layout(self) -> None:
        """Configure Wayland layer-shell anchors and pill alignment for all 9 positions."""
        pos = self.cfg.position
        em = self.cfg.edge_margin_px
        sm = self.cfg.side_margin_px

        # Reset all 4 edge anchors and margins first
        for edge in (
            Gtk4LayerShell.Edge.TOP,
            Gtk4LayerShell.Edge.BOTTOM,
            Gtk4LayerShell.Edge.LEFT,
            Gtk4LayerShell.Edge.RIGHT,
        ):
            Gtk4LayerShell.set_anchor(self.win, edge, False)
            Gtk4LayerShell.set_margin(self.win, edge, 0)

        self.wrapper.set_margin_top(0)
        self.wrapper.set_margin_bottom(0)
        self.wrapper.set_margin_start(0)
        self.wrapper.set_margin_end(0)

        if pos.startswith("bottom"):
            Gtk4LayerShell.set_anchor(self.win, Gtk4LayerShell.Edge.BOTTOM, True)
            Gtk4LayerShell.set_anchor(self.win, Gtk4LayerShell.Edge.LEFT, True)
            Gtk4LayerShell.set_anchor(self.win, Gtk4LayerShell.Edge.RIGHT, True)
            self.overlay.set_size_request(-1, HORIZ_STRIP_HEIGHT_PX)
            self.glow_area.set_content_width(0)
            self.glow_area.set_content_height(HORIZ_STRIP_HEIGHT_PX)
            self.win.set_default_size(-1, HORIZ_STRIP_HEIGHT_PX)
            self.wrapper.set_valign(Gtk.Align.END)
            self.wrapper.set_margin_bottom(em)
            if pos == "bottom-left":
                self.wrapper.set_halign(Gtk.Align.START)
                self.wrapper.set_margin_start(sm)
            elif pos == "bottom-right":
                self.wrapper.set_halign(Gtk.Align.END)
                self.wrapper.set_margin_end(sm)
            else:
                self.wrapper.set_halign(Gtk.Align.CENTER)

        elif pos.startswith("top"):
            Gtk4LayerShell.set_anchor(self.win, Gtk4LayerShell.Edge.TOP, True)
            Gtk4LayerShell.set_anchor(self.win, Gtk4LayerShell.Edge.LEFT, True)
            Gtk4LayerShell.set_anchor(self.win, Gtk4LayerShell.Edge.RIGHT, True)
            self.overlay.set_size_request(-1, HORIZ_STRIP_HEIGHT_PX)
            self.glow_area.set_content_width(0)
            self.glow_area.set_content_height(HORIZ_STRIP_HEIGHT_PX)
            self.win.set_default_size(-1, HORIZ_STRIP_HEIGHT_PX)
            self.wrapper.set_valign(Gtk.Align.START)
            self.wrapper.set_margin_top(em)
            if pos == "top-left":
                self.wrapper.set_halign(Gtk.Align.START)
                self.wrapper.set_margin_start(sm)
            elif pos == "top-right":
                self.wrapper.set_halign(Gtk.Align.END)
                self.wrapper.set_margin_end(sm)
            else:
                self.wrapper.set_halign(Gtk.Align.CENTER)

        elif pos == "center-left":
            Gtk4LayerShell.set_anchor(self.win, Gtk4LayerShell.Edge.LEFT, True)
            Gtk4LayerShell.set_anchor(self.win, Gtk4LayerShell.Edge.TOP, True)
            Gtk4LayerShell.set_anchor(self.win, Gtk4LayerShell.Edge.BOTTOM, True)
            self.overlay.set_size_request(VERT_STRIP_WIDTH_PX, -1)
            self.glow_area.set_content_width(VERT_STRIP_WIDTH_PX)
            self.glow_area.set_content_height(0)
            self.win.set_default_size(VERT_STRIP_WIDTH_PX, -1)
            self.wrapper.set_halign(Gtk.Align.START)
            self.wrapper.set_valign(Gtk.Align.CENTER)
            self.wrapper.set_margin_start(em)

        elif pos == "center-right":
            Gtk4LayerShell.set_anchor(self.win, Gtk4LayerShell.Edge.RIGHT, True)
            Gtk4LayerShell.set_anchor(self.win, Gtk4LayerShell.Edge.TOP, True)
            Gtk4LayerShell.set_anchor(self.win, Gtk4LayerShell.Edge.BOTTOM, True)
            self.overlay.set_size_request(VERT_STRIP_WIDTH_PX, -1)
            self.glow_area.set_content_width(VERT_STRIP_WIDTH_PX)
            self.glow_area.set_content_height(0)
            self.win.set_default_size(VERT_STRIP_WIDTH_PX, -1)
            self.wrapper.set_halign(Gtk.Align.END)
            self.wrapper.set_valign(Gtk.Align.CENTER)
            self.wrapper.set_margin_end(em)

        else:  # "center"
            for edge in (
                Gtk4LayerShell.Edge.TOP,
                Gtk4LayerShell.Edge.BOTTOM,
                Gtk4LayerShell.Edge.LEFT,
                Gtk4LayerShell.Edge.RIGHT,
            ):
                Gtk4LayerShell.set_anchor(self.win, edge, True)
            self.overlay.set_size_request(-1, -1)
            self.glow_area.set_content_width(0)
            self.glow_area.set_content_height(0)
            self.win.set_default_size(-1, -1)
            self.wrapper.set_halign(Gtk.Align.CENTER)
            self.wrapper.set_valign(Gtk.Align.CENTER)

    def _pill_center(self, canvas_w: float, canvas_h: float) -> tuple[float, float, float, float]:
        pw = float(self.shell.get_width() or 420)
        ph = float(self.shell.get_height() or 52)
        ok, rect = self.shell.compute_bounds(self.glow_area)
        if ok and rect.get_width() > 1:
            return (
                rect.get_x() + rect.get_width() / 2.0,
                rect.get_y() + rect.get_height() / 2.0,
                rect.get_width(),
                rect.get_height(),
            )
        # Fallback before first allocation
        pos = self.cfg.position
        sm = self.cfg.side_margin_px
        em = self.cfg.edge_margin_px
        cx = canvas_w / 2.0
        if pos.endswith("-left"):
            cx = sm + pw / 2.0
        elif pos.endswith("-right"):
            cx = canvas_w - sm - pw / 2.0
        cy = canvas_h / 2.0
        if pos.startswith("bottom"):
            cy = canvas_h - em - ph / 2.0
        elif pos.startswith("top"):
            cy = em + ph / 2.0
        return cx, cy, pw, ph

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
        self.win.set_resizable(True)
        self.win.set_focusable(False)
        self.win.connect("map", self._apply_click_through)
        self.win.connect("realize", self._apply_click_through)

        Gtk4LayerShell.init_for_window(self.win)
        Gtk4LayerShell.set_namespace(self.win, "voxtype-hud")
        Gtk4LayerShell.set_layer(self.win, Gtk4LayerShell.Layer.OVERLAY)
        Gtk4LayerShell.set_keyboard_mode(self.win, Gtk4LayerShell.KeyboardMode.NONE)
        Gtk4LayerShell.set_exclusive_zone(self.win, -1)

        self.overlay = Gtk.Overlay()

        self.glow_area = Gtk.DrawingArea()
        self.glow_area.set_hexpand(True)
        self.glow_area.set_vexpand(True)
        self.glow_area.set_draw_func(self._on_draw_glow)
        self.overlay.set_child(self.glow_area)

        self.wrapper = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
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
        self.vol_area.set_content_width(54)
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
        self.msg_label.set_max_width_chars(62)
        self.msg_label.set_lines(3)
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

        self.wrapper.append(self.shell)
        self.overlay.add_overlay(self.wrapper)
        self.overlay.set_clip_overlay(self.wrapper, False)

        self._apply_position_layout()

        self.win.set_child(self.overlay)
        self.win.set_opacity(0.0)
        self.win.set_visible(False)

        start_status_follower(lambda s: GLib.idle_add(self._on_daemon_state, s))
        start_audio_follower(self.audio)
        GLib.timeout_add(16, self._frame_tick)

    def _set_mode_css(self, mode: str) -> None:
        for cls in ("recording", "paused", "transcribing", "done", "warning"):
            self.shell.remove_css_class(cls)
            self.status_label.remove_css_class(cls)
        if mode in ("recording", "paused", "transcribing", "done", "warning"):
            self.shell.add_css_class(mode)
            self.status_label.add_css_class(mode)

    def _enter_paused_view(self) -> None:
        now = time.monotonic()
        if self.display_mode == "recording":
            self.accumulated_secs += max(0.0, now - self.record_started_at)
        self.display_mode = "paused"
        self.mode_started_at = now
        self.auto_hide_duration = 0.0
        self._set_mode_css("paused")

        mins = int(self.accumulated_secs) // 60
        secs = int(self.accumulated_secs) % 60
        self.timer_label.set_text(f"{mins}:{secs:02d}")
        self.timer_label.remove_css_class("warn-near")
        self.timer_label.set_visible(True)

        self.status_label.set_text("Paused")
        self.status_label.set_visible(True)
        self.wave_area.set_visible(False)
        self.vol_area.set_visible(False)
        self.chip_label.set_text("2× RCtrl resume")
        self.chip_label.set_visible(True)
        self.warn_label.set_visible(False)
        self.progress_area.set_visible(False)

        buffered = read_text_file(PAUSE_BUFFER_PATH)
        if buffered:
            self.msg_label.set_text(buffered)
            self.msg_label.set_visible(True)
        else:
            self.msg_label.set_visible(False)

        self.target_opacity = 1.0
        self.win.set_visible(True)
        self._apply_click_through()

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
        self._apply_click_through()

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
        self._reload_runtime_configs()

        if new_state == "recording":
            resuming = (self.display_mode == "paused") or bool(read_text_file(PAUSE_BUFFER_PATH))
            if not resuming:
                self.accumulated_secs = 0.0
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
            mins = int(self.accumulated_secs) // 60
            secs = int(self.accumulated_secs) % 60
            self.timer_label.set_text(f"{mins}:{secs:02d}")
            self.timer_label.remove_css_class("warn-near")
            self.timer_label.set_visible(True)
            self.status_label.set_visible(False)
            self.wave_area.set_visible(True)
            self.vol_area.set_visible(True)
            self.chip_label.set_text("F12")
            self.chip_label.set_visible(True)
            self.msg_label.set_visible(False)
            self.warn_label.set_visible(False)
            self.progress_area.set_visible(False)
            self.target_opacity = 1.0
            self.win.set_visible(True)
            self._apply_click_through()

        elif new_state == "transcribing":
            if is_paused():
                self._enter_paused_view()
                return False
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
            self._apply_click_through()

        elif new_state == "idle":
            if is_paused():
                self._enter_paused_view()
                return False
            self.accumulated_secs = 0.0
            if prev == "transcribing":
                mtime = file_mtime(LAST_TEXT_PATH)
                text = read_text_file(LAST_TEXT_PATH) if mtime > self.transcribe_start_mtime else ""
                if text:
                    self.display_mode = "done"
                    self.mode_started_at = now
                    self.auto_hide_duration = self.cfg.auto_hide_secs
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
                    self._apply_click_through()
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

        if self.display_mode == "paused":
            if not is_paused() and self.daemon_state == "idle":
                self.accumulated_secs = 0.0
                self.target_opacity = 0.0
            else:
                mt = file_mtime(PAUSE_BUFFER_PATH)
                if mt > self.last_pause_buf_mtime:
                    self.last_pause_buf_mtime = mt
                    buffered = read_text_file(PAUSE_BUFFER_PATH)
                    if buffered:
                        self.msg_label.set_text(buffered)
                        self.msg_label.set_visible(True)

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
            seg_elapsed = max(0.0, now - self.record_started_at)
            total_elapsed = self.accumulated_secs + seg_elapsed
            mins = int(total_elapsed) // 60
            secs = int(total_elapsed) % 60
            self.timer_label.set_text(f"{mins}:{secs:02d}")

            remaining = self.max_duration_secs - seg_elapsed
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

        elif self.display_mode in ("transcribing", "paused"):
            self.glyph_area.queue_draw()
            if self.display_mode == "transcribing":
                self.wave_area.queue_draw()

        elif self.display_mode in ("done", "warning"):
            self.glyph_area.queue_draw()
            self.progress_area.queue_draw()

        return True

    def _on_draw_glow(self, _area, cr, w, h):
        pcx, pcy, pw, ph = self._pill_center(w, h)
        draw_ambient_glow(
            cr,
            w,
            h,
            self.display_mode,
            self.anim_time,
            self.vol_spring.value,
            self.rgb,
            position=self.cfg.position,
            palette_name=self.cfg.palette,
            custom_colors=self.cfg.custom_colors,
            intensity=self.cfg.glow_intensity,
            pill_width=pw,
            pill_height=ph,
            pill_cx=pcx,
            pill_cy=pcy,
        )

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
            palette_name=self.cfg.palette,
            custom_colors=self.cfg.custom_colors,
        )

    def _on_draw_volume(self, _area, cr, w, h):
        draw_volume_bar(
            cr,
            w,
            h,
            self.vol_spring.value,
            self.peak_vol,
            self.rgb,
            palette_name=self.cfg.palette,
            custom_colors=self.cfg.custom_colors,
        )

    def _on_draw_progress(self, _area, cr, w, h):
        if self.auto_hide_duration <= 0:
            return
        frac = 1.0 - (time.monotonic() - self.mode_started_at) / self.auto_hide_duration
        draw_wavy_progress(cr, w, h, frac, self.anim_time, self.display_mode, self.rgb)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="voxglow",
        description="Ambient-glow Wayland overlay HUD for Voxtype.",
    )
    parser.add_argument("--config", default=CONFIG_PATH, help="Path to voxglow config.toml")
    parser.add_argument("--position", choices=VALID_POSITIONS, help="Anchor position on screen")
    parser.add_argument("--palette", choices=VALID_PALETTES, help="Glow color palette")
    args = parser.parse_args(argv)

    app = VoxglowHud(
        config_path=args.config,
        position_override=args.position,
        palette_override=args.palette,
    )
    return app.run(None)
