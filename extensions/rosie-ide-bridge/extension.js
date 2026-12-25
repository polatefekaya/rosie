'use strict';

/* Rosie Universal IDE Bridge (VS Code / Cursor / Windsurf / VSCodium / Antigravity IDE)
 *
 * Speaks the exact same 9-verb Universal Semantic UI Protocol v2 over `ws://127.0.0.1:7879/bridge`
 * using Node's built-in `WebSocket` (Node 20+ / Electron 28+ — zero npm dependencies!):
 *   - `observe`: exposes active file, cursor line/col, open editor tabs, live LSP diagnostics,
 *                and integrated terminals as semantic RosieSceneGraph elements.
 *   - `read`   : returns active file excerpt + all live compiler/linter diagnostics.
 *   - `navigate`: opens `file:///path/to/file.c:42` directly at the exact line.
 *   - `click`  : jumps directly to a diagnostic line, switches tab, or focuses terminal.
 *   - `type`   : inserts text at active cursor or sends command to active integrated terminal.
 */

const vscode = require('vscode');
const path = require('path');

let ws = null;
let reconnectTimer = null;
let disposed = false;
const elemRegistry = new Map();

function buildObservePayload(reqId) {
    elemRegistry.clear();
    const elements = [];
    let nextId = 1;

    const ed = vscode.window.activeTextEditor;
    const activeUrl = ed
        ? `ide://${ed.document.uri.fsPath}:${ed.selection.active.line + 1}`
        : 'ide://workspace';
    const title = ed
        ? `${path.basename(ed.document.uri.fsPath)}:${ed.selection.active.line + 1} — IDE`
        : 'IDE Workspace';

    if (ed) {
        const id = nextId++;
        elemRegistry.set(id, { kind: 'editor', uri: ed.document.uri });
        elements.push({
            id,
            role: 'input',
            label: `Active Editor: ${path.basename(ed.document.uri.fsPath)}`,
            value: `line ${ed.selection.active.line + 1}`,
            x: 100, y: 120, w: 600, h: 36,
            focused: true,
            editable: true
        });
    }

    // Expose live LSP diagnostics (errors & warnings) as clickable semantic elements
    const allDiags = vscode.languages.getDiagnostics();
    let diagCount = 0;
    for (const [uri, list] of allDiags) {
        for (const d of list) {
            if (diagCount >= 16) break;
            if (d.severity > vscode.DiagnosticSeverity.Warning) continue;
            const sev = d.severity === vscode.DiagnosticSeverity.Error ? 'ERROR' : 'WARN';
            const line = d.range.start.line + 1;
            const label = `${sev} ${path.basename(uri.fsPath)}:${line}: ${d.message}`.slice(0, 120);
            const id = nextId++;
            elemRegistry.set(id, { kind: 'diagnostic', uri, line });
            elements.push({
                id,
                role: 'list',
                label,
                value: uri.fsPath,
                x: 100, y: 180 + diagCount * 24, w: 640, h: 22,
                focused: false,
                editable: false
            });
            diagCount++;
        }
    }

    // Expose integrated terminals
    for (let i = 0; i < vscode.window.terminals.length && i < 6; i++) {
        const term = vscode.window.terminals[i];
        const id = nextId++;
        elemRegistry.set(id, { kind: 'terminal', term });
        elements.push({
            id,
            role: 'button',
            label: `Terminal: ${term.name}`.slice(0, 80),
            value: '',
            x: 100, y: 580 + i * 24, w: 300, h: 22,
            focused: false,
            editable: false
        });
    }

    return {
        id: reqId,
        ok: true,
        url: activeUrl,
        title,
        width: 1280,
        height: 720,
        active_editable: !!ed,
        elements
    };
}

function buildReadText() {
    const lines = [];
    const ed = vscode.window.activeTextEditor;
    if (ed) {
        const ln = ed.selection.active.line;
        lines.push(`FILE: ${ed.document.uri.fsPath} (line ${ln + 1})`);
        const start = Math.max(0, ln - 10);
        const end = Math.min(ed.document.lineCount - 1, ln + 20);
        for (let i = start; i <= end; i++) {
            lines.push(`${i + 1}: ${ed.document.lineAt(i).text}`);
        }
    }
    const allDiags = vscode.languages.getDiagnostics();
    let dcount = 0;
    for (const [uri, list] of allDiags) {
        for (const d of list) {
            if (dcount >= 16) break;
            if (d.severity > vscode.DiagnosticSeverity.Warning) continue;
            const sev = d.severity === vscode.DiagnosticSeverity.Error ? 'ERROR' : 'WARN';
            lines.push(`DIAG ${sev} ${uri.fsPath}:${d.range.start.line + 1}: ${d.message}`);
            dcount++;
        }
    }
    return lines.join('\n').slice(0, 4000);
}

