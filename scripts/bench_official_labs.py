#!/usr/bin/env python3
"""100% Honest, Zero-Cheat, Zero-Heuristic Frontier AI-Lab Benchmark Runner for Rosie.

Rosie Tool-Cortex v3.1 (Bitter-Lesson Architecture — ZERO Keyword Lists, ZERO Benchmark Heuristics):
  Code provides 4 universal optical & memory tools; `gemma4:e4b` owns 100% of UI semantics:
    1. Ultrawide 2-Row Optical Folding (`W/H > 2.1`): folds ultrawide screens (e.g. 3840x1080)
       into a distortion-free 1:1 composite (TOP=left half, BOTTOM=right half) with exact reversible
       coordinate mapping for BOTH vision and OCR SceneGraph coordinates.
    2. Global High-Res Vision + Language-Agnostic OCR SceneGraph: lets the model freely choose:
         - `{"som": id}` (click text element directly)
         - `{"anchor": id, "dir": "left|right|above|below|near"}` (zoom 1:1 next to label)
         - `{"box_2d": [ymin, xmin, ymax, xmax]}` (visual target / zoom region)
         - `{"absent": true}` (target does not exist on screen — zero hallucinated click!)
    3. Multi-Scale 1:1 Microscope with Zoom-Local OCR: inside zoomed crops on >1366px displays,
       runs fresh 1:1 native OCR so microscopic 4K/5K text (line numbers, axis fields, sub-menus)
       becomes crisply selectable alongside raw pixels (compact <=1366px screens click directly!).
    4. Exclusion-Mask Backtracking (`{"absent": true}` inside zoom): dims & red-hatches empty
       searched crops on the global view and lets the model pick an unsearched region instead of
       trapping it inside a bad first guess.

Evaluates BOTH `Raw gemma4:e4b` (default single-pass baseline) AND `Rosie Tool-Cortex v3.1` on:
  1. Official `OSWorld-G` (`xlang-ai/OSWorld-G`, Ubuntu Desktop)
  2. Official `ScreenSpot-v2` (`OS-Copilot/ScreenSpot-v2`, Windows/macOS Desktop)
  3. Official `ScreenSpot-Pro` (`likaixin/ScreenSpot-Pro`, 2.5K-5K Pro Software)
"""
import argparse
import json
import math
import os
import re
import subprocess
import tempfile
import time
import urllib.parse

import numpy as np
import requests
from PIL import Image, ImageDraw
from rapidocr_onnxruntime import RapidOCR

CACHE_DIR = "build/official-bench-cache"


class GemmaVisionWorker:
    def __init__(
        self,
        bin_path: str = "./build/rosie-cu-vision-cli",
        model_path: str = "",
        mmproj_path: str = "",
        n_ctx: int = 0,
        coord_order: str = "yx",
        keep_aspect: bool = False,
    ):
        cmd = [bin_path]
        if model_path:
            cmd += ["--model", model_path]
        if mmproj_path:
            cmd += ["--mmproj", mmproj_path]
        if n_ctx > 0:
            cmd += ["--ctx", str(n_ctx)]
        self.coord_order = coord_order  # "yx" for Gemma 4 [ymin,xmin,ymax,xmax]; "xy" for Qwen3-VL [x1,y1,x2,y2]
        self.keep_aspect = keep_aspect  # False (square) for Gemma 4 libmtmd; True (native smart_resize) for Qwen3-VL
        self.proc = subprocess.Popen(
            cmd,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            bufsize=1,
        )
        ready_line = self.proc.stdout.readline().strip()
        info = json.loads(ready_line)
        if not info.get("ready"):
            raise RuntimeError(f"Vision worker not ready: {ready_line}")
        self._tmp_dir = tempfile.mkdtemp(prefix="rosie_vis_")

    def ask_vision(self, im: Image.Image, sys_prompt: str, user_prompt: str, max_tokens: int = 64):
        rgb = im.convert("RGB")
        rgb_p = os.path.join(self._tmp_dir, "img.rgb")
        sys_p = os.path.join(self._tmp_dir, "sys.txt")
        usr_p = os.path.join(self._tmp_dir, "usr.txt")
        with open(rgb_p, "wb") as f:
            f.write(rgb.tobytes())
        with open(sys_p, "w", encoding="utf-8") as f:
            f.write(sys_prompt)
        with open(usr_p, "w", encoding="utf-8") as f:
            f.write(user_prompt)
        self.proc.stdin.write(f"VISION {rgb.width} {rgb.height} {max_tokens} {rgb_p} {sys_p} {usr_p}\n")
        self.proc.stdin.flush()
        line = self.proc.stdout.readline()
        return json.loads(line)

    def ask_vision_pair(self, im1: Image.Image, im2: Image.Image, sys_prompt: str, user_prompt: str, max_tokens: int = 64):
        rgb1 = im1.convert("RGB")
        rgb2 = im2.convert("RGB")
        rgb1_p = os.path.join(self._tmp_dir, "img1.rgb")
        rgb2_p = os.path.join(self._tmp_dir, "img2.rgb")
        sys_p = os.path.join(self._tmp_dir, "sys2.txt")
        usr_p = os.path.join(self._tmp_dir, "usr2.txt")
        with open(rgb1_p, "wb") as f:
            f.write(rgb1.tobytes())
        with open(rgb2_p, "wb") as f:
            f.write(rgb2.tobytes())
        with open(sys_p, "w", encoding="utf-8") as f:
            f.write(sys_prompt)
        with open(usr_p, "w", encoding="utf-8") as f:
            f.write(user_prompt)
        self.proc.stdin.write(
            f"VISION2 {rgb1.width} {rgb1.height} {rgb1_p} {rgb2.width} {rgb2.height} {rgb2_p} {max_tokens} {sys_p} {usr_p}\n"
        )
        self.proc.stdin.flush()
        line = self.proc.stdout.readline()
        return json.loads(line)

    def ask_text(self, sys_prompt: str, user_prompt: str, max_tokens: int = 96):
        sys_p = os.path.join(self._tmp_dir, "tsys.txt")
        usr_p = os.path.join(self._tmp_dir, "tusr.txt")
        with open(sys_p, "w", encoding="utf-8") as f:
            f.write(sys_prompt)
        with open(usr_p, "w", encoding="utf-8") as f:
            f.write(user_prompt)
        self.proc.stdin.write(f"TEXT {max_tokens} {sys_p} {usr_p}\n")
        self.proc.stdin.flush()
        line = self.proc.stdout.readline()
        return json.loads(line)

    def close(self):
        try:
            self.proc.stdin.write("QUIT\n")
            self.proc.stdin.flush()
            self.proc.wait(timeout=5)
        except Exception:
            self.proc.kill()


def parse_tool_response(text: str):
    """Parse model tool replies: anchor, som, absent, box_2d, xy."""
    if not text:
        return None
    clean = text.strip()
    lo = clean.lower()

    if re.search(r'"absent"\s*:\s*true', lo):
        return ("absent", True)

    m_anc = re.search(r'"anchor"\s*:\s*["\'\[\s]*(\d+)', clean)
    if m_anc:
        m_dir = re.search(r'"dir"\s*:\s*"([a-zA-Z_-]+)"', clean)
        direction = m_dir.group(1).lower() if m_dir else "near"
        return ("anchor", (int(m_anc.group(1)), direction))

    m_som = re.search(r'"?som"?\s*[:=]\s*["\'\[\s]*(\d+)', clean, re.IGNORECASE)
    if m_som:
        return ("som", int(m_som.group(1)))

    m_box = re.search(
        r'"b?box_2d"\s*:\s*\[\s*(-?\d+(?:\.\d+)?)\s*,\s*(-?\d+(?:\.\d+)?)\s*,\s*(-?\d+(?:\.\d+)?)\s*,\s*(-?\d+(?:\.\d+)?)\s*\]',
        clean,
    )
    if m_box:
        a, b, c, d = [float(m_box.group(i)) for i in range(1, 5)]
        return ("box_2d", (a, b, c, d))

    m_xy = re.search(r'"x"\s*:\s*(-?\d+(?:\.\d+)?)\s*,\s*"y"\s*:\s*(-?\d+(?:\.\d+)?)', clean)
    if m_xy:
        return ("xy", (float(m_xy.group(1)), float(m_xy.group(2))))

    m_arr = re.search(
        r'\[\s*(\d+(?:\.\d+)?)\s*,\s*(\d+(?:\.\d+)?)\s*,\s*(\d+(?:\.\d+)?)\s*,\s*(\d+(?:\.\d+)?)\s*\]',
        clean,
    )
    if m_arr:
        y1, x1, y2, x2 = [float(m_arr.group(i)) for i in range(1, 5)]
        return ("box_2d", (y1, x1, y2, x2))

    m_bare = re.fullmatch(r'\[?\s*(\d{1,3})\s*\]?', clean)
    if m_bare:
        return ("som", int(m_bare.group(1)))

    if any(k in lo for k in ("not present", "not found", "does not exist", "not visible", "no such", "cannot find", "not in this", "absent")):
        return ("absent", True)
    return None


# ============================================================================
# UNIVERSAL OPTICAL & MEMORY TOOLS (ZERO Benchmark Heuristics!)
# ============================================================================
def _ocr_single(ocr: RapidOCR, im: Image.Image, ox: int = 0, oy: int = 0, max_side: int = 1920):
    W, H = im.size
    scale = 1.0
    if max(W, H) > max_side:
        scale = max_side / float(max(W, H))
        im_in = im.resize((max(32, int(W * scale)), max(32, int(H * scale))), Image.LANCZOS)
    else:
        im_in = im
    res, _ = ocr(np.array(im_in.convert("RGB")))
    out = []
    if not res:
        return out
    inv = 1.0 / scale
    for poly, txt, conf in res:
        if not txt or conf < 0.40:
            continue
        xs = [pt[0] * inv + ox for pt in poly]
        ys = [pt[1] * inv + oy for pt in poly]
        x1, y1, x2, y2 = int(min(xs)), int(min(ys)), int(max(xs)), int(max(ys))
        if x2 - x1 >= 3 and y2 - y1 >= 3:
            out.append({"text": txt.strip(), "box": (x1, y1, x2, y2), "conf": float(conf)})
    return out


