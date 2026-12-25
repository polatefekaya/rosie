# Rosie Verification, Fuzzing & Real-World Benchmark Suite

Rosie's test architecture is organized into **5 strict tiers**, clearly separating fast deterministic unit tests from real external-process end-to-end benchmarks and coverage-guided fuzzing.

| Tier | Command | What It Actually Runs | Mock / Real Boundary |
|---|---|---|---|
| **1. Unit + Sanitizer Core** | `make test` | 38 pure-C17 core tests + 7 Pango/Cairo HUD tests (`ASan + UBSan`) | Deterministic unit & local loopback protocol tests |
| **2. Coverage-Guided Fuzzing** | `make fuzz` | 6 Clang `libFuzzer` harnesses (`ASan + UBSan + LSan`) across VWP1, RFC 6455 WS, OSC 133/ANSI, Bridge/CDP/MCP JSON, Cortex/Agent parsers, Skills/Voice | Zero mocks — millions of adversarial byte mutations against production C parsers |
| **3. Chaos & Zero-FD-Leak Stress** | `make test-stress` | Hostile POSIX PTY burst/kill, crashing MCP stdio child, truncated CDP WebSocket frames, 30× multi-threaded agent race storm, TLS 1.3 malformed client storm (`ASan + UBSan` + `/proc/self/fd` delta == 0) | Real OS processes, real pipes, real TCP/TLS sockets |
| **4. Real-World Full-Stack E2E** | `make bench-realworld` | 10 end-to-end tasks driving **real headless Chromium** via `RosieCuCdp` against a **real HTTP + SQLite3 web app** (`tests/realworld_arena/server.py`), **real POSIX PTY** (`cc` compiler), **real SQLite MCP stdio server** (`tests/realworld_arena/sqlite_mcp_server.py`), and **real local Gemma 4 E4B on GPU** | **Zero fake scene graphs, zero mock LLM.** Graded strictly via black-box SQLite DB state, HTTP `/api/verify`, and independent Chromium DOM rects. Emits `build/realworld-bench-results.jsonl`. |
| **5. Real Hardware & Official Vision Labs** | `make cu-e2e`, `make test-eval-audit`, `scripts/bench_official_labs.py` | Live Wayland DMA-BUF + Vulkan compute tile hashing + Linux `timerfd` + real Gemma 4 Cortex (`cu-e2e`), mathematical audit of official grounding evaluators (`test-eval-audit`), and official `OSWorld-G` / `ScreenSpot-v2` / `ScreenSpot-Pro` vision grounding runner | Real Wayland compositor, real Vulkan GPU, official external datasets |

## Quick Commands

```bash
# Fast CI gate (Unit + Chaos/FD-Leak + Eval Audit + 3s/target libFuzzer + Win32 cross-compile)
make check-ci

# Run individual open-source verification suites
make test                              # 38/38 Core + 7/7 HUD (ASan/UBSan)
make fuzz FUZZ_SECONDS=10              # 6 Clang libFuzzer targets (ASan/UBSan/LSan)
make test-stress                       # 5 Chaos/Concurrency/Zero-FD-Leak suites
make test-eval-audit                   # Mathematical audit of OSWorld-G / ScreenSpot box & refusal math
make bench-realworld                   # 10 real Chromium + SQLite + PTY + MCP + Gemma 4 E4B tasks
make cu-e2e                            # Live Wayland + Vulkan + timerfd + Gemma 4 Cortex
make win32-check                       # Cross-compile Win32 GPU + IUIAutomation binaries

# Official external vision grounding datasets (downloads official HuggingFace/GitHub datasets)
python3 scripts/bench_official_labs.py --suite all --limit 50 --json-out build/official-bench.json
```

## Real-World Arena (`make bench-realworld`) Design Principles
1. **No Memorization:** Audit tokens (`SEAL-*`), pending release tags (`rel-*`), and artifact checksums (`sha-*`) are freshly randomized every run.
2. **Real Browser Engine:** Connects Rosie's pure-C17 `RosieCuCdp` directly to headless Chromium (`ROSIE_CHROMIUM_BIN` env var overrides auto-detection of Chromium / Chrome / Helium).
3. **Black-Box External Grading:** Pass/Fail is computed solely from independent SQLite queries (`/api/verify`) and live Chromium `getBoundingClientRect()` queries—never from self-reported mock flags.
4. **Reproducible Telemetry:** Every run writes per-task JSONL records (`task`, `name`, `passed`, `elapsed_s`, `llm_calls`, `bridge_acts`, `evidence`) to `build/realworld-bench-results.jsonl`.
