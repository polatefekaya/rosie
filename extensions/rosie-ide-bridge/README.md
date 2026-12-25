# Rosie Universal IDE Bridge

One zero-dependency extension compatible with **VS Code, Cursor, Windsurf, VSCodium, and Antigravity IDE** across **Linux, Windows, and macOS**.

Connects automatically to Rosie's local Universal Semantic UI Bridge (`ws://127.0.0.1:7879/bridge`) and exposes:
- Active file, cursor line/column, and live editor excerpt
- Live LSP compiler/linter diagnostics (`file:line:error`)
- Integrated terminals (background `sendText` without focus theft)
- Deterministic file navigation (`ide:///path/to/file.c:42`)

## Install Locally
Symlink or copy this folder into your editor's extensions directory:
- VS Code / Cursor / Windsurf: `~/.vscode/extensions/rosie-ide-bridge` (or `%USERPROFILE%\.vscode\extensions\rosie-ide-bridge` on Windows)
