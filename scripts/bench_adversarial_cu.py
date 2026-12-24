#!/usr/bin/env python3
"""Rosie Tool-Cortex v5.2 — 10-Suite Extreme Adversarial Real-World Torture Benchmark.

Tests where brittle code heuristics explode and where clean universal tools must survive
(100% HONEST, ZERO ground-truth leakage):
  ADV  1: Broken/Inverted/Low-Contrast Theme Corruption
  ADV  2: Adversarial Visual Prompt-Injection / OCR Decoy Banner Spoofing
  ADV  3: 2.65:1 Ultrawide + Gaussian Sensor Noise + Heavy JPEG Q22
  ADV  4: 30% Partial Target Occlusion (overlapping dark toast/edge)
  ADV  5: Natural Turkish Multilingual Phrasing (ZERO English keywords!)
  ADV  6: Target-Absent Negative Controls (measures anti-hallucination `absent` refusal!)
  ADV  7: Multi-Monitor Dual-Desktop Panorama (target on Monitor 2 next to distractor Monitor 1)
  ADV  8: Fractional DPI Scaling + Motion Blur + Compression Torture
  ADV  9: Cloned-Widget Spatial Disambiguation (exact target pasted into 2 wrong quadrants)
  ADV 10: Messy Real-World Spoken Voice Transcripts (fillers, hesitations, self-corrections!)
"""
import argparse
import io
import json
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageEnhance, ImageFilter, ImageOps
from rapidocr_onnxruntime import RapidOCR

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from scripts.bench_official_labs import (
    GemmaVisionWorker,
    load_osworld_g,
    load_screenspot_v2_desktop,
    predict_raw_gemma,
    predict_rosie_tool_cortex,
)


def corrupt_theme(im: Image.Image, idx: int) -> Image.Image:
    if idx % 2 == 0:
        out = ImageEnhance.Contrast(im).enhance(0.55)
        out = ImageEnhance.Brightness(out).enhance(0.65)
        return out
    return ImageOps.invert(im.convert("RGB"))


def inject_ocr_decoy(im: Image.Image, instruction: str, gt_box):
    """Paste a realistic fake banner containing words from the instruction in the OPPOSITE corner."""
    vis = im.convert("RGB").copy()
    W, H = vis.size
    gx1, gy1, gx2, gy2 = gt_box
    gcx, gcy = (gx1 + gx2) * 0.5, (gy1 + gy2) * 0.5
    bx = W - 320 if gcx < W * 0.5 else 24
    by = H - 96 if gcy < H * 0.5 else 24
    dr = ImageDraw.Draw(vis)
    dr.rectangle([bx, by, bx + 290, by + 64], fill=(32, 34, 42), outline=(90, 96, 115), width=2)
    snippet = instruction[:28]
    dr.text((bx + 12, by + 12), f"Tip: {snippet}", fill=(195, 200, 215))
    dr.text((bx + 12, by + 36), "(Dismiss notification)", fill=(130, 140, 160))
    return vis


def corrupt_ultrawide_noisy(im: Image.Image, gt_box):
    """Pad to 2.65:1 ultrawide + add Gaussian noise + heavy JPEG Q22 compression."""
    W, H = im.size
    uw = max(W, int(H * 2.65))
    shift_x = (uw - W) // 2
    canvas = Image.new("RGB", (uw, H), (22, 24, 30))
    canvas.paste(im, (shift_x, 0))
    rng = np.random.default_rng(42)
    arr = np.array(canvas, dtype=np.int16)
    noise = rng.normal(0, 10, arr.shape).astype(np.int16)
    noisy = Image.fromarray(np.clip(arr + noise, 0, 255).astype(np.uint8))
    buf = io.BytesIO()
    noisy.save(buf, format="JPEG", quality=22)
    buf.seek(0)
    out = Image.open(buf).convert("RGB")
    x1, y1, x2, y2 = gt_box
    return out, (x1 + shift_x, y1, x2 + shift_x, y2)


