/* Rosie Universal Semantic UI Bridge v2 — MV3 Background Client (Firefox + Chromium).
 *
 * Dual-transport localhost bridge to Rosie's 9-verb Universal Semantic UI Protocol v2
 * (`observe`, `click`, `type`, `scroll`, `navigate`, `read`, `back`, `wait`, `fill_form`):
 *   1) Preferred: Native Messaging (`connectNative("rosie_bridge")`) — completely immune to
 *      Firefox 162+ HTTPS-First / Mixed-Content / Local-Network-Access restrictions!
 *   2) Automatic fallback: direct localhost WebSocket (`ws://127.0.0.1:7879/bridge`) when
 *      running without the native messaging host manifest installed.
 */
const NATIVE_HOST = "rosie_bridge";
const BRIDGE_URL = "ws://127.0.0.1:7879/bridge";
const ALARM_NAME = "rosie-bridge-keepalive";
const api = typeof browser !== "undefined" ? browser : chrome;

let nativePort = null;
let ws = null;
let reconnectTimer = null;

function sendJson(obj) {
  if (nativePort) {
    try {
      nativePort.postMessage(obj);
      return;
    } catch (_) {
      nativePort = null;
    }
  }
  if (ws && ws.readyState === WebSocket.OPEN) {
    ws.send(JSON.stringify(obj));
  }
}

async function getActiveTab() {
  const tabs = await api.tabs.query({ active: true, lastFocusedWindow: true });
  if (tabs && tabs.length > 0) return tabs[0];
  const fallback = await api.tabs.query({ active: true });
  return fallback && fallback.length > 0 ? fallback[0] : null;
}

async function sendToTab(tabId, msg) {
  try {
    return await api.tabs.sendMessage(tabId, msg);
  } catch (_) {
    /* Content script might not be injected yet (e.g. tab open before extension loaded) */
    try {
      await api.scripting.executeScript({ target: { tabId }, files: ["content.js"] });
      return await api.tabs.sendMessage(tabId, msg);
    } catch (err) {
      return { ok: false, error: String(err || "inject failed") };
    }
  }
}

async function handleRpc(req) {
  const id = req && typeof req.id === "number" ? req.id : 0;
  const op = req && typeof req.op === "string" ? req.op : "";
  if (!id || !op) return;

  try {
    const tab = await getActiveTab();
    if (!tab || typeof tab.id !== "number") {
      sendJson({ id, ok: false, error: "no active tab" });
      return;
    }

    if (op === "navigate") {
      const url = typeof req.url === "string" ? req.url : "";
      if (!url.startsWith("http://") && !url.startsWith("https://")) {
        sendJson({ id, ok: false, error: "invalid url" });
        return;
      }
      await api.tabs.update(tab.id, { url });
      sendJson({ id, ok: true, url });
      return;
    }

    if (op === "back") {
      if (api.tabs && typeof api.tabs.goBack === "function") {
        try {
          await api.tabs.goBack(tab.id);
          sendJson({ id, ok: true, url: tab.url || "" });
          return;
        } catch (_) {
          /* Fall through to content script history.back() for SPA / unsupported tab states */
        }
      }
    }

    const res = await sendToTab(tab.id, req);
    if (res && typeof res === "object") {
      res.id = id;
      if (!res.url && tab.url) res.url = tab.url;
      if (!res.title && tab.title) res.title = tab.title;
      sendJson(res);
    } else {
      sendJson({ id, ok: false, error: "empty tab response" });
    }
  } catch (err) {
    sendJson({ id, ok: false, error: String(err || "rpc error") });
  }
}

function scheduleReconnect(delayMs) {
  if (reconnectTimer) return;
  reconnectTimer = setTimeout(() => {
    reconnectTimer = null;
    connect();
  }, delayMs);
}

function connectWebSocket() {
  if (ws && (ws.readyState === WebSocket.OPEN || ws.readyState === WebSocket.CONNECTING)) {
    return;
  }
  try {
    const sock = new WebSocket(BRIDGE_URL);
    ws = sock;

    sock.addEventListener("open", () => {
      sendJson({ event: "hello", client: "rosie-mv3-bridge" });
    });

    sock.addEventListener("message", (ev) => {
      try {
        const msg = JSON.parse(String(ev.data || "{}"));
        handleRpc(msg);
      } catch (_) {
        /* ignore malformed frame */
      }
    });

    sock.addEventListener("close", () => {
      if (ws === sock) ws = null;
      scheduleReconnect(2000);
    });

    sock.addEventListener("error", () => {
      try { sock.close(); } catch (_) {}
    });
  } catch (_) {
    scheduleReconnect(3000);
  }
}

function connect() {
  if (nativePort) return;
  if (ws && (ws.readyState === WebSocket.OPEN || ws.readyState === WebSocket.CONNECTING)) {
    return;
  }

  /* 1) Preferred: Native Messaging (bypasses Firefox 162+ HTTPS-First / Mixed-Content ws:// upgrade!) */
  if (api.runtime && typeof api.runtime.connectNative === "function") {
    try {
      const port = api.runtime.connectNative(NATIVE_HOST);
      nativePort = port;
      port.onMessage.addListener((msg) => {
        if (msg && typeof msg === "object") handleRpc(msg);
      });
      port.onDisconnect.addListener(() => {
        if (nativePort === port) nativePort = null;
        /* If native host failed to launch (not installed), fall back to direct WebSocket */
        connectWebSocket();
      });
      return;
    } catch (_) {
      nativePort = null;
    }
  }

  /* 2) Fallback: Direct localhost WebSocket */
  connectWebSocket();
}

/* Keep MV3 worker awake and auto-reconnect cleanly when Rosie daemon starts/restarts */
if (api.alarms) {
  api.alarms.create(ALARM_NAME, { periodInMinutes: 0.4 });
  api.alarms.onAlarm.addListener((alarm) => {
    if (alarm && alarm.name === ALARM_NAME) connect();
  });
}

api.runtime.onInstalled.addListener(() => connect());
api.runtime.onStartup.addListener(() => connect());
connect();
