# Rosie Verification, Fuzzing & Real-World Benchmark Suite

Rosie's test architecture is organized into **5 strict tiers**, separating fast deterministic unit tests from real external-process E2E benchmarks, coverage-guided fuzzing, and full-size official AI-lab datasets evaluated directly through Rosie's **production C17 codebase** (zero Python grounding fork).

| Tier | Command | What It Actually Runs | Mock / Real Boundary |
|---|---|---|---|
| **1. Unit + Sanitizer Core** | `make test` | 38 pure-C17 core tests + 7 Pango/Cairo HUD tests (`ASan + UBSan`) | Deterministic unit & loopback protocol tests |
| **2. Coverage-Guided Fuzzing** | `make fuzz` | 6 Clang `libFuzzer` harnesses (`ASan + UBSan + LSan`) across VWP1, RFC 6455 WS, OSC 133/ANSI, Bridge/CDP/BiDi/MCP JSON, Cortex/Agent parsers, Skills/Voice | Zero mocks — millions of adversarial byte mutations against production C parsers |
| **3. Chaos & Zero-FD-Leak Stress** | `make test-stress` | Hostile POSIX PTY burst/kill, crashing MCP stdio child, truncated CDP frames, 30× multi-threaded agent race storm, TLS 1.3 malformed client storm (`ASan + UBSan` + `/proc/self/fd` delta == 0) | Real OS processes, real pipes, real TCP/TLS sockets |
| **4. Real-World Dual-Browser E2E** | `make bench-realworld` | 20 end-to-end tasks (**10 on real headless Firefox via pure-C17 W3C WebDriver BiDi `RosieCuBidi`** + **10 on real headless Chromium via `RosieCuCdp`**) against a real HTTP + SQLite3 web app (`tests/realworld_arena/server.py`), real POSIX PTY (`cc`), real SQLite MCP stdio server, and real local Gemma 4 E4B on GPU | **Zero fake scene graphs, zero mock LLM.** Graded strictly via black-box SQLite `/api/verify` and live browser DOM rects. Emits `build/realworld-bench-{firefox,chromium}.jsonl`. |
| **5. Full-Size Official AI-Lab Grounding** | `make bench-ai-labs-full` | Runs **ALL 3,363 official samples** (`OSWorld-G` 510 bbox+polygon, `ScreenSpot-v2` 1,272 Desktop+Web+Mobile, `ScreenSpot-Pro` 1,581 all-26 4K apps) straight through **`build/rosie-cu-ground-prod`** (exact production `src/cu/vision_specialist.c` + `src/core/rosie_cu_ground.c` + `src/cu/ocr_onnx.c`) | **Zero Python grounding code, zero heuristics, zero box padding.** Resumable per-sample JSONL traces + exact ray-cast polygon grading (`make test-eval-audit`). |

## Verified Full-Size Results (RX 9070 XT 16 GiB, Production C17 Harness)

| Benchmark | Split / Engine | Score | Latency (p50 / p95) |
|---|---|---:|---|
| **Real-World Full-Stack Arena (Firefox 162)** | Pure-C17 W3C BiDi + SQLite + PTY + MCP + Gemma 4 E4B | **10/10 (`100.0%`)** | `26.49s` total (`519 ms/call`) |
| **Real-World Full-Stack Arena (Chromium 159)** | Pure-C17 CDP + SQLite + PTY + MCP + Gemma 4 E4B | **10/10 (`100.0%`)** | `27.14s` total (`522 ms/call`) |
| **ScreenSpot-v2 FULL** | All 1,272 (Desktop + Web + Mobile, Text + Icon), `UI-Venus-1.5-8B` Q4_K_M (0 OCR) | **1,206/1,272 (`94.81%`)** | `1412 ms` / `1995 ms` |
| **OSWorld-G FULL** | All 510 positive (`OSWorld-G_refined.json`: 470 bbox + 40 polygon), `UI-Venus-1.5-8B` Q4_K_M | **399/510 (`78.24%`)** | `1972 ms` / `2006 ms` |
| **ScreenSpot-Pro FULL** | All 1,581 across all 26 4K pro apps, `UI-Venus-1.5-8B` Q4_K_M (0 OCR) | **870/1,581 (`55.03%`)** | `1977 ms` / `2113 ms` |

## Quick Commands

```bash
# Fast CI gate (Unit + Chaos/FD-Leak + Eval Audit + Win32 cross-compile + 3s/target libFuzzer)
make check-ci

# Real-world dual-browser full-stack E2E
make bench-realworld-firefox           # 10 tasks on real headless Firefox (W3C WebDriver BiDi)
make bench-realworld-chromium          # 10 tasks on real headless Chromium (CDP)
make bench-realworld                   # Both Firefox + Chromium (20 tasks)

# Full-size official AI-lab benchmarks via production C17 harness (zero Python grounding code)
make bench-ai-labs-full                # All 3,363 official samples (resumable JSONL traces)
python3 scripts/bench_prod_harness.py --suite osworld_g --mode hybrid --limit 0
```
