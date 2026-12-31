#!/usr/bin/env bash
# Universal Linux Installer for Rosie (Arch/CachyOS, Fedora, Debian/Ubuntu, openSUSE, NixOS)
# Builds & installs rosie, systemd user service, browser native bridges, and zero-root uinput udev rule.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WAKE_BACKEND="${WAKE_BACKEND:-auto}"
INSTALL_UDEV=1
START_SERVICE=1

for arg in "$@"; do
    case "$arg" in
        --no-udev)    INSTALL_UDEV=0 ;;
        --no-service) START_SERVICE=0 ;;
        --stream-only)
            export LLM_BACKEND=none ASR_BACKEND=stdin AUDIO_BACKEND=none PREVIEW_BACKEND=none WAKE_BACKEND=none
            ;;
        --help|-h)
            echo "Usage: $0 [--stream-only] [--no-udev] [--no-service]"
            exit 0
            ;;
    esac
done

cd "$ROOT"
echo "==> Building Rosie for Linux ($(nproc) threads)..."
make -j"$(nproc)" WAKE_BACKEND="$WAKE_BACKEND"
make install WAKE_BACKEND="$WAKE_BACKEND"

if [ "$INSTALL_UDEV" -eq 1 ] && [ -f "$ROOT/scripts/99-rosie-uinput.rules" ]; then
    if [ ! -f /etc/udev/rules.d/99-rosie-uinput.rules ]; then
        echo "==> Installing /etc/udev/rules.d/99-rosie-uinput.rules (zero-root gamepad & FPS mouse)..."
        if command -v sudo >/dev/null 2>&1; then
            sudo install -Dm644 "$ROOT/scripts/99-rosie-uinput.rules" /etc/udev/rules.d/99-rosie-uinput.rules
            sudo udevadm control --reload-rules
            sudo udevadm trigger /dev/uinput || true
        else
            echo "    [skip] sudo unavailable — copy scripts/99-rosie-uinput.rules to /etc/udev/rules.d/ manually"
        fi
    else
        echo "==> uinput udev rule already installed"
    fi
fi

if [ "$START_SERVICE" -eq 1 ] && command -v systemctl >/dev/null 2>&1; then
    systemctl --user daemon-reload
    systemctl --user enable --now rosie.service || systemctl --user restart rosie.service
    systemctl --user status rosie.service --no-pager | head -n 16 || true
fi

echo "==> Rosie installed cleanly! Open Settings -> Network -> Pair Device for QR, Secret Key & Host Key."
