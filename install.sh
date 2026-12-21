#!/usr/bin/env bash
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN_DIR="${HOME}/.local/bin"
SYSTEMD_DIR="${HOME}/.config/systemd/user"

mkdir -p "$BIN_DIR" "$SYSTEMD_DIR"

cd "$REPO_DIR"
make -j"$(nproc)"
make install

# Clean up legacy Python/Bash prototype symlinks if upgrading from v0.x
rm -f \
    "$BIN_DIR/voxtype-postprocess" \
    "$BIN_DIR/voxtype-notice-bridge" \
    "$BIN_DIR/voxglow-pause"

systemctl --user daemon-reload
systemctl --user enable --now voxglow.service
systemctl --user restart voxglow.service

echo ""
echo "voxglow built and installed to $BIN_DIR/voxglow."
echo "Run 'voxglow doctor' to verify your ASR, LLM, and Wayland setup, or 'voxglow preview' to inspect the HUD."
