# Rosie

Rosie is a local-first desktop voice assistant, dictation engine, meeting recorder, and computer-use agent written in C17. The Linux desktop build compiles into a single native binary (`rosie`) with a GTK4/Wayland layer-shell overlay, built-in `llama.cpp` inference, PipeWire audio capture, and Vulkan screen tracking.

Everything in `src/core/` is plain C17 with no GTK or OS GUI dependencies, so the same engine also backs the Windows native shell (`src/win32/`), the headless satellite binary (`rosie-satellite`), and the TLS 1.3 protocol spoken by the Android companion app and keyboard IME (`android/`).

## What it does

- **Local dictation and Voice Edit**: Uses Gemma 4 Audio (`libllama` + `libmtmd`) by default for single-pass speech recognition and cleanup, or `whisper.cpp`, Voxtype, or `stdin` if you swap backends in `build.conf`. Includes live floating captions while speaking, pause/resume mid-thought, one-pass translation, 0 ms text snippets, personal vocabulary, and clipboard-preserving paste on Wayland (`Ctrl+Shift+V` in terminals, `Ctrl+V` elsewhere).
- **Zero idle CPU HUD**: Runs on Wayland's `overlay` layer across Hyprland, Sway, Niri, River, Labwc, and KDE Wayland. When hidden, the frame clock detaches and the daemon sleeps on `inotify` and Unix sockets.
- **Hands-free voice chat and computer-use agent**: Continuous voice chat with local ONNX TTS (Supertonic-3, Chatterbox, or Qwen3-TTS), plus a hybrid desktop agent that reads windows via AT-SPI2, browser DOM via the local extension bridge, local PP-OCRv4 OCR, and Vulkan tile hashing. When local VRAM is tight, Rosie cooperatively swaps the chat/brain model and the vision specialist on demand.
- **Universal OS control plane**: Built-in handlers for audio volume/sinks, display brightness, network/Wi-Fi, Bluetooth, power, windows/workspaces (including Hyprland 0.57+ Hyprlua), system health, GPU VRAM, top processes, systemd user services, clipboard, and file search, gated by a 3-tier safety and RBAC model.
- **Pluggable models and API providers**: Mix local GGUF models with external OpenAI-compatible, Anthropic, Gemini, Cerebras, Groq, OpenRouter, or Ollama endpoints. Bind models separately per role (dictation, chat, vision, meeting, workflow) from Model Studio (`~/.config/rosie/models.json`, `0600` permissions). Incognito mode and private Drop Vault queries hard-block cloud providers and fall back locally.
- **Meeting mode (no cloud bot)**: Captures mic and PipeWire system loopback simultaneously, runs local CAM++ ONNX speaker diarization and retroactive clustering, detects presentation slide changes automatically, highlights decisions/blockers/actions, and writes Markdown + JSONL archives to `~/.local/share/rosie/meetings/`. Shows an optional top-right corner mascot while recording and switches the Rosie Hub Meeting tab to a live status entry while a call is active.
- **Hybrid workflows**: Deterministic YAML workflows (`~/.config/rosie/workflows/`) that can mix background browser tabs, native desktop apps, visual crop anchors, variables, bounded AI steps, and human approval gates.
- **Voice profiles, Drop Vault, and local IoT**: Per-speaker voiceprint enrollment (`speakers.json`) with owner/trusted/contact/sandbox permissions, private and shared local document folders (`~/.local/share/rosie/files/`) with path-jail protection, SHA-256 hash-chained audit logs (`audit.jsonl`), and simultaneous local MQTT + Home Assistant control.
- **Multi-device support**: Built-in TLS 1.3 WebSocket server (`VWP1.2`) with hybrid post-quantum encryption (ML-KEM-768 + X25519 + AES-256-GCM) for the Android companion app/keyboard IME and headless room satellites (`rosie-satellite`).

## Requirements (Linux)

Required build tools and libraries:

