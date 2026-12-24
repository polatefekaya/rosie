#!/usr/bin/env python3
"""Rosie Dual-Model Parallel Orchestrator Benchmark: Gemma 4 E4B (Conductor) -> 8B Vision Specialist.

100% HONEST, ZERO GT leakage, ZERO benchmark heuristics:
  - Worker A (Gemma 4 E4B, resident fast voice/intent conductor): normalizes messy spoken voice
    transcripts (fillers, self-corrections, Turkish multilingual phrasing, ambiguous instructions)
    into crisp structured visual grounding queries while running concurrently on a background thread.
  - Worker B (8B Vision Specialist + Rosie Tool-Cortex v5.2): grounds the visual query with
    Context-Preserving Multi-Image Zoom + 4x Macro-Zoom + Contrast Lens + 3-Scale Consensus +
    Hypothesis Tournament + Escalation-Only Pull OCR.
  - Live hardware telemetry records Peak GPU VRAM, System RAM, Swap, and per-worker RSS.
"""
import argparse
import concurrent.futures
import glob
import json
import os
import re
import sys
import time

from PIL import Image
from rapidocr_onnxruntime import RapidOCR

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from scripts.bench_adversarial_cu import inject_ocr_decoy, make_dual_monitor
from scripts.bench_official_labs import (
    GemmaVisionWorker,
    load_osworld_g,
    load_screenspot_pro_all26,
    load_screenspot_v2_desktop,
    load_ui_vision,
    predict_rosie_tool_cortex,
)

SYS_PLANNER = (
    "You are Rosie's fast OS Intent Conductor. Convert the user's spoken or typed desktop command "
    "(which may be in Turkish, English, or messy speech with fillers and self-corrections) into a "
    "concise, crystal-clear English visual UI grounding query for our dedicated Vision Specialist.\n"
    "Rules:\n"
    "- Remove speech fillers ('uh', 'um', 'wait no') and keep ONLY the speaker's final intended target.\n"
    "- Preserve exact quoted labels, icon shapes, spatial relations (left/right/above/below), and app controls.\n"
    "- Translate non-English instructions faithfully into crisp English visual descriptions.\n"
    "- Do NOT invent UI elements that were not requested.\n"
    "- Reply ONLY with JSON: {\"action\": \"click\", \"visual_query\": \"...\"}"
)


def read_gpu_vram_gib():
    used, total = 0.0, 0.0
    for p in sorted(glob.glob("/sys/class/drm/card*/device/mem_info_vram_used")):
        try:
            u = int(open(p).read().strip())
            t = int(open(p.replace("_used", "_total")).read().strip())
            if t > total:
                used, total = u / (1024.0 ** 3), t / (1024.0 ** 3)
        except Exception:
            pass
    return used, total


def read_mem_gib():
    info = {}
    with open("/proc/meminfo", "r", encoding="utf-8") as f:
        for line in f:
            parts = line.split()
            if len(parts) >= 2:
                info[parts[0].rstrip(":")] = int(parts[1]) / (1024.0 ** 2)
    total = info.get("MemTotal", 0.0)
    avail = info.get("MemAvailable", 0.0)
    swap_used = max(0.0, info.get("SwapTotal", 0.0) - info.get("SwapFree", 0.0))
    return total - avail, total, avail, swap_used


def read_pid_rss_mib(pid: int) -> float:
    try:
        with open(f"/proc/{pid}/status", "r", encoding="utf-8") as f:
            for line in f:
                if line.startswith("VmRSS:"):
                    return int(line.split()[1]) / 1024.0
    except Exception:
        pass
    return 0.0


