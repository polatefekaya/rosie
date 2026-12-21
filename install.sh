#!/usr/bin/env bash
# Universal cross-distro installer for volly (native C17 Wayland HUD & companion).
# Usage:
#   ./install.sh                  # check deps, build with build.conf, install & enable systemd unit
#   ./install.sh --deps           # also install missing build/runtime packages via your distro's PM
#   ./install.sh LLM_BACKEND=none # pass any Makefile / build.conf override straight through
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN_DIR="${HOME}/.local/bin"
SYSTEMD_DIR="${HOME}/.config/systemd/user"
INSTALL_DEPS=0
SETUP_WAKE=0
MAKE_ARGS=()

for arg in "$@"; do
    case "$arg" in
        --deps) INSTALL_DEPS=1 ;;
        --wake) SETUP_WAKE=1 ;;
        -h|--help)
            echo "Usage: ./install.sh [--deps] [--wake] [KEY=VALUE ...]"
            echo "  --deps       Automatically install missing build packages for your distro"
            echo "  --wake       Also ensure onnxruntime is installed and download wake-word ONNX models"
            echo "  KEY=VALUE    Optional build.conf overrides (e.g. LLM_BACKEND=none ASR_BACKEND=stdin)"
            exit 0
            ;;
        *) MAKE_ARGS+=("$arg") ;;
    esac
done

detect_distro_cmd() {
    if command -v pacman >/dev/null 2>&1; then
        echo "sudo pacman -S --needed base-devel pkgconf gtk4 gtk4-layer-shell json-glib curl pipewire whisper-cpp llama-cpp ggml-vulkan onnxruntime-cpu wtype wl-clipboard"
    elif command -v dnf >/dev/null 2>&1; then
        echo "sudo dnf install -y gcc make pkgconf-pkg-config gtk4-devel gtk4-layer-shell-devel json-glib-devel libcurl-devel pipewire-devel wtype wl-clipboard"
    elif command -v apt-get >/dev/null 2>&1; then
        echo "sudo apt-get update && sudo apt-get install -y build-essential pkg-config libgtk-4-dev libgtk4-layer-shell-dev libjson-glib-dev libcurl4-openssl-dev libpipewire-0.3-dev wtype wl-clipboard"
    elif command -v zypper >/dev/null 2>&1; then
        echo "sudo zypper install -y gcc make pkg-config gtk4-devel gtk4-layer-shell-devel json-glib-devel libcurl-devel pipewire-devel wtype wl-clipboard"
    else
        echo ""
    fi
}

