#!/usr/bin/env bash
# Rosie Zero-CLI Live Human-Simulation End-to-End Test Suite (`tests/test_live_human_e2e.sh`)
#
# STRICT RULE: ZERO `rosie` CLI invocations anywhere in this suite!
# Exercises the live running `rosie.service` strictly via:
#   - Real Wayland/Hyprland UI interaction (`wtype`, `hyprctl`, `grim`)
#   - Real PipeWire virtual mic audio injection (`pactl`, `pw-play`)
#   - Real VWP1.2 TLS 1.3 binary WebSocket client (77 short + long-horizon cases across 10 arenas)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec python3 "$SCRIPT_DIR/live_human_e2e.py"
