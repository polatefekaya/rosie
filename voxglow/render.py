"""Cairo renderers for the bottom-edge ambient horizon glow, morphing shapes, waveform, and progress."""

import math
import cairo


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


def _draw_horizon_orb(cr, cx: float, cy: float, rx: float, ry: float, rgb, alpha: float) -> None:
    """Paint a rich, feathered elliptical light cloud anchored to the bottom horizon."""
    if rx <= 1.0 or ry <= 1.0 or alpha <= 0.002:
        return
    cr.save()
    cr.translate(cx, cy)
    cr.scale(rx, ry)
    grad = cairo.RadialGradient(0.0, 0.0, 0.0, 0.0, 0.0, 1.0)
    r, g, b = rgb
    grad.add_color_stop_rgba(0.00, r, g, b, alpha)
    grad.add_color_stop_rgba(0.32, r, g, b, alpha * 0.68)
    grad.add_color_stop_rgba(0.62, r, g, b, alpha * 0.24)
    grad.add_color_stop_rgba(0.85, r, g, b, alpha * 0.05)
    grad.add_color_stop_rgba(1.00, r, g, b, 0.0)
    cr.set_source(grad)
    cr.arc(0.0, 0.0, 1.0, 0.0, 2.0 * math.pi)
    cr.fill()
    cr.restore()


def _saturate(rgb: tuple[float, float, float], boost: float = 1.35) -> tuple[float, float, float]:
    """Push a Material 3 color toward higher chroma for luminous glow rendering."""
    r, g, b = rgb
    lum = 0.299 * r + 0.587 * g + 0.114 * b
    return (
        max(0.0, min(1.0, lum + (r - lum) * boost)),
        max(0.0, min(1.0, lum + (g - lum) * boost)),
        max(0.0, min(1.0, lum + (b - lum) * boost)),
    )


def draw_ambient_glow(
    cr,
    w: float,
    h: float,
    mode: str,
    anim_time: float,
    voice_level: float,
    rgb: dict,
    pill_width: float = 420.0,
) -> None:
    """Paint a vibrant Gemini-style bottom-edge horizon glow rising up behind the floating pill.

    Because the layer surface spans the full monitor width and sits flush with the
    bottom edge (y = h), the light blooms smoothly upward and outward with zero hard edges.
    """
    cx = w / 2.0
    bottom = h
    span = max(pill_width, 360.0)

    vivid_primary = _saturate(rgb["primary"], 1.45)
    gemini_blue = (0.18, 0.52, 1.0)
    gemini_violet = (0.62, 0.34, 1.0)
    gemini_cyan = (0.04, 0.88, 0.84)
    vivid_coral = (1.0, 0.22, 0.36)
    vivid_magenta = (1.0, 0.26, 0.62)
    vivid_amber = (1.0, 0.68, 0.16)
    calm_indigo = (0.38, 0.46, 1.0)

    # Use additive-like bright layering with normal OVER compositing so colors stay luminous
    if mode == "recording":
        energy = 0.85 + 0.55 * voice_level
        drift = math.sin(anim_time * 1.6) * (span * 0.22)
        height_scale = 0.82 + 0.26 * voice_level

        # Wide atmospheric bloom rising from the bottom edge
        _draw_horizon_orb(
            cr,
            cx - span * 0.34 + drift * 0.7,
            bottom + 8.0,
            span * 0.78,
            h * 0.92 * height_scale,
            vivid_coral,
            min(0.72, 0.46 * energy),
        )
        _draw_horizon_orb(
            cr,
            cx + span * 0.34 - drift * 0.6,
            bottom + 8.0,
            span * 0.78,
            h * 0.88 * height_scale,
            vivid_primary,
            min(0.62, 0.38 * energy),
        )
        _draw_horizon_orb(
            cr,
            cx + drift * 0.9,
            bottom + 6.0,
            span * 0.62,
            h * 0.84 * height_scale,
            vivid_magenta,
            min(0.56, 0.34 * energy),
        )
        # Intense bright rim right along the bottom edge of the screen
        _draw_horizon_orb(
            cr,
            cx + drift * 0.4,
            bottom + 4.0,
            span * 0.68,
            h * 0.34,
            (1.0, 0.38, 0.52),
            min(0.86, 0.56 * energy),
        )

    elif mode == "transcribing":
        sweep = math.sin(anim_time * 2.4) * (span * 0.42)
        counter = math.cos(anim_time * 1.9) * (span * 0.32)

        _draw_horizon_orb(cr, cx - span * 0.32 + sweep, bottom + 6.0, span * 0.82, h * 0.92, gemini_blue, 0.62)
        _draw_horizon_orb(cr, cx + span * 0.30 - sweep, bottom + 6.0, span * 0.80, h * 0.90, gemini_violet, 0.58)
        _draw_horizon_orb(cr, cx + counter, bottom + 8.0, span * 0.66, h * 0.82, gemini_cyan, 0.50)
        # Bright sweeping bottom edge highlight
        _draw_horizon_orb(cr, cx + sweep * 0.75, bottom + 3.0, span * 0.55, h * 0.30, (0.55, 0.78, 1.0), 0.78)

    elif mode == "paused":
        breathe = 0.88 + 0.12 * math.sin(anim_time * 1.8)
        _draw_horizon_orb(cr, cx - span * 0.25, bottom + 8.0, span * 0.74, h * 0.80, calm_indigo, 0.44 * breathe)
        _draw_horizon_orb(cr, cx + span * 0.25, bottom + 8.0, span * 0.74, h * 0.78, gemini_violet, 0.38 * breathe)
        _draw_horizon_orb(cr, cx, bottom + 4.0, span * 0.58, h * 0.28, (0.64, 0.70, 1.0), 0.52 * breathe)

    elif mode == "done":
        breathe = 0.92 + 0.08 * math.sin(anim_time * 2.2)
        _draw_horizon_orb(cr, cx - span * 0.22, bottom + 8.0, span * 0.82, h * 0.86, vivid_primary, 0.48 * breathe)
        _draw_horizon_orb(cr, cx + span * 0.24, bottom + 8.0, span * 0.76, h * 0.82, gemini_cyan, 0.40 * breathe)
        _draw_horizon_orb(cr, cx, bottom + 3.0, span * 0.62, h * 0.30, vivid_primary, 0.62 * breathe)

    elif mode == "warning":
        _draw_horizon_orb(cr, cx - span * 0.22, bottom + 8.0, span * 0.80, h * 0.86, vivid_amber, 0.54)
        _draw_horizon_orb(cr, cx + span * 0.22, bottom + 8.0, span * 0.78, h * 0.84, vivid_coral, 0.48)
        _draw_horizon_orb(cr, cx, bottom + 3.0, span * 0.60, h * 0.30, vivid_amber, 0.68)


