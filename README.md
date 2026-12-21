# voxglow

A lightweight, ambient-glow floating HUD and Hyprland companion for [**Voxtype**](https://voxtype.io).

`voxglow` does not replace Voxtype — it sits alongside it. Voxtype handles all speech capture, local Whisper transcription, and Wayland text injection; `voxglow` brings together the floating overlay UI, live audio waveform and volume meter, fast local LLM cleanup via Ollama, and Hyprland + Waybar + SwayNC glue so local voice dictation feels effortless on Linux.

## What it looks like & does

- **Ambient glow behind a borderless floating bar:** Inspired by Google's AI-era Material 3 / Gemini overlay aesthetic, `voxglow` paints soft, drifting light clouds *behind* a borderless tonal pill on Wayland's `overlay` layer (above fullscreen apps, never stealing keyboard focus).
- **Dynamic Material 3 colors:** Reads your live Matugen tokens from `~/.config/hypr/colors.conf` and hot-reloads when your wallpaper changes (with a clean dark fallback if you don't use Matugen).
- **Real-time waveform & volume level:** Connects straight to Voxtype's `audio.sock` Unix socket and renders 26 spring-animated bars alongside a smooth volume meter at 60 FPS — no extra PipeWire stream.
- **Clear state transitions:**
  - **Recording:** Voice-reactive red dot, elapsed timer on the left, live waveform, volume meter, and a quiet `F12` cancel hint.
  - **Transcribing:** Flowing multi-hue ambient glow, Material 3 Expressive morphing shape loader, and a sinusoidal progress wave.
  - **Delivered:** Smoothly shows your cleaned text right in the bottom card with a wavy auto-hide track.
  - **Warnings & limits:** Routes Voxtype warnings (like approaching the recording limit or no speech detected) directly into the bottom pill instead of cluttering your notification corner.
- **Fast local LLM post-processing (`scripts/voxtype-postprocess`):** Talks directly to Ollama's local `/v1/chat/completions` endpoint with `reasoning_effort: "none"` so models like `qwen3.5:4b` clean filler words and mid-sentence self-corrections in ~0.2s on GPU without `<think>` chatter.

## Built on top of

Huge credit to the open-source tools that make this possible:

- [**Voxtype**](https://voxtype.io) by Peter Jackson (MIT) — the core push-to-talk ASR & Wayland injection daemon.
- [**Ollama**](https://ollama.com) & [**Qwen 3.5**](https://qwenlm.github.io) — fast, fully local text cleanup.
- [**Hyprland**](https://hyprland.org) & [**gtk4-layer-shell**](https://github.com/wmww/gtk4-layer-shell) — native Wayland overlay rendering and compositor-level hotkeys.

## Requirements

- Linux with Wayland (tested on CachyOS / Arch + Hyprland 0.57+)
- `voxtype` (1.3+ recommended, with GPU backend enabled)
- `python3`, `python-gobject`, `python-cairo`, `gtk4`, `gtk4-layer-shell`
- `wtype`, `wl-clipboard`, `curl`, `jq`
- Optional: `ollama` (for local LLM post-processing), `waybar`, `swaync`, `matugen`

On Arch / CachyOS:

```bash
paru -S --needed voxtype-bin wtype wl-clipboard gtk4 gtk4-layer-shell python-gobject python-cairo jq curl
```

## Quick Start

1. **Clone and install:**

   ```bash
   git clone https://github.com/polatefekaya/voxglow.git
   cd voxglow
   ./install.sh
   ```

   This symlinks `voxglow`, `voxtype-postprocess`, and `voxtype-notice-bridge` into `~/.local/bin`, installs the `voxglow.service` user unit, and starts it.

2. **Configure Voxtype:**

   Copy or adapt [`examples/voxtype-config.toml`](examples/voxtype-config.toml) into `~/.config/voxtype/config.toml` (replace `YOUR_USER` with your username). If you use Ollama:

   ```bash
   ollama pull qwen3.5:4b
   ```

   You can override the model or endpoint anytime with `VOXGLOW_OLLAMA_MODEL` and `VOXGLOW_OLLAMA_URL`.

3. **Add Hyprland keybindings & blur rule:**

   Drop [`examples/hyprland-lua.lua`](examples/hyprland-lua.lua) into your `~/.config/hypr/hyprland.lua` and run `hyprctl reload`.
   - **Hold-to-talk:** `Right Ctrl + Right Shift` (works regardless of press/release order, layout, or submap)
   - **Tap-to-toggle:** `Right Ctrl + Right Alt` (supports both US `Alt_R` and Turkish/international `AltGr`)
   - **Pause / Resume:** Rapidly double-tap `Right Ctrl` while recording to pause (buffers what you said so far without burning the recording timer), and double-tap `Right Ctrl` again to resume. Tap `Right Ctrl + Right Alt` while paused to finish and paste right away.
   - **Re-paste last dictation:** `Ctrl + Alt + V`
   - **Cancel:** `F12`

4. **Optional — Waybar & SwayNC:**
   - Waybar module and styling: [`examples/waybar-module.jsonc`](examples/waybar-module.jsonc) and [`examples/waybar-style.css`](examples/waybar-style.css)
   - Route Voxtype notifications into the bottom HUD instead of top-right popups: [`examples/swaync-snippet.json`](examples/swaync-snippet.json)

## Configuration (`~/.config/voxglow/config.toml`)

Copy [`examples/voxglow-config.toml`](examples/voxglow-config.toml) to `~/.config/voxglow/config.toml` to customize placement and colors (changes hot-reload automatically):

- **9 anchorable screen positions** (with edge-aware glow direction so nothing ever clips):
  - Bottom edge: `bottom-center` *(default)*, `bottom-left`, `bottom-right`
  - Top edge: `top-center`, `top-left`, `top-right`
  - Side edges & center: `center-left`, `center-right`, `center`
- **5 glow palettes:**
  - `gemini` *(default)* — 4-color Google AI spectrum (electric blue, luminous violet, warm coral-rose, solar gold)
  - `matugen` — full 4-tone wallpaper-derived Material 3 palette from `~/.config/hypr/colors.conf`
  - `aurora` — emerald, arctic cyan, deep indigo, ultraviolet
  - `sunset` — coral, tangerine gold, rose magenta, twilight plum
  - `custom` — provide any 3–4 hex colors via `custom_colors = [...]`

You can also override position or palette directly via CLI (`voxglow --position bottom-right --palette aurora`) or environment variables.

## Environment Variables

| Variable | Default | Purpose |
| :--- | :--- | :--- |
| `VOXGLOW_CONFIG` | `~/.config/voxglow/config.toml` | Path to `voxglow` config file |
| `VOXGLOW_POSITION` | `bottom-center` | Override HUD screen anchor (any of the 9 positions) |
| `VOXGLOW_PALETTE` | `gemini` | Override glow palette (`gemini`, `matugen`, `aurora`, `sunset`, `custom`) |
| `VOXGLOW_COLORS_CONF` | `~/.config/hypr/colors.conf` | Path to Matugen Material 3 color definitions |
| `VOXGLOW_OLLAMA_URL` | `http://127.0.0.1:11434/v1/chat/completions` | Local OpenAI-compatible chat endpoint |
| `VOXGLOW_OLLAMA_MODEL` | `qwen3.5:4b` | Model used by `voxtype-postprocess` |
| `VOXGLOW_DOUBLE_TAP_MS` | `420` | Double-tap window (ms) for Right Ctrl pause/resume |

## License

MIT — see [LICENSE](LICENSE).