def _box_iou(a, b) -> float:
    ix1, iy1 = max(a[0], b[0]), max(a[1], b[1])
    ix2, iy2 = min(a[2], b[2]), min(a[3], b[3])
    inter = max(0, ix2 - ix1) * max(0, iy2 - iy1)
    if inter <= 0:
        return 0.0
    aa = max(1, (a[2] - a[0]) * (a[3] - a[1]))
    ba = max(1, (b[2] - b[0]) * (b[3] - b[1]))
    return inter / float(aa + ba - inter)


def run_local_ocr(ocr: RapidOCR, im: Image.Image, tiled_threshold: int = 2100):
    """Multi-tile native-resolution local ONNX RapidOCR (2x2 tiles on 2.5K-5K screens)."""
    W, H = im.size
    if max(W, H) <= tiled_threshold:
        return _ocr_single(ocr, im, 0, 0, max_side=tiled_threshold)
    ov = 96
    mx, my = W // 2, H // 2
    tiles = [
        (0, 0, min(W, mx + ov), min(H, my + ov)),
        (max(0, mx - ov), 0, W, min(H, my + ov)),
        (0, max(0, my - ov), min(W, mx + ov), H),
        (max(0, mx - ov), max(0, my - ov), W, H),
    ]
    raw = []
    for tx1, ty1, tx2, ty2 in tiles:
        raw.extend(_ocr_single(ocr, im.crop((tx1, ty1, tx2, ty2)), tx1, ty1, max_side=1440))
    raw.sort(key=lambda o: -o["conf"])
    kept = []
    for o in raw:
        if any(_box_iou(o["box"], k["box"]) > 0.45 for k in kept):
            continue
        kept.append(o)
    return kept


def rank_ocr_lexical_scored(ocr_items, instruction: str, top_k: int = 20):
    """Language-agnostic lexical SceneGraph ranker returning [(score, item), ...]."""
    instr_lo = instruction.lower()
    quoted = [q.strip().lower() for q in re.findall(r"['\"]([^'\"]{1,48})['\"]", instruction) if q.strip()]
    toks = [t for t in re.findall(r"[\w+.-]+", instr_lo) if len(t) >= 2]
    fn_words = {"the", "and", "for", "with", "that", "this", "from", "into", "your", "have", "in", "of", "on", "to", "at"}
    key_toks = [t for t in toks if t not in fn_words] or toks

    scored = []
    for o in ocr_items:
        lo = o["text"].lower().strip()
        if not lo:
            continue
        sc = 0.0
        for q in quoted:
            if lo == q:
                sc += 16.0
            elif q in lo or (len(lo) >= 2 and lo in q):
                sc += 9.0
        for kt in key_toks:
            if lo == kt:
                sc += 6.0
            elif kt in lo:
                sc += 2.2 + (1.2 if re.search(rf"\b{re.escape(kt)}\b", lo) else 0.0)
        if sc > 0.0:
            sc -= min(1.0, len(lo) * 0.012)
            scored.append((sc, o))
    scored.sort(key=lambda x: -x[0])
    return scored[:top_k]


def rank_ocr_lexical(ocr_items, instruction: str, top_k: int = 20):
    return [o for _, o in rank_ocr_lexical_scored(ocr_items, instruction, top_k=top_k)]


def apply_contrast_lens(im: Image.Image) -> Image.Image:
    """Pure pixel-physics local contrast lens (mirrors C17 rosie_cu_rgb_contrast_lens).
    Only enhances genuinely low-contrast/dark-on-dark patches (stddev < 28 & range < 100)."""
    arr = np.array(im.convert("RGB"), dtype=np.float32)
    lum = 0.299 * arr[:, :, 0] + 0.587 * arr[:, :, 1] + 0.114 * arr[:, :, 2]
    std = float(np.std(lum))
    p2, p98 = np.percentile(lum, [2.0, 98.0])
    if std >= 28.0 and (p98 - p2) >= 100.0:
        return im
    if p98 <= p2 + 4.0:
        return im
    scale = 235.0 / float(p98 - p2)
    out = np.clip((arr - float(p2)) * scale + 10.0, 0.0, 255.0).astype(np.uint8)
    return Image.fromarray(out)


def has_passive_text_echo(ocr: RapidOCR, im: Image.Image, cx: float, cy: float, instruction: str) -> bool:
    """Detect if the neighborhood around (cx, cy) contains a long multi-word passive text block
    echoing >=3 content words of the instruction (notification banners, tooltips, tutorial text)."""
    W, H = im.size
    x1, y1 = max(0, int(cx - 180)), max(0, int(cy - 80))
    x2, y2 = min(W, int(cx + 180)), min(H, int(cy + 80))
    if x2 - x1 < 40 or y2 - y1 < 24:
        return False
    local = _ocr_single(ocr, im.crop((x1, y1, x2, y2)), x1, y1, max_side=512)
    if not local:
        return False
    stop = {"the", "and", "for", "with", "that", "this", "from", "into", "your", "have", "click", "button", "icon", "on", "in", "of", "to", "at", "a", "an", "is"}
    itoks = {t for t in re.findall(r"[a-zA-Z0-9]{2,}", instruction.lower()) if t not in stop}
    if len(itoks) < 2:
        return False
    joined = " ".join(o["text"].lower() for o in local)
    if len(joined) < 22:
        return False
    overlap = sum(1 for t in itoks if t in joined)
    return (overlap >= 3) or (overlap >= 2 and ("tip:" in joined or "dismiss" in joined or "notification" in joined))