def m3_shape_radius(theta: float, shape_idx: int) -> float:
    """Canonical Material 3 Expressive morphing polygon radii."""
    if shape_idx == 0:
        return 0.78 + 0.22 * math.cos(4.0 * theta)  # soft 4-lobe clover
    if shape_idx == 1:
        return 0.84 + 0.16 * math.cos(8.0 * theta)  # 8-scallop cookie
    if shape_idx == 2:
        return 0.80 + 0.20 * math.cos(6.0 * theta)  # 6-petal flower
    return 0.82 + 0.18 * math.cos(3.0 * theta)      # expressive soft triangle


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
        # Clean rounded pause bars inside a soft tonal indigo circle
        cr.set_source_rgba(0.38, 0.46, 1.0, 0.26)
        cr.arc(cx, cy, 11.0, 0, 2 * math.pi)
        cr.fill()
        cr.set_source_rgba(0.84, 0.88, 1.0, 0.98)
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


def draw_waveform(cr, w: float, h: float, mode: str, anim_time: float, bar_values: list[float], rgb: dict) -> None:
    if mode == "transcribing":
        mid_y = h / 2.0
        grad = cairo.LinearGradient(0, 0, w, 0)
        grad.add_color_stop_rgba(0.0, 0.22, 0.56, 1.0, 0.92)
        grad.add_color_stop_rgba(0.5, 0.68, 0.42, 1.0, 0.98)
        grad.add_color_stop_rgba(1.0, 0.08, 0.92, 0.86, 0.95)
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
    p_r, p_g, p_b = _saturate(rgb["primary"], 1.35)

    for i, raw in enumerate(bar_values):
        val = max(0.06, min(1.0, raw))
        bh = max(4.0, val * max_bar_h)
        x = i * (bar_w + gap)
        y = mid_y - bh / 2.0

        t = max(0.0, min(1.0, (val - 0.14) / 0.70))
        r = 1.0 * t + p_r * (1.0 - t)
        g = 0.28 * t + p_g * (1.0 - t)
        b = 0.46 * t + p_b * (1.0 - t)
        alpha = 0.48 + 0.52 * val
        cr.set_source_rgba(r, g, b, alpha)
        draw_rounded_rect(cr, x, y, bar_w, bh, bar_w / 2.0)
        cr.fill()


def draw_volume_bar(cr, w: float, h: float, level: float, peak: float, rgb: dict) -> None:
    tr_r, tr_g, tr_b = rgb["surface_container_highest"]
    cr.set_source_rgba(tr_r, tr_g, tr_b, 1.0)
    draw_rounded_rect(cr, 0, 1, w, h - 2, (h - 2) / 2.0)
    cr.fill()

    fill_w = max(0.0, level * w)
    if fill_w > 2.0:
        p_r, p_g, p_b = _saturate(rgb["primary"], 1.35)
        grad = cairo.LinearGradient(0, 0, w, 0)
        grad.add_color_stop_rgba(0.0, p_r, p_g, p_b, 0.98)
        grad.add_color_stop_rgba(0.68, 1.0, 0.62, 0.28, 0.98)
        grad.add_color_stop_rgba(1.0, 1.0, 0.24, 0.42, 1.0)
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
        ar, ag, ab = rgb["error"] if mode == "warning" else _saturate(rgb["primary"], 1.25)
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
