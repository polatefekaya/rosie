# Rosie Semantic UI Bridge (Universal Manifest V3 Extension)

ONE lightweight, local-only (`ws://127.0.0.1:7879`) browser extension that gives Rosie deterministic DOM observation, exact editable-focus verification, React/Vue/SPA-safe typing, and active-tab navigation across **every** modern browser — zero per-browser C adapters, zero external telemetry, zero cloud calls.

## Load in 10 Seconds

- **Firefox / Zen:** open `about:debugging#/runtime/this-firefox` → **Load Temporary Add-on** → pick `extensions/rosie-browser-bridge/manifest.json`.
- **Chrome / Brave / Edge / Chromium / Helium:** open `chrome://extensions` → enable **Developer mode** → **Load unpacked** → pick `extensions/rosie-browser-bridge/`.

## 6-Verb Local Protocol (`ws://127.0.0.1:7879`)

Any other app (Electron, IDE, custom tool) can connect to the exact same localhost WebSocket and speak the same 6 JSON verbs:

| Verb | Request | Response |
|---|---|---|
| `observe` | `{"id":1,"op":"observe"}` | `{"id":1,"ok":true,"url":"...","title":"...","active_editable":true,"elements":[...]}` |
| `click` | `{"id":2,"op":"click","elem":4,"label":"Search"}` | `{"id":2,"ok":true,"active_editable":true}` |
| `type` | `{"id":3,"op":"type","elem":4,"text":"lofi beats","submit":true}` | `{"id":3,"ok":true,"value":"lofi beats"}` |
| `scroll` | `{"id":4,"op":"scroll","dy":4}` | `{"id":4,"ok":true}` |
| `navigate` | `{"id":5,"op":"navigate","url":"https://..."}` | `{"id":5,"ok":true,"url":"https://..."}` |
| `read` | `{"id":6,"op":"read"}` | `{"id":6,"ok":true,"text":"..."}` |

When no bridge client is connected, Rosie seamlessly falls back to AT-SPI2 → PP-OCRv4 → Vision.