- `gcc` or `clang`, `make`, `pkg-config`, `wayland-scanner`
- `gtk4`, `gtk4-layer-shell`, `cairo`, `glib-2.0`, `gio-2.0`, `json-glib`, `wayland-client`, `wayland-protocols`
- `libpipewire-0.3` (default audio backend, or `libpulse-simple` with `AUDIO_BACKEND=pulse`)
- `llama.cpp` with `libmtmd` and `ggml` (required for default `ASR_BACKEND=gemma4` and `LLM_BACKEND=llamacpp`)

Optional libraries (auto-detected by `Makefile` when installed):

- `vulkan` + `glslc` (GPU tile hashing and HUD glow shader)
- `atspi-2` (Linux accessibility tree for the desktop agent)
- `libcurl` (external API providers and `LLM_BACKEND=openai`)
- `onnxruntime` (wake word `WAKE_BACKEND=openwakeword`, local OCR, local TTS, speaker ID)
- `mbedtls` 3.x + `libopus` (TLS 1.3 companion/satellite server and compressed audio)
- `whisper.cpp` (only if building with `ASR_BACKEND=builtin` or `PREVIEW_BACKEND=whispercpp`)

Runtime Wayland helpers:

- `wtype` and `wl-clipboard` (text injection and clipboard restore)
- `grim` (fallback screenshots)
- `wpctl` / `pactl` (PipeWire audio control)

### Install packages by distro

**Arch / CachyOS:**

```bash
sudo pacman -S --needed base-devel pkgconf wayland wayland-protocols \
  gtk4 gtk4-layer-shell json-glib pipewire libcurl \
  vulkan-headers shaderc at-spi2-core mbedtls opus \
  llama-cpp ggml-vulkan onnxruntime-cpu wtype wl-clipboard grim
```

**Fedora:**

```bash
sudo dnf install -y gcc make pkgconf-pkg-config wayland-devel wayland-protocols-devel \
  gtk4-devel gtk4-layer-shell-devel json-glib-devel pipewire-devel libcurl-devel \
  vulkan-devel glslc at-spi2-core-devel mbedtls-devel opus-devel \
  wtype wl-clipboard grim
```

**Debian / Ubuntu:**

```bash
sudo apt-get update && sudo apt-get install -y build-essential pkg-config \
  libwayland-dev wayland-protocols libgtk-4-dev libgtk4-layer-shell-dev \
  libjson-glib-dev libpipewire-0.3-dev libcurl4-openssl-dev \
  libvulkan-dev glslc libatspi2.0-dev libmbedtls-dev libopus-dev \
  wtype wl-clipboard grim
```

On Fedora/Debian/Ubuntu, install `llama.cpp` (with `libmtmd`) and `onnxruntime` from source or packages if using local Gemma 4 / ONNX features, or build with `LLM_BACKEND=openai ASR_BACKEND=stdin` if you only want external endpoints.

## Build and install (Linux)

### Quick install script

```bash
git clone git@github.com:polatefekaya/rosie.git
cd rosie
./install.sh --deps
```

Pass `--wake` as well if you want `WAKE_BACKEND=openwakeword` enabled and wake-word assets downloaded automatically.

### Manual build

```bash
make -j$(nproc) WAKE_BACKEND=openwakeword
make install WAKE_BACKEND=openwakeword
```

This installs:

- `~/.local/bin/rosie` (main daemon and CLI)
- `~/.local/bin/rosie-satellite` (zero-GTK standalone satellite)
- `~/.local/bin/rosie-native-bridge` (symlink for Firefox/Chromium native messaging)
- `~/.local/bin/rosie-cu-vision-cli` (vision grounding helper, when `libmtmd` is enabled)
- Native messaging host manifests for Firefox, Chrome, Chromium, Brave, and Edge
- Bundled wake-word model `hey_rosie.onnx`

### Start the daemon

```bash
mkdir -p ~/.config/systemd/user
cp systemd/rosie.service ~/.config/systemd/user/rosie.service
systemctl --user daemon-reload
systemctl --user enable --now rosie.service
```

Check that everything is healthy:

```bash
rosie init
rosie doctor
rosie preview
```

### Compile-time options (`build.conf`)

You can change backends in `build.conf` or pass overrides directly to `make` without editing any C code:

| Variable | Values | Default |
| :--- | :--- | :--- |
| `ASR_BACKEND` | `gemma4`, `builtin`, `voxtype`, `stdin` | `gemma4` |
| `LLM_BACKEND` | `llamacpp`, `openai`, `none` | `llamacpp` |
| `AUDIO_BACKEND` | `pipewire`, `pulse`, `none` | `pipewire` |
| `PREVIEW_BACKEND` | `gemma4`, `whispercpp`, `none` | `gemma4` |
| `WAKE_BACKEND` | `openwakeword`, `none` | `none` |
| `ENABLE_HYPRLAND` / `ENABLE_SWAY` / `ENABLE_NIRI` | `1`, `0` | `1` |
| `DEFAULT_POSITION` | `bottom-center`, `bottom-left`, `bottom-right`, `top-center`, `top-left`, `top-right`, `center` | `bottom-center` |
| `DEFAULT_PALETTE` | `rose`, `gemini`, `matugen`, `aurora`, `sunset`, `custom` | `rose` |
| `BUILD_PROFILE` | `release` (`-O2 -flto`), `debug` (`-O1 -g -fsanitize=address,undefined`) | `release` |
| `PREFIX` | Install prefix | `~/.local` |

Minimal build without `llama.cpp`, `onnxruntime`, or `libcurl`:

```bash
make clean && make ASR_BACKEND=stdin LLM_BACKEND=none PREVIEW_BACKEND=none WAKE_BACKEND=none
```

Inspect active flags and linked libraries:

```bash
make info
```

## Models and configuration

### Local GGUF models

Rosie can load GGUF models directly from `~/.local/share/rosie/models/`, from local Ollama blobs (`~/.ollama/models/`), or from explicit paths in `~/.config/rosie/config.toml`:

- **Dictation / primary audio model**: Gemma 4 E4B or E2B GGUF + audio `mmproj` (for example `ollama pull gemma4:e4b`).
- **Optional brain slot (chat and agent)**: Any local GGUF + vision `mmproj` (e.g. `Qwen3.5-9B-UD-Q4_K_XL.gguf`).
- **Optional vision specialist**: A dedicated GUI grounding VLM (e.g. `UI-Venus-1.5-8B.Q4_K_M.gguf`) loaded on demand when the brain model escalates a visual click.

### Optional ONNX models

All ONNX models run on CPU with 0 MB GPU VRAM and are auto-discovered under `~/.local/share/rosie/models/`:

- **Wake word**: Run `rosie wake setup` (downloads openWakeWord melspectrogram + embedding models alongside bundled `hey_rosie.onnx`).
- **Local OCR**: Place `ch_PP-OCRv4_det_infer.onnx` and `ch_PP-OCRv4_rec_infer.onnx` in `~/.local/share/rosie/models/ocr/`.
- **Local TTS**: Place Supertonic-3 ONNX assets (`onnx/`, `voice_styles/`, `engine.json`) in `~/.local/share/rosie/models/tts/supertonic3/`.
- **Speaker ID (meeting diarization & voice profiles)**: Place `campplus.onnx` in `~/.local/share/rosie/models/speaker/`.

### External cloud/API providers (Model Studio)

To use external providers (Cerebras, Groq, Anthropic, Gemini, OpenRouter, or a remote Ollama/vLLM server):

1. Open the Rosie Hub (`rosie menu` or your Menu hotkey).
2. Go to **Settings**, press `Tab` to switch to the **System** tab, and open **Model Studio**.
3. Add a provider (API URL, key, driver) and one or more models, run a live probe, and bind models to roles (Dictation, Chat, Vision, Meeting, Workflow).

Provider keys and model bindings are stored in `~/.config/rosie/models.json` with `0600` file permissions. Incognito mode and private vault queries never send data to cloud providers.

### Runtime config and data paths