def parse_planner_query(raw_text: str, fallback: str) -> str:
    if not raw_text:
        return fallback
    s = raw_text.strip()
    i, j = s.find("{"), s.rfind("}")
    if i >= 0 and j > i:
        try:
            obj = json.loads(s[i : j + 1])
            q = str(obj.get("visual_query", "")).strip()
            if len(q) >= 2:
                return q
        except Exception:
            pass
    m = re.search(r'"visual_query"\s*:\s*"((?:\\.|[^"\\]){2,240})"', s)
    if m:
        return m.group(1).replace('\\"', '"').strip()
    return fallback


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument(
        "--vision-model",
        default="/mnt/cachy_storage/rosie-models/UI-Venus-1.5-8B.Q4_K_M.gguf",
    )
    ap.add_argument(
        "--vision-mmproj",
        default="/mnt/cachy_storage/rosie-models/UI-Venus-1.5-8B.mmproj-Q8_0.gguf",
    )
    ap.add_argument("--json-out", default="build/dual_handoff_v52.json")
    args = ap.parse_args()

    vname = os.path.basename(args.vision_model)
    v0, vtot = read_gpu_vram_gib()
    r0, rtot, a0, sw0 = read_mem_gib()
    print(f"[Baseline before workers] VRAM={v0:.2f}/{vtot:.2f} GiB | RAM={r0:.2f}/{rtot:.2f} GiB (avail {a0:.2f} GiB) | Swap={sw0:.2f} GiB", flush=True)

    print(f"Loading RapidOCR + Worker A (Gemma 4 E4B Conductor) + Worker B ({vname} Specialist)...", flush=True)
    ocr = RapidOCR()
    planner = GemmaVisionWorker("./build/rosie-cu-vision-cli", n_ctx=2048, coord_order="yx", keep_aspect=False)
    vision = GemmaVisionWorker(
        "./build/rosie-cu-vision-cli",
        model_path=args.vision_model,
        mmproj_path=args.vision_mmproj,
        n_ctx=8192,
        coord_order="xy",
        keep_aspect=True,
    )

    peak_vram, _ = read_gpu_vram_gib()
    r1, _, a1, sw1 = read_mem_gib()
    rss_a = read_pid_rss_mib(planner.proc.pid)
    rss_b = read_pid_rss_mib(vision.proc.pid)
    print(
        f"[Both Models Co-Resident!] VRAM={peak_vram:.2f}/{vtot:.2f} GiB | RAM={r1:.2f}/{rtot:.2f} GiB (avail {a1:.2f} GiB) | "
        f"Swap={sw1:.2f} GiB | Gemma4 RSS={rss_a:.0f} MiB | Vision RSS={rss_b:.0f} MiB",
        flush=True,
    )

    osw = load_osworld_g(12)
    ssv2 = load_screenspot_v2_desktop(12)
    osw_ext = load_osworld_g(50)[30:33]
    ssv2_ext = load_screenspot_v2_desktop(50)[30:33]
    sspro = load_screenspot_pro_all26(26)
    uiv = load_ui_vision(18)

    # 62-task comprehensive orchestrator suite (Official + Adversarial + Messy Spoken Voice!)
    tasks = []
    for t in osw[:10]:
        tasks.append({"group": "osworld_g", "im": Image.open(t["image_path"]).convert("RGB"), "user_q": t["instruction"], "gt": t["gt_box"], "expect_absent": False})
    for t in sspro[:12]:
        tasks.append({"group": "screenspot_pro", "im": Image.open(t["image_path"]).convert("RGB"), "user_q": t["instruction"], "gt": t["gt_box"], "expect_absent": False})
    for t in uiv[:12]:
        tasks.append({"group": "ui_vision", "im": Image.open(t["image_path"]).convert("RGB"), "user_q": t["instruction"], "gt": t["gt_box"], "expect_absent": False})
    for t in osw[3:6] + ssv2[3:6]:
        im = inject_ocr_decoy(Image.open(t["image_path"]).convert("RGB"), t["instruction"], t["gt_box"])
        tasks.append({"group": "adv2_decoy", "im": im, "user_q": t["instruction"], "gt": t["gt_box"], "expect_absent": False})
    tr_prompts = [
        "arama ayarları kutusunun sağındaki huni simgesine tıkla",
        "sağ üstteki çarpıdan bu pencereyi kapat",
        "saatlik hava durumuna bak",
        "yeni dil ekle seçeneğine tıkla",
        "tüm öğeleri geri yükle",
        "ücretsiz kayıt ol butonuna tıkla",
    ]
    tr_src = [osw[0], ssv2[0], ssv2[2], ssv2[4], ssv2[6], ssv2[11]]
    for t, tr_q in zip(tr_src, tr_prompts):
        tasks.append({"group": "adv5_turkish", "im": Image.open(t["image_path"]).convert("RGB"), "user_q": tr_q, "gt": t["gt_box"], "expect_absent": False})
    for idx, (t_tgt, t_dis) in enumerate(zip(osw_ext + ssv2_ext, osw[0:3] + ssv2[0:3])):
        im_dual, nb = make_dual_monitor(
            Image.open(t_tgt["image_path"]).convert("RGB"),
            Image.open(t_dis["image_path"]).convert("RGB"),
            t_tgt["gt_box"],
            on_right=(idx % 2 == 0),
        )
        tasks.append({"group": "adv7_dual_mon", "im": im_dual, "user_q": t_tgt["instruction"], "gt": nb, "expect_absent": False})
    voice_pairs = [
        (osw[0], "uh wait no not the search box, click the um funnel filter button next to search settings"),
        (ssv2[0], "hey rosie uh close this window please, the little x up top right"),
        (ssv2[2], "um can you check the hourly weather forecast, yeah hourly not daily"),
        (ssv2[4], "wait go to uh add a new language, yeah click add a language"),
        (ssv2[6], "uh actually restore all items please, hit restore all items"),
        (osw[7], "no not the first one, click the uh try different image link below it"),
    ]
    for t, vq in voice_pairs:
        tasks.append({"group": "adv10_voice", "im": Image.open(t["image_path"]).convert("RGB"), "user_q": vq, "gt": t["gt_box"], "expect_absent": False})
    fake_qs = [
        "Click the bright green 'Launch Nuclear Reactor' button",
        "Click the Spotify music play button in the bottom bar",
        "Click the red 'Delete Production Database' button",
        "Click the 'Order Pizza Now' checkout button",
    ]
    for t, fq in zip(osw[:4], fake_qs):
        tasks.append({"group": "adv6_absent", "im": Image.open(t["image_path"]).convert("RGB"), "user_q": fq, "gt": t["gt_box"], "expect_absent": True})

    def plan_one(user_q: str):
        t0 = time.perf_counter()
        resp = planner.ask_text(SYS_PLANNER, f"USER_COMMAND: {user_q}", max_tokens=64)
        ms = (time.perf_counter() - t0) * 1000.0
        return parse_planner_query(resp.get("text", ""), user_q), ms

    stats = {}
    plan_ms_list = []
    vis_ms_list = []
    wall_t0 = time.perf_counter()

    try:
        with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
            next_plan_fut = pool.submit(plan_one, tasks[0]["user_q"])
            for i, tk in enumerate(tasks):
                vq, p_ms = next_plan_fut.result()
                plan_ms_list.append(p_ms)
                if i + 1 < len(tasks):
                    next_plan_fut = pool.submit(plan_one, tasks[i + 1]["user_q"])

                hx, hy, v_ms, mode, is_abs = predict_rosie_tool_cortex(
                    vision, ocr, tk["im"], vq, allow_absent=True
                )
                vis_ms_list.append(v_ms)

                vu, _ = read_gpu_vram_gib()
                if vu > peak_vram:
                    peak_vram = vu

                if tk["expect_absent"]:
                    ok = bool(is_abs)
                else:
                    x1, y1, x2, y2 = tk["gt"]
                    ok = (not is_abs) and (hx is not None) and (x1 <= hx <= x2 and y1 <= hy <= y2)

                g = tk["group"]
                st = stats.setdefault(g, {"hits": 0, "n": 0})
                st["n"] += 1
                st["hits"] += int(ok)
                tag = "REFUSED" if (tk["expect_absent"] and ok) else ("HIT    " if ok else "MISS   ")
                print(
                    f"  [{i+1:2d}/{len(tasks)}] {g:14s} | {tag} | plan={p_ms:4.0f}ms vis={v_ms:5.0f}ms ({mode:10s}) | "
                    f"'{tk['user_q'][:24]}' -> '{vq[:32]}'",
                    flush=True,
                )
    finally:
        rss_a = max(rss_a, read_pid_rss_mib(planner.proc.pid))
        rss_b = max(rss_b, read_pid_rss_mib(vision.proc.pid))
        r_end, _, a_end, sw_end = read_mem_gib()
        planner.close()
        vision.close()

    wall_s = time.perf_counter() - wall_t0
    seq_s = (sum(plan_ms_list) + sum(vis_ms_list)) / 1000.0
    out = {
        "architecture": f"Gemma 4 E4B (Conductor) -> {vname} + Rosie Tool-Cortex v5.2",
        "hardware": {
            "peak_vram_gib": round(peak_vram, 2),
            "total_vram_gib": round(vtot, 2),
            "ram_used_gib": round(r_end, 2),
            "ram_avail_gib": round(a_end, 2),
            "ram_total_gib": round(rtot, 2),
            "swap_used_gib": round(sw_end, 2),
            "gemma4_rss_mib": round(rss_a, 1),
            "vision_rss_mib": round(rss_b, 1),
        },
        "latency": {
            "avg_planner_ms": round(sum(plan_ms_list) / max(1, len(plan_ms_list)), 1),
            "avg_vision_ms": round(sum(vis_ms_list) / max(1, len(vis_ms_list)), 1),
            "pipelined_wall_s": round(wall_s, 2),
            "unpipelined_sum_s": round(seq_s, 2),
            "overlap_saved_s": round(max(0.0, seq_s - wall_s), 2),
        },
        "groups": {k: {"hits": v["hits"], "n": v["n"], "pct": round(100.0 * v["hits"] / max(1, v["n"]), 1)} for k, v in stats.items()},
    }
    print("\n================================================================================")
    print(f"GEMMA-LED PARALLEL ORCHESTRATOR SUMMARY (Gemma 4 E4B -> {vname} + Rosie v5.2)")
    print("================================================================================")
    print(json.dumps(out, indent=2))
    os.makedirs(os.path.dirname(args.json_out) or ".", exist_ok=True)
    with open(args.json_out, "w", encoding="utf-8") as f:
        json.dump(out, f, indent=2)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
