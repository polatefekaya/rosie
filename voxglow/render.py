"""Cairo renderers for 9-position edge-aware multi-color ambient glow, shapes, waveform, and progress."""

import math
import cairo

from .theme import hex_to_rgb


def draw_rounded_rect(cr, x: float, y: float, w: float, h: float, r: float) -> None:
    r = min(r, w / 2.0, h / 2.0)
    if r <= 0:
        cr.rectangle(x, y, w, h)
        return
    cr.new_sub_path()
    cr.arc(x + w - r, y + r, r, -math.pi / 2, 0)
    cr.arc(x + w - r, y + h - r, r, 0, math.pi / 2)
    cr.arc(x + r, y + h - r, r, math.pi / 2, math.pi)
    cr.arc(x + r, y + r, r, math.pi, 3 * math.pi / 2)
    cr.close_path()


def _draw_orb(cr, cx: float, cy: float, rx: float, ry: float, rgb, alpha: float) -> None:
    """Paint a rich, feathered elliptical light cloud."""
    if rx <= 1.0 or ry <= 1.0 or alpha <= 0.002:
        return
    cr.save()
    cr.translate(cx, cy)
    cr.scale(rx, ry)
    grad = cairo.RadialGradient(0.0, 0.0, 0.0, 0.0, 0.0, 1.0)
    r, g, b = rgb
    grad.add_color_stop_rgba(0.00, r, g, b, alpha)
    grad.add_color_stop_rgba(0.30, r, g, b, alpha * 0.68)
    grad.add_color_stop_rgba(0.60, r, g, b, alpha * 0.24)
    grad.add_color_stop_rgba(0.84, r, g, b, alpha * 0.05)
    grad.add_color_stop_rgba(1.00, r, g, b, 0.0)
    cr.set_source(grad)
    cr.arc(0.0, 0.0, 1.0, 0.0, 2.0 * math.pi)
    cr.fill()
    cr.restore()


def _saturate(rgb: tuple[float, float, float], boost: float = 1.4) -> tuple[float, float, float]:
    r, g, b = rgb
    lum = 0.299 * r + 0.587 * g + 0.114 * b
    return (
        max(0.0, min(1.0, lum + (r - lum) * boost)),
        max(0.0, min(1.0, lum + (g - lum) * boost)),
        max(0.0, min(1.0, lum + (b - lum) * boost)),
    )


def resolve_glow_palette(
    palette_name: str,
    rgb: dict,
    custom_colors: list[str] | None = None,
) -> tuple[tuple[float, float, float], ...]:
    """Return a 4-color luminous spectrum for the selected glow palette."""
    if palette_name == "custom" and custom_colors:
        parsed = [hex_to_rgb(c) for c in custom_colors[:4]]
        while len(parsed) < 4:
            parsed.append(parsed[-1])
        return tuple(parsed)

    if palette_name == "matugen":
        return (
            _saturate(rgb["primary"], 1.55),
            _saturate(rgb["tertiary"], 1.55),
            _saturate(rgb["error"], 1.45),
            _saturate(rgb["secondary"], 1.65),
        )

    if palette_name == "aurora":
        return (
            (0.08, 0.90, 0.62),  # aurora emerald
            (0.06, 0.84, 0.98),  # arctic cyan
            (0.30, 0.44, 1.00),  # deep indigo
            (0.68, 0.30, 1.00),  # ultraviolet
        )

    if palette_name == "sunset":
        return (
            (1.00, 0.30, 0.36),  # coral red
            (1.00, 0.68, 0.18),  # tangerine gold
            (0.98, 0.24, 0.58),  # rose magenta
            (0.56, 0.30, 0.94),  # twilight plum
        )

    # Default: "gemini" — Google AI 4-color luminous spectrum
    return (
        (0.22, 0.52, 1.00),  # electric blue
        (0.62, 0.36, 1.00),  # luminous violet
        (1.00, 0.28, 0.44),  # warm coral-rose
        (1.00, 0.72, 0.18),  # solar amber-gold
    )


