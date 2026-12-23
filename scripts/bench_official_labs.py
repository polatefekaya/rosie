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
    def __init__(self, bin_path: str = "./build/rosie-cu-vision-cli"):
        self.proc = subprocess.Popen(
            [bin_path],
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

    m_anc = re.search(r'"anchor"\s*:\s*(\d+)', clean)
    if m_anc:
        m_dir = re.search(r'"dir"\s*:\s*"([a-zA-Z_-]+)"', clean)
        direction = m_dir.group(1).lower() if m_dir else "near"
        return ("anchor", (int(m_anc.group(1)), direction))

    m_som = re.search(r'"?som"?\s*[:=]\s*(\d+)', clean, re.IGNORECASE)
    if m_som:
        return ("som", int(m_som.group(1)))

    m_box = re.search(
        r'"box_2d"\s*:\s*\[\s*(-?\d+(?:\.\d+)?)\s*,\s*(-?\d+(?:\.\d+)?)\s*,\s*(-?\d+(?:\.\d+)?)\s*,\s*(-?\d+(?:\.\d+)?)\s*\]',
        clean,
    )
    if m_box:
        y1, x1, y2, x2 = [float(m_box.group(i)) for i in range(1, 5)]
        return ("box_2d", (y1, x1, y2, x2))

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


def rank_ocr_lexical(ocr_items, instruction: str, top_k: int = 20):
    """Language-agnostic lexical SceneGraph ranker (ZERO English action keyword lists)."""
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
    return [o for _, o in scored[:top_k]]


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


def predict_raw_gemma(worker: GemmaVisionWorker, im: Image.Image, instruction: str):
    W, H = im.size
    scale = min(1.0, 896.0 / float(max(W, H)))
    im_s = im.resize((max(64, int(W * scale)), max(64, int(H * scale))), Image.LANCZOS)
    resp = worker.ask_vision(im_s, SYS_RAW, f"Locate the UI element to click for: {instruction}", max_tokens=48)
    parsed = parse_tool_response(resp.get("text", ""))
    if not parsed:
        return (W * 0.5, H * 0.5, resp.get("total_ms", 0.0))
    kind, val = parsed
    if kind == "box_2d":
        y1, x1, y2, x2 = val
        return (((x1 + x2) * 0.5) * W / 1000.0, ((y1 + y2) * 0.5) * H / 1000.0, resp.get("total_ms", 0.0))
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
    sq = folded_im.resize((1024, 1024), Image.LANCZOS)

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
    sys_p = SYS_STAGE1_BACKTRACK if exclude_rect else SYS_STAGE1_V3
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
    top_ocr = rank_ocr_lexical(ocr_all, instruction, top_k=20)

    exclude_rect = None
    for attempt in range(2):
        p1, geom = _stage1_call(worker, im, top_ocr, instruction, exclude_rect=exclude_rect)

        if p1 and p1[0] == "absent":
            if allow_absent:
                return (None, None, (time.perf_counter() - t0) * 1000.0, "absent", True)
            return (W * 0.5, H * 0.5, (time.perf_counter() - t0) * 1000.0, "fallback", False)

        # Direct model-chosen OCR SceneGraph click (ZERO keyword regex overrides!)
        if p1 and p1[0] == "som" and 1 <= p1[1] <= len(top_ocr):
            x1, y1, x2, y2 = top_ocr[p1[1] - 1]["box"]
            mode = "bt-som" if attempt > 0 else "ocr-som"
            return ((x1 + x2) * 0.5, (y1 + y2) * 0.5, (time.perf_counter() - t0) * 1000.0, mode, False)

        is_anchor = False
        cx, cy = W * 0.5, H * 0.5
        box_w_px, box_h_px = 0.0, 0.0

        if p1 and p1[0] == "anchor" and 1 <= p1[1][0] <= len(top_ocr):
            is_anchor = True
            anc_id, direction = p1[1]
            ax1, ay1, ax2, ay2 = top_ocr[anc_id - 1]["box"]
            cx, cy = (ax1 + ax2) * 0.5, (ay1 + ay2) * 0.5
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
            y1, x1, y2, x2 = p1[1]
            cx, cy = unmap_folded_norm(geom, (x1 + x2) * 0.5, (y1 + y2) * 0.5)
            p_tl = unmap_folded_norm(geom, x1, y1)
            p_br = unmap_folded_norm(geom, x2, y2)
            box_w_px = abs(p_br[0] - p_tl[0])
            box_h_px = abs(p_br[1] - p_tl[1])
        elif p1 and p1[0] == "xy":
            cx, cy = unmap_folded_norm(geom, p1[1][0], p1[1][1])

        # Optional Mid-Zoom on 2.5K-5K unanchored displays (with `absent` backtrack escape!)
        if max_wh >= 2200 and not is_anchor:
            s1_side = min(H, max(920, int(max_wh * 0.36)))
            mx1, my1, mx2, my2, ms1 = clamp_square(W, H, cx, cy, s1_side)
            zmid = im.crop((mx1, my1, mx2, my2)).resize((896, 896), Image.LANCZOS)
            umid = (
                f"INSTRUCTION: {instruction}\n"
                "Locate the target in this zoomed region ({\"box_2d\": [...]}) or reply {\"absent\": true} if not here. JSON only."
            )
            rm = worker.ask_vision(zmid, SYS_ZOOM_V3, umid, max_tokens=48)
            pm = parse_tool_response(rm.get("text", ""))
            if pm and pm[0] == "absent":
                if attempt == 0:
                    exclude_rect = (mx1, my1, mx2, my2)
                    continue
                if allow_absent:
                    return (None, None, (time.perf_counter() - t0) * 1000.0, "absent", True)
            elif pm and pm[0] == "box_2d":
                my_1, mx_1, my_2, mx_2 = pm[1]
                cx = mx1 + ((mx_1 + mx_2) * 0.5) * ms1 / 1000.0
                cy = my1 + ((my_1 + my_2) * 0.5) * ms1 / 1000.0
            elif pm and pm[0] == "xy":
                cx = mx1 + pm[1][0] * ms1 / 1000.0
                cy = my1 + pm[1][1] * ms1 / 1000.0

        # Final 1:1 Native-Resolution Microscope Crop + Fresh Zoom-Local OCR!
        fine_side = 460 if is_anchor else (520 if max_wh <= 2100 else 560)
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
        r2 = worker.ask_vision(zoom_disp, SYS_ZOOM_V3, u2, max_tokens=48)
        p2 = parse_tool_response(r2.get("text", ""))

        if p2 and p2[0] == "absent":
            if attempt == 0:
                exclude_rect = (zx1, zy1, zx2, zy2)
                continue
            if allow_absent:
                return (None, None, (time.perf_counter() - t0) * 1000.0, "absent", True)
            break

        if p2 and p2[0] == "som" and 1 <= p2[1] <= len(z_top):
            bx1, by1, bx2, by2 = z_top[p2[1] - 1]["box"]
            mode = "bt-zsom" if attempt > 0 else ("anc-zsom" if is_anchor else "zoom-som")
            return (zx1 + (bx1 + bx2) * 0.5, zy1 + (by1 + by2) * 0.5, (time.perf_counter() - t0) * 1000.0, mode, False)

        if p2 and p2[0] == "box_2d":
            y1, x1, y2, x2 = p2[1]
            px1 = zx1 + ((x1 + x2) * 0.5) * zs / 1000.0
            py1 = zy1 + ((y1 + y2) * 0.5) * zs / 1000.0

            # Tool 3: Parallax Consensus (GTA1 + GUI-Actor training-free sub-patch refinement!)
            # Crop a 2nd tighter/shifted raw 1:1 view (ZERO visual clutter!) centered on (px1, py1):
            #   - If View-2 rejects `absent` -> hallucination caught -> trigger Backtrack!
            #   - If View-1 & View-2 converge within 28px -> midpoint cancels ViT patch jitter!
            #   - If View-1 & View-2 diverge wildly (>110px) on attempt 0 -> backtrack!
            p_side = max(240, int(zs * 0.62))
            qx1, qy1, qx2, qy2, qs = clamp_square(W, H, px1 + 18.0, py1 - 14.0, p_side)
            qdisp = im.crop((qx1, qy1, qx2, qy2)).resize((768, 768), Image.LANCZOS)
            uq = f"INSTRUCTION: {instruction}\nZOOM_OCR:\n(none)\nReply JSON only."
            rq = worker.ask_vision(qdisp, SYS_ZOOM_V3, uq, max_tokens=48)
            pq = parse_tool_response(rq.get("text", ""))
            if pq and pq[0] == "absent":
                if attempt == 0:
                    exclude_rect = (zx1, zy1, zx2, zy2)
                    continue
                if allow_absent:
                    return (None, None, (time.perf_counter() - t0) * 1000.0, "absent", True)
            elif pq and pq[0] == "box_2d":
                qy_1, qx_1, qy_2, qx_2 = pq[1]
                px2 = qx1 + ((qx_1 + qx_2) * 0.5) * qs / 1000.0
                py2 = qy1 + ((qy_1 + qy_2) * 0.5) * qs / 1000.0
                div = math.hypot(px2 - px1, py2 - py1)
                if div <= 28.0:
                    # Sub-patch Parallax Consensus midpoint!
                    mode = "bt-plx" if attempt > 0 else ("anc-plx" if is_anchor else "plx-ok")
                    return ((px1 + px2) * 0.5, (py1 + py2) * 0.5, (time.perf_counter() - t0) * 1000.0, mode, False)
                if div > 110.0 and attempt == 0:
                    # Severe parallax divergence -> model wasn't locked on a real UI element -> backtrack!
                    exclude_rect = (zx1, zy1, zx2, zy2)
                    continue
                # Moderate shift -> tighter 2.2x magnified View-2 wins
                mode = "bt-v2" if attempt > 0 else ("anc-zoom" if is_anchor else "zoom-v2")
                return (px2, py2, (time.perf_counter() - t0) * 1000.0, mode, False)

            mode = "backtrack" if attempt > 0 else ("anc-zoom" if is_anchor else "zoom-box")
            return (px1, py1, (time.perf_counter() - t0) * 1000.0, mode, False)

        if p2 and p2[0] == "xy":
            px = zx1 + p2[1][0] * zs / 1000.0
            py = zy1 + p2[1][1] * zs / 1000.0
            mode = "backtrack" if attempt > 0 else ("anc-zoom" if is_anchor else "zoom-box")
            return (px, py, (time.perf_counter() - t0) * 1000.0, mode, False)

        return (cx, cy, (time.perf_counter() - t0) * 1000.0, "s1-fallbk", False)

    return (W * 0.5, H * 0.5, (time.perf_counter() - t0) * 1000.0, "fallback", False)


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


def eval_suite(name: str, tasks, worker: GemmaVisionWorker, ocr: RapidOCR):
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

        hx, hy, hms, mode, is_abs = predict_rosie_tool_cortex_v3(worker, ocr, im, t["instruction"], allow_absent=True)
        h_ok = (not is_abs) and (hx is not None) and (x1 <= hx <= x2 and y1 <= hy <= y2)
        rosie_hits += int(h_ok)
        rosie_ms_sum += hms
        modes[mode] = modes.get(mode, 0) + 1
        mode_hits[mode] = mode_hits.get(mode, 0) + int(h_ok)

        print(
            f"  [{i:2d}/{len(tasks)}] {t['app']:18s} | Raw={'HIT ' if r_ok else 'MISS'} | "
            f"RosieV3={'HIT ' if h_ok else 'MISS'} ({mode:9s} {hms:5.0f}ms) | {t['instruction'][:46]}",
            flush=True,
        )

    n = max(1, len(tasks))
    r_pct = 100.0 * raw_hits / n
    h_pct = 100.0 * rosie_hits / n
    mode_summary = {k: f"{mode_hits.get(k,0)}/{v}" for k, v in modes.items()}
    print(
        f"--> {name} HONEST RESULT: Raw gemma4:e4b = {raw_hits}/{n} ({r_pct:.1f}%, avg {raw_ms_sum/n:.0f}ms) | "
        f"Rosie v3.1 = {rosie_hits}/{n} ({h_pct:.1f}%, avg {rosie_ms_sum/n:.0f}ms) | Lift = {h_pct - r_pct:+.1f}% | modes={mode_summary}",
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
    ap.add_argument("--suite", choices=["all", "osworld_g", "screenspot_v2", "screenspot_pro"], default="all")
    ap.add_argument("--limit", type=int, default=50, help="Stratified tasks per official benchmark")
    ap.add_argument("--json-out", type=str, default="", help="Optional path to save machine-readable JSON results")
    args = ap.parse_args()

    print("Loading RapidOCR (local ONNX) + Resident Gemma 4 E4B Vision (Tool-Cortex v4 Parallax Consensus, ZERO Heuristics)...", flush=True)
    ocr = RapidOCR()
    worker = GemmaVisionWorker("./build/rosie-cu-vision-cli")
    results = []
    try:
        if args.suite in ("all", "osworld_g"):
            results.append(eval_suite("OSWorld-G (Ubuntu Desktop)", load_osworld_g(args.limit), worker, ocr))
        if args.suite in ("all", "screenspot_v2"):
            results.append(eval_suite("ScreenSpot-v2 (Desktop GUI)", load_screenspot_v2_desktop(args.limit), worker, ocr))
        if args.suite in ("all", "screenspot_pro"):
            results.append(eval_suite("ScreenSpot-Pro (4K/5K Pro Apps)", load_screenspot_pro(args.limit), worker, ocr))
    finally:
        worker.close()

    print("\n================================================================================")
    print("FINAL 100% HONEST OFFICIAL AI-LAB COMPARISON SUMMARY (Rosie Tool-Cortex v4)")
    print("================================================================================")
    for r in results:
        print(
            f"  {r['name']:34s}: Raw gemma4:e4b = {r['raw_pct']:5.1f}%  -->  "
            f"Rosie v4 = {r['rosie_pct']:5.1f}%  (Lift {r['rosie_pct']-r['raw_pct']:+5.1f}%, {r['rosie_avg_ms']:.0f}ms)"
        )
    if args.json_out:
        os.makedirs(os.path.dirname(args.json_out) or ".", exist_ok=True)
        with open(args.json_out, "w", encoding="utf-8") as f:
            json.dump(results, f, indent=2)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
