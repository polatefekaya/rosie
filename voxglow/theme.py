"""Material 3 dynamic color token loader (Matugen + fallback dark palette)."""

import os
import re

COLORS_CONF_PATH = os.path.expanduser(
    os.environ.get("VOXGLOW_COLORS_CONF", "~/.config/hypr/colors.conf")
)

DEFAULT_M3_TOKENS = {
    "surface_container": "#181e1d",
    "surface_container_high": "#222928",
    "surface_container_highest": "#2d3433",
    "on_surface": "#e1e8e5",
    "on_surface_variant": "#bcc7c4",
    "primary": "#82d5ca",
    "primary_container": "#005049",
    "on_primary_container": "#9ef2e6",
    "secondary": "#b1ccc7",
    "secondary_container": "#324b48",
    "on_secondary_container": "#cce8e3",
    "tertiary": "#aec9e6",
    "tertiary_container": "#2e4961",
    "on_tertiary_container": "#cde5ff",
    "error": "#ffb4ab",
    "error_container": "#93000a",
    "on_error_container": "#ffdad6",
}


def hex_to_rgb(hex_color: str, fallback=(0.51, 0.84, 0.79)) -> tuple[float, float, float]:
    h = hex_color.strip().lstrip("#")
    if len(h) >= 6:
        try:
            return (
                int(h[0:2], 16) / 255.0,
                int(h[2:4], 16) / 255.0,
                int(h[4:6], 16) / 255.0,
            )
        except ValueError:
            pass
    return fallback


def rgba_css(rgb: tuple[float, float, float], alpha: float) -> str:
    r, g, b = (int(c * 255) for c in rgb)
    return f"rgba({r}, {g}, {b}, {alpha:.3f})"


def load_m3_tokens(path: str = COLORS_CONF_PATH) -> tuple[dict[str, str], dict[str, tuple[float, float, float]]]:
    """Read Matugen Material 3 color tokens from colors.conf, falling back gracefully."""
    tokens = dict(DEFAULT_M3_TOKENS)
    try:
        with open(path, "r", encoding="utf-8") as f:
            content = f.read()
        for key in DEFAULT_M3_TOKENS:
            match = re.search(rf"\${key}\s*=\s*rgba\(([0-9a-fA-F]{{6}})[0-9a-fA-F]{{2}}\)", content)
            if match:
                tokens[key] = "#" + match.group(1)
    except OSError:
        pass
    rgb = {k: hex_to_rgb(v) for k, v in tokens.items()}
    return tokens, rgb


def build_css(tokens: dict[str, str], rgb: dict[str, tuple[float, float, float]]) -> str:
    """Borderless Material 3 tonal CSS using clean humanist sans-serif typography."""
    sans = '"Adwaita Sans", "Fira Sans", "Noto Sans", sans-serif'
    return f"""
window {{
    background-color: transparent;
}}

.hud-shell {{
    background-color: {rgba_css(rgb["surface_container_high"], 0.92)};
    border: none;
    border-radius: 999px;
    padding: 10px 18px 10px 14px;
    box-shadow: 0 8px 24px rgba(0, 0, 0, 0.28);
    transition: background-color 260ms ease, border-radius 260ms ease;
}}

.hud-shell.done {{
    border-radius: 26px;
    padding: 13px 20px 11px 20px;
}}

.hud-shell.paused {{
    border-radius: 26px;
    padding: 11px 18px;
}}

.hud-shell.warning {{
    background-color: {rgba_css(rgb["error_container"], 0.94)};
    border-radius: 24px;
    padding: 12px 18px 10px 18px;
}}

.hud-timer {{
    color: {tokens["on_surface"]};
    font-family: {sans};
    font-size: 14px;
    font-weight: 500;
    font-feature-settings: "tnum";
    letter-spacing: 0.1px;
}}

.hud-timer.warn-near {{
    color: {tokens["error"]};
    font-weight: 600;
}}

.hud-status {{
    color: {tokens["on_surface"]};
    font-family: {sans};
    font-size: 14px;
    font-weight: 500;
    letter-spacing: 0.1px;
}}

.hud-status.transcribing {{
    color: {tokens["on_tertiary_container"]};
}}

.hud-status.done {{
    color: {tokens["primary"]};
    font-size: 13px;
    font-weight: 600;
    letter-spacing: 0.2px;
}}

.hud-status.warning {{
    color: {tokens["on_error_container"]};
    font-weight: 600;
}}

.hud-chip {{
    color: {tokens["on_surface_variant"]};
    background-color: {rgba_css(rgb["surface_container_highest"], 0.88)};
    border: none;
    border-radius: 999px;
    padding: 3px 10px;
    font-family: {sans};
    font-size: 11px;
    font-weight: 500;
}}

.hud-message {{
    color: {tokens["on_surface"]};
    font-family: {sans};
    font-size: 15px;
    font-weight: 400;
    letter-spacing: 0.05px;
    margin-top: 6px;
}}

.hud-warning-banner {{
    color: {tokens["on_error_container"]};
    background-color: {rgba_css(rgb["error_container"], 0.88)};
    border: none;
    border-radius: 14px;
    padding: 6px 12px;
    font-family: {sans};
    font-size: 13px;
    font-weight: 500;
    margin-top: 8px;
}}

.hud-shell.warning .hud-warning-banner {{
    background-color: transparent;
    padding: 0px;
    margin-top: 4px;
}}
"""