- `~/.config/rosie/config.toml`: Main runtime config (hot-reloads automatically; see `examples/rosie-config.toml`).
- `~/.config/rosie/models.json`: Providers, per-model controls, and role bindings (`0600`).
- `~/.config/rosie/iot.json`: Optional local MQTT and Home Assistant configuration (`0600`).
- `~/.config/rosie/workflows/`: Saved YAML hybrid workflows.
- `~/.local/share/rosie/files/owner/` and `everyone/`: Private and shared Drop Vault folders.
- `~/.local/share/rosie/meetings/`: Saved meeting `.md`, `.jsonl`, and captured slide PNGs.
- `~/.local/share/rosie/speakers.json`: Enrolled voiceprint profiles.
- `~/.local/share/rosie/audit.jsonl`: Hash-chained audit log (`rosie audit verify`).

## Running and keybindings

### Rosie Menu Hub and Settings

Run `rosie menu` (or `rosie settings`) to open the game-style Menu Hub with 5 pillars: **Chat**, **Meeting**, **Vault**, **Profiles**, and **Settings**.

- `Tab` / `Left` / `Right`: Move across pillars and actions.
- `Enter` / `Up`: Confirm or enter Settings.
- `Esc`: Step back cleanly (Model Studio -> Settings -> Hub Home -> Close; Meeting UI -> Hub Home when opened from Hub).

When a meeting is recording, an optional subtle top-right Wild Rose mascot appears (toggleable in `Settings -> Meeting -> Live Mascot`, `[meeting] live_indicator = true`). Opening the Rosie Hub Meeting tab while recording shows **Live Meeting** with the elapsed timer so you can jump straight to the meeting controls instead of starting a duplicate recording.

### Compositor keybindings

- **Hyprland 0.57+ Lua**: Copy `examples/hyprland-lua.lua` into `~/.config/hypr/hyprland.lua` and run `hyprctl reload`.
  - Hold-to-talk: `Right Ctrl + Right Shift`
  - Tap-to-toggle: `Right Ctrl + Right Alt` (`Enter` while recording pastes and submits)
  - Pause / resume: Double-tap `Right Ctrl` while recording
  - Switch language: `Right Ctrl + Right Alt + Right Shift`
  - Voice Edit: `Ctrl + Alt + E`
  - History picker: `Ctrl + Alt + H`
  - Paste last dictation: `Ctrl + Alt + V`
  - Cancel: `Esc`
- **Waybar & SwayNC**: Reference configs are in `examples/waybar-module.jsonc`, `examples/waybar-style.css`, and `examples/swaync-snippet.json`.

### CLI subcommands

| Command | Description |
| :--- | :--- |
| `rosie daemon` | Run the Wayland HUD and background server (default if no subcommand given) |
| `rosie menu` / `rosie settings [--direct]` | Open the Rosie Menu Hub (or jump straight to Settings) |
| `rosie chat [start\|end\|<msg>]` | Hands-free voice chat or single text turn |
| `rosie agent [hub\|run <goal>\|status\|pause\|resume\|stop]` | Drive the desktop agent from CLI |
| `rosie meeting [hub\|start\|system\|pause\|bookmark\|note\|ask\|stop\|pick\|list\|export\|transcribe <file>]` | Control meeting capture, vault, and file transcription |
| `rosie workflow [list\|show\|new\|run\|dry-run\|stop\|pick-web\|pick-native\|rm]` | Manage and execute YAML workflows |
| `rosie edit [toggle\|start\|cancel]` | Transform highlighted text by voice |
| `rosie translate [toggle\|start\|cancel]` | One-pass speech-to-translated-text dictation |
| `rosie speak "<text>" [voice]` | Synthesize speech locally via ONNX TTS |
| `rosie sys [caps\|<sys.verb> [arg1] [arg2]]` | Run a 10-domain OS control verb directly |
| `rosie vault search <query>` | Search Drop Vault files |
| `rosie identity [list\|role\|prefs]` | Manage enrolled speaker profiles and roles |
| `rosie wake [status\|toggle\|on\|off\|setup]` | Control or set up local wake-word detection |
| `rosie pair [connect <uri>\|rotate]` | Show pairing QR/URI for Android/satellite or rotate server token |
| `rosie history [pick\|paste <N>\|--json\|clear]` | Search or clear dictation history |
| `rosie audit verify` | Verify the SHA-256 audit log hash chain |
| `rosie pqc self-test` | Run ML-KEM-768, X25519, AES-256-GCM, and Argon2id self-tests |
| `rosie doctor` | Check backends, models, compositor, and runtime tools |