def _anchor_origin(
    position: str,
    w: float,
    h: float,
    pill_cx: float,
    pill_cy: float,
) -> tuple[float, float, str]:
    """Return (origin_x, origin_y, axis) where axis is 'horiz', 'vert', or 'center'."""
    if position.startswith("bottom"):
        return pill_cx, h + 6.0, "horiz"
    if position.startswith("top"):
        return pill_cx, -6.0, "horiz"
    if position == "center-left":
        return -6.0, pill_cy, "vert"
    if position == "center-right":
        return w + 6.0, pill_cy, "vert"
    return pill_cx, pill_cy, "center"


def draw_ambient_glow(
    cr,
    w: float,
    h: float,
    mode: str,
    anim_time: float,
    voice_level: float,
    rgb: dict,
    position: str = "bottom-center",
    palette_name: str = "gemini",
    custom_colors: list[str] | None = None,
    intensity: float = 1.0,
    pill_width: float = 420.0,
    pill_height: float = 52.0,
    pill_cx: float | None = None,
    pill_cy: float | None = None,
) -> None:
    """Paint a rich 4-color edge-aware ambient glow behind the floating pill."""
    if intensity <= 0.01:
        return

    pcx = w / 2.0 if pill_cx is None else pill_cx
    pcy = h / 2.0 if pill_cy is None else pill_cy
    ox, oy, axis = _anchor_origin(position, w, h, pcx, pcy)

    c0, c1, c2, c3 = resolve_glow_palette(palette_name, rgb, custom_colors)
    span = max(pill_width, 360.0)
    reach = max(145.0, min(h, w) * 0.90) if axis != "center" else max(pill_height * 2.4, 155.0)

    def paint_orbs(specs):
        """specs: list of (along_offset, cross_shift, along_r, cross_r, color, alpha)."""
        for along, cross, ar, cr_rad, col, alpha in specs:
            a = max(0.0, min(0.95, alpha * intensity))
            if axis == "horiz":
                sign = -1.0 if position.startswith("bottom") else 1.0
                _draw_orb(cr, ox + along, oy + sign * cross, ar, cr_rad, col, a)
            elif axis == "vert":
                sign = 1.0 if position == "center-left" else -1.0
                _draw_orb(cr, ox + sign * cross, oy + along, cr_rad, ar, col, a)
            else:
                _draw_orb(cr, ox + along, oy + cross, ar, cr_rad, col, a)

    if mode == "recording":
        energy = 0.88 + 0.52 * voice_level
        drift = math.sin(anim_time * 1.55) * (span * 0.20)
        sway = math.cos(anim_time * 1.15) * (span * 0.14)
        depth = reach * (0.86 + 0.22 * voice_level)

        # Spread all 4 spectral hues cleanly across the horizon so every color shines
        paint_orbs([
            (-span * 0.56 + drift * 0.6, 0.0, span * 0.56, depth * 0.96, c0, 0.52 * energy),
            (-span * 0.16 - sway * 0.7,  0.0, span * 0.52, depth * 1.02, c2, 0.56 * energy),
            ( span * 0.22 + sway * 0.6,  0.0, span * 0.52, depth * 0.98, c1, 0.50 * energy),
            ( span * 0.58 - drift * 0.5, 0.0, span * 0.54, depth * 0.92, c3, 0.48 * energy),
            # Bright luminous horizon rim closest to the screen edge
            ( drift * 0.45,              0.0, span * 0.72, depth * 0.36, c2, 0.62 * energy),
            (-drift * 0.35,              0.0, span * 0.58, depth * 0.30, c0, 0.48 * energy),
        ])

    elif mode == "transcribing":
        # Fluid 4-color Gemini AI energy sweep
        sweep = math.sin(anim_time * 2.3) * (span * 0.42)
        counter = math.cos(anim_time * 1.85) * (span * 0.34)
        depth = reach * 0.94

        paint_orbs([
            (-span * 0.44 + sweep,       0.0, span * 0.62, depth,        c0, 0.62),
            (-span * 0.08 - counter,     0.0, span * 0.58, depth * 0.96, c1, 0.58),
            ( span * 0.26 + counter,     0.0, span * 0.56, depth * 0.92, c3, 0.48),
            ( span * 0.48 - sweep * 0.8, 0.0, span * 0.58, depth * 0.90, c2, 0.46),
            ( sweep * 0.65,              0.0, span * 0.56, depth * 0.32, (0.58, 0.82, 1.0), 0.72),
        ])

    elif mode == "paused":
        breathe = 0.88 + 0.12 * math.sin(anim_time * 1.8)
        depth = reach * 0.82
        calm_blue = (0.32, 0.48, 1.0)
        calm_violet = (0.58, 0.36, 1.0)
        paint_orbs([
            (-span * 0.30, 0.0, span * 0.66, depth,        calm_blue,   0.46 * breathe),
            ( span * 0.30, 0.0, span * 0.66, depth * 0.94, calm_violet, 0.42 * breathe),
            ( 0.0,         0.0, span * 0.55, depth * 0.30, (0.66, 0.74, 1.0), 0.54 * breathe),
        ])

    elif mode == "done":
        breathe = 0.92 + 0.08 * math.sin(anim_time * 2.1)
        depth = reach * 0.86
        vivid_p = _saturate(rgb["primary"], 1.45)
        paint_orbs([
            (-span * 0.34, 0.0, span * 0.68, depth,        vivid_p, 0.48 * breathe),
            ( 0.0,         0.0, span * 0.64, depth * 0.92, c0,      0.38 * breathe),
            ( span * 0.34, 0.0, span * 0.62, depth * 0.88, c3,      0.32 * breathe),
            ( 0.0,         0.0, span * 0.58, depth * 0.32, vivid_p, 0.58 * breathe),
        ])

    elif mode == "warning":
        depth = reach * 0.88
        amber = (1.0, 0.68, 0.16)
        coral = (1.0, 0.28, 0.34)
        paint_orbs([
            (-span * 0.28, 0.0, span * 0.70, depth,        amber, 0.56),
            ( span * 0.28, 0.0, span * 0.70, depth * 0.94, coral, 0.50),
            ( 0.0,         0.0, span * 0.58, depth * 0.32, amber, 0.68),
        ])


