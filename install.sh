#!/usr/bin/env bash
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN_DIR="${HOME}/.local/bin"
SYSTEMD_DIR="${HOME}/.config/systemd/user"

mkdir -p "$BIN_DIR" "$SYSTEMD_DIR"

chmod +x \
    "$REPO_DIR/bin/voxglow" \
    "$REPO_DIR/scripts/voxtype-postprocess" \
    "$REPO_DIR/scripts/voxtype-notice-bridge" \
    "$REPO_DIR/scripts/voxglow-pause"

ln -sfn "$REPO_DIR/bin/voxglow" "$BIN_DIR/voxglow"
ln -sfn "$REPO_DIR/scripts/voxtype-postprocess" "$BIN_DIR/voxtype-postprocess"
ln -sfn "$REPO_DIR/scripts/voxtype-notice-bridge" "$BIN_DIR/voxtype-notice-bridge"
ln -sfn "$REPO_DIR/scripts/voxglow-pause" "$BIN_DIR/voxglow-pause"
cp -f "$REPO_DIR/systemd/voxglow.service" "$SYSTEMD_DIR/voxglow.service"

systemctl --user daemon-reload
systemctl --user enable --now voxglow.service

echo "voxglow installed and running."
echo "Next: check examples/ for Hyprland, Voxtype, Waybar, and SwayNC snippets."