## Browser bridge extension (Firefox and Chromium)

The browser extension gives the desktop agent and workflow engine direct DOM access, background tab control, and an interactive element picker without taking over your mouse.

1. `make install` (or `make install-native-hosts`) installs the native messaging host manifests automatically.
2. Load `extensions/rosie-browser-bridge/`:
   - **Firefox**: Open `about:debugging#/runtime/this-firefox`, click **Load Temporary Add-on**, and select `extensions/rosie-browser-bridge/manifest.json`.
   - **Chrome / Chromium / Brave / Edge**: Open `chrome://extensions`, enable **Developer mode**, click **Load unpacked**, and select `extensions/rosie-browser-bridge/`.
3. The extension authenticates automatically using `~/.local/share/rosie/bridge.token` over `ws://127.0.0.1:7879`.

## Building on Windows

Windows 10/11 uses a native Win32 GPU/UIA shell (`src/win32/`) compiled via CMake on top of the exact same `src/core/` C17 sources.

From PowerShell on Windows:

```powershell
# Core + Windows shell without local llama.cpp
.\scripts\build-windows.ps1

# Full local Gemma 4 Audio + Vulkan GPU build
.\scripts\build-windows.ps1 -LlamaDir C:\path\to\llama-cpp-install
```

From Linux, you can cross-compile check the Windows target with MinGW-w64:

```bash
make win32-check
```

## Android companion app and keyboard IME

The Android project lives in `android/` (Kotlin + Jetpack Compose). It includes both a system voice keyboard (IME) and a companion app for chats, TTS, workflows, profiles, smart home, Model Studio, and desktop settings over TLS 1.3 (`VWP1.2`).

Build a debug APK (requires JDK 17 and Android SDK):

```bash
cd android
gradle assembleDebug
```

The APK is written to `android/app/build/outputs/apk/debug/app-debug.apk`. Install it with `adb install -r`, then run `rosie pair` on your desktop to pair over LAN/Tailscale.

## Standalone headless satellite

`rosie-satellite` is a zero-GTK, zero-GPU C17 binary designed for a Raspberry Pi Zero 2 W or headless machine:

```bash
make satellite
./build/rosie-satellite --self-test
./build/rosie-satellite --room kitchen --server 192.168.1.42:7878 --token <token> --cert-pin <64-hex>
```

## Running tests

```bash
# Pure C17 core tests (95 suites) + HUD tests (7 suites) under ASan + UBSan
make test

# 13-arena chaos and fuzz test suite (29,658 vectors under ASan + UBSan)
make chaos-test

# Windows MinGW-w64 cross-compile verification
make win32-check

# Zero-CLI live human-simulation E2E suite (118 real Wayland + Voice + VWP cases)
# Requires rosie.service running on a live Wayland session
make live-e2e-test
```

## Project layout

```text
src/
  core/          Portable C17 engine (ASR/LLM router, models, chat, agent, meetings,
                 speaker ID, workflows, OS control plane, PQC/TLS/VWP1.2, IoT, hub model)
  asr/           ASR backend adapters (gemma4, whispercpp, voxtype, stdin)
  llm/           LLM backend adapters (llamacpp, openai, none)
  audio/         Audio capture, SFX, and system loopback (PipeWire, Pulse, none)
  cu/            Linux computer-use adapters (Vulkan retina, AT-SPI2, ONNX OCR, Wayland input)
  compositor/    Hyprland, Sway, Niri window/shortcut adapters
  cli/           CLI subcommand handlers
  win32/         Native Windows shell, settings, and UIA/DXGI backend
  satellite/     Zero-GTK standalone room satellite binary
extensions/      Firefox/Chromium browser bridge + IDE bridge
android/         Android voice keyboard IME + companion app
shaders/         GLSL Vulkan shaders
systemd/         systemd user unit
examples/        Config, Hyprland Lua, Waybar, and SwayNC examples
tests/           ASan/UBSan core tests, HUD tests, chaos suite, and live E2E suite
```

## License

MIT. See [LICENSE](LICENSE).
