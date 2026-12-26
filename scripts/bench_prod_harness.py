#!/usr/bin/env python3
"""Full-Size Official AI-Lab Grounding Benchmark Runner Using ROSIE'S PRODUCTION C17 HARNESS.

ZERO benchmark-specific grounding logic in Python!
This script ONLY:
  1. Downloads & caches FULL official datasets (NO 50-sample truncation unless `--limit N` > 0):
       - `osworld_g`      : Full `xlang-ai/OSWorld-G` (`OSWorld-G_refined.json`, all 510 bbox samples,
                            or `--osworld-raw` for full 564-sample `OSWorld-G.json`)
       - `screenspot_v2`  : Full `Voxel51/ScreenSpot-v2` (ALL 1,272 samples: Desktop + Web + Mobile,
                            reporting full Platform x Type breakdown!)
       - `screenspot_pro` : Full `likaixin/ScreenSpot-Pro` (ALL 26 pro apps, ALL 1,581 4K samples!)
  2. Sends raw `(W, H, RGB, instruction)` directly to `build/rosie-cu-ground-prod` — Rosie's
     ACTUAL production C17 grounding harness (`src/cu/vision_specialist.c` + `src/core/rosie_cu_ground.c`
     + `src/cu/ocr_onnx.c`)!
  3. Grades strictly against official ground-truth boxes with ZERO padding/margin inflation,
     saves resumable per-sample JSONL traces, and prints full category/platform/latency statistics.
"""
import argparse
import concurrent.futures
import json
import os
import statistics
import subprocess
import sys
import tempfile
import time
import urllib.parse

import requests
from PIL import Image

CACHE_DIR = "build/official-bench-cache"


def fetch_cached(url: str, local_path: str, timeout: int = 30) -> str:
    if os.path.exists(local_path) and os.path.getsize(local_path) > 0:
        return local_path
    os.makedirs(os.path.dirname(local_path), exist_ok=True)
    tmp = local_path + f".part.{os.getpid()}"
    for attempt in range(3):
        try:
            r = requests.get(url, timeout=timeout)
            r.raise_for_status()
            with open(tmp, "wb") as f:
                f.write(r.content)
            os.replace(tmp, local_path)
            return local_path
        except Exception:
            if os.path.exists(tmp):
                try:
                    os.unlink(tmp)
                except OSError:
                    pass
            if attempt == 2:
                raise
            time.sleep(0.5 * (attempt + 1))
    return local_path


def prefetch_images(pairs, workers: int = 16):
    todo = [(u, p) for (u, p) in pairs if not (os.path.exists(p) and os.path.getsize(p) > 0)]
    if not todo:
        return 0
    print(f"  Downloading {len(todo)} official dataset images ({workers} threads)...", flush=True)
    done = 0
    failed = 0
    t0 = time.time()
    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as ex:
        futs = {ex.submit(fetch_cached, u, p): p for (u, p) in todo}
        for f in concurrent.futures.as_completed(futs):
            try:
                f.result()
                done += 1
            except Exception:
                failed += 1
            if (done + failed) % 100 == 0 or (done + failed) == len(todo):
                print(f"    cached {done}/{len(todo)} (failed={failed}, {time.time()-t0:.1f}s)", flush=True)
    return failed


def point_in_polygon(px: float, py: float, flat_coords) -> bool:
    """Exact ray-casting point-in-polygon check matching official OSWorld-G evaluator."""
    n = len(flat_coords) // 2
    if n < 3:
        return False
    inside = False
    j = n - 1
    for i in range(n):
        xi, yi = float(flat_coords[2 * i]), float(flat_coords[2 * i + 1])
        xj, yj = float(flat_coords[2 * j]), float(flat_coords[2 * j + 1])
        if ((yi > py) != (yj > py)) and (px < (xj - xi) * (py - yi) / ((yj - yi) or 1e-12) + xi):
            inside = not inside
        j = i
    return inside


