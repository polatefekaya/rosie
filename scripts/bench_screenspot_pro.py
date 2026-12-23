#!/usr/bin/env python3
"""Official Open-Source ScreenSpot-Pro (`likaixin/ScreenSpot-Pro`) Real-Desktop Evaluator for Rosie.

Streams real high-resolution professional desktop screenshots (VSCode, Blender, AutoCAD,
Photoshop, GIMP, Linux/macOS/Windows) + ground-truth widget bounding boxes from Hugging Face
and benchmarks Rosie's REAL compiled C17 + Vulkan Compute TileEngine & Tier-3 Re-ID engine.
"""
import argparse
import io
import json
import os
import subprocess
import sys
import tempfile
import urllib.parse
import urllib.request

from PIL import Image

HF_REPO = "likaixin/ScreenSpot-Pro"
ANNOT_FILES = [
    "annotations/vscode_macos.json",
    "annotations/blender_windows.json",
    "annotations/photoshop_macos.json",
    "annotations/autocad_windows.json",
    "annotations/linux_common_linux.json",
    "annotations/git_macos.json",
    "annotations/pycharm_macos.json",
]


def fetch_bytes(url: str) -> bytes:
    req = urllib.request.Request(url, headers={"User-Agent": "rosie-bench/1.0"})
    with urllib.request.urlopen(req, timeout=20) as resp:
        return resp.read()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", default="build/rosie-cu-eval-cli")
    ap.add_argument("--cache", default="build/screenspot-cache")
    ap.add_argument("--limit", type=int, default=18, help="Real ScreenSpot-Pro samples to evaluate")
    args = ap.parse_args()

    os.makedirs(args.cache, exist_ok=True)
    if not os.path.exists(args.bin):
        print(f"ERROR: {args.bin} not built (run `make cu-screenspot`)", file=sys.stderr)
        return 2

    # Discover available annotation JSONs via HF API
    api_url = f"https://huggingface.co/api/datasets/{HF_REPO}"
    meta = json.loads(fetch_bytes(api_url).decode("utf-8"))
    siblings = [s["rfilename"] for s in meta.get("siblings", [])]
    annots = [f for f in ANNOT_FILES if f in siblings]
    if not annots:
        annots = [f for f in siblings if f.startswith("annotations/") and f.endswith(".json")][:6]

    samples = []
    per_file = max(2, (args.limit + len(annots) - 1) // max(1, len(annots)))
    for af in annots:
        cache_j = os.path.join(args.cache, os.path.basename(af))
        if os.path.exists(cache_j):
            data = json.loads(open(cache_j, "r", encoding="utf-8").read())
        else:
            raw = fetch_bytes(f"https://huggingface.co/datasets/{HF_REPO}/resolve/main/{af}")
            open(cache_j, "wb").write(raw)
            data = json.loads(raw.decode("utf-8"))
        for row in data[:per_file]:
            samples.append((os.path.basename(af).replace(".json", ""), row))
            if len(samples) >= args.limit:
                break
        if len(samples) >= args.limit:
            break

    print(f"Rosie Open-Source Benchmark: likaixin/ScreenSpot-Pro ({len(samples)} real high-res desktop tasks)")
    print("========================================================================================")
    n_ok = 0
    scroll_hits = 0
    reid_hits = 0
    gpu_sum = 0.0
    tile_sum = 0.0
    reid_ms_sum = 0.0
    err_sum = 0.0

    for idx, (app, row) in enumerate(samples):
        rel_img = row.get("img_filename", "")
        bbox = row.get("bbox", [])
        if not rel_img or len(bbox) != 4:
            continue
        local_img = os.path.join(args.cache, rel_img.replace("/", "_"))
        if os.path.exists(local_img) and os.path.getsize(local_img) == 0:
            os.unlink(local_img)
        if not os.path.exists(local_img):
            url = f"https://huggingface.co/datasets/{HF_REPO}/resolve/main/images/{urllib.parse.quote(rel_img)}"
            try:
                blob = fetch_bytes(url)
                open(local_img, "wb").write(blob)
            except Exception as e:
                print(f"  [SKIP] {app} {rel_img}: {e}")
                continue

        im = Image.open(local_img).convert("RGBA")
        w, h = im.size
        x1, y1, x2, y2 = bbox
        # ScreenSpot-Pro stores either absolute pixels [x1,y1,x2,y2] or normalized [0..1]
        if max(bbox) <= 1.01:
            gx, gy = int(x1 * w), int(y1 * h)
            gw, gh = max(8, int((x2 - x1) * w)), max(8, int((y2 - y1) * h))
        else:
            gx, gy = int(x1), int(y1)
            gw, gh = max(8, int(x2 - x1)), max(8, int(y2 - y1))

        with tempfile.NamedTemporaryFile(suffix=".rgba", delete=False) as tf:
            tf.write(im.tobytes())
            tmp_rgba = tf.name
        try:
            out = subprocess.check_output(
                [args.bin, tmp_rgba, str(w), str(h), str(gx), str(gy), str(gw), str(gh)],
                stderr=subprocess.DEVNULL,
                text=True,
            ).strip()
            res = json.loads(out)
        finally:
            os.unlink(tmp_rgba)

        n_ok += 1
        scroll_hits += res["scroll_ok"]
        reid_hits += res["reid_hit"]
        gpu_sum += res["gpu_ms"]
        tile_sum += res["tile_ms"]
        reid_ms_sum += res["reid_ms"]
        err_sum += res["reid_err_px"]
        instr = (row.get("instruction", "")[:34]).ljust(34)
        print(
            f"  [{idx+1:2d}/{len(samples)}] {app:18s} {w:4d}x{h:<4d} | "
            f"Vk={res['gpu_ms']:5.2f}ms Tile={res['tile_ms']:5.3f}ms Scroll={'OK' if res['scroll_ok'] else 'NO'} | "
            f"ReID={'HIT ' if res['reid_hit'] else 'MISS'} (err={res['reid_err_px']:4.1f}px {res['reid_ms']:5.1f}ms) | {instr}"
        )

    print("----------------------------------------------------------------------------------------")
    if n_ok == 0:
        print("No ScreenSpot-Pro samples evaluated.")
        return 1
    print(
        f"ScreenSpot-Pro Summary ({n_ok} REAL high-res desktop screenshots): "
        f"ScrollExact={scroll_hits}/{n_ok} ({100.0*scroll_hits/n_ok:.1f}%) | "
        f"Real-UI Re-ID (+12% hover + 25% occl + 80px jump)={reid_hits}/{n_ok} ({100.0*reid_hits/n_ok:.1f}%, avgErr={err_sum/n_ok:.2f}px) | "
        f"Avg Vulkan={gpu_sum/n_ok:.2f}ms, TileEngine={tile_sum/n_ok:.3f}ms, ReID={reid_ms_sum/n_ok:.1f}ms"
    )
    return 0 if (scroll_hits == n_ok and reid_hits * 100 >= n_ok * 75) else 1


if __name__ == "__main__":
    raise SystemExit(main())
