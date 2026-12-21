"""Cairo renderers for unified 3-color flowing ambient glow, shapes, waveform, and progress."""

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


def _saturate(rgb: tuple[float, float, float], boost: float = 1.45) -> tuple[float, float, float]:
    r, g, b = rgb
    lum = 0.299 * r + 0.587 * g + 0.114 * b
    return (
        max(0.0, min(1.0, lum + (r - lum) * boost)),
        max(0.0, min(1.0, lum + (g - lum) * boost)),
        max(0.0, min(1.0, lum + (b - lum) * boost)),
    )


def _lerp_rgb(
    a: tuple[float, float, float],
    b: tuple[float, float, float],
    t: float,
) -> tuple[float, float, float]:
    t = max(0.0, min(1.0, t))
    return (
        a[0] + (b[0] - a[0]) * t,
        a[1] + (b[1] - a[1]) * t,
        a[2] + (b[2] - a[2]) * t,
    )


def _sample_cycle(colors: tuple[tuple[float, float, float], ...], u: float) -> tuple[float, float, float]:
    """Smoothly sample a cyclic 3-color spectrum at normalized position u."""
    n = len(colors)
    pos = (u % 1.0) * n
    idx = int(pos) % n
    nxt = (idx + 1) % n
    frac = pos - math.floor(pos)
    # Cosine ease for silky transitions
    smooth = 0.5 - 0.5 * math.cos(frac * math.pi)
    return _lerp_rgb(colors[idx], colors[nxt], smooth)


def resolve_glow_palette(
    palette_name: str,
    rgb: dict,
    custom_colors: list[str] | None = None,
) -> tuple[tuple[float, float, float], tuple[float, float, float], tuple[float, float, float]]:
    """Return a cohesive 3-color luminous spectrum (maximum 3 hues)."""
    if palette_name == "custom" and custom_colors:
        parsed = [hex_to_rgb(c) for c in custom_colors[:3]]
        while len(parsed) < 3:
            parsed.append(parsed[-1])
        return (parsed[0], parsed[1], parsed[2])

    if palette_name == "matugen":
        return (
            _saturate(rgb["primary"], 1.50),
            _saturate(rgb["tertiary"], 1.55),
            _saturate(rgb["secondary"], 1.60),
        )

    if palette_name == "aurora":
        return (
            (0.08, 0.90, 0.66),  # emerald
            (0.14, 0.72, 1.00),  # sky cyan
            (0.54, 0.34, 1.00),  # ultraviolet
        )

    if palette_name == "sunset":
        return (
            (1.00, 0.32, 0.42),  # coral
            (0.96, 0.28, 0.68),  # rose magenta
            (0.56, 0.32, 0.98),  # twilight violet
        )

    # Default: "gemini" — clean 3-color luminous AI spectrum (blue -> violet -> cyan)
    return (
        (0.24, 0.52, 1.00),  # electric blue
        (0.60, 0.36, 1.00),  # luminous violet
        (0.08, 0.88, 0.84),  # vivid cyan-teal
    )


def _anchor_origin(
    position: str,
    w: float,
    h: float,
    pill_cx: float,
    pill_cy: float,
) -> tuple[float, float, str]:
    if position.startswith("bottom"):
        return pill_cx, h, "horiz"
    if position.startswith("top"):
        return pill_cx, 0.0, "horiz"
    if position == "center-left":
        return 0.0, pill_cy, "vert"
    if position == "center-right":
        return w, pill_cy, "vert"
    return pill_cx, pill_cy, "center"