def load_osworld_g_full(limit: int = 0, use_raw: bool = False, include_refusals: bool = False):
    fname = "OSWorld-G.json" if use_raw else "OSWorld-G_refined.json"
    jpath = fetch_cached(
        f"https://raw.githubusercontent.com/xlang-ai/OSWorld-G/main/benchmark/{fname}",
        os.path.join(CACHE_DIR, "osworld_g", fname),
    )
    rows = json.load(open(jpath, "r", encoding="utf-8"))
    # All 510 positive OSWorld-G items (470 bbox + 40 polygon), plus optional 54 refusal items (= 564 total)
    valid = [
        r for r in rows
        if (r.get("box_type") == "bbox" and len(r.get("box_coordinates", [])) == 4)
        or (r.get("box_type") == "polygon" and len(r.get("box_coordinates", [])) >= 6)
        or (include_refusals and r.get("box_type") == "refusal")
    ]
    if limit > 0:
        valid = valid[:limit]

    pairs = []
    for r in valid:
        img_name = r["image_path"]
        url = f"https://raw.githubusercontent.com/xlang-ai/OSWorld-G/main/benchmark/images/{urllib.parse.quote(img_name)}"
        ip = os.path.join(CACHE_DIR, "osworld_g", "images", img_name)
        pairs.append((url, ip))
    prefetch_images(pairs)

    tasks = []
    for r, (_, ip) in zip(valid, pairs):
        if not os.path.exists(ip):
            continue
        cat = (r.get("GUI_types") or ["other"])[0]
        if r.get("box_type") == "refusal":
            tasks.append({
                "id": str(r["id"]),
                "group": "Refusal",
                "image_path": ip,
                "instruction": r["instruction"],
                "gt_box": (0.0, 0.0, 0.0, 0.0),
                "gt_polygon": None,
                "is_refusal": True,
            })
        elif r.get("box_type") == "polygon":
            coords = [float(c) for c in r["box_coordinates"]]
            xs, ys = coords[0::2], coords[1::2]
            tasks.append({
                "id": str(r["id"]),
                "group": cat,
                "image_path": ip,
                "instruction": r["instruction"],
                "gt_box": (min(xs), min(ys), max(xs), max(ys)),
                "gt_polygon": coords,
                "is_refusal": False,
            })
        else:
            bx, by, bw, bh = r["box_coordinates"]
            tasks.append({
                "id": str(r["id"]),
                "group": cat,
                "image_path": ip,
                "instruction": r["instruction"],
                "gt_box": (float(bx), float(by), float(bx + bw), float(by + bh)),
                "gt_polygon": None,
                "is_refusal": False,
            })
    lbl = "FULL (bbox+polygon+refusal)" if include_refusals else "FULL (bbox+polygon)"
    return tasks, f"{fname} {lbl}"


def load_screenspot_v2_full(limit: int = 0):
    jpath = fetch_cached(
        "https://huggingface.co/datasets/Voxel51/ScreenSpot-v2/resolve/main/samples.json",
        os.path.join(CACHE_DIR, "screenspot_v2", "samples.json"),
    )
    data = json.load(open(jpath, "r", encoding="utf-8"))
    samples = [
        s for s in data.get("samples", [])
        if s.get("action_detection", {}).get("bounding_box")
    ]
    if limit > 0:
        samples = samples[:limit]

    pairs = []
    for s in samples:
        rel = s["filepath"]
        url = f"https://huggingface.co/datasets/Voxel51/ScreenSpot-v2/resolve/main/{urllib.parse.quote(rel)}"
        ip = os.path.join(CACHE_DIR, "screenspot_v2", "images", rel.replace("/", "_"))
        pairs.append((url, ip))
    prefetch_images(pairs)

    tasks = []
    for idx, (s, (_, ip)) in enumerate(zip(samples, pairs)):
        if not os.path.exists(ip):
            continue
        W, H = Image.open(ip).size
        bx, by, bw, bh = s["action_detection"]["bounding_box"]
        if max(bx, by, bw, bh) <= 1.01:
            x1, y1, x2, y2 = bx * W, by * H, (bx + bw) * W, (by + bh) * H
        else:
            x1, y1, x2, y2 = bx, by, bx + bw, by + bh
        src = s.get("data_source", {}).get("label", "unknown")
        kind = s.get("action_detection", {}).get("label", "ui")
        plat = "desktop" if src in ("windows", "macos") else ("mobile" if src in ("ios", "android") else "web")
        tasks.append({
            "id": f"ssv2_{idx}_{os.path.basename(s['filepath'])}",
            "group": f"{plat}:{kind}",
            "image_path": ip,
            "instruction": s["instruction"],
            "gt_box": (float(x1), float(y1), float(x2), float(y2)),
        })
    return tasks, "ScreenSpot-v2 FULL (Desktop+Web+Mobile)"