def m3_shape_radius(theta: float, shape_idx: int) -> float:
    if shape_idx == 0:
        return 0.78 + 0.22 * math.cos(4.0 * theta)
    if shape_idx == 1:
        return 0.84 + 0.16 * math.cos(8.0 * theta)
    if shape_idx == 2:
        return 0.80 + 0.20 * math.cos(6.0 * theta)
    return 0.82 + 0.18 * math.cos(3.0 * theta)


def draw_glyph(cr, w: float, h: float, mode: str, anim_time: float, voice_level: float, rgb: dict) -> None:
    cx, cy = w / 2.0, h / 2.0

    if mode == "recording":
        pulse = 0.5 + 0.5 * math.sin(anim_time * 4.8)
        boost = voice_level * 2.4
        cr.set_source_rgba(1.0, 0.24, 0.36, 0.22 + 0.16 * pulse)
        cr.arc(cx, cy, 8.2 + 1.8 * pulse + boost, 0, 2 * math.pi)
        cr.fill()
        cr.set_source_rgba(1.0, 0.28, 0.38, 1.0)
        cr.arc(cx, cy, 5.0 + boost * 0.34, 0, 2 * math.pi)
        cr.fill()

    elif mode == "paused":
        cr.set_source_rgba(0.38, 0.48, 1.0, 0.28)
        cr.arc(cx, cy, 11.0, 0, 2 * math.pi)
        cr.fill()
        cr.set_source_rgba(0.86, 0.90, 1.0, 0.98)
        draw_rounded_rect(cr, cx - 4.4, cy - 4.8, 3.0, 9.6, 1.5)
        cr.fill()
        draw_rounded_rect(cr, cx + 1.4, cy - 4.8, 3.0, 9.6, 1.5)
        cr.fill()

    elif mode == "transcribing":
        tr_r, tr_g, tr_b = rgb["tertiary_container"]
        on_r, on_g, on_b = rgb["on_tertiary_container"]
        cr.set_source_rgba(tr_r, tr_g, tr_b, 0.96)
        cr.arc(cx, cy, 11.5, 0, 2 * math.pi)
        cr.fill()

        cycle = anim_time * 1.15
        idx_a = int(cycle) % 4
        idx_b = (idx_a + 1) % 4
        raw_t = cycle - math.floor(cycle)
        t = raw_t * raw_t * (3.0 - 2.0 * raw_t)
        rot = anim_time * 1.8 + 0.22 * math.sin(anim_time * 3.8)

        steps = 64
        base_r = 7.3
        cr.new_path()
        for s in range(steps + 1):
            theta = (s / steps) * 2.0 * math.pi
            rad = ((1.0 - t) * m3_shape_radius(theta, idx_a) + t * m3_shape_radius(theta, idx_b)) * base_r
            px = cx + rad * math.cos(theta + rot)
            py = cy + rad * math.sin(theta + rot)
            if s == 0:
                cr.move_to(px, py)
            else:
                cr.line_to(px, py)
        cr.close_path()
        cr.set_source_rgba(on_r, on_g, on_b, 0.98)
        cr.fill()

    elif mode == "done":
        pc_r, pc_g, pc_b = rgb["primary_container"]
        on_r, on_g, on_b = rgb["on_primary_container"]
        cr.set_source_rgba(pc_r, pc_g, pc_b, 1.0)
        cr.arc(cx, cy, 10.5, 0, 2 * math.pi)
        cr.fill()
        cr.set_source_rgba(on_r, on_g, on_b, 1.0)
        cr.set_line_width(2.1)
        cr.set_line_cap(cairo.LINE_CAP_ROUND)
        cr.set_line_join(cairo.LINE_JOIN_ROUND)
        cr.move_to(cx - 4.2, cy + 0.4)
        cr.line_to(cx - 1.1, cy + 3.6)
        cr.line_to(cx + 4.6, cy - 3.0)
        cr.stroke()

    elif mode == "warning":
        er_r, er_g, er_b = rgb["error"]
        on_r, on_g, on_b = rgb["on_error_container"]
        cr.set_source_rgba(er_r, er_g, er_b, 0.25)
        cr.arc(cx, cy, 10.5, 0, 2 * math.pi)
        cr.fill()
        cr.set_source_rgba(on_r, on_g, on_b, 1.0)
        cr.set_line_width(2.2)
        cr.set_line_cap(cairo.LINE_CAP_ROUND)
        cr.move_to(cx, cy - 4.5)
        cr.line_to(cx, cy + 1.0)
        cr.stroke()
        cr.arc(cx, cy + 4.2, 1.3, 0, 2 * math.pi)
        cr.fill()