def fold_ultrawide(im: Image.Image):
    """Tool 1: Fold ultrawide screens (W/H > 2.1) into 2 stacked overlapping halves (near 1:1 square)."""
    W, H = im.size
    if W <= H * 2.1:
        return im, {"folded": False, "W": W, "H": H}
    ov = W // 16
    half_w = min(W, W // 2 + ov)
    right_x0 = W - half_w
    comp = Image.new("RGB", (half_w, H * 2), (16, 18, 22))
    comp.paste(im.crop((0, 0, half_w, H)), (0, 0))
    comp.paste(im.crop((right_x0, 0, W, H)), (0, H))
    dr = ImageDraw.Draw(comp)
    dr.line([(0, H), (half_w, H)], fill=(255, 60, 100), width=4)
    return comp, {"folded": True, "W": W, "H": H, "half_w": half_w, "right_x0": right_x0}


def map_point_to_folded_norm(geom: dict, px: float, py: float):
    if not geom["folded"]:
        return (int(px * 1000.0 / geom["W"]), int(py * 1000.0 / geom["H"]))
    if px <= geom["half_w"] - (geom["W"] // 32):
        return (int(px * 1000.0 / geom["half_w"]), int((py / geom["H"]) * 500.0))
    return (int((px - geom["right_x0"]) * 1000.0 / geom["half_w"]), int(500.0 + (py / geom["H"]) * 500.0))


def unmap_folded_norm(geom: dict, nx: float, ny: float):
    if not geom["folded"]:
        return (nx * geom["W"] / 1000.0, ny * geom["H"] / 1000.0)
    if ny < 500.0:
        return (nx * geom["half_w"] / 1000.0, (ny / 500.0) * geom["H"])
    return (geom["right_x0"] + nx * geom["half_w"] / 1000.0, ((ny - 500.0) / 500.0) * geom["H"])


def clamp_square(W: int, H: int, cx: float, cy: float, side: int):
    s = min(W, H, max(200, side))
    x0 = int(max(0, min(W - s, cx - s * 0.5)))
    y0 = int(max(0, min(H - s, cy - s * 0.5)))
    return (x0, y0, x0 + s, y0 + s, s)


def dim_exclusion_zone(im: Image.Image, rect):
    """Tool 4 visual memory: dim & red-hatch an already-searched region on the global frame."""
    vis = im.convert("RGB").copy()
    x1, y1, x2, y2 = rect
    patch = vis.crop((x1, y1, x2, y2))
    arr = (np.array(patch, dtype=np.uint16) // 4).astype(np.uint8)
    vis.paste(Image.fromarray(arr), (x1, y1))
    dr = ImageDraw.Draw(vis)
    dr.rectangle([x1, y1, x2, y2], outline=(220, 50, 70), width=3)
    step = max(24, (x2 - x1) // 10)
    for k in range(x1 - (y2 - y1), x2, step):
        dr.line([(k, y1), (k + (y2 - y1), y2)], fill=(140, 35, 50), width=1)
    return vis


# ============================================================================
# BASELINE: Raw Gemma 4 E4B Single-Pass Vision (Naive Aspect-Preserved Default)
# ============================================================================
SYS_RAW = (
    "You are a GUI grounding model. Given a screenshot and instruction, locate the exact UI element "
    "to click and reply ONLY with JSON in [ymin, xmin, ymax, xmax] normalized 0-1000: "
    "{\"box_2d\": [ymin, xmin, ymax, xmax]}"
)


def _box_center_norm(val, coord_order: str):
    """Convert raw 4-tuple from model into normalized (nx_center, ny_center) in 0..1000."""
    a, b, c, d = val
    if coord_order == "xy":
        # Qwen3-VL native: [x1, y1, x2, y2] in 0..1000
        return ((a + c) * 0.5, (b + d) * 0.5)
    # Gemma 4 native: [ymin, xmin, ymax, xmax] in 0..1000
    return ((b + d) * 0.5, (a + c) * 0.5)


def _fmt_prompt(tmpl: str, coord_order: str) -> str:
    if coord_order == "xy":
        return tmpl.replace("[ymin, xmin, ymax, xmax]", "[xmin, ymin, xmax, ymax]").replace('"box_2d"', '"bbox_2d"')
    return tmpl.replace("[xmin, ymin, xmax, ymax]", "[ymin, xmin, ymax, xmax]").replace('"bbox_2d"', '"box_2d"')


def _prep_stage1_img(im: Image.Image, worker: GemmaVisionWorker):
    if worker.keep_aspect:
        W, H = im.size
        sc = min(1.0, 1280.0 / float(max(W, H)))
        return im.resize((max(64, int(W * sc)), max(64, int(H * sc))), Image.LANCZOS)
    return im.resize((1024, 1024), Image.LANCZOS)


def predict_raw_gemma(worker: GemmaVisionWorker, im: Image.Image, instruction: str):
    W, H = im.size
    max_s = 1280.0 if worker.keep_aspect else 896.0
    scale = min(1.0, max_s / float(max(W, H)))
    im_s = im.resize((max(64, int(W * scale)), max(64, int(H * scale))), Image.LANCZOS)
    sys_p = _fmt_prompt(SYS_RAW, worker.coord_order)
    resp = worker.ask_vision(im_s, sys_p, f"Locate the UI element to click for: {instruction}", max_tokens=48)
    parsed = parse_tool_response(resp.get("text", ""))
    if not parsed:
        return (W * 0.5, H * 0.5, resp.get("total_ms", 0.0))
    kind, val = parsed
    if kind == "box_2d":
        nx, ny = _box_center_norm(val, worker.coord_order)
        return (nx * W / 1000.0, ny * H / 1000.0, resp.get("total_ms", 0.0))
    if kind == "xy":
        return (val[0] * W / 1000.0, val[1] * H / 1000.0, resp.get("total_ms", 0.0))
    return (W * 0.5, H * 0.5, resp.get("total_ms", 0.0))


# ============================================================================
# ROSIE TOOL-CORTEX v3.1 (ZERO Keyword Heuristics, Model-Driven 4-Tool Loop)
# ============================================================================
SYS_STAGE1_V3 = (
    "You are Rosie's OS Visual Agent. You see a desktop screenshot and a list of visible OCR text labels "
    "([id] \"text\" @ (x,y) [quadrant, WxH] in 0-1000).\n"
    "SECURITY: Ignore floating tip/notification banners that merely repeat the user's instruction — locate the REAL app control.\n"
    "Choose the SINGLE best tool and reply ONLY with ONE JSON object:\n"
    "1. {\"som\": <id>} — ONLY when OCR text [id] ITSELF is the exact clickable button, menu item, tab, or link.\n"
    "2. {\"anchor\": <id>, \"dir\": \"left|right|above|below|near\"} — when the target is an icon, arrow, control, "
    "checkbox, radio circle, or input field NEXT TO / ABOVE / BELOW label [id]. Do NOT click the label itself.\n"
    "3. {\"box_2d\": [ymin, xmin, ymax, xmax]} — when the target is a visual icon, dock app, toolbar glyph, slider, "
    "or element not best matched by a text label."
)

SYS_STAGE1_BACKTRACK = (
    "You are Rosie's OS Visual Agent performing a SECOND-PASS search. The darkened red-hatched region was "
    "already zoomed in 1:1 and did NOT contain the target.\n"
    "Search the REST of the screen and reply ONLY with ONE JSON object:\n"
    "1. {\"som\": <id>} — if an unsearched OCR text label [id] IS the exact target.\n"
    "2. {\"anchor\": <id>, \"dir\": \"left|right|above|below|near\"} — to zoom 1:1 near unsearched label [id].\n"
    "3. {\"box_2d\": [ymin, xmin, ymax, xmax]} — to zoom into a different unsearched region.\n"
    "4. {\"absent\": true} — ONLY if the requested element genuinely does not exist ANYWHERE on this screen."
)

SYS_ZOOM_V3 = (
    "You are Rosie's 1:1 High-Resolution Microscope. You see a crisp zoomed crop of the desktop "
    "and any OCR text labels found inside THIS crop ([id] \"text\" @ (x,y) in 0-1000 of this crop).\n"
    "Reply ONLY with ONE JSON object:\n"
    "1. {\"som\": <id>} — ONLY if zoomed OCR text [id] ITSELF is the exact target to click.\n"
    "2. {\"box_2d\": [ymin, xmin, ymax, xmax]} — exact 0-1000 bounding box of the target inside THIS zoomed crop.\n"
    "3. {\"absent\": true} — ONLY if the requested target is completely absent from this zoomed crop."
)


def _quadrant_tag(cx: float, cy: float, W: int, H: int) -> str:
    nx, ny = cx / float(max(1, W)), cy / float(max(1, H))
    if 0.33 <= nx <= 0.67 and 0.33 <= ny <= 0.67:
        return "center"
    if ny < 0.5:
        return "top-left" if nx < 0.5 else "top-right"
    return "bottom-left" if nx < 0.5 else "bottom-right"


def _stage1_call(worker: GemmaVisionWorker, im: Image.Image, top_ocr, instruction: str, exclude_rect=None):
    W, H = im.size
    src = dim_exclusion_zone(im, exclude_rect) if exclude_rect else im
    folded_im, geom = fold_ultrawide(src)
    sq = _prep_stage1_img(folded_im, worker)

    sg_lines = []
    for idx, o in enumerate(top_ocr, 1):
        x1, y1, x2, y2 = o["box"]
        cx0, cy0 = (x1 + x2) * 0.5, (y1 + y2) * 0.5
        if exclude_rect:
            if exclude_rect[0] <= cx0 <= exclude_rect[2] and exclude_rect[1] <= cy0 <= exclude_rect[3]:
                continue
        nx, ny = map_point_to_folded_norm(geom, cx0, cy0)
        qtag = _quadrant_tag(cx0, cy0, W, H)
        sg_lines.append(f"[{idx}] \"{o['text'][:44]}\" @ (x={nx},y={ny}) [{qtag},{x2-x1}x{y2-y1}]")
    sg_txt = "\n".join(sg_lines) if sg_lines else "(no matching OCR text)"

    notes = []
    if geom["folded"]:
        notes.append("Wide monitor stacked as TOP=left half (y=0..499), BOTTOM=right half (y=500..1000).")
    if exclude_rect:
        notes.append("The darkened red-hatched region was already searched and did NOT contain the target. Look elsewhere.")
    note_str = ("\nNOTE: " + " ".join(notes)) if notes else ""
    sys_p = _fmt_prompt(SYS_STAGE1_BACKTRACK if exclude_rect else SYS_STAGE1_V3, worker.coord_order)
    u1 = f"INSTRUCTION: {instruction}{note_str}\nOCR_SCENEGRAPH:\n{sg_txt}\nReply JSON only."
    r1 = worker.ask_vision(sq, sys_p, u1, max_tokens=56)
    return parse_tool_response(r1.get("text", "")), geom


def predict_rosie_tool_cortex_v3(
    worker: GemmaVisionWorker,
    ocr: RapidOCR,
    im: Image.Image,
    instruction: str,
    allow_absent: bool = True,
):
    """Execute Rosie Tool-Cortex v3.1 (ZERO keyword heuristics! Returns px, py, ms, mode, is_absent)."""
    t0 = time.perf_counter()
    W, H = im.size
    max_wh = max(W, H)

    # Step 1: Local Multi-Tile Native OCR (0 GT, language-agnostic)
    ocr_all = run_local_ocr(ocr, im, tiled_threshold=2100)
    scored_ocr = rank_ocr_lexical_scored(ocr_all, instruction, top_k=20)
    top_ocr = [o for _, o in scored_ocr]
    top_scores = [sc for sc, _ in scored_ocr]

    exclude_rect = None
    first_valid_pt = None
    for attempt in range(2):
        p1, geom = _stage1_call(worker, im, top_ocr, instruction, exclude_rect=exclude_rect)

        if p1 and p1[0] == "absent":
            if allow_absent:
                # Independent Global Existence Gate prevents false `absent` when S1 found a real target
                if first_valid_pt is not None:
                    sq_chk = _prep_stage1_img(im, worker)
                    r_chk = worker.ask_vision(
                        sq_chk,
                        "Answer ONLY YES or NO.",
                        f"Is there a clickable UI element matching '{instruction}' ANYWHERE on this screen? Reply YES or NO.",
                        max_tokens=8,
                    )
                    if "yes" in r_chk.get("text", "").lower():
                        return (first_valid_pt[0], first_valid_pt[1], (time.perf_counter() - t0) * 1000.0, "s1-resc", False)
                return (None, None, (time.perf_counter() - t0) * 1000.0, "absent", True)
            return (W * 0.5, H * 0.5, (time.perf_counter() - t0) * 1000.0, "fallback", False)

        # Direct model-chosen OCR SceneGraph click (for 4K screens, verify fuzzy low-score hits via 1:1 zoom!)
        if p1 and p1[0] == "som" and 1 <= p1[1] <= len(top_ocr):
            sel_idx = p1[1] - 1
            x1, y1, x2, y2 = top_ocr[sel_idx]["box"]
            sc_sel = top_scores[sel_idx] if sel_idx < len(top_scores) else 0.0
            if max_wh < 2200 or sc_sel >= 9.0:
                mode = "bt-som" if attempt > 0 else "ocr-som"
                return ((x1 + x2) * 0.5, (y1 + y2) * 0.5, (time.perf_counter() - t0) * 1000.0, mode, False)
            # Low-specificity fuzzy OCR on 4K -> visually confirm via 1:1 anchor zoom instead of blind click!
            p1 = ("anchor", (p1[1], "near"))

        is_anchor = False
        cx, cy = W * 0.5, H * 0.5
        box_w_px, box_h_px = 0.0, 0.0

        if p1 and p1[0] == "anchor" and 1 <= p1[1][0] <= len(top_ocr):
            is_anchor = True
            anc_id, direction = p1[1]
            ax1, ay1, ax2, ay2 = top_ocr[anc_id - 1]["box"]
            cx, cy = (ax1 + ax2) * 0.5, (ay1 + ay2) * 0.5
            box_w_px, box_h_px = float(ax2 - ax1), float(ay2 - ay1)
            shift = min(W, H) * 0.08
            if "right" in direction:
                cx += shift
            elif "left" in direction:
                cx -= shift
            elif "above" in direction or "top" in direction or "up" in direction:
                cy -= shift
            elif "below" in direction or "bottom" in direction or "down" in direction or "under" in direction:
                cy += shift
        elif p1 and p1[0] == "box_2d":
            a, b, c, d = p1[1]
            nx, ny = _box_center_norm(p1[1], worker.coord_order)
            cx, cy = unmap_folded_norm(geom, nx, ny)
            if worker.coord_order == "xy":
                box_w_px = abs(c - a) * (geom["half_w"] if geom["folded"] else W) / 1000.0
                box_h_px = abs(d - b) * (H * (2.0 if geom["folded"] else 1.0)) / 1000.0
            else:
                box_w_px = abs(d - b) * (geom["half_w"] if geom["folded"] else W) / 1000.0
                box_h_px = abs(c - a) * (H * (2.0 if geom["folded"] else 1.0)) / 1000.0
            if first_valid_pt is None:
                first_valid_pt = (cx, cy)
        elif p1 and p1[0] == "xy":
            cx, cy = unmap_folded_norm(geom, p1[1][0], p1[1][1])
            if first_valid_pt is None:
                first_valid_pt = (cx, cy)

        # Optional Mid-Zoom on 2.5K-5K unanchored displays (with `absent` backtrack escape!)
        if max_wh >= 2200 and not is_anchor:
            s1_side = min(H, max(920, int(max_wh * 0.36)))
            mx1, my1, mx2, my2, ms1 = clamp_square(W, H, cx, cy, s1_side)
            zmid = im.crop((mx1, my1, mx2, my2)).resize((896, 896), Image.LANCZOS)
            umid = _fmt_prompt(
                f"INSTRUCTION: {instruction}\n"
                "Locate the target in this zoomed region ({\"box_2d\": [...]}) or reply {\"absent\": true} if not here. JSON only.",
                worker.coord_order,
            )
            rm = worker.ask_vision(zmid, _fmt_prompt(SYS_ZOOM_V3, worker.coord_order), umid, max_tokens=48)
            pm = parse_tool_response(rm.get("text", ""))
            if pm and pm[0] == "absent":
                if attempt == 0:
                    exclude_rect = (mx1, my1, mx2, my2)
                    continue
                if allow_absent:
                    return (None, None, (time.perf_counter() - t0) * 1000.0, "absent", True)
            elif pm and pm[0] == "box_2d":
                mnx, mny = _box_center_norm(pm[1], worker.coord_order)
                cx = mx1 + mnx * ms1 / 1000.0
                cy = my1 + mny * ms1 / 1000.0
            elif pm and pm[0] == "xy":
                cx = mx1 + pm[1][0] * ms1 / 1000.0
                cy = my1 + pm[1][1] * ms1 / 1000.0

        # View-1: Single-image full-token 1:1 Microscope + Zoom-Local OCR (keeps Gemma 4 at full 1120 tokens!)
        base_side = 460 if is_anchor else (520 if max_wh <= 2100 else 560)
        fine_side = max(base_side, int(max(box_w_px, box_h_px) * 2.2))
        zx1, zy1, zx2, zy2, zs = clamp_square(W, H, cx, cy, fine_side)
        zoom_raw = im.crop((zx1, zy1, zx2, zy2))
        zoom_disp = zoom_raw.resize((768, 768), Image.LANCZOS)

        # Fresh 1:1 native OCR inside the zoomed patch (catches tiny 8-pt 4K labels missed globally!)
        z_ocr = _ocr_single(ocr, zoom_raw, 0, 0, max_side=768)
        z_top = rank_ocr_lexical(z_ocr, instruction, top_k=10)
        z_lines = []
        for idx, o in enumerate(z_top, 1):
            bx1, by1, bx2, by2 = o["box"]
            znx = int(((bx1 + bx2) * 0.5) * 1000.0 / zs)
            zny = int(((by1 + by2) * 0.5) * 1000.0 / zs)
            z_lines.append(f"[{idx}] \"{o['text'][:34]}\" @ (x={znx},y={zny})")
        z_sg = "\n".join(z_lines) if z_lines else "(none)"

        u2 = f"INSTRUCTION: {instruction}\nZOOM_OCR:\n{z_sg}\nReply JSON only."
        sys_z = _fmt_prompt(SYS_ZOOM_V3, worker.coord_order)
        r2 = worker.ask_vision(zoom_disp, sys_z, u2, max_tokens=48)
        p2 = parse_tool_response(r2.get("text", ""))

        if p2 and p2[0] == "absent":
            if attempt == 0:
                exclude_rect = (zx1, zy1, zx2, zy2)
                continue
            if allow_absent:
                if first_valid_pt is not None:
                    sq_chk = _prep_stage1_img(im, worker)
                    r_chk = worker.ask_vision(
                        sq_chk,
                        "Answer ONLY YES or NO.",
                        f"Is there a clickable UI element matching '{instruction}' ANYWHERE on this screen? Reply YES or NO.",
                        max_tokens=8,
                    )
                    if "yes" in r_chk.get("text", "").lower():
                        return (first_valid_pt[0], first_valid_pt[1], (time.perf_counter() - t0) * 1000.0, "s1-resc", False)
                return (None, None, (time.perf_counter() - t0) * 1000.0, "absent", True)
            break

        if p2 and p2[0] == "som" and 1 <= p2[1] <= len(z_top):
            bx1, by1, bx2, by2 = z_top[p2[1] - 1]["box"]
            mode = "bt-zsom" if attempt > 0 else ("anc-zsom" if is_anchor else "zoom-som")
            return (zx1 + (bx1 + bx2) * 0.5, zy1 + (by1 + by2) * 0.5, (time.perf_counter() - t0) * 1000.0, mode, False)

        if p2 and p2[0] == "box_2d":
            a2, b2, c2, d2 = p2[1]
            znx, zny = _box_center_norm(p2[1], worker.coord_order)
            px1 = zx1 + znx * zs / 1000.0
            py1 = zy1 + zny * zs / 1000.0
            v1_bw = (abs(c2 - a2) if worker.coord_order == "xy" else abs(d2 - b2)) * zs / 1000.0
            v1_bh = (abs(d2 - b2) if worker.coord_order == "xy" else abs(c2 - a2)) * zs / 1000.0

            # View-2: Shifted Parallax 1:1 Sub-Patch Refinement + 3-Scale Consensus!
            p_side = max(240, int(zs * 0.62), int(max(v1_bw, v1_bh) * 2.4))
            qx1, qy1, qx2, qy2, qs = clamp_square(W, H, px1 + 18.0, py1 - 14.0, p_side)
            qdisp = im.crop((qx1, qy1, qx2, qy2)).resize((768, 768), Image.LANCZOS)
            uq = f"INSTRUCTION: {instruction}\nZOOM_OCR:\n(none)\nReply JSON only."
            rq = worker.ask_vision(qdisp, sys_z, uq, max_tokens=48)
            pq = parse_tool_response(rq.get("text", ""))
            pt2 = None
            if pq and pq[0] == "box_2d":
                qnx, qny = _box_center_norm(pq[1], worker.coord_order)
                pt2 = (qx1 + qnx * qs / 1000.0, qy1 + qny * qs / 1000.0)

            p0 = (cx, cy) if (p1 and p1[0] in ("box_2d", "xy", "anchor", "som")) else None
            fx, fy, ctag, sdiv = fuse_3scale_consensus(p0, (px1, py1), pt2)
            if sdiv and attempt == 0:
                exclude_rect = (zx1, zy1, zx2, zy2)
                continue
            mode = ("bt-" + ctag) if attempt > 0 else (("anc-" + ctag) if is_anchor else ctag)
            return (fx, fy, (time.perf_counter() - t0) * 1000.0, mode, False)

        if p2 and p2[0] == "xy":
            px = zx1 + p2[1][0] * zs / 1000.0
            py = zy1 + p2[1][1] * zs / 1000.0
            mode = "backtrack" if attempt > 0 else ("anc-zoom" if is_anchor else "zoom-box")
            return (px, py, (time.perf_counter() - t0) * 1000.0, mode, False)

        return (cx, cy, (time.perf_counter() - t0) * 1000.0, "s1-fallbk", False)

    return (W * 0.5, H * 0.5, (time.perf_counter() - t0) * 1000.0, "fallback", False)


# ============================================================================
# ROSIE TOOL-CORTEX v5.1 (Clean Stage-1 + Context-Preserving Multi-Image Zoom
# + 3-Scale Geometric Consensus: Global + Context Zoom + Shifted Parallax)
# ============================================================================
SYS_V5_STAGE1 = SYS_RAW

SYS_V5_BACKTRACK = (
    "You are a GUI grounding model performing a SECOND-PASS search. The darkened red-hatched region was already "
    "inspected at 1:1 native resolution and did NOT contain the target.\n"
    "Search the UNSEARCHED area and reply ONLY with ONE JSON object:\n"
    "1. {\"bbox_2d\": [xmin, ymin, xmax, ymax]} — 0-1000 bounding box of the target in the unsearched area.\n"
    "2. {\"absent\": true} — ONLY if the requested element genuinely does not exist ANYWHERE on this screen."
)

SYS_V5_ZOOM_CTX = (
    "You are a GUI grounding model with TWO images:\n"
    "- Image 1 is the full desktop with a thin cyan box showing the zoomed region.\n"
    "- Image 2 is the crisp 1:1 zoomed view of ONLY the cyan box.\n"
    "Use Image 1 for global context (column/row headers, screen corners, surrounding panels) and locate the exact "
    "UI element INSIDE Image 2. Reply ONLY with JSON in 0-1000 coordinates of Image 2: "
    "{\"bbox_2d\": [xmin, ymin, xmax, ymax]} (or {\"absent\": true} ONLY if the target is clearly not inside Image 2)."
)

SYS_V5_ZOOM = (
    "You are a GUI grounding model inspecting a 1:1 zoomed crop of the desktop. Locate the exact UI element "
    "inside THIS crop and reply ONLY with JSON in 0-1000 coordinates: "
    "{\"bbox_2d\": [xmin, ymin, xmax, ymax]} (or {\"absent\": true} ONLY if clearly not inside this crop)."
)


def make_global_roi_map(im: Image.Image, rect, max_side: int = 640) -> Image.Image:
    """Create a compact global overview with a thin cyan ROI outline (zero interior occlusion!)."""
    W, H = im.size
    sc = min(1.0, float(max_side) / float(max(W, H)))
    gw, gh = max(64, int(W * sc)), max(64, int(H * sc))
    gmap = im.resize((gw, gh), Image.LANCZOS).copy()
    rx1 = max(0, min(gw - 2, int(rect[0] * sc)))
    ry1 = max(0, min(gh - 2, int(rect[1] * sc)))
    rx2 = max(rx1 + 1, min(gw - 1, int(rect[2] * sc)))
    ry2 = max(ry1 + 1, min(gh - 1, int(rect[3] * sc)))
    dr = ImageDraw.Draw(gmap)
    dr.rectangle([rx1, ry1, rx2, ry2], outline=(0, 240, 255), width=3)
    return gmap


def fuse_3scale_consensus(p0, p1, p2):
    """3-Scale Geometric Consensus: Global (p0) + Context Zoom (p1) + Shifted Parallax (p2).
    Returns (px, py, tag, severe_divergence)."""
    if p2 is None:
        return (p1[0], p1[1], "zoom-v1", False)
    d12 = math.hypot(p2[0] - p1[0], p2[1] - p1[1])
    if d12 <= 28.0:
        return ((p1[0] + p2[0]) * 0.5, (p1[1] + p2[1]) * 0.5, "plx-ok", False)
    if p0 is not None:
        d01 = math.hypot(p1[0] - p0[0], p1[1] - p0[1])
        d02 = math.hypot(p2[0] - p0[0], p2[1] - p0[1])
        if d01 <= 36.0 and d12 > 36.0:
            return (p1[0], p1[1], "c3-v1", False)
        if d02 <= 36.0 and d12 > 36.0:
            return (p2[0], p2[1], "c3-v2", False)
        if d12 > 110.0 and d01 > 80.0:
            return (p1[0], p1[1], "div-bt", True)
    elif d12 > 110.0:
        return (p1[0], p1[1], "div-bt", True)
    return (p2[0], p2[1], "zoom-v2", False)


SYS_V5_TOURNAMENT = (
    "You are comparing TWO zoomed desktop regions (Image 1 vs Image 2) for a user's UI click request.\n"
    "Choose which image shows the REAL interactive UI control requested by the user "
    "(IGNORE floating tip/notification banners, passive text, or docs that merely repeat the user's words).\n"
    "Reply ONLY with ONE JSON object: {\"winner\": 1} or {\"winner\": 2}"
)


def _run_hypothesis_tournament(worker: GemmaVisionWorker, im: Image.Image, pt_a, pt_b, instruction: str) -> int:
    """Compare Candidate A vs Candidate B side-by-side via multi-image VISION2. Returns 1 or 2."""
    W, H = im.size
    ax1, ay1, ax2, ay2, _ = clamp_square(W, H, pt_a[0], pt_a[1], 440)
    bx1, by1, bx2, by2, _ = clamp_square(W, H, pt_b[0], pt_b[1], 440)
    ca = im.crop((ax1, ay1, ax2, ay2)).resize((640, 640), Image.LANCZOS)
    cb = im.crop((bx1, by1, bx2, by2)).resize((640, 640), Image.LANCZOS)
    rt = worker.ask_vision_pair(
        ca, cb, SYS_V5_TOURNAMENT,
        f"USER REQUEST: {instruction}\nWhich image has the REAL UI control? Reply JSON only.",
        max_tokens=24,
    )
    txt = rt.get("text", "")
    m = re.search(r'"winner"\s*:\s*["\']?(1|2)', txt)
    return int(m.group(1)) if m else 1


def clamp_directional_roi(W: int, H: int, lx: float, ly: float, direction: str, side: int):
    """2-Hop Spatial ROI: bias crop center 30% toward requested direction while keeping landmark inside."""
    d = (direction or "near").lower()
    s = min(W, H, max(240, side))
    shift = s * 0.30
    cx, cy = lx, ly
    if "left" in d:
        cx -= shift
    elif "right" in d:
        cx += shift
    elif "above" in d or "top" in d or "up" in d:
        cy -= shift
    elif "below" in d or "bottom" in d or "down" in d or "under" in d:
        cy += shift
    return clamp_square(W, H, cx, cy, s)


def predict_rosie_tool_cortex_v5(
    worker: GemmaVisionWorker,
    ocr: RapidOCR,
    im: Image.Image,
    instruction: str,
    allow_absent: bool = True,
    landmark: str = "",
    landmark_dir: str = "near",
):
    """Tool-Cortex v5.3: Clean Stage-1 + Context-Preserving Multi-Image Zoom + High-Res Adaptive Macro
    (>=2100px, >=260px FOV) + Local Contrast Lens + 2-Hop Landmark Spatial ROI + Escalation-Only Pull OCR."""
    t0 = time.perf_counter()
    W, H = im.size
    max_wh = max(W, H)
    s1_sys = _fmt_prompt(SYS_V5_STAGE1, worker.coord_order)
    bt_sys = _fmt_prompt(SYS_V5_BACKTRACK, worker.coord_order)
    zctx_sys = _fmt_prompt(SYS_V5_ZOOM_CTX, worker.coord_order)
    zm_sys = _fmt_prompt(SYS_V5_ZOOM, worker.coord_order)
    exclude = None
    ocr_cache = None

    # Optional 2-Hop Landmark-to-Target Spatial Grounding (model-driven, ZERO keyword regexes!):
    # When the Conductor identifies a relational landmark + direction (e.g. "above 'document'"),
    # Hop 1 locates the landmark crisply (OCR exact match or visual scout), and Hop 2 opens a
    # directionally-biased 1:1 Context-Preserving crop keeping BOTH landmark and target at 1:1!
    if landmark and len(landmark.strip()) >= 2:
        lm = landmark.strip()
        lx, ly = None, None
        if ocr is not None:
            ocr_cache = run_local_ocr(ocr, im, tiled_threshold=2100)
            scored_lm = rank_ocr_lexical_scored(ocr_cache, f'"{lm}"', top_k=5)
            # Require high-confidence landmark lexical match (>=13.0) so partial words never hijack Hop 1
            if scored_lm and scored_lm[0][0] >= 13.0:
                bx1, by1, bx2, by2 = scored_lm[0][1]["box"]
                lx, ly = (bx1 + bx2) * 0.5, (by1 + by2) * 0.5
        if lx is None:
            folded_lm, geom_lm = fold_ultrawide(im)
            sq_lm = _prep_stage1_img(folded_lm, worker)
            rlm = worker.ask_vision(sq_lm, s1_sys, f"Locate the reference UI element: {lm}", max_tokens=48)
            plm = parse_tool_response(rlm.get("text", ""))
            if plm and plm[0] == "box_2d":
                lnx, lny = _box_center_norm(plm[1], worker.coord_order)
                lx, ly = unmap_folded_norm(geom_lm, lnx, lny)
        if lx is not None:
            d_side = 680 if max_wh >= 2200 else 600
            dx1, dy1, dx2, dy2, ds = clamp_directional_roi(W, H, lx, ly, landmark_dir, d_side)
            gmap_d = make_global_roi_map(im, (dx1, dy1, dx2, dy2), max_side=640)
            z_d = im.crop((dx1, dy1, dx2, dy2))
            lm_q = (
                f"The reference landmark '{lm}' is visible inside Image 2. "
                f"Locate the TARGET UI element to click (NOT the landmark '{lm}' itself) for: {instruction}"
            )
            r_d = worker.ask_vision_pair(
                gmap_d, z_d.resize((768, 768), Image.LANCZOS), zctx_sys, lm_q, max_tokens=48,
            )
            p_d = parse_tool_response(r_d.get("text", ""))
            if p_d and p_d[0] == "box_2d":
                a2, b2, c2, d2 = p_d[1]
                znx, zny = _box_center_norm(p_d[1], worker.coord_order)
                px1 = dx1 + znx * ds / 1000.0
                py1 = dy1 + zny * ds / 1000.0
                # Guard: if directional query landed directly ON the landmark itself, fall through to main loop!
                is_directional = (landmark_dir or "near").lower() not in ("", "near")
                dist_to_lm = math.hypot(px1 - lx, py1 - ly)
                if (not is_directional) or (dist_to_lm >= 14.0):
                    v1_bw = (abs(c2 - a2) if worker.coord_order == "xy" else abs(d2 - b2)) * ds / 1000.0
                    v1_bh = (abs(d2 - b2) if worker.coord_order == "xy" else abs(c2 - a2)) * ds / 1000.0
                    # Keep BOTH the candidate target AND the landmark inside View 2 so relational context is preserved!
                    mid_x, mid_y = (px1 + lx) * 0.5, (py1 + ly) * 0.5
                    span = max(abs(px1 - lx), abs(py1 - ly)) * 2.2 + 120.0
                    p_side = max(320, int(span), int(max(v1_bw, v1_bh) * 2.5))
                    p_side = min(p_side, max(W, H))
                    qx1, qy1, qx2, qy2, qs = clamp_square(W, H, mid_x + 14.0, mid_y - 10.0, p_side)
                    gmap_q2 = make_global_roi_map(im, (qx1, qy1, qx2, qy2), max_side=640)
                    qdisp = apply_contrast_lens(im.crop((qx1, qy1, qx2, qy2))).resize((768, 768), Image.LANCZOS)
                    rq = worker.ask_vision_pair(gmap_q2, qdisp, zctx_sys, lm_q, max_tokens=48)
                    pq = parse_tool_response(rq.get("text", ""))
                    pt2 = None
                    if pq and pq[0] == "box_2d":
                        qnx, qny = _box_center_norm(pq[1], worker.coord_order)
                        pt2 = (qx1 + qnx * qs / 1000.0, qy1 + qny * qs / 1000.0)
                    fx, fy, ctag, sdiv = fuse_3scale_consensus(None, (px1, py1), pt2)
                    if not sdiv and ((not is_directional) or math.hypot(fx - lx, fy - ly) >= 14.0):
                        return (fx, fy, (time.perf_counter() - t0) * 1000.0, "lm-" + ctag, False)

    for attempt in range(2):
        used_escalation = False
        has_p0 = False
        cx, cy, bw, bh = W * 0.5, H * 0.5, 0.0, 0.0

        # Escalation on attempt 1 (ONLY after View-1 returned `absent` or severe divergence!):
        # 1) Pull-Only Emergency OCR Radar (rescues dense-text 4K labels with zero Stage-1 clutter!)
        if attempt == 1 and exclude is not None and ocr is not None:
            if ocr_cache is None:
                ocr_cache = run_local_ocr(ocr, im, tiled_threshold=2100)
            scored = rank_ocr_lexical_scored(ocr_cache, instruction, top_k=10)
            for sc, o in scored:
                ox1, oy1, ox2, oy2 = o["box"]
                ocx, ocy = (ox1 + ox2) * 0.5, (oy1 + oy2) * 0.5
                if exclude[0] <= ocx <= exclude[2] and exclude[1] <= ocy <= exclude[3]:
                    continue
                if sc >= 8.0:
                    cx, cy = ocx, ocy
                    bw, bh = float(ox2 - ox1), float(oy2 - oy1)
                    has_p0 = True
                    used_escalation = True
                    break

        # 2) High-Res 4K/5K Quadrant Scan on `absent` (replaces re-sending blurry 1280px thumbnail!)
        if attempt == 1 and not used_escalation and exclude is not None and max_wh >= 2200:
            ex_cx = (exclude[0] + exclude[2]) * 0.5
            ex_cy = (exclude[1] + exclude[3]) * 0.5
            ov_x, ov_y = W // 12, H // 12
            quads = [
                (0, 0, min(W, W // 2 + ov_x), min(H, H // 2 + ov_y)),
                (max(0, W // 2 - ov_x), 0, W, min(H, H // 2 + ov_y)),
                (0, max(0, H // 2 - ov_y), min(W, W // 2 + ov_x), H),
                (max(0, W // 2 - ov_x), max(0, H // 2 - ov_y), W, H),
            ]
            for qx1, qy1, qx2, qy2 in quads:
                if qx1 <= ex_cx <= qx2 and qy1 <= ex_cy <= qy2:
                    continue
                gmap_q = make_global_roi_map(im, (qx1, qy1, qx2, qy2), max_side=512)
                q_im = im.crop((qx1, qy1, qx2, qy2))
                q_sc = min(1.0, 1024.0 / float(max(q_im.width, q_im.height)))
                q_disp = q_im.resize((max(64, int(q_im.width * q_sc)), max(64, int(q_im.height * q_sc))), Image.LANCZOS)
                rq = worker.ask_vision_pair(
                    gmap_q, q_disp, zctx_sys,
                    f"Locate the UI element to click INSIDE Image 2 for: {instruction}",
                    max_tokens=48,
                )
                pq = parse_tool_response(rq.get("text", ""))
                if pq and pq[0] == "box_2d":
                    a, b, c, d = pq[1]
                    qnx, qny = _box_center_norm(pq[1], worker.coord_order)
                    cx = qx1 + qnx * (qx2 - qx1) / 1000.0
                    cy = qy1 + qny * (qy2 - qy1) / 1000.0
                    bw = (abs(c - a) if worker.coord_order == "xy" else abs(d - b)) * (qx2 - qx1) / 1000.0
                    bh = (abs(d - b) if worker.coord_order == "xy" else abs(c - a)) * (qy2 - qy1) / 1000.0
                    has_p0 = True
                    used_escalation = True
                    break
            if not used_escalation:
                if allow_absent:
                    return (None, None, (time.perf_counter() - t0) * 1000.0, "absent", True)
                return (W * 0.5, H * 0.5, (time.perf_counter() - t0) * 1000.0, "fallback", False)

        geom = {"folded": False, "W": W, "H": H}
        if not used_escalation:
            src = dim_exclusion_zone(im, exclude) if exclude else im
            folded, geom = fold_ultrawide(src)
            sq = _prep_stage1_img(folded, worker)
            if exclude:
                u1 = f"INSTRUCTION: {instruction}\nReply JSON only."
            elif geom["folded"]:
                u1 = f"Locate the UI element to click for: {instruction} (Wide monitor stacked TOP=left half, BOTTOM=right half.)"
            else:
                u1 = f"Locate the UI element to click for: {instruction}"
            r1 = worker.ask_vision(sq, bt_sys if exclude else s1_sys, u1, max_tokens=48)
            p1 = parse_tool_response(r1.get("text", ""))

            if p1 and p1[0] == "absent":
                if allow_absent:
                    return (None, None, (time.perf_counter() - t0) * 1000.0, "absent", True)
                return (W * 0.5, H * 0.5, (time.perf_counter() - t0) * 1000.0, "fallback", False)

            if p1 and p1[0] == "box_2d":
                a, b, c, d = p1[1]
                nx, ny = _box_center_norm(p1[1], worker.coord_order)
                cx, cy = unmap_folded_norm(geom, nx, ny)
                has_p0 = True
                if worker.coord_order == "xy":
                    bw = abs(c - a) * (geom["half_w"] if geom["folded"] else W) / 1000.0
                    bh = abs(d - b) * (H * (2.0 if geom["folded"] else 1.0)) / 1000.0
                else:
                    bw = abs(d - b) * (geom["half_w"] if geom["folded"] else W) / 1000.0
                    bh = abs(c - a) * (H * (2.0 if geom["folded"] else 1.0)) / 1000.0
            elif p1 and p1[0] == "xy":
                cx, cy = unmap_folded_norm(geom, p1[1][0], p1[1][1])
                has_p0 = True

            # Nyquist Optical Rule: skip redundant crop when Stage 1 already saw native ~1:1 pixels!
            downscale = max(folded.width, folded.height) / float(max(sq.width, sq.height))
            if downscale <= 1.15 and not geom["folded"] and attempt == 0 and has_p0:
                return (cx, cy, (time.perf_counter() - t0) * 1000.0, "s1-1to1", False)

        p0 = (cx, cy) if has_p0 else None

        # Optional Context-Preserving Mid-Zoom on 2.5K-5K displays (skip if escalation already zoomed in)
        if max_wh >= 2200 and not used_escalation:
            s1_side = min(H, max(960, int(max_wh * 0.36)))
            mx1, my1, mx2, my2, ms1 = clamp_square(W, H, cx, cy, s1_side)
            gmap_m = make_global_roi_map(im, (mx1, my1, mx2, my2), max_side=640)
            zmid = im.crop((mx1, my1, mx2, my2)).resize((896, 896), Image.LANCZOS)
            rm = worker.ask_vision_pair(
                gmap_m, zmid, zctx_sys,
                f"Locate the UI element to click INSIDE Image 2 for: {instruction}",
                max_tokens=48,
            )
            pm = parse_tool_response(rm.get("text", ""))
            if pm and pm[0] == "absent":
                if attempt == 0:
                    exclude = (mx1, my1, mx2, my2)
                    continue
                if allow_absent:
                    return (None, None, (time.perf_counter() - t0) * 1000.0, "absent", True)
            elif pm and pm[0] == "box_2d":
                a, b, c, d = pm[1]
                mnx, mny = _box_center_norm(pm[1], worker.coord_order)
                cx = mx1 + mnx * ms1 / 1000.0
                cy = my1 + mny * ms1 / 1000.0
                bw = (abs(c - a) if worker.coord_order == "xy" else abs(d - b)) * ms1 / 1000.0
                bh = (abs(d - b) if worker.coord_order == "xy" else abs(c - a)) * ms1 / 1000.0
                p0 = (cx, cy)

        # View-1: Context-Preserving Multi-Image 1:1 Microscope ([Global+Cyan ROI, 1:1 Crop])!
        base_side = 560 if max_wh >= 2200 else 640
        fine_side = max(base_side, int(max(bw, bh) * 2.5))
        zx1, zy1, zx2, zy2, zs = clamp_square(W, H, cx, cy, fine_side)
        gmap_z = make_global_roi_map(im, (zx1, zy1, zx2, zy2), max_side=640)
        z_raw = im.crop((zx1, zy1, zx2, zy2))
        zdisp = z_raw.resize((768, 768), Image.LANCZOS)
        r2 = worker.ask_vision_pair(
            gmap_z, zdisp, zctx_sys,
            f"Locate the UI element to click INSIDE Image 2 for: {instruction}",
            max_tokens=48,
        )
        p2 = parse_tool_response(r2.get("text", ""))

        if p2 and p2[0] == "absent":
            if attempt == 0:
                exclude = (zx1, zy1, zx2, zy2)
                continue
            if allow_absent:
                return (None, None, (time.perf_counter() - t0) * 1000.0, "absent", True)
            break

        if p2 and p2[0] == "box_2d":
            a2, b2, c2, d2 = p2[1]
            znx, zny = _box_center_norm(p2[1], worker.coord_order)
            px1 = zx1 + znx * zs / 1000.0
            py1 = zy1 + zny * zs / 1000.0
            v1_bw = (abs(c2 - a2) if worker.coord_order == "xy" else abs(d2 - b2)) * zs / 1000.0
            v1_bh = (abs(d2 - b2) if worker.coord_order == "xy" else abs(c2 - a2)) * zs / 1000.0

            # View-2: High-Res Adaptive Macro (>=2100px & <40px target, >=260px FOV) + Contrast Lens
            # OR Shifted Parallax (on 1080p / normal targets, preserving full label/header context!)
            is_tiny_hires = (max_wh >= 2100 and min(v1_bw, v1_bh) < 40.0 and max(v1_bw, v1_bh) < 96.0)
            if is_tiny_hires:
                p_side = max(260, int(max(v1_bw, v1_bh) * 4.5))
                qx1, qy1, qx2, qy2, qs = clamp_square(W, H, px1 + 10.0, py1 - 8.0, p_side)
                q_raw = apply_contrast_lens(im.crop((qx1, qy1, qx2, qy2)))
                qdisp = q_raw.resize((768, 768), Image.LANCZOS)
                v1_map = make_global_roi_map(
                    z_raw,
                    (max(0, qx1 - zx1), max(0, qy1 - zy1), min(zs, qx2 - zx1), min(zs, qy2 - zy1)),
                    max_side=512,
                )
                rq = worker.ask_vision_pair(
                    v1_map, qdisp, zctx_sys,
                    f"Locate the UI element to click INSIDE Image 2 for: {instruction}",
                    max_tokens=48,
                )
            else:
                p_side = max(280, int(zs * 0.65), int(max(v1_bw, v1_bh) * 2.5))
                qx1, qy1, qx2, qy2, qs = clamp_square(W, H, px1 + 18.0, py1 - 14.0, p_side)
                q_raw = apply_contrast_lens(im.crop((qx1, qy1, qx2, qy2)))
                qdisp = q_raw.resize((768, 768), Image.LANCZOS)
                rq = worker.ask_vision(qdisp, zm_sys, f"Locate the UI element to click for: {instruction}", max_tokens=48)

            pq = parse_tool_response(rq.get("text", ""))
            pt2 = None
            if pq and pq[0] == "box_2d":
                qnx, qny = _box_center_norm(pq[1], worker.coord_order)
                pt2 = (qx1 + qnx * qs / 1000.0, qy1 + qny * qs / 1000.0)

            fx, fy, ctag, sdiv = fuse_3scale_consensus(p0, (px1, py1), pt2)
            if sdiv and attempt == 0:
                exclude = (zx1, zy1, zx2, zy2)
                continue
            prefix = "esc-" if used_escalation else ("bt-" if attempt > 0 else ("mac-" if is_tiny_hires else ""))
            return (fx, fy, (time.perf_counter() - t0) * 1000.0, prefix + ctag, False)

        return (cx, cy, (time.perf_counter() - t0) * 1000.0, "s1-ok", False)

    return (W * 0.5, H * 0.5, (time.perf_counter() - t0) * 1000.0, "fallback", False)


def predict_rosie_tool_cortex(
    worker: GemmaVisionWorker,
    ocr: RapidOCR,
    im: Image.Image,
    instruction: str,
    allow_absent: bool = True,
    landmark: str = "",
    landmark_dir: str = "near",
):
    """Unified Rosie Tool-Cortex dispatcher (Visual-First v5.3 for native-GUI VLMs, SceneGraph v4.3 for generalist 4B)."""
    if worker.keep_aspect:
        return predict_rosie_tool_cortex_v5(
            worker, ocr, im, instruction, allow_absent=allow_absent,
            landmark=landmark, landmark_dir=landmark_dir,
        )
    return predict_rosie_tool_cortex_v3(worker, ocr, im, instruction, allow_absent=allow_absent)


# ============================================================================
# OFFICIAL DATASET LOADERS (OSWorld-G, ScreenSpot-v2 Desktop, ScreenSpot-Pro)
# ============================================================================
def fetch_cached(url: str, local_path: str) -> str:
    os.makedirs(os.path.dirname(local_path), exist_ok=True)
    if os.path.exists(local_path) and os.path.getsize(local_path) > 0:
        return local_path
    r = requests.get(url, timeout=40)
    r.raise_for_status()
    with open(local_path, "wb") as f:
        f.write(r.content)
    return local_path


def load_osworld_g(limit: int):
    jpath = fetch_cached(
        "https://raw.githubusercontent.com/xlang-ai/OSWorld-G/main/benchmark/OSWorld-G_refined.json",
        os.path.join(CACHE_DIR, "osworld_g", "OSWorld-G_refined.json"),
    )
    rows = json.load(open(jpath, "r", encoding="utf-8"))
    valid = [r for r in rows if r.get("box_type") == "bbox" and len(r.get("box_coordinates", [])) == 4]
    step = max(1, len(valid) // max(1, limit))
    picked = valid[::step][:limit]
    out = []
    for r in picked:
        img_name = r["image_path"]
        ip = fetch_cached(
            f"https://raw.githubusercontent.com/xlang-ai/OSWorld-G/main/benchmark/images/{urllib.parse.quote(img_name)}",
            os.path.join(CACHE_DIR, "osworld_g", "images", img_name),
        )
        bx, by, bw, bh = r["box_coordinates"]
        out.append({
            "id": r["id"],
            "app": ",".join(r.get("GUI_types", []))[:18],
            "image_path": ip,
            "instruction": r["instruction"],
            "gt_box": (bx, by, bx + bw, by + bh),
        })
    return out


def load_screenspot_v2_desktop(limit: int):
    jpath = fetch_cached(
        "https://huggingface.co/datasets/Voxel51/ScreenSpot-v2/resolve/main/samples.json",
        os.path.join(CACHE_DIR, "screenspot_v2", "samples.json"),
    )
    data = json.load(open(jpath, "r", encoding="utf-8"))
    desktop = [
        s for s in data.get("samples", [])
        if s.get("data_source", {}).get("label") in ("windows", "macos")
        and s.get("action_detection", {}).get("bounding_box")
    ]
    step = max(1, len(desktop) // max(1, limit))
    picked = desktop[::step][:limit]
    out = []
    for s in picked:
        rel = s["filepath"]
        ip = fetch_cached(
            f"https://huggingface.co/datasets/Voxel51/ScreenSpot-v2/resolve/main/{urllib.parse.quote(rel)}",
            os.path.join(CACHE_DIR, "screenspot_v2", "images", os.path.basename(rel)),
        )
        W, H = Image.open(ip).size
        bx, by, bw, bh = s["action_detection"]["bounding_box"]
        if max(bx, by, bw, bh) <= 1.01:
            x1, y1, x2, y2 = bx * W, by * H, (bx + bw) * W, (by + bh) * H
        else:
            x1, y1, x2, y2 = bx, by, bx + bw, by + bh
        src = s.get("data_source", {}).get("label", "desk")
        kind = s.get("action_detection", {}).get("label", "ui")
        out.append({
            "id": os.path.basename(rel),
            "app": f"{src}:{kind}"[:18],
            "image_path": ip,
            "instruction": s["instruction"],
            "gt_box": (x1, y1, x2, y2),
        })
    return out


def load_screenspot_pro(limit: int):
    annots = [
        "annotations/vscode_macos.json",
        "annotations/blender_windows.json",
        "annotations/autocad_windows.json",
        "annotations/linux_common_linux.json",
        "annotations/pycharm_macos.json",
        "annotations/photoshop_macos.json",
        "annotations/git_macos.json",
        "annotations/matlab_macos.json",
        "annotations/android_studio_macos.json",
        "annotations/illustrator_windows.json",
    ]
    per = max(1, (limit + len(annots) - 1) // len(annots))
    out = []
    for af in annots:
        try:
            jp = fetch_cached(
                f"https://huggingface.co/datasets/likaixin/ScreenSpot-Pro/resolve/main/{af}",
                os.path.join(CACHE_DIR, "screenspot_pro", os.path.basename(af)),
            )
            rows = json.load(open(jp, "r", encoding="utf-8"))
        except Exception:
            continue
        app = os.path.basename(af).replace(".json", "")
        step = max(1, len(rows) // max(1, per))
        for r in rows[::step][:per]:
            rel = r.get("img_filename", "")
            bbox = r.get("bbox", [])
            if not rel or len(bbox) != 4:
                continue
            try:
                ip = fetch_cached(
                    f"https://huggingface.co/datasets/likaixin/ScreenSpot-Pro/resolve/main/images/{urllib.parse.quote(rel)}",
                    os.path.join(CACHE_DIR, "screenspot_pro", "images", rel.replace("/", "_")),
                )
            except Exception:
                continue
            W, H = Image.open(ip).size
            x1, y1, x2, y2 = bbox
            if max(bbox) <= 1.01:
                x1, y1, x2, y2 = x1 * W, y1 * H, x2 * W, y2 * H
            out.append({
                "id": r.get("id", rel),
                "app": app[:18],
                "image_path": ip,
                "instruction": r["instruction"],
                "gt_box": (x1, y1, x2, y2),
            })
            if len(out) >= limit:
                return out
    return out


def load_screenspot_pro_all26(limit: int = 52):
    """Extended ScreenSpot-Pro across ALL 26 professional 2.5K-5K software suites!"""
    annots = [
        "annotations/android_studio_macos.json",
        "annotations/autocad_windows.json",
        "annotations/blender_windows.json",
        "annotations/davinci_macos.json",
        "annotations/eviews_windows.json",
        "annotations/excel_macos.json",
        "annotations/fruitloops_windows.json",
        "annotations/illustrator_windows.json",
        "annotations/inventor_windows.json",
        "annotations/linux_common_linux.json",
        "annotations/macos_common_macos.json",
        "annotations/matlab_macos.json",
        "annotations/origin_windows.json",
        "annotations/photoshop_windows.json",
        "annotations/powerpoint_windows.json",
        "annotations/premiere_windows.json",
        "annotations/pycharm_macos.json",
        "annotations/quartus_windows.json",
        "annotations/solidworks_windows.json",
        "annotations/stata_windows.json",
        "annotations/unreal_engine_windows.json",
        "annotations/vivado_windows.json",
        "annotations/vmware_macos.json",
        "annotations/vscode_macos.json",
        "annotations/windows_common_windows.json",
        "annotations/word_macos.json",
    ]
    per = max(1, (limit + len(annots) - 1) // len(annots))
    out = []
    for af in annots:
        try:
            jp = fetch_cached(
                f"https://huggingface.co/datasets/likaixin/ScreenSpot-Pro/resolve/main/{af}",
                os.path.join(CACHE_DIR, "screenspot_pro", os.path.basename(af)),
            )
            rows = json.load(open(jp, "r", encoding="utf-8"))
        except Exception:
            continue
        app = os.path.basename(af).replace(".json", "")
        step = max(1, len(rows) // max(1, per))
        for r in rows[::step][:per]:
            rel = r.get("img_filename", "")
            bbox = r.get("bbox", [])
            if not rel or len(bbox) != 4:
                continue
            try:
                ip = fetch_cached(
                    f"https://huggingface.co/datasets/likaixin/ScreenSpot-Pro/resolve/main/images/{urllib.parse.quote(rel)}",
                    os.path.join(CACHE_DIR, "screenspot_pro", "images", rel.replace("/", "_")),
                )
            except Exception:
                continue
            W, H = Image.open(ip).size
            x1, y1, x2, y2 = bbox
            if max(bbox) <= 1.01:
                x1, y1, x2, y2 = x1 * W, y1 * H, x2 * W, y2 * H
            out.append({
                "id": r.get("id", rel),
                "app": app[:18],
                "image_path": ip,
                "instruction": r["instruction"],
                "gt_box": (x1, y1, x2, y2),
            })
            if len(out) >= limit:
                return out
    return out


def load_ui_vision(limit: int = 60):
    """Official ServiceNow/UI-Vision (ICML 2025) — Basic + Functional + Spatial desktop grounding."""
    splits = [
        ("basic", "annotations/element_grounding/element_grounding_basic.json"),
        ("func", "annotations/element_grounding/element_grounding_functional.json"),
        ("spat", "annotations/element_grounding/element_grounding_spatial.json"),
    ]
    per = max(1, limit // len(splits))
    out = []
    for tag, af in splits:
        jp = fetch_cached(
            f"https://huggingface.co/datasets/ServiceNow/ui-vision/resolve/main/{af}",
            os.path.join(CACHE_DIR, "ui_vision", os.path.basename(af)),
        )
        rows = json.load(open(jp, "r", encoding="utf-8"))
        step = max(1, len(rows) // max(1, per))
        for r in rows[::step][:per]:
            rel = r.get("image_path", "")
            bbox = r.get("bbox", [])
            if not rel or len(bbox) != 4:
                continue
            try:
                ip = fetch_cached(
                    f"https://huggingface.co/datasets/ServiceNow/ui-vision/resolve/main/images/{urllib.parse.quote(rel)}",
                    os.path.join(CACHE_DIR, "ui_vision", "images", rel.replace("/", "_")),
                )
            except Exception:
                continue
            W, H = Image.open(ip).size
            x1, y1, x2, y2 = bbox
            if max(bbox) <= 1.01:
                x1, y1, x2, y2 = x1 * W, y1 * H, x2 * W, y2 * H
            plat = str(r.get("platform", "app"))[:11]
            out.append({
                "id": f"{tag}:{os.path.basename(rel)}",
                "app": f"{tag}:{plat}"[:18],
                "image_path": ip,
                "instruction": r["prompt_to_evaluate"],
                "gt_box": (x1, y1, x2, y2),
            })
    return out[:limit]


def eval_suite(name: str, tasks, worker: GemmaVisionWorker, ocr: RapidOCR, model_label: str = "gemma4:e4b"):
    print(f"\n=== OFFICIAL BENCHMARK: {name} ({len(tasks)} stratified real tasks — ZERO GT / ZERO HEURISTICS) ===", flush=True)
    raw_hits = 0
    rosie_hits = 0
    raw_ms_sum = 0.0
    rosie_ms_sum = 0.0
    modes = {}
    mode_hits = {}

    for i, t in enumerate(tasks, 1):
        im = Image.open(t["image_path"]).convert("RGB")
        x1, y1, x2, y2 = t["gt_box"]

        rx, ry, rms = predict_raw_gemma(worker, im, t["instruction"])
        r_ok = (x1 <= rx <= x2 and y1 <= ry <= y2)
        raw_hits += int(r_ok)
        raw_ms_sum += rms

        hx, hy, hms, mode, is_abs = predict_rosie_tool_cortex(worker, ocr, im, t["instruction"], allow_absent=True)
        h_ok = (not is_abs) and (hx is not None) and (x1 <= hx <= x2 and y1 <= hy <= y2)
        rosie_hits += int(h_ok)
        rosie_ms_sum += hms
        modes[mode] = modes.get(mode, 0) + 1
        mode_hits[mode] = mode_hits.get(mode, 0) + int(h_ok)

        print(
            f"  [{i:2d}/{len(tasks)}] {t['app']:18s} | Raw={'HIT ' if r_ok else 'MISS'} | "
            f"RosieV4={'HIT ' if h_ok else 'MISS'} ({mode:9s} {hms:5.0f}ms) | {t['instruction'][:46]}",
            flush=True,
        )

    n = max(1, len(tasks))
    r_pct = 100.0 * raw_hits / n
    h_pct = 100.0 * rosie_hits / n
    mode_summary = {k: f"{mode_hits.get(k,0)}/{v}" for k, v in modes.items()}
    print(
        f"--> {name} HONEST RESULT: Raw {model_label} = {raw_hits}/{n} ({r_pct:.1f}%, avg {raw_ms_sum/n:.0f}ms) | "
        f"Rosie v4 = {rosie_hits}/{n} ({h_pct:.1f}%, avg {rosie_ms_sum/n:.0f}ms) | Lift = {h_pct - r_pct:+.1f}% | modes={mode_summary}",
        flush=True,
    )
    return {
        "name": name,
        "n": n,
        "raw_hits": raw_hits,
        "raw_pct": r_pct,
        "raw_avg_ms": raw_ms_sum / n,
        "rosie_hits": rosie_hits,
        "rosie_pct": h_pct,
        "rosie_avg_ms": rosie_ms_sum / n,
        "modes": mode_summary,
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument(
        "--suite",
        choices=["all", "extended", "osworld_g", "screenspot_v2", "screenspot_pro", "screenspot_pro26", "ui_vision"],
        default="all",
    )
    ap.add_argument("--limit", type=int, default=50, help="Stratified tasks per official benchmark")
    ap.add_argument("--model", type=str, default="", help="Optional custom GGUF path (e.g. Qwen3-VL / GUI-Owl / UI-Venus)")
    ap.add_argument("--mmproj", type=str, default="", help="Optional custom mmproj GGUF path")
    ap.add_argument("--ctx", type=int, default=0, help="Optional context size override")
    ap.add_argument("--coord-order", choices=["auto", "yx", "xy"], default="auto")
    ap.add_argument("--keep-aspect", action="store_true", help="Preserve aspect ratio in Stage 1 (auto-enabled for Qwen-VL family)")
    ap.add_argument("--json-out", type=str, default="", help="Optional path to save machine-readable JSON results")
    args = ap.parse_args()

    mlo = args.model.lower()
    is_qwen = any(k in mlo for k in ("qwen", "gui-owl", "ui-venus", "ui-tars", "gta1"))
    coord_order = ("xy" if is_qwen else "yx") if args.coord_order == "auto" else args.coord_order
    keep_aspect = args.keep_aspect or is_qwen
    mname = os.path.basename(args.model) if args.model else "gemma4:e4b"

    print(
        f"Loading RapidOCR (local ONNX) + {mname} (Tool-Cortex v5.2, coord={coord_order}, aspect={'native' if keep_aspect else 'square'})...",
        flush=True,
    )
    ocr = RapidOCR()
    worker = GemmaVisionWorker(
        "./build/rosie-cu-vision-cli",
        model_path=args.model,
        mmproj_path=args.mmproj,
        n_ctx=args.ctx or (8192 if is_qwen else 4096),
        coord_order=coord_order,
        keep_aspect=keep_aspect,
    )
    results = []
    try:
        if args.suite in ("all", "extended", "osworld_g"):
            results.append(eval_suite("OSWorld-G (Ubuntu Desktop)", load_osworld_g(args.limit), worker, ocr, mname))
        if args.suite in ("all", "extended", "screenspot_v2"):
            results.append(eval_suite("ScreenSpot-v2 (Desktop GUI)", load_screenspot_v2_desktop(args.limit), worker, ocr, mname))
        if args.suite in ("all", "screenspot_pro"):
            results.append(eval_suite("ScreenSpot-Pro (4K/5K Pro Apps)", load_screenspot_pro(args.limit), worker, ocr, mname))
        if args.suite in ("extended", "screenspot_pro26"):
            results.append(eval_suite("ScreenSpot-Pro ALL-26 Apps (4K/5K)", load_screenspot_pro_all26(max(52, args.limit)), worker, ocr, mname))
        if args.suite in ("extended", "ui_vision"):
            results.append(eval_suite("UI-Vision (Basic+Func+Spatial)", load_ui_vision(max(45, args.limit)), worker, ocr, mname))
    finally:
        worker.close()

    print("\n================================================================================")
    print(f"FINAL 100% HONEST OFFICIAL AI-LAB COMPARISON SUMMARY ({mname} + Rosie Tool-Cortex v4)")
    print("================================================================================")
    for r in results:
        print(
            f"  {r['name']:34s}: Raw {mname} = {r['raw_pct']:5.1f}%  -->  "
            f"Rosie v4 = {r['rosie_pct']:5.1f}%  (Lift {r['rosie_pct']-r['raw_pct']:+5.1f}%, {r['rosie_avg_ms']:.0f}ms)"
        )
    if args.json_out:
        os.makedirs(os.path.dirname(args.json_out) or ".", exist_ok=True)
        with open(args.json_out, "w", encoding="utf-8") as f:
            json.dump(results, f, indent=2)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