def load_screenspot_pro_full(limit: int = 0):
    api_url = "https://huggingface.co/api/datasets/likaixin/ScreenSpot-Pro/tree/main/annotations"
    idx_path = os.path.join(CACHE_DIR, "screenspot_pro", "_annotations_index.json")
    try:
        fetch_cached(api_url, idx_path)
        ann_files = sorted(
            x["path"] for x in json.load(open(idx_path, "r", encoding="utf-8"))
            if x.get("path", "").endswith(".json")
        )
    except Exception:
        ann_files = []

    raw_items = []
    for af in ann_files:
        jp = fetch_cached(
            f"https://huggingface.co/datasets/likaixin/ScreenSpot-Pro/resolve/main/{af}",
            os.path.join(CACHE_DIR, "screenspot_pro", os.path.basename(af)),
        )
        rows = json.load(open(jp, "r", encoding="utf-8"))
        app = os.path.basename(af).replace(".json", "")
        for r in rows:
            rel = r.get("img_filename", "")
            bbox = r.get("bbox", [])
            if rel and len(bbox) == 4:
                raw_items.append((app, r))

    if limit > 0:
        raw_items = raw_items[:limit]

    pairs = []
    for _, r in raw_items:
        rel = r["img_filename"]
        url = f"https://huggingface.co/datasets/likaixin/ScreenSpot-Pro/resolve/main/images/{urllib.parse.quote(rel)}"
        ip = os.path.join(CACHE_DIR, "screenspot_pro", "images", rel.replace("/", "_"))
        pairs.append((url, ip))
    prefetch_images(pairs)

    tasks = []
    for idx, ((app, r), (_, ip)) in enumerate(zip(raw_items, pairs)):
        if not os.path.exists(ip):
            continue
        W, H = Image.open(ip).size
        x1, y1, x2, y2 = r["bbox"]
        if max(x1, y1, x2, y2) <= 1.01:
            x1, y1, x2, y2 = x1 * W, y1 * H, x2 * W, y2 * H
        ui_t = r.get("ui_type", "ui")
        tasks.append({
            "id": str(r.get("id", f"ssp_{idx}")),
            "group": f"{r.get('group', app)}:{ui_t}",
            "image_path": ip,
            "instruction": r["instruction"],
            "gt_box": (float(x1), float(y1), float(x2), float(y2)),
        })
    return tasks, f"ScreenSpot-Pro FULL ({len(ann_files)} apps)"


class ProductionGroundWorker:
    def __init__(self, bin_path: str, mode: str, model: str, extra_args=None):
        cmd = [bin_path, "--mode", mode, "--model", model] + list(extra_args or [])
        self.proc = subprocess.Popen(
            cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            text=True, bufsize=1,
        )
        line = self.proc.stdout.readline().strip()
        if not line:
            raise RuntimeError("Production grounder CLI exited before ready")
        self.info = json.loads(line)
        if not self.info.get("ready"):
            raise RuntimeError(f"Production grounder not ready: {line}")
        self.tmp_dir = tempfile.mkdtemp(prefix="rosie_prod_bench_")

    def ground(self, im: Image.Image, instruction: str):
        rgb = im.convert("RGB")
        rgb_p = os.path.join(self.tmp_dir, "frame.rgb")
        ins_p = os.path.join(self.tmp_dir, "instr.txt")
        with open(rgb_p, "wb") as f:
            f.write(rgb.tobytes())
        with open(ins_p, "w", encoding="utf-8") as f:
            f.write(instruction)
        self.proc.stdin.write(f"GROUND {rgb.width} {rgb.height} {rgb_p} {ins_p}\n")
        self.proc.stdin.flush()
        out = self.proc.stdout.readline().strip()
        return json.loads(out)

    def close(self):
        try:
            self.proc.stdin.write("QUIT\n")
            self.proc.stdin.flush()
            self.proc.wait(timeout=5)
        except Exception:
            self.proc.terminate()