async function handleRequest(msg) {
    const id = msg.id || 0;
    const op = msg.op || '';
    try {
        if (op === 'observe') {
            return buildObservePayload(id);
        }
        if (op === 'read') {
            return { id, ok: true, text: buildReadText() };
        }
        if (op === 'navigate' && msg.url) {
            let target = String(msg.url).replace(/^ide:\/\//, '').replace(/^file:\/\//, '');
            let line = 1;
            const m = target.match(/^(.*):(\d+)$/);
            if (m) {
                target = m[1];
                line = Math.max(1, parseInt(m[2], 10));
            }
            const doc = await vscode.workspace.openTextDocument(vscode.Uri.file(target));
            const editor = await vscode.window.showTextDocument(doc);
            const pos = new vscode.Position(line - 1, 0);
            editor.selection = new vscode.Selection(pos, pos);
            editor.revealRange(new vscode.Range(pos, pos));
            return { id, ok: true };
        }
        if (op === 'click') {
            const entry = elemRegistry.get(msg.elem);
            if (!entry) return { id, ok: false };
            if (entry.kind === 'diagnostic') {
                const doc = await vscode.workspace.openTextDocument(entry.uri);
                const editor = await vscode.window.showTextDocument(doc);
                const pos = new vscode.Position(Math.max(0, entry.line - 1), 0);
                editor.selection = new vscode.Selection(pos, pos);
                editor.revealRange(new vscode.Range(pos, pos));
                return { id, ok: true };
            }
            if (entry.kind === 'terminal') {
                entry.term.show(false);
                return { id, ok: true };
            }
            return { id, ok: true };
        }
        if (op === 'type' && typeof msg.text === 'string') {
            const entry = elemRegistry.get(msg.elem);
            if (entry && entry.kind === 'terminal') {
                entry.term.show(true);
                entry.term.sendText(msg.text, !!msg.submit);
                return { id, ok: true };
            }
            const ed = vscode.window.activeTextEditor;
            if (!ed) return { id, ok: false };
            await ed.edit((eb) => eb.insert(ed.selection.active, msg.text + (msg.submit ? '\n' : '')));
            return { id, ok: true };
        }
        if (op === 'back') {
            await vscode.commands.executeCommand('workbench.action.navigateBack');
            return { id, ok: true };
        }
        return { id, ok: false };
    } catch (err) {
        return { id, ok: false, error: String(err && err.message ? err.message : err) };
    }
}

function connectBridge() {
    if (disposed || typeof WebSocket === 'undefined') return;
    const cfg = vscode.workspace.getConfiguration('rosieBridge');
    const url = cfg.get('url', 'ws://127.0.0.1:7879/bridge');
    try {
        ws = new WebSocket(url);
    } catch (_) {
        scheduleReconnect();
        return;
    }
    ws.onmessage = async (ev) => {
        try {
            const req = JSON.parse(String(ev.data));
            const reply = await handleRequest(req);
            if (ws && ws.readyState === WebSocket.OPEN) {
                ws.send(JSON.stringify(reply));
            }
        } catch (_) { /* ignore malformed */ }
    };
    ws.onclose = () => { ws = null; scheduleReconnect(); };
    ws.onerror = () => { try { if (ws) ws.close(); } catch (_) {} };
}

function scheduleReconnect() {
    if (disposed || reconnectTimer) return;
    reconnectTimer = setTimeout(() => {
        reconnectTimer = null;
        connectBridge();
    }, 3000);
}

function activate() {
    disposed = false;
    connectBridge();
}

function deactivate() {
    disposed = true;
    if (reconnectTimer) { clearTimeout(reconnectTimer); reconnectTimer = null; }
    if (ws) { try { ws.close(); } catch (_) {} ws = null; }
}

module.exports = { activate, deactivate };
