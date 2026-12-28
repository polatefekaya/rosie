# Rosie Semantic UI Bridge (Universal Manifest V3 Extension)

ONE lightweight, local-only, token-authenticated browser extension that gives Rosie deterministic DOM observation, exact editable-focus verification, React/Vue/SPA-safe typing, silent background workflow tabs, and active-tab navigation across **every** modern browser — zero external telemetry, zero cloud calls.

## Security Model

- **Native Messaging Preferred (`connectNative("rosie_bridge")`)**: Authenticated by the browser against pinned extension IDs in the native host manifest. The native host authenticates to the local bridge server using the per-user 256-bit CSPRNG token stored with mode `0600` (POSIX) / user-only DACL (Win32) at:
  - Linux: `~/.local/share/rosie/bridge.token` (or `$XDG_DATA_HOME/rosie/bridge.token`)
  - Windows: `%LOCALAPPDATA%\rosie\bridge.token`
- **Authenticated WebSocket Fallback (`ws://127.0.0.1:7879/bridge`)**: Never connects unauthenticated. Requires a valid pairing token in `chrome.storage.local` (provisioned automatically by the native host, or pasted manually via the extension popup). The bridge server rejects missing `Origin` without a valid handshake token, rejects web origins, verifies tokens in constant time, and strictly prefers native-messaging clients over WS fallback.
- **Origin Pinning**: Set `ROSIE_BRIDGE_ALLOWED_ORIGINS="moz-extension://<uuid>,chrome-extension://<id>"` to pin exact browser extension origins. To stabilize your unpacked Chromium extension ID, add a `"key"` field to `manifest.json` from a packed `.crx`.
- **Credential & Secret Redaction**: `input[type="password"]`, elements with sensitive `autocomplete` (`current-password`, `new-password`, `cc-number`, `cc-csc`, `cc-exp`, `one-time-code`, `webauthn`), and credential/payment fields are strictly excluded from `isEditableEl()`, `observe`, and `anchor_extract` — their `.value` is never read or transmitted, and the C bridge applies defense-in-depth scrubbing before storing into `RosieSceneGraph`.

## Load in 10 Seconds

- **Firefox / Zen:** open `about:debugging#/runtime/this-firefox` → **Load Temporary Add-on** → pick `extensions/rosie-browser-bridge/manifest.json`.
- **Chrome / Brave / Edge / Chromium / Helium:** open `chrome://extensions` → enable **Developer mode** → **Load unpacked** → pick `extensions/rosie-browser-bridge/`.

## Native Messaging Host Setup (Templates in `native-manifests/`)

Replace the `"path"` and `<PINNED_EXTENSION_ID>` placeholders in the template matching your browser/OS:

- **Firefox (Linux):** copy `native-manifests/rosie_bridge.firefox.json` to `~/.mozilla/native-messaging-hosts/rosie_bridge.json`.
- **Chromium-family (Linux):** copy `native-manifests/rosie_bridge.chromium.json` to:
  - Chrome: `~/.config/google-chrome/NativeMessagingHosts/rosie_bridge.json`
  - Chromium: `~/.config/chromium/NativeMessagingHosts/rosie_bridge.json`
  - Brave: `~/.config/BraveSoftware/Brave-Browser/NativeMessagingHosts/rosie_bridge.json`
  - Edge: `~/.config/microsoft-edge/NativeMessagingHosts/rosie_bridge.json`
- **Windows (Chrome / Chromium / Brave / Edge / Firefox):** copy `native-manifests/rosie_bridge.win32.json` (and `rosie_bridge.firefox.json` with a Windows `"path"` for Firefox) to your install directory, update `native-manifests/register_win32.reg.template`, and import it under `HKEY_CURRENT_USER` (no administrator privileges required).

## WebSocket Fallback Pairing (Without Native Host)

If you load the extension unpacked before installing a native messaging manifest:
1. Click the **Rosie Semantic UI Bridge** toolbar icon to open the pairing popup.
2. Paste the 64-character hex token from `~/.local/share/rosie/bridge.token` (or `%LOCALAPPDATA%\rosie\bridge.token`).
3. Click **Save & Pair**.

## Local Protocol Verbs

| Verb | Request | Response |
|---|---|---|
| `observe` | `{"id":1,"op":"observe"}` | `{"id":1,"ok":true,"url":"...","title":"...","active_editable":true,"elements":[...]}` |
| `click` | `{"id":2,"op":"click","elem":4,"label":"Search"}` | `{"id":2,"ok":true,"active_editable":true}` |
| `type` | `{"id":3,"op":"type","elem":4,"text":"lofi beats","submit":true}` | `{"id":3,"ok":true,"value":"lofi beats"}` |
| `scroll` | `{"id":4,"op":"scroll","dy":4}` | `{"id":4,"ok":true}` |
| `navigate` | `{"id":5,"op":"navigate","url":"https://..."}` | `{"id":5,"ok":true,"url":"https://..."}` |
| `read` | `{"id":6,"op":"read"}` | `{"id":6,"ok":true,"text":"..."}` |
| `back` | `{"id":7,"op":"back"}` | `{"id":7,"ok":true}` |
| `wait` | `{"id":8,"op":"wait","text":"Order Confirmed","timeout_ms":4000}` | `{"id":8,"ok":true,"matched":"Order Confirmed"}` |
| `fill_form` | `{"id":9,"op":"fill_form","fields":[{"elem":1,"text":"Ada"}],"submit_elem":2}` | `{"id":9,"ok":true,"filled":1,"submitted":true}` |

When no bridge client is connected, Rosie seamlessly falls back to AT-SPI2 → PP-OCRv4 → Vision.