check_deps() {
    local missing=()
    local pkgs=(gtk4 gtk4-layer-shell-0 cairo glib-2.0 gio-2.0 json-glib-1.0)
    local want_llm="llamacpp"
    if [[ " ${MAKE_ARGS[*]} " =~ "LLM_BACKEND=openai" ]]; then
        want_llm="openai"
    elif [[ " ${MAKE_ARGS[*]} " =~ "LLM_BACKEND=none" ]]; then
        want_llm="none"
    fi
    if [[ "$want_llm" == "llamacpp" ]]; then
        if ! pkg-config --exists llama 2>/dev/null && [[ ! -f /usr/include/llama.h ]]; then
            missing+=(llama-cpp)
        fi
    elif [[ "$want_llm" == "openai" ]]; then
        pkgs+=(libcurl)
    fi
    if [[ " ${MAKE_ARGS[*]} " =~ "AUDIO_BACKEND=pulse" ]]; then
        pkgs+=(libpulse-simple)
    elif [[ ! " ${MAKE_ARGS[*]} " =~ "AUDIO_BACKEND=none" ]]; then
        pkgs+=(libpipewire-0.3)
    fi
    local need_whisper=0
    if [[ ! " ${MAKE_ARGS[*]} " =~ "PREVIEW_BACKEND=none" ]]; then
        need_whisper=1
    fi
    if [[ ! " ${MAKE_ARGS[*]} " =~ "ASR_BACKEND=voxtype" ]] && [[ ! " ${MAKE_ARGS[*]} " =~ "ASR_BACKEND=stdin" ]]; then
        need_whisper=1
    fi
    if (( need_whisper == 1 )); then
        pkgs+=(whisper)
        if command -v pacman >/dev/null 2>&1 && [[ ! -f /usr/lib/ggml/libggml-vulkan.so ]]; then
            missing+=(ggml-vulkan)
        fi
    fi
    if (( SETUP_WAKE == 1 )) || [[ " ${MAKE_ARGS[*]} " =~ "WAKE_BACKEND=openwakeword" ]]; then
        if ! pkg-config --exists libonnxruntime 2>/dev/null && [[ ! -f /usr/include/onnxruntime/onnxruntime_c_api.h ]]; then
            missing+=(onnxruntime-cpu)
        fi
    fi

    if ! command -v gcc >/dev/null 2>&1 && ! command -v clang >/dev/null 2>&1; then
        missing+=(C-compiler)
    fi
    if ! command -v pkg-config >/dev/null 2>&1; then
        missing+=(pkg-config)
    else
        for p in "${pkgs[@]}"; do
            if ! pkg-config --exists "$p"; then
                missing+=("$p")
            fi
        done
    fi

    if (( ${#missing[@]} > 0 )); then
        echo "Missing build dependencies: ${missing[*]}"
        local cmd
        cmd="$(detect_distro_cmd)"
        if (( INSTALL_DEPS == 1 )) && [[ -n "$cmd" ]]; then
            echo "Installing dependencies via: $cmd"
            eval "$cmd"
        else
            if [[ -n "$cmd" ]]; then
                echo "Install them with:"
                echo "  $cmd"
                echo "Or re-run with: ./install.sh --deps"
            fi
            exit 1
        fi
    fi
}

check_deps
mkdir -p "$BIN_DIR" "$SYSTEMD_DIR"

# Auto-enable WAKE_BACKEND=openwakeword when libonnxruntime headers are present (unless overridden)
if [[ ! " ${MAKE_ARGS[*]} " =~ "WAKE_BACKEND=" ]]; then
    if (( SETUP_WAKE == 1 )) || pkg-config --exists libonnxruntime 2>/dev/null || [[ -f /usr/include/onnxruntime/onnxruntime_c_api.h ]] || [[ -f /usr/include/onnxruntime_c_api.h ]]; then
        MAKE_ARGS+=("WAKE_BACKEND=openwakeword")
    fi
fi

cd "$REPO_DIR"
make -j"$(nproc)" "${MAKE_ARGS[@]}"
make install "${MAKE_ARGS[@]}"

if (( SETUP_WAKE == 1 )); then
    "$BIN_DIR/volly" wake setup
fi

# Clean up legacy voxglow / Python prototype artifacts if upgrading
rm -f \
    "$BIN_DIR/voxtype-postprocess" \
    "$BIN_DIR/voxtype-notice-bridge" \
    "$BIN_DIR/voxglow" \
    "$BIN_DIR/voxglow-pause" \
    "$BIN_DIR/volly-pause"

if command -v systemctl >/dev/null 2>&1 && systemctl --user status >/dev/null 2>&1; then
    systemctl --user disable --now voxglow.service >/dev/null 2>&1 || true
    rm -f "$SYSTEMD_DIR/voxglow.service"
    systemctl --user daemon-reload
    systemctl --user enable --now volly.service
    systemctl --user restart volly.service
fi

echo ""
echo "volly built and installed to $BIN_DIR/volly."
echo "Next steps:"
echo "  volly init      # generate starter ~/.config/volly/config.toml (if missing)"
echo "  volly doctor    # verify ASR, LLM, and Wayland tools"
echo "  volly preview   # showcase the HUD live on screen"