def _paint_unified_wash(
    cr,
    ox: float,
    oy: float,
    rx: float,
    ry: float,
    axis: str,
    colors: tuple[tuple[float, float, float], ...],
    phase: float,
    peak_alpha: float,
) -> None:
    """Paint ONE continuous flowing 3-color gradient masked by a single silky elliptical falloff."""
    if rx <= 2.0 or ry <= 2.0 or peak_alpha <= 0.002:
        return

    cr.save()

    # Flowing 3-color linear gradient along the pill's main axis (colors visibly glide!)
    if axis == "vert":
        color_grad = cairo.LinearGradient(ox, oy - ry, ox, oy + ry)
    else:
        color_grad = cairo.LinearGradient(ox - rx, oy, ox + rx, oy)

    # 7 smooth stops sampled from the continuously shifting 3-color ring
    for idx in range(7):
        stop = idx / 6.0
        r, g, b = _sample_cycle(colors, stop * 0.95 - phase)
        color_grad.add_color_stop_rgba(stop, r, g, b, 1.0)

    cr.set_source(color_grad)

    # Single unified radial alpha mask -> zero separate circles, zero hard edges
    cr.translate(ox, oy)
    cr.scale(rx, ry)
    mask = cairo.RadialGradient(0.0, 0.0, 0.0, 0.0, 0.0, 1.0)
    mask.add_color_stop_rgba(0.00, 1.0, 1.0, 1.0, peak_alpha)
    mask.add_color_stop_rgba(0.30, 1.0, 1.0, 1.0, peak_alpha * 0.72)
    mask.add_color_stop_rgba(0.60, 1.0, 1.0, 1.0, peak_alpha * 0.28)
    mask.add_color_stop_rgba(0.84, 1.0, 1.0, 1.0, peak_alpha * 0.06)
    mask.add_color_stop_rgba(1.00, 1.0, 1.0, 1.0, 0.0)
    cr.mask(mask)

    cr.restore()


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
    """Paint one unified, living, continuously flowing 3-color glow from the anchored screen edge."""
    if intensity <= 0.01:
        return

    pcx = w / 2.0 if pill_cx is None else pill_cx
    pcy = h / 2.0 if pill_cy is None else pill_cy
    ox, oy, axis = _anchor_origin(position, w, h, pcx, pcy)

    base_colors = resolve_glow_palette(palette_name, rgb, custom_colors)
    span = max(pill_width, 380.0)
    reach = max(150.0, min(h, w) * 0.94) if axis != "center" else max(pill_height * 2.6, 165.0)

    def make_radii(along_radius: float, depth_radius: float) -> tuple[float, float]:
        if axis == "vert":
            return depth_radius, along_radius
        return along_radius, depth_radius

    if mode == "recording":
        # Smooth continuous color drift + voice-reactive swell (max 3 colors)
        phase = anim_time * 0.28
        energy = 0.88 + 0.42 * voice_level
        rx, ry = make_radii(span * (1.28 + 0.14 * voice_level), reach * (0.90 + 0.14 * voice_level))
        _paint_unified_wash(cr, ox, oy, rx, ry, axis, base_colors, phase, min(0.72, 0.54 * energy * intensity))

        # Brighter concentrated horizon rim along the very screen edge (slightly faster phase)
        rim_rx, rim_ry = make_radii(span * 0.92, reach * 0.34)
        _paint_unified_wash(cr, ox, oy, rim_rx, rim_ry, axis, base_colors, phase * 1.45 + 0.18, min(0.88, 0.62 * energy * intensity))

    elif mode == "transcribing":
        # Faster fluid color glide during AI processing
        phase = anim_time * 0.62
        rx, ry = make_radii(span * 1.32, reach * 0.94)
        _paint_unified_wash(cr, ox, oy, rx, ry, axis, base_colors, phase, min(0.78, 0.60 * intensity))

        rim_rx, rim_ry = make_radii(span * 0.95, reach * 0.32)
        _paint_unified_wash(cr, ox, oy, rim_rx, rim_ry, axis, base_colors, phase * 1.35 + 0.25, min(0.90, 0.70 * intensity))

    elif mode == "paused":
        phase = anim_time * 0.12
        breathe = 0.88 + 0.12 * math.sin(anim_time * 1.8)
        paused_colors = ((0.30, 0.48, 1.0), (0.56, 0.36, 1.0), (0.24, 0.64, 0.96))
        rx, ry = make_radii(span * 1.18, reach * 0.82)
        _paint_unified_wash(cr, ox, oy, rx, ry, axis, paused_colors, phase, min(0.62, 0.46 * breathe * intensity))

    elif mode == "done":
        phase = anim_time * 0.20
        breathe = 0.92 + 0.08 * math.sin(anim_time * 2.0)
        rx, ry = make_radii(span * 1.22, reach * 0.86)
        _paint_unified_wash(cr, ox, oy, rx, ry, axis, base_colors, phase, min(0.64, 0.48 * breathe * intensity))

    elif mode == "warning":
        phase = anim_time * 0.30
        warn_colors = ((1.0, 0.30, 0.36), (1.0, 0.56, 0.22), (0.98, 0.26, 0.52))
        rx, ry = make_radii(span * 1.20, reach * 0.88)
        _paint_unified_wash(cr, ox, oy, rx, ry, axis, warn_colors, phase, min(0.72, 0.56 * intensity))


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
    colors = resolve_glow_palette(palette_name, rgb, custom_colors)

    if mode == "transcribing":
        mid_y = h / 2.0
        phase = anim_time * 0.55
        grad = cairo.LinearGradient(0, 0, w, 0)
        for idx in range(5):
            stop = idx / 4.0
            r, g, b = _sample_cycle(colors, stop * 0.85 - phase)
            grad.add_color_stop_rgba(stop, r, g, b, 0.96)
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
    phase = anim_time * 0.28

    for i, raw in enumerate(bar_values):
        val = max(0.08, min(1.0, raw))
        bh = max(4.2, val * max_bar_h)
        x = i * (bar_w + gap)
        y = mid_y - bh / 2.0

        r, g, b = _sample_cycle(colors, (i / max(1, n - 1)) * 0.85 - phase)
        cr.set_source_rgba(r, g, b, 0.50 + 0.50 * val)
        draw_rounded_rect(cr, x, y, bar_w, bh, bar_w / 2.0)
        cr.fill()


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
    c0, c1, c2 = resolve_glow_palette(palette_name, rgb, custom_colors)
    tr_r, tr_g, tr_b = rgb["surface_container_highest"]
    cr.set_source_rgba(tr_r, tr_g, tr_b, 1.0)
    draw_rounded_rect(cr, 0, 1, w, h - 2, (h - 2) / 2.0)
    cr.fill()

    fill_w = max(0.0, level * w)
    if fill_w > 2.0:
        grad = cairo.LinearGradient(0, 0, w, 0)
        grad.add_color_stop_rgba(0.00, *c0, 0.98)
        grad.add_color_stop_rgba(0.55, *c1, 0.98)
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
