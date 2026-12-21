"""Configuration loader for voxglow (~/.config/voxglow/config.toml)."""

import os
import tomllib
from dataclasses import dataclass, field

CONFIG_PATH = os.path.expanduser(
    os.environ.get("VOXGLOW_CONFIG", "~/.config/voxglow/config.toml")
)

VALID_POSITIONS = (
    "bottom-center",
    "bottom-left",
    "bottom-right",
    "top-center",
    "top-left",
    "top-right",
    "center-left",
    "center-right",
    "center",
)

VALID_PALETTES = ("gemini", "matugen", "aurora", "sunset", "custom")


@dataclass
class VoxglowConfig:
    position: str = "bottom-center"
    palette: str = "gemini"
    glow_intensity: float = 1.0
    edge_margin_px: int = 26
    side_margin_px: int = 28
    auto_hide_secs: float = 4.0
    custom_colors: list[str] = field(default_factory=list)


def load_config(
    path: str = CONFIG_PATH,
    position_override: str | None = None,
    palette_override: str | None = None,
) -> VoxglowConfig:
    cfg = VoxglowConfig()
    try:
        with open(path, "rb") as f:
            data = tomllib.load(f)
        hud = data.get("hud", data)
        pos = str(hud.get("position", cfg.position)).strip().lower()
        if pos in VALID_POSITIONS:
            cfg.position = pos
        pal = str(hud.get("palette", cfg.palette)).strip().lower()
        if pal in VALID_PALETTES:
            cfg.palette = pal
        if "glow_intensity" in hud:
            cfg.glow_intensity = max(0.0, min(1.8, float(hud["glow_intensity"])))
        if "edge_margin_px" in hud:
            cfg.edge_margin_px = max(8, min(200, int(hud["edge_margin_px"])))
        if "side_margin_px" in hud:
            cfg.side_margin_px = max(8, min(200, int(hud["side_margin_px"])))
        if "auto_hide_secs" in hud:
            cfg.auto_hide_secs = max(1.0, min(15.0, float(hud["auto_hide_secs"])))
        if isinstance(hud.get("custom_colors"), list):
            cfg.custom_colors = [str(c) for c in hud["custom_colors"] if isinstance(c, str)]
    except (OSError, tomllib.TOMLDecodeError, ValueError, TypeError):
        pass

    env_pos = os.environ.get("VOXGLOW_POSITION", "").strip().lower()
    if env_pos in VALID_POSITIONS:
        cfg.position = env_pos
    env_pal = os.environ.get("VOXGLOW_PALETTE", "").strip().lower()
    if env_pal in VALID_PALETTES:
        cfg.palette = env_pal

    if position_override and position_override in VALID_POSITIONS:
        cfg.position = position_override
    if palette_override and palette_override in VALID_PALETTES:
        cfg.palette = palette_override

    return cfg
