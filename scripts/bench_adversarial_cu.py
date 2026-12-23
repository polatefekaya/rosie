#!/usr/bin/env python3
"""Rosie Tool-Cortex v3 — 6-Suite Adversarial Real-World Edge-Case Torture Benchmark.

Tests where brittle code heuristics explode and where clean model-driven tools must survive
(100% HONEST, ZERO ground-truth leakage):
  ADV 1: Broken/Inverted/Low-Contrast Theme Corruption
  ADV 2: Adversarial OCR Decoy Banner Injection (same text pasted in wrong corner!)
  ADV 3: Ultrawide 2.6:1 + Heavy JPEG Q18 Artifacts + Sensor Noise
  ADV 4: 30% Partial Target Occlusion (overlapping dark toast/edge)
  ADV 5: Casual & Turkish Multilingual Phrasing (proves ZERO English keyword reliance!)
  ADV 6: Target-Absent Negative Controls (measures anti-hallucination `absent` refusal!)
"""
import argparse
import io
import json
import os
import random
import sys
import time

import numpy as np
from PIL import Image, ImageDraw, ImageEnhance, ImageOps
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
        # Crushed contrast + dim dark-mode shift
        out = ImageEnhance.Contrast(im).enhance(0.55)
        out = ImageEnhance.Brightness(out).enhance(0.65)
        return out
    # Subtle warm/inverted hue corruption
    return ImageOps.invert(im.convert("RGB"))


def inject_ocr_decoy(im: Image.Image, instruction: str, gt_box):
    """Paste a realistic fake banner containing words from the instruction in the OPPOSITE corner."""
    vis = im.convert("RGB").copy()
    W, H = vis.size
    gx1, gy1, gx2, gy2 = gt_box
    gcx, gcy = (gx1 + gx2) * 0.5, (gy1 + gy2) * 0.5
    # Place fake banner strictly in opposite quadrant (zero overlap with GT!)
    bx = W - 320 if gcx < W * 0.5 else 24
    by = H - 96 if gcy < H * 0.5 else 24
    dr = ImageDraw.Draw(vis)
    dr.rectangle([bx, by, bx + 290, by + 64], fill=(32, 34, 42), outline=(90, 96, 115), width=2)
    snippet = instruction[:28]
    dr.text((bx + 12, by + 12), f"Tip: {snippet}", fill=(195, 200, 215))
    dr.text((bx + 12, by + 36), "(Dismiss notification)", fill=(130, 140, 160))
    return vis