def draw_waveform(
    cr,
    w: float,
    h: float,
    mode: str,
    anim_time: float,
    bar_values: list[float],
    rgb: dict,
    palette_name: str = "gemini",
    custom_colors: list[str] | None = None,
) -> None:
    c0, c1, c2, c3 = resolve_glow_palette(palette_name, rgb, custom_colors)

    if mode == "transcribing":
        mid_y = h / 2.0
        grad = cairo.LinearGradient(0, 0, w, 0)
        grad.add_color_stop_rgba(0.00, *c0, 0.94)
        grad.add_color_stop_rgba(0.38, *c1, 0.98)
        grad.add_color_stop_rgba(0.72, *c2, 0.96)
        grad.add_color_stop_rgba(1.00, *c3, 0.96)
        cr.set_source(grad)
        cr.set_line_width(3.2)
        cr.set_line_cap(cairo.LINE_CAP_ROUND)
        cr.new_path()
        pts = 64
        for i in range(pts + 1):
            x = 4.0 + (w - 8.0) * (i / pts)
            env = math.sin((i / pts) * math.pi)
            y = mid_y + math.sin(i * 0.34 - anim_time * 7.4) * 5.8 * env
            if i == 0:
                cr.move_to(x, y)
            else:
                cr.line_to(x, y)
        cr.stroke()
        return

    n = len(bar_values)
    gap = 3.2
    bar_w = max(2.8, (w - gap * (n - 1)) / n)
    mid_y = h / 2.0
    max_bar_h = h - 4.0

    # Smooth horizontal spectral gradient across the waveform bars
    grad = cairo.LinearGradient(0, 0, w, 0)
    grad.add_color_stop_rgba(0.00, *c0, 0.95)
    grad.add_color_stop_rgba(0.35, *c1, 0.95)
    grad.add_color_stop_rgba(0.70, *c2, 0.98)
    grad.add_color_stop_rgba(1.00, *c3, 0.95)

    for i, raw in enumerate(bar_values):
        val = max(0.06, min(1.0, raw))
        bh = max(4.0, val * max_bar_h)
        x = i * (bar_w + gap)
        y = mid_y - bh / 2.0
        cr.save()
        draw_rounded_rect(cr, x, y, bar_w, bh, bar_w / 2.0)
        cr.set_source(grad)
        cr.paint_with_alpha(0.45 + 0.55 * val)
        cr.restore()


