#!/usr/bin/env bash
# Universal cross-distro installer for Rosie (native C17 Wayland HUD & unified Gemma 4 Audio engine).
# Usage:
#   ./install.sh                  # check deps, build with build.conf, install & enable systemd unit
#   ./install.sh --deps           # also install missing build/runtime packages + pull gemma4:e4b if Ollama present
#   ./install.sh --wake           # also install onnxruntime and set up wake-word ONNX models
#   ./install.sh ASR_BACKEND=builtin PREVIEW_BACKEND=whispercpp  # optional Whisper fallback build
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
            echo "  KEY=VALUE    Optional build.conf overrides (e.g. ASR_BACKEND=builtin PREVIEW_BACKEND=whispercpp)"
            exit 0
            ;;
        *) MAKE_ARGS+=("$arg") ;;
    esac
done

get_make_override() {
    local key="$1" def="$2"
    for arg in "${MAKE_ARGS[@]}"; do
        if [[ "$arg" == "${key}="* ]]; then
            echo "${arg#*=}"
            return
        fi
    done
    echo "$def"
}

ASR_BE="$(get_make_override ASR_BACKEND gemma4)"
LLM_BE="$(get_make_override LLM_BACKEND llamacpp)"
AUDIO_BE="$(get_make_override AUDIO_BACKEND pipewire)"
PREVIEW_BE="$(get_make_override PREVIEW_BACKEND gemma4)"

NEED_LLAMA=0
NEED_MTMD=0
NEED_WHISPER=0
[[ "$LLM_BE" == "llamacpp" || "$ASR_BE" == "gemma4" || "$PREVIEW_BE" == "gemma4" ]] && NEED_LLAMA=1
[[ "$ASR_BE" == "gemma4" || "$PREVIEW_BE" == "gemma4" ]] && NEED_MTMD=1
[[ "$ASR_BE" == "builtin" || "$PREVIEW_BE" == "whispercpp" ]] && NEED_WHISPER=1

detect_distro_cmd() {
    if command -v pacman >/dev/null 2>&1; then
        local arch_pkgs="base-devel pkgconf gtk4 gtk4-layer-shell json-glib pipewire llama-cpp ggml-vulkan onnxruntime-cpu wtype wl-clipboard"
        (( NEED_WHISPER == 1 )) && arch_pkgs="$arch_pkgs whisper-cpp"
        [[ "$LLM_BE" == "openai" ]] && arch_pkgs="$arch_pkgs curl"
        echo "sudo pacman -S --needed $arch_pkgs"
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

    if (( NEED_LLAMA == 1 )); then
        if ! pkg-config --exists llama 2>/dev/null && [[ ! -f /usr/include/llama.h ]]; then
            missing+=(llama-cpp)
        fi
        if command -v pacman >/dev/null 2>&1 && [[ ! -f /usr/lib/ggml/libggml-vulkan.so ]]; then
            missing+=(ggml-vulkan)
        fi
    fi
    if (( NEED_MTMD == 1 )); then
        if [[ ! -f /usr/include/mtmd.h ]] || [[ ! -e /usr/lib/libmtmd.so ]]; then
            missing+=(llama-cpp/libmtmd)
        fi
    fi
    if [[ "$LLM_BE" == "openai" ]]; then
        pkgs+=(libcurl)
    fi
    if [[ "$AUDIO_BE" == "pulse" ]]; then
        pkgs+=(libpulse-simple)
    elif [[ "$AUDIO_BE" != "none" ]]; then
        pkgs+=(libpipewire-0.3)
    fi
    if (( NEED_WHISPER == 1 )); then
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
    "$BIN_DIR/rosie" wake setup
fi

# Ensure unified Gemma 4 Audio model is available when --deps is passed (reuses local Ollama blobs)
if (( NEED_MTMD == 1 )) && (( INSTALL_DEPS == 1 )) && command -v ollama >/dev/null 2>&1; then
    if ! ollama list 2>/dev/null | grep -qE '^gemma4:(e4b|e2b)\b'; then
        echo "Pulling unified Gemma 4 E4B Audio model via Ollama (one-time ~6.5 GB)..."
        ollama pull gemma4:e4b
    fi
fi

# Clean up legacy voxglow / Python prototype artifacts if upgrading
rm -f \
    "$BIN_DIR/voxtype-postprocess" \
    "$BIN_DIR/voxtype-notice-bridge" \
    "$BIN_DIR/voxglow" \
    "$BIN_DIR/voxglow-pause" \
    "$BIN_DIR/rosie-pause"

if command -v systemctl >/dev/null 2>&1 && systemctl --user status >/dev/null 2>&1; then
    systemctl --user disable --now voxglow.service >/dev/null 2>&1 || true
    rm -f "$SYSTEMD_DIR/voxglow.service"
    systemctl --user daemon-reload
    systemctl --user enable --now rosie.service
    systemctl --user restart rosie.service
fi

echo ""
echo "rosie built and installed to $BIN_DIR/rosie (ASR=${ASR_BE}, PREVIEW=${PREVIEW_BE}, LLM=${LLM_BE})."
echo "Next steps:"
if (( NEED_MTMD == 1 )); then
    echo "  ollama pull gemma4:e4b   # (or gemma4:e2b for 8 GB GPUs) if not already downloaded"
fi
echo "  rosie init               # generate starter ~/.config/rosie/config.toml (if missing)"
echo "  rosie doctor             # verify Gemma 4 Audio, LLM, and Wayland tools"
echo "  rosie preview            # showcase the HUD live on screen"
