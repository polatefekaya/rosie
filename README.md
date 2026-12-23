# Rosie

A fully standalone native **C17** local voice-dictation engine & ambient-glow Wayland HUD powered by built-in [**whisper.cpp**](https://github.com/ggml-org/whisper.cpp) GPU ASR, [**openWakeWord**](https://github.com/dscripka/openWakeWord) (*"Hey Rosie"*), and local LLMs like [**Ollama**](https://ollama.com) (`gemma4:e2b`).

`Rosie` compiles into a single native C17 binary with **zero external dictation daemon required**: one resident `whisper.cpp` GPU model and one PipeWire/Pulse mic stream drive the 144 Hz Material 3 ambient-glow overlay, kinetic volume-expressive live captions, final Whisper transcription, local LLM copy-editing, Voice Edit, and Wayland clipboard-preserving paste — all in-process. Prefer an external ASR daemon like [**Voxtype**](https://voxtype.io) or a custom pipeline? Switch `ASR_BACKEND=voxtype|stdin` in [`build.conf`](build.conf) and rebuild with zero `.c` edits.

## Highlights

- **Native C17 single binary — zero runtime bloat:**
  - Links `gtk4-layer-shell` directly (no `LD_PRELOAD` hack, no Python interpreter, no Bash/`jq`/`curl` wrapper scripts).
  - **0.00% idle CPU:** When hidden, the 60 FPS frame timer is completely detached and the daemon sleeps on Linux `inotify` (`GFileMonitor`) and non-blocking Unix socket I/O.
  - Strictly compiled with `-std=c17 -Wall -Wextra -Wpedantic -Wshadow` and verified clean under AddressSanitizer + UndefinedBehaviorSanitizer (`BUILD_PROFILE=debug`).
- **Ambient edge-anchored glow behind a borderless pill:**
  - Inspired by Google's AI-era Material 3 / Gemini overlay aesthetic, `rosie` paints a continuously flowing 3-color light wash emerging seamlessly from the anchored screen edge behind a borderless tonal pill on Wayland's `overlay` layer (above fullscreen apps, 100% click-through, never stealing focus).
  - Clean humanist sans-serif typography (`Adwaita Sans` / `Fira Sans` / `Noto Sans`) and live Matugen wallpaper color sync (`~/.config/hypr/colors.conf`) with a dark Material 3 fallback.
- **7 anchorable positions & curated palettes (max 3 colors):**
  - Stick the HUD to `bottom-center`, `bottom-left`, `bottom-right`, `top-center`, `top-left`, `top-right`, or `center` — with automatic edge-aware glow & caption alignment.
  - Palettes: `gemini` *(default)*, `matugen`, `aurora`, `sunset`, or custom `[themes]` mapped per language (`[language.themes]`). Changes in `~/.config/rosie/config.toml` hot-reload live.
- **Standalone C17 Whisper.cpp ASR + Shared GPU Model & Single Mic Stream (`ASR_BACKEND=builtin`):**
  - Shares **one** resident `whisper.cpp` GPU context (`large-v3-turbo` on Vulkan/CUDA/ROCm) between live kinetic preview and final transcription — cutting VRAM usage in half (~1.6 GB saved vs running a separate daemon).
  - Opens **one** PipeWire/Pulse mic stream per session feeding HUD waveform bars, live preview, and the dynamic growable PCM buffer (freed back to 0 bytes immediately on idle, plus optional `on_demand_loading = true` for low-VRAM laptops).
  - Preserves your Wayland clipboard automatically (`restore_clipboard = true`) and detects terminals (`Ctrl+Shift+V` vs `Ctrl+V`).
- **Hands-free *"Hey Rosie"* Wake-Word + Auto-Stop on Silence + Voice Commands:**
  - Bundled custom `hey_rosie.onnx` wake-word model (`WAKE_BACKEND=openwakeword`, ~1.2% CPU), configurable silence auto-stop (`auto_stop_silence_ms = 3200`), and opt-in bilingual voice commands (`[commands]`).
- **144 Hz Kinetic Live Captions & Token-by-Token Polishing:**
  - **Live preview while speaking (`PREVIEW_BACKEND=whispercpp`):** Displays volume-expressive spring-animated words directly above/below the pill while speaking.
  - **Zero-flicker LLM token streaming (`stream: true` SSE):** When you stop speaking, the live preview stays calmly visible until the very first cleaned `gemma4:e2b` token streams in, smoothly polishing your text token by token before pasting.
- **Pause & resume mid-thought:**
  - Rapidly double-tap `Right Ctrl` while recording to pause without burning your recording timer; double-tap `Right Ctrl` again to resume. `rosie` buffers segments in RAM and stitches everything into one unified LLM cleanup pass at the end.
- **Voice Edit (Transform Selection):**
  - Highlight any text anywhere on Wayland, press `Ctrl + Alt + E`, speak an instruction (*"translate to Turkish"*, *"make this shorter"*, *"turn this into a C17 struct"*), and press `Ctrl + Alt + E` again — `rosie` transforms and replaces the selection in place locally.
- **Instant Voice Snippets (`[snippets]`):**
  - Deterministic 0 ms macro expansions handled directly in C before the LLM (URLs, emails, boilerplate templates — never hallucinated).
- **Faithful Local Cleanup, App-Aware Context & Personal Vocabulary:**
  - Strict copy-editor mode (`cleanup_mode = "faithful" | "minimal" | "off"`, `temperature = 0.0`) removes spoken fillers and applies self-corrections **without** translating, paraphrasing, or altering technical terms or mixed-language speech (e.g. English + Turkish).
  - Detects the focused window across **Hyprland**, **Sway**, and **Niri** (`code`, `terminal`, `chat`, `prose`) and preserves your custom terms (`vocabulary = [...]`).
  - Sends `"reasoning_effort": "none"` (plus defensive `<think>` stripping) so modern edge models like `gemma4:e2b` respond in ~0.28s on GPU with zero reasoning chatter.
- **Cross-distro & cross-compositor:**
  - Works on any Linux distro and any `wlr-layer-shell` Wayland compositor (Hyprland, Sway, Niri, River, Labwc, KDE Wayland).
- **Compile-time modular (`build.conf`):**
  - Swap the ASR backend, disable the LLM / drop `libcurl` entirely, or change defaults by editing [`build.conf`](build.conf) and rebuilding — zero `.c` file edits required.

## Built on top of

Huge credit to the open-source projects that make local Linux voice dictation possible:

- [**Voxtype**](https://voxtype.io) by Peter Jackson (MIT) — local push-to-talk Whisper ASR & Wayland text injection.
- [**Ollama**](https://ollama.com) & [**Gemma 4**](https://ai.google.dev/gemma) — fast local text cleanup & Voice Edit over OpenAI-compatible HTTP.
- [**gtk4-layer-shell**](https://github.com/wmww/gtk4-layer-shell), [**GTK4**](https://gtk.org), & [**Cairo**](https://cairographics.org) — native Wayland `wlr-layer-shell` overlay rendering.
- [**Hyprland**](https://hyprland.org) — compositor-level hotkeys and submaps.

## Dependencies

Runtime & build packages: `gcc` (or `clang`), `make`, `pkg-config`, `gtk4`, `gtk4-layer-shell`, `cairo`, `glib-2.0`, `json-glib`, and `libcurl` (only required when `LLM_BACKEND=openai`). Optional runtime tools: `voxtype`, `wtype`, `wl-clipboard`, `ollama`, `waybar`, `swaync`, `matugen`.

- **Arch / CachyOS:**
  ```bash
  paru -S --needed base-devel pkgconf gtk4 gtk4-layer-shell json-glib curl voxtype-bin wtype wl-clipboard
  ```
- **Fedora:**
  ```bash
  sudo dnf install gcc make pkgconf-pkg-config gtk4-devel gtk4-layer-shell-devel json-glib-devel libcurl-devel wtype wl-clipboard
  ```
- **Debian / Ubuntu:**
  ```bash
  sudo apt install build-essential pkg-config libgtk-4-dev libgtk4-layer-shell-dev libjson-glib-dev libcurl4-openssl-dev wtype wl-clipboard
  ```

## Quick Start

1. **Clone, build, and install:**

   ```bash
   git clone https://github.com/polatefekaya/rosie.git
   cd rosie
   ./install.sh --deps   # auto-detects Arch/Fedora/Debian/openSUSE deps, builds & enables service
   ```

   On Arch / CachyOS, an AUR-ready [`packaging/arch/PKGBUILD`](packaging/arch/PKGBUILD) is also included (`makepkg -si`).

2. **Initialize config & verify your setup:**

   ```bash
   rosie init       # creates starter ~/.config/rosie/config.toml if missing
   rosie doctor     # checks ASR daemon, LLM latency, compositor, wtype/wl-copy
   rosie preview    # cycles live demo states on screen (no mic needed)
   ```

3. **Configure Voxtype & Ollama:**

   Adapt [`examples/voxtype-config.toml`](examples/voxtype-config.toml) into `~/.config/voxtype/config.toml` (setting `command = "/home/YOUR_USER/.local/bin/rosie postprocess"`). If using Ollama:

   ```bash
   ollama pull gemma4:e2b
   ```

4. **Add Compositor Keybindings & Optional Integrations:**

   - **Hyprland 0.57+ Lua:** Drop [`examples/hyprland-lua.lua`](examples/hyprland-lua.lua) into `~/.config/hypr/hyprland.lua` and run `hyprctl reload`:
     - **Hold-to-talk:** `Right Ctrl + Right Shift` (works regardless of press/release order or layout)
     - **Tap-to-toggle:** `Right Ctrl + Right Alt` (supports both US `Alt_R` and international `AltGr`) — tap again to stop & paste without sending
     - **Speak & Send:** Press `Enter` while recording in toggle mode to stop, paste, and press `Enter` automatically to send the message
     - **Pause / Resume:** Double-tap `Right Ctrl` while recording (tap `Right Ctrl + Right Alt` to paste, or `Enter` to paste & send)
     - **Switch Language (Primary ↔ Secondary):** `Right Ctrl + Right Alt + Right Shift` (works even while HUD is sleeping)
     - **Voice Edit (Transform Selection):** Highlight text → `Ctrl + Alt + E` → speak instruction → `Ctrl + Alt + E` *(warm gold-rose glow)*
     - **Interactive History Picker:** `Ctrl + Alt + H` (native frosted-glass search & paste overlay)
     - **Re-paste last dictation:** `Ctrl + Alt + V`
     - **Cancel:** `ESC`
   - **Waybar:** [`examples/waybar-module.jsonc`](examples/waybar-module.jsonc) & [`examples/waybar-style.css`](examples/waybar-style.css)
   - **SwayNC warning routing:** [`examples/swaync-snippet.json`](examples/swaync-snippet.json)

## CLI Subcommands

Everything lives in one binary:

| Command | Purpose |
| :--- | :--- |
| `rosie daemon` *(default)* | Run the Wayland overlay HUD daemon |
| `rosie preview [--position ...] [--palette ...]` | Cycle demo states (`recording → transcribing → delivered → paused → warning`) on screen |
| `rosie postprocess` | Read raw transcript on `stdin`, run Voice Edit, snippets, or faithful LLM cleanup, print to `stdout` |
| `rosie edit [toggle\|start\|cancel]` | Transform highlighted Wayland text by speaking an instruction |
| `rosie pause {rctrl-tap\|pause-toggle\|toggle\|cancel}` | Control recording toggle, double-tap pause/resume, or cancel |
| `rosie notice [summary] [body]` | Push a notice to the HUD (reads `SWAYNC_*` env vars automatically) |
| `rosie lang [toggle\|primary\|secondary\|get]` | Switch active spoken language (primary ↔ secondary) and trigger the HUD flip animation |
| `rosie paste-last` | Re-paste the most recent delivered dictation cleanly (clipboard-preserving) |
| `rosie wake [status\|toggle\|on\|off\|setup]` | Inspect, mute/unmute, or install *"Hey Rosie"* openWakeWord ONNX assets |
| `rosie history [pick\|paste <N>\|--json\|clear]` | Browse, fuzzy-pick & paste, export JSON, or clear configurable RAM + optional disk history |
| `rosie doctor` | Verify compiled backends, compositor detection, ASR health, LLM response time, and Wayland tools |
| `rosie init` | Generate a starter `~/.config/rosie/config.toml` |

## Compile-Time Configuration (`build.conf`)

Team members or packagers can swap components at build time without touching any C source files. Edit [`build.conf`](build.conf) or pass overrides directly to `make`:

```bash
# Example: drop Ollama/OpenAI & libcurl completely, using raw transcription + generic stdin ASR
make clean && make ASR_BACKEND=stdin LLM_BACKEND=none

# Example: build with AddressSanitizer + UndefinedBehaviorSanitizer for development
make clean && make BUILD_PROFILE=debug

# Inspect active build configuration & linked pkg-config libraries
make info
```

Available options in [`build.conf`](build.conf):

| Option | Values | Default |
| :--- | :--- | :--- |
| `ASR_BACKEND` | `builtin`, `voxtype`, `stdin` | `builtin` |
| `LLM_BACKEND` | `openai`, `none` *(drops `libcurl`)* | `openai` |
| `AUDIO_BACKEND` | `pipewire`, `pulse`, `none` | `pipewire` |
| `PREVIEW_BACKEND` | `whispercpp`, `none` *(drops `libwhisper` when `ASR_BACKEND != builtin`)* | `whispercpp` |
| `WAKE_BACKEND` | `openwakeword`, `none` *(drops `libonnxruntime`)* | `none` *(auto-enabled by `install.sh` when `onnxruntime` is installed)* |
| `ENABLE_HYPRLAND` / `ENABLE_SWAY` / `ENABLE_NIRI` | `1`, `0` | `1` |
| `DEFAULT_POSITION` | Any of the 7 positions | `bottom-center` |
| `DEFAULT_PALETTE` | `gemini`, `matugen`, `aurora`, `sunset`, `custom` | `gemini` |
| `DEFAULT_LLM_URL` / `DEFAULT_LLM_MODEL` | Endpoint URL / model string | Ollama `gemma4:e2b` |
| `DEFAULT_PREVIEW_MODEL` | `tiny`, `base`, `small`, or `.bin` path | `small` |
| `BUILD_PROFILE` | `release` (`-O2 -flto`), `debug` (ASan + UBSan) | `release` |

## Runtime Configuration (`~/.config/rosie/config.toml`)

See [`examples/rosie-config.toml`](examples/rosie-config.toml) for all options (`[hud]` layout/palette/margins/timers and `[llm]` endpoint/model/`disable_thinking`/`app_aware`/`vocabulary`). Environment overrides are also supported: `ROSIE_CONFIG`, `ROSIE_POSITION`, `ROSIE_PALETTE`, `ROSIE_COLORS_CONF`, `ROSIE_OLLAMA_URL`, `ROSIE_OLLAMA_MODEL`, `ROSIE_DOUBLE_TAP_MS`.

## License

MIT — see [LICENSE](LICENSE).