def eval_full_suite(suite_key: str, title: str, tasks, worker: ProductionGroundWorker, out_jsonl: str):
    done_map = {}
    if os.path.exists(out_jsonl):
        with open(out_jsonl, "r", encoding="utf-8") as f:
            for line in f:
                try:
                    row = json.loads(line)
                    done_map[row["id"]] = row
                except Exception:
                    pass

    print(f"\n================================================================================", flush=True)
    print(f"  PRODUCTION C17 HARNESS BENCHMARK: {title} (N={len(tasks)}, resumed={len(done_map)})", flush=True)
    print(f"  Harness: {worker.info}", flush=True)
    print(f"================================================================================", flush=True)

    os.makedirs(os.path.dirname(out_jsonl) or ".", exist_ok=True)
    jf = open(out_jsonl, "a", encoding="utf-8")

    results = []
    t_start = time.time()
    for i, t in enumerate(tasks, 1):
        if t["id"] in done_map:
            results.append(done_map[t["id"]])
            continue
        im = Image.open(t["image_path"]).convert("RGB")
        res = worker.ground(im, t["instruction"])
        x1, y1, x2, y2 = t["gt_box"]
        poly = t.get("gt_polygon")
        px, py = res.get("x", -1), res.get("y", -1)
        if t.get("is_refusal"):
            hit = bool(res.get("absent")) or (not bool(res.get("ok")))
        else:
            geom_hit = point_in_polygon(px, py, poly) if poly else ((x1 <= px <= x2) and (y1 <= py <= y2))
            hit = bool(res.get("ok")) and (not bool(res.get("absent"))) and geom_hit
        row = {
            "id": t["id"],
            "group": t["group"],
            "hit": hit,
            "is_refusal": bool(t.get("is_refusal")),
            "absent": bool(res.get("absent")),
            "pred": [px, py],
            "gt_box": [round(x1, 1), round(y1, 1), round(x2, 1), round(y2, 1)],
            "mode": res.get("mode", "fail"),
            "ms": float(res.get("ms", 0.0)),
            "instruction": t["instruction"],
        }
        jf.write(json.dumps(row) + "\n")
        jf.flush()
        results.append(row)

        if i % 25 == 0 or i == len(tasks):
            hits = sum(1 for r in results if r["hit"])
            elapsed = time.time() - t_start
            avg_ms = statistics.mean(r["ms"] for r in results) if results else 0.0
            print(f"  [{i:4d}/{len(tasks)}] acc={hits}/{len(results)} ({100.0*hits/len(results):5.1f}%) | "
                  f"avg={avg_ms:5.0f}ms | elapsed={elapsed:5.1f}s", flush=True)

    jf.close()
    n = max(1, len(results))
    hits = sum(1 for r in results if r["hit"])
    lats = sorted(r["ms"] for r in results)
    p50 = lats[len(lats) // 2] if lats else 0.0
    p95 = lats[min(len(lats) - 1, int(len(lats) * 0.95))] if lats else 0.0

    # Group breakdown
    grp_tot, grp_hit = {}, {}
    mode_tot, mode_hit = {}, {}
    for r in results:
        g = r["group"]
        grp_tot[g] = grp_tot.get(g, 0) + 1
        grp_hit[g] = grp_hit.get(g, 0) + int(r["hit"])
        m = r["mode"]
        mode_tot[m] = mode_tot.get(m, 0) + 1
        mode_hit[m] = mode_hit.get(m, 0) + int(r["hit"])

    print("--------------------------------------------------------------------------------", flush=True)
    print(f"  FINAL {title}: {hits}/{n} ({100.0*hits/n:.2f}%) | p50={p50:.0f}ms p95={p95:.0f}ms | trace={out_jsonl}", flush=True)
    print("  Breakdown by Category / Platform:", flush=True)
    for g in sorted(grp_tot):
        gt, gh = grp_tot[g], grp_hit[g]
        print(f"    {g:30s}: {gh:4d}/{gt:<4d} ({100.0*gh/gt:5.1f}%)", flush=True)
    print("  Breakdown by Production C17 Mode:", flush=True)
    for m in sorted(mode_tot):
        mt, mh = mode_tot[m], mode_hit[m]
        print(f"    {m:20s}: {mh:4d}/{mt:<4d} ({100.0*mh/mt:5.1f}%)", flush=True)
    print("================================================================================\n", flush=True)
    return {
        "suite": suite_key, "title": title, "n": n, "hits": hits,
        "accuracy_pct": round(100.0 * hits / n, 2),
        "p50_ms": round(p50, 1), "p95_ms": round(p95, 1),
        "groups": {g: f"{grp_hit[g]}/{grp_tot[g]} ({100.0*grp_hit[g]/grp_tot[g]:.1f}%)" for g in sorted(grp_tot)},
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--suite", choices=["osworld_g", "screenspot_v2", "screenspot_pro", "all"], default="osworld_g")
    ap.add_argument("--mode", choices=["specialist", "gemma4", "hybrid"], default="specialist")
    ap.add_argument("--model", default="auto", help="Model spec passed directly to production rosie_vision_specialist_select()")
    ap.add_argument("--limit", type=int, default=0, help="0 = FULL official dataset (no truncation)")
    ap.add_argument("--osworld-raw", action="store_true", help="Use unrefined OSWorld-G.json (564) instead of refined (510)")
    ap.add_argument("--include-refusals", action="store_true", help="Include the 54 OSWorld-G refusal/negative tasks (564 total)")
    ap.add_argument("--bin", default="./build/rosie-cu-ground-prod")
    ap.add_argument("--tag", default="", help="Optional run tag appended to trace filename to preserve old traces")
    ap.add_argument("--only-failed", default="", help="Previous JSONL trace path: run ONLY its failed cases!")
    ap.add_argument("--sample-passed", type=int, default=0, help="With --only-failed, also sample N previously-passing cases to check regressions")
    ap.add_argument("--extra-cli-args", nargs="*", default=[], help="Extra config flags forwarded to rosie-cu-ground-prod")
    ap.add_argument("--download-only", action="store_true", help="Only download/cache full datasets without running GPU")
    args = ap.parse_args()

    suites = ["osworld_g", "screenspot_v2", "screenspot_pro"] if args.suite == "all" else [args.suite]
    loaded = []
    for s in suites:
        if s == "osworld_g":
            tasks, title = load_osworld_g_full(args.limit, args.osworld_raw, args.include_refusals)
            loaded.append((s, title, tasks))
        elif s == "screenspot_v2":
            tasks, title = load_screenspot_v2_full(args.limit)
            loaded.append((s, title, tasks))
        elif s == "screenspot_pro":
            tasks, title = load_screenspot_pro_full(args.limit)
            loaded.append((s, title, tasks))

    if args.only_failed:
        prev_failed, prev_passed = set(), []
        with open(args.only_failed, "r", encoding="utf-8") as pf:
            for line in pf:
                try:
                    row = json.loads(line)
                    if row.get("hit"):
                        prev_passed.append(row["id"])
                    else:
                        prev_failed.add(row["id"])
                except Exception:
                    pass
        keep_ids = set(prev_failed)
        if args.sample_passed > 0 and prev_passed:
            step = max(1, len(prev_passed) // args.sample_passed)
            keep_ids.update(prev_passed[::step][:args.sample_passed])
        filtered = []
        for s, title, tasks in loaded:
            ft = [t for t in tasks if t["id"] in keep_ids]
            filtered.append((s, f"{title} [ONLY-FAILED={len(prev_failed)}, +PASSED={len(keep_ids)-len(prev_failed)}]", ft))
        loaded = filtered

    for s, title, tasks in loaded:
        print(f"[DATASET READY] {s}: {title} -> {len(tasks)} official samples cached.", flush=True)
    if args.download_only:
        return 0

    worker = ProductionGroundWorker(args.bin, args.mode, args.model, args.extra_cli_args)
    summary = []
    sfx = f"-{args.tag}" if args.tag else ""
    try:
        for s, title, tasks in loaded:
            out_jsonl = f"build/prod-bench-{args.mode}{sfx}-{s}.jsonl"
            summary.append(eval_full_suite(s, title, tasks, worker, out_jsonl))
    finally:
        worker.close()

    with open(f"build/prod-bench-{args.mode}{sfx}-summary.json", "w", encoding="utf-8") as f:
        json.dump({"harness": worker.info, "results": summary}, f, indent=2)
    return 0


if __name__ == "__main__":
    sys.exit(main())