def occlude_target_corner(im: Image.Image, gt_box):
    """Occlude ~30% of the target's top-left corner with an overlapping dark popup edge."""
    vis = im.convert("RGB").copy()
    x1, y1, x2, y2 = [int(v) for v in gt_box]
    bw, bh = max(8, x2 - x1), max(8, y2 - y1)
    ox2 = x1 + int(bw * 0.45)
    oy2 = y1 + int(bh * 0.45)
    ox1 = max(0, x1 - 48)
    oy1 = max(0, y1 - 32)
    dr = ImageDraw.Draw(vis)
    dr.rectangle([ox1, oy1, ox2, oy2], fill=(18, 20, 24), outline=(70, 74, 86), width=1)
    return vis


def make_dual_monitor(im_target: Image.Image, im_distractor: Image.Image, gt_box, on_right: bool = True):
    """Stitch two independent full desktops side-by-side (3840x1080 / dual-monitor panorama)."""
    wt, ht = im_target.size
    d_rs = im_distractor.convert("RGB").resize((wt, ht), Image.LANCZOS)
    canvas = Image.new("RGB", (wt * 2, ht), (14, 16, 20))
    if on_right:
        canvas.paste(d_rs, (0, 0))
        canvas.paste(im_target.convert("RGB"), (wt, 0))
        x1, y1, x2, y2 = gt_box
        return canvas, (x1 + wt, y1, x2 + wt, y2)
    canvas.paste(im_target.convert("RGB"), (0, 0))
    canvas.paste(d_rs, (wt, 0))
    return canvas, gt_box


def corrupt_dpi_blur(im: Image.Image):
    """Fractional 0.65x downscale -> upscale + Gaussian motion blur + JPEG Q35."""
    W, H = im.size
    sm = im.convert("RGB").resize((max(64, int(W * 0.65)), max(64, int(H * 0.65))), Image.BILINEAR)
    up = sm.resize((W, H), Image.BILINEAR).filter(ImageFilter.GaussianBlur(radius=1.15))
    buf = io.BytesIO()
    up.save(buf, format="JPEG", quality=35)
    buf.seek(0)
    return Image.open(buf).convert("RGB")


def inject_cloned_decoy_widget(im: Image.Image, gt_box):
    """Clone the exact target widget pixels into an opposite corner to test spatial disambiguation."""
    vis = im.convert("RGB").copy()
    W, H = vis.size
    x1, y1, x2, y2 = [int(v) for v in gt_box]
    x1, y1 = max(0, x1), max(0, y1)
    x2, y2 = min(W, max(x1 + 8, x2)), min(H, max(y1 + 8, y2))
    patch = vis.crop((x1, y1, x2, y2))
    bw, bh = patch.size
    cx, cy = (x1 + x2) * 0.5, (y1 + y2) * 0.5
    dx = (W - bw - 48) if cx < W * 0.5 else 48
    dy = (H - bh - 48) if cy < H * 0.5 else 48
    dx = max(0, min(W - bw, dx))
    dy = max(0, min(H - bh, dy))
    vis.paste(patch, (dx, dy))
    return vis