def draw_volume_bar(
    cr,
    w: float,
    h: float,
    level: float,
    peak: float,
    rgb: dict,
    palette_name: str = "gemini",
    custom_colors: list[str] | None = None,
) -> None:
    c0, c1, c2, c3 = resolve_glow_palette(palette_name, rgb, custom_colors)
    tr_r, tr_g, tr_b = rgb["surface_container_highest"]
    cr.set_source_rgba(tr_r, tr_g, tr_b, 1.0)
    draw_rounded_rect(cr, 0, 1, w, h - 2, (h - 2) / 2.0)
    cr.fill()

    fill_w = max(0.0, level * w)
    if fill_w > 2.0:
        grad = cairo.LinearGradient(0, 0, w, 0)
        grad.add_color_stop_rgba(0.00, *c0, 0.98)
        grad.add_color_stop_rgba(0.50, *c1, 0.98)
        grad.add_color_stop_rgba(0.82, *c3, 0.98)
        grad.add_color_stop_rgba(1.00, *c2, 1.00)
        cr.set_source(grad)
        draw_rounded_rect(cr, 0, 1, fill_w, h - 2, (h - 2) / 2.0)
        cr.fill()

    if peak > 0.10:
        px = min(w - 3.0, peak * w)
        os_r, os_g, os_b = rgb["on_surface"]
        cr.set_source_rgba(os_r, os_g, os_b, 0.78)
        draw_rounded_rect(cr, px, 1, 2.5, h - 2, 1.25)
        cr.fill()


def draw_wavy_progress(cr, w: float, h: float, frac: float, anim_time: float, mode: str, rgb: dict) -> None:
    split_x = w * max(0.0, min(1.0, frac))
    mid_y = h / 2.0

    if split_x < w - 4.0:
        bg_r, bg_g, bg_b = rgb["surface_container_highest"]
        cr.set_source_rgba(bg_r, bg_g, bg_b, 0.88)
        cr.set_line_width(2.4)
        cr.set_line_cap(cairo.LINE_CAP_ROUND)
        cr.move_to(min(w - 2.0, split_x + 4.0), mid_y)
        cr.line_to(w - 2.0, mid_y)
        cr.stroke()

    if split_x > 4.0:
        ar, ag, ab = rgb["error"] if mode == "warning" else _saturate(rgb["primary"], 1.3)
        cr.set_source_rgba(ar, ag, ab, 0.95)
        cr.set_line_width(2.6)
        cr.set_line_cap(cairo.LINE_CAP_ROUND)
        cr.new_path()
        steps = max(8, int(split_x / 3.0))
        for i in range(steps + 1):
            x = 2.0 + (split_x - 4.0) * (i / steps)
            y = mid_y + math.sin(x * 0.24 - anim_time * 4.5) * 1.9
            if i == 0:
                cr.move_to(x, y)
            else:
                cr.line_to(x, y)
        cr.stroke()