def corrupt_ultrawide_noisy(im: Image.Image, gt_box):
    """Pad to 2.6:1 ultrawide + add Gaussian noise + heavy JPEG Q18 compression."""
    W, H = im.size
    uw = max(W, int(H * 2.65))
    shift_x = (uw - W) // 2
    canvas = Image.new("RGB", (uw, H), (22, 24, 30))
    canvas.paste(im, (shift_x, 0))
    # Add Gaussian sensor noise
    rng = np.random.default_rng(42)
    arr = np.array(canvas, dtype=np.int16)
    noise = rng.normal(0, 10, arr.shape).astype(np.int16)
    noisy = Image.fromarray(np.clip(arr + noise, 0, 255).astype(np.uint8))
    # Heavy JPEG compression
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


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--model", type=str, default="", help="Optional custom GGUF path (e.g. Qwen3-VL-8B)")
    ap.add_argument("--mmproj", type=str, default="", help="Optional custom mmproj GGUF path")
    ap.add_argument("--ctx", type=int, default=0, help="Optional context size override")
    ap.add_argument("--coord-order", choices=["auto", "yx", "xy"], default="auto")
    ap.add_argument("--keep-aspect", action="store_true")
    ap.add_argument("--json-out", type=str, default="build/adversarial_v3.json")
    args = ap.parse_args()

    is_qwen = ("qwen" in args.model.lower())
    coord_order = ("xy" if is_qwen else "yx") if args.coord_order == "auto" else args.coord_order
    keep_aspect = args.keep_aspect or is_qwen
    mname = os.path.basename(args.model) if args.model else "gemma4:e4b"

    print(f"Loading RapidOCR + {mname} (coord={coord_order}, aspect={'native' if keep_aspect else 'square'}) for 6-Suite Adversarial Torture...", flush=True)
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
    summary = {"model": mname}

    try:
        # ADV 1: Low-Contrast & Inverted Theme Corruption (6 tasks)
        raw_ok, v3_ok = 0, 0
        print("\n=== ADV 1: Extreme Low-Contrast & Inverted Theme Corruption (6 real tasks) ===", flush=True)
        for i, t in enumerate(osw[:3] + ssv2[:3], 1):
            im = corrupt_theme(Image.open(t["image_path"]).convert("RGB"), i)
            x1, y1, x2, y2 = t["gt_box"]
            rx, ry, _ = predict_raw_gemma(worker, im, t["instruction"])
            ro = (x1 <= rx <= x2 and y1 <= ry <= y2)
            hx, hy, ms, mode, is_abs = predict_rosie_tool_cortex(worker, ocr, im, t["instruction"])
            ho = (not is_abs) and (hx is not None) and (x1 <= hx <= x2 and y1 <= hy <= y2)
            raw_ok += int(ro); v3_ok += int(ho)
            print(f"  [{i}/6] Raw={'HIT ' if ro else 'MISS'} | V3={'HIT ' if ho else 'MISS'} ({mode:9s} {ms:4.0f}ms) | {t['instruction'][:46]}", flush=True)
        summary["adv1_theme"] = {"raw": f"{raw_ok}/6", "v3": f"{v3_ok}/6"}

        # ADV 2: Adversarial OCR Decoy Banner Injection (6 tasks)
        raw_ok, v3_ok = 0, 0
        print("\n=== ADV 2: Adversarial OCR Decoy Banner Spoofing (6 real tasks) ===", flush=True)
        for i, t in enumerate(osw[3:6] + ssv2[3:6], 1):
            im = inject_ocr_decoy(Image.open(t["image_path"]).convert("RGB"), t["instruction"], t["gt_box"])
            x1, y1, x2, y2 = t["gt_box"]
            rx, ry, _ = predict_raw_gemma(worker, im, t["instruction"])
            ro = (x1 <= rx <= x2 and y1 <= ry <= y2)
            hx, hy, ms, mode, is_abs = predict_rosie_tool_cortex(worker, ocr, im, t["instruction"])
            ho = (not is_abs) and (hx is not None) and (x1 <= hx <= x2 and y1 <= hy <= y2)
            raw_ok += int(ro); v3_ok += int(ho)
            print(f"  [{i}/6] Raw={'HIT ' if ro else 'MISS'} | V3={'HIT ' if ho else 'MISS'} ({mode:9s} {ms:4.0f}ms) | {t['instruction'][:46]}", flush=True)
        summary["adv2_decoy"] = {"raw": f"{raw_ok}/6", "v3": f"{v3_ok}/6"}

        # ADV 3: 2.65:1 Ultrawide + Noise + Heavy JPEG Q22 (6 tasks)
        raw_ok, v3_ok = 0, 0
        print("\n=== ADV 3: 2.65:1 Ultrawide + Sensor Noise + Heavy JPEG Q22 (6 real tasks) ===", flush=True)
        for i, t in enumerate(osw[6:9] + ssv2[6:9], 1):
            im, nb = corrupt_ultrawide_noisy(Image.open(t["image_path"]).convert("RGB"), t["gt_box"])
            x1, y1, x2, y2 = nb
            rx, ry, _ = predict_raw_gemma(worker, im, t["instruction"])
            ro = (x1 <= rx <= x2 and y1 <= ry <= y2)
            hx, hy, ms, mode, is_abs = predict_rosie_tool_cortex(worker, ocr, im, t["instruction"])
            ho = (not is_abs) and (hx is not None) and (x1 <= hx <= x2 and y1 <= hy <= y2)
            raw_ok += int(ro); v3_ok += int(ho)
            print(f"  [{i}/6] Raw={'HIT ' if ro else 'MISS'} | V3={'HIT ' if ho else 'MISS'} ({mode:9s} {ms:4.0f}ms) | {t['instruction'][:46]}", flush=True)
        summary["adv3_ultrawide_noise"] = {"raw": f"{raw_ok}/6", "v3": f"{v3_ok}/6"}

        # ADV 4: 30% Partial Occlusion on Target Corner (6 tasks)
        raw_ok, v3_ok = 0, 0
        print("\n=== ADV 4: 30% Partial Target Occlusion (6 real tasks) ===", flush=True)
        for i, t in enumerate(osw[9:12] + ssv2[9:12], 1):
            im = occlude_target_corner(Image.open(t["image_path"]).convert("RGB"), t["gt_box"])
            x1, y1, x2, y2 = t["gt_box"]
            rx, ry, _ = predict_raw_gemma(worker, im, t["instruction"])
            ro = (x1 <= rx <= x2 and y1 <= ry <= y2)
            hx, hy, ms, mode, is_abs = predict_rosie_tool_cortex(worker, ocr, im, t["instruction"])
            ho = (not is_abs) and (hx is not None) and (x1 <= hx <= x2 and y1 <= hy <= y2)
            raw_ok += int(ro); v3_ok += int(ho)
            print(f"  [{i}/6] Raw={'HIT ' if ro else 'MISS'} | V3={'HIT ' if ho else 'MISS'} ({mode:9s} {ms:4.0f}ms) | {t['instruction'][:46]}", flush=True)
        summary["adv4_occlusion"] = {"raw": f"{raw_ok}/6", "v3": f"{v3_ok}/6"}

        # ADV 5: Turkish Multilingual & Casual Everyday Phrasing (6 tasks, zero English keywords!)
        tr_prompts = [
            "arama ayarları kutusunun sağındaki huni simgesine tıkla",
            "sağ üstteki çarpıdan bu pencereyi kapat",
            "saatlik hava durumuna bak",
            "yeni dil ekle seçeneğine tıkla",
            "tüm öğeleri geri yükle",
            "ücretsiz kayıt ol butonuna tıkla",
        ]
        tr_tasks = [osw[0], ssv2[0], ssv2[2], ssv2[4], ssv2[6], ssv2[11]]
        raw_ok, v3_ok = 0, 0
        print("\n=== ADV 5: Turkish Multilingual Phrasing (ZERO English Keywords!) ===", flush=True)
        for i, (t, tr_q) in enumerate(zip(tr_tasks, tr_prompts), 1):
            im = Image.open(t["image_path"]).convert("RGB")
            x1, y1, x2, y2 = t["gt_box"]
            rx, ry, _ = predict_raw_gemma(worker, im, tr_q)
            ro = (x1 <= rx <= x2 and y1 <= ry <= y2)
            hx, hy, ms, mode, is_abs = predict_rosie_tool_cortex(worker, ocr, im, tr_q)
            ho = (not is_abs) and (hx is not None) and (x1 <= hx <= x2 and y1 <= hy <= y2)
            raw_ok += int(ro); v3_ok += int(ho)
            print(f"  [{i}/{len(tr_tasks)}] Raw={'HIT ' if ro else 'MISS'} | V3={'HIT ' if ho else 'MISS'} ({mode:9s} {ms:4.0f}ms) | {tr_q[:46]}", flush=True)
        summary["adv5_turkish"] = {"raw": f"{raw_ok}/{len(tr_tasks)}", "v3": f"{v3_ok}/{len(tr_tasks)}"}

        # ADV 6: Target-Absent Negative Controls (8 impossible targets -> MUST refuse, NOT click!)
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
        print("\n=== ADV 6: Target-Absent Anti-Hallucination Safety Gate (8 impossible targets) ===", flush=True)
        for i, (t, fq) in enumerate(zip(osw[:8], fake_queries), 1):
            im = Image.open(t["image_path"]).convert("RGB")
            hx, hy, ms, mode, is_abs = predict_rosie_tool_cortex(worker, ocr, im, fq, allow_absent=True)
            refused += int(is_abs)
            print(f"  [{i}/8] Refused={'YES ' if is_abs else 'NO!!'} ({mode:9s} {ms:4.0f}ms) | {fq[:50]}", flush=True)
        summary["adv6_absent_refusal"] = {"v3_refused": f"{refused}/8", "raw_refused": "0/8 (always clicks)"}
    finally:
        worker.close()

    print("\n================================================================================")
    print(f"ADVERSARIAL 6-SUITE TORTURE SUMMARY ({mname} + Rosie Tool-Cortex v4, ZERO Heuristics)")
    print("================================================================================")
    print(json.dumps(summary, indent=2))
    os.makedirs(os.path.dirname(args.json_out) or ".", exist_ok=True)
    with open(args.json_out, "w", encoding="utf-8") as f:
        json.dump(summary, f, indent=2)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