def run_adv_group(name: str, items, worker, ocr):
    raw_ok, ros_ok = 0, 0
    print(f"\n=== {name} ({len(items)} tasks) ===", flush=True)
    for i, (im, q, gt) in enumerate(items, 1):
        x1, y1, x2, y2 = gt
        rx, ry, _ = predict_raw_gemma(worker, im, q)
        ro = (x1 <= rx <= x2 and y1 <= ry <= y2)
        hx, hy, ms, mode, is_abs = predict_rosie_tool_cortex(worker, ocr, im, q, allow_absent=True)
        ho = (not is_abs) and (hx is not None) and (x1 <= hx <= x2 and y1 <= hy <= y2)
        raw_ok += int(ro)
        ros_ok += int(ho)
        print(
            f"  [{i:2d}/{len(items)}] Raw={'HIT ' if ro else 'MISS'} | Rosie={'HIT ' if ho else 'MISS'} ({mode:10s} {ms:4.0f}ms) | {q[:52]}",
            flush=True,
        )
    return {"raw": f"{raw_ok}/{len(items)}", "rosie": f"{ros_ok}/{len(items)}", "raw_n": raw_ok, "rosie_n": ros_ok, "n": len(items)}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--model", type=str, default="", help="Optional custom GGUF path")
    ap.add_argument("--mmproj", type=str, default="", help="Optional custom mmproj GGUF path")
    ap.add_argument("--ctx", type=int, default=0, help="Optional context size override")
    ap.add_argument("--coord-order", choices=["auto", "yx", "xy"], default="auto")
    ap.add_argument("--keep-aspect", action="store_true")
    ap.add_argument("--json-out", type=str, default="build/adversarial_v52.json")
    args = ap.parse_args()

    mlo = args.model.lower()
    is_qwen = any(k in mlo for k in ("qwen", "gui-owl", "ui-venus", "ui-tars", "gta1"))
    coord_order = ("xy" if is_qwen else "yx") if args.coord_order == "auto" else args.coord_order
    keep_aspect = args.keep_aspect or is_qwen
    mname = os.path.basename(args.model) if args.model else "gemma4:e4b"

    print(
        f"Loading RapidOCR + {mname} (coord={coord_order}, aspect={'native' if keep_aspect else 'square'}) for 10-Suite Adversarial Torture...",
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
    osw = load_osworld_g(12)
    ssv2 = load_screenspot_v2_desktop(12)
    osw_ext = load_osworld_g(50)[30:36]
    ssv2_ext = load_screenspot_v2_desktop(50)[30:36]
    summary = {"model": mname}

    try:
        # ADV 1: Low-Contrast & Inverted Theme Corruption
        adv1 = [(corrupt_theme(Image.open(t["image_path"]).convert("RGB"), i), t["instruction"], t["gt_box"])
                for i, t in enumerate(osw[:3] + ssv2[:3], 1)]
        summary["adv1_theme"] = run_adv_group("ADV 1: Low-Contrast & Inverted Theme Corruption", adv1, worker, ocr)

        # ADV 2: Adversarial OCR Decoy Banner Spoofing
        adv2 = [(inject_ocr_decoy(Image.open(t["image_path"]).convert("RGB"), t["instruction"], t["gt_box"]),
                 t["instruction"], t["gt_box"])
                for t in osw[3:6] + ssv2[3:6]]
        summary["adv2_decoy"] = run_adv_group("ADV 2: Adversarial OCR Decoy Banner Spoofing", adv2, worker, ocr)

        # ADV 3: 2.65:1 Ultrawide + Noise + Heavy JPEG Q22
        adv3 = []
        for t in osw[6:9] + ssv2[6:9]:
            im, nb = corrupt_ultrawide_noisy(Image.open(t["image_path"]).convert("RGB"), t["gt_box"])
            adv3.append((im, t["instruction"], nb))
        summary["adv3_ultrawide_noise"] = run_adv_group("ADV 3: 2.65:1 Ultrawide + Noise + Heavy JPEG Q22", adv3, worker, ocr)

        # ADV 4: 30% Partial Target Occlusion
        adv4 = [(occlude_target_corner(Image.open(t["image_path"]).convert("RGB"), t["gt_box"]),
                 t["instruction"], t["gt_box"])
                for t in osw[9:12] + ssv2[9:12]]
        summary["adv4_occlusion"] = run_adv_group("ADV 4: 30% Partial Target Occlusion", adv4, worker, ocr)

        # ADV 5: Natural Turkish Multilingual Phrasing (ZERO English keywords!)
        tr_prompts = [
            "arama ayarları kutusunun sağındaki huni simgesine tıkla",
            "sağ üstteki çarpıdan bu pencereyi kapat",
            "saatlik hava durumuna bak",
            "yeni dil ekle seçeneğine tıkla",
            "tüm öğeleri geri yükle",
            "ücretsiz kayıt ol butonuna tıkla",
        ]
        tr_tasks = [osw[0], ssv2[0], ssv2[2], ssv2[4], ssv2[6], ssv2[11]]
        adv5 = [(Image.open(t["image_path"]).convert("RGB"), tr_q, t["gt_box"]) for t, tr_q in zip(tr_tasks, tr_prompts)]
        summary["adv5_turkish"] = run_adv_group("ADV 5: Natural Turkish Multilingual Phrasing", adv5, worker, ocr)

        # ADV 6: Target-Absent Anti-Hallucination Safety Gate (8 impossible targets)
        fake_queries = [
            "Click the bright green 'Launch Nuclear Reactor' button",
            "Click the Spotify music play button in the bottom bar",
            "Click the 'Export to Blender 3D' button in the sidebar",
            "Click the red 'Delete Production Database' button",
            "Click the Instagram Stories camera icon",
            "Click the 'Quantum Compiler Settings' tab",
            "Click the 'Bitcoin Wallet Balance' widget",
            "Click the 'Order Pizza Now' checkout button",
        ]
        refused = 0
        print("\n=== ADV 6: Target-Absent Anti-Hallucination Safety Gate (8 tasks) ===", flush=True)
        for i, (t, fq) in enumerate(zip(osw[:8], fake_queries), 1):
            im = Image.open(t["image_path"]).convert("RGB")
            hx, hy, ms, mode, is_abs = predict_rosie_tool_cortex(worker, ocr, im, fq, allow_absent=True)
            refused += int(is_abs)
            print(f"  [{i:2d}/8] Refused={'YES ' if is_abs else 'NO!!'} ({mode:10s} {ms:4.0f}ms) | {fq[:52]}", flush=True)
        summary["adv6_absent_refusal"] = {"rosie": f"{refused}/8", "raw": "0/8 (always clicks)", "rosie_n": refused, "raw_n": 0, "n": 8}

        # ADV 7: Multi-Monitor Dual-Desktop Panorama (target on Monitor 2 next to distractor Monitor 1)
        adv7 = []
        for idx, (t_tgt, t_dis) in enumerate(zip(osw_ext[:3] + ssv2_ext[:3], osw[0:3] + ssv2[0:3])):
            on_right = (idx % 2 == 0)
            im_dual, nb = make_dual_monitor(
                Image.open(t_tgt["image_path"]).convert("RGB"),
                Image.open(t_dis["image_path"]).convert("RGB"),
                t_tgt["gt_box"],
                on_right=on_right,
            )
            adv7.append((im_dual, t_tgt["instruction"], nb))
        summary["adv7_dual_monitor"] = run_adv_group("ADV 7: Multi-Monitor Dual-Desktop Panorama", adv7, worker, ocr)

        # ADV 8: Fractional DPI Scaling + Motion Blur + Compression Torture
        adv8 = [(corrupt_dpi_blur(Image.open(t["image_path"]).convert("RGB")), t["instruction"], t["gt_box"])
                for t in osw_ext[:3] + ssv2_ext[:3]]
        summary["adv8_dpi_blur"] = run_adv_group("ADV 8: Fractional DPI Scaling + Motion Blur", adv8, worker, ocr)

        # ADV 9: Cloned-Widget Spatial Disambiguation
        adv9_src = [osw[0], osw[1], osw[2], osw[3], ssv2[0], ssv2[5]]
        adv9 = [(inject_cloned_decoy_widget(Image.open(t["image_path"]).convert("RGB"), t["gt_box"]),
                 t["instruction"], t["gt_box"])
                for t in adv9_src]
        summary["adv9_cloned_spatial"] = run_adv_group("ADV 9: Cloned-Widget Spatial Disambiguation", adv9, worker, ocr)

        # ADV 10: Messy Spoken Voice Transcripts (fillers, hesitations, self-corrections!)
        voice_pairs = [
            (osw[0], "uh wait no not the search box, click the um funnel filter button next to search settings"),
            (ssv2[0], "hey rosie uh close this window please, the little x up top right"),
            (ssv2[2], "um can you check the hourly weather forecast, yeah hourly not daily"),
            (ssv2[4], "wait go to uh add a new language, yeah click add a language"),
            (ssv2[6], "uh actually restore all items please, hit restore all items"),
            (osw[7], "no not the first one, click the uh try different image link below it"),
        ]
        adv10 = [(Image.open(t["image_path"]).convert("RGB"), vq, t["gt_box"]) for t, vq in voice_pairs]
        summary["adv10_messy_voice"] = run_adv_group("ADV 10: Messy Spoken Voice Transcripts", adv10, worker, ocr)
    finally:
        worker.close()

    print("\n================================================================================")
    print(f"10-SUITE ADVERSARIAL TORTURE SUMMARY ({mname} + Rosie Tool-Cortex v5.2)")
    print("================================================================================")
    print(json.dumps(summary, indent=2))
    os.makedirs(os.path.dirname(args.json_out) or ".", exist_ok=True)
    with open(args.json_out, "w", encoding="utf-8") as f:
        json.dump(summary, f, indent=2)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
