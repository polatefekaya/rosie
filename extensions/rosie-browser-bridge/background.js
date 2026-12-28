/* Rosie Universal Semantic UI Bridge v2 — MV3 Background Client (Firefox + Chromium).
 *
 * Dual-transport localhost bridge to Rosie's Universal Semantic UI Protocol:
 *   1) Preferred: Native Messaging (`connectNative("rosie_bridge")`) — authenticated by the
 *      browser itself (only the pinned extension ID listed in the native host manifest can
 *      launch the host). The native host also provisions the WS pairing token into
 *      `chrome.storage.local` (`event: "pair_token"`).
 *   2) Fallback: direct localhost WebSocket (`ws://127.0.0.1:7879/bridge?token=...`) — ONLY
 *      when a pairing token is stored in `chrome.storage.local` (provisioned by the native host
 *      or pasted in the popup). NEVER connects unauthenticated.
 *
 * MV3: connection objects are per-worker-lifetime only; all durable state (pairing token)
 * lives in `chrome.storage.local` and is re-read on every connection attempt.
 */
const NATIVE_HOST = "rosie_bridge";
const BRIDGE_URL = "ws://127.0.0.1:7879/bridge";
const ALARM_NAME = "rosie-bridge-keepalive";
const TOKEN_KEY = "rosieBridgeToken";
const TOKEN_RE = /^[A-Za-z0-9._~-]{16,64}$/;
const api = typeof browser !== "undefined" ? browser : chrome;

let nativePort = null;
let ws = null;
let reconnectTimer = null;
let bridgeHost = "";
let wsConnecting = false;

async function detectBridgeHost() {
  if (bridgeHost) return bridgeHost;
  try {
    if (api.runtime && typeof api.runtime.getBrowserInfo === "function") {
      const info = await api.runtime.getBrowserInfo();
      if (info && info.name) {
        bridgeHost = String(info.name).trim().toLowerCase();
        return bridgeHost;
      }
    }
  } catch (_) {}
  try {
    const ua = String((typeof navigator !== "undefined" && navigator.userAgent) || "").toLowerCase();
    if (ua.includes("firefox") || ua.includes("gecko/")) bridgeHost = "firefox";
    else if (ua.includes("edg/")) bridgeHost = "edge";
    else if (ua.includes("opr/") || ua.includes("opera")) bridgeHost = "opera";
    else if (ua.includes("vivaldi")) bridgeHost = "vivaldi";
    else if (ua.includes("brave")) bridgeHost = "brave";
    else if (ua.includes("chrome") || ua.includes("chromium")) bridgeHost = "chromium";
  } catch (_) {}
  return bridgeHost;
}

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

async function listWindowTabs(activeTab) {
  try {
    const q = (activeTab && typeof activeTab.windowId === "number")
      ? { windowId: activeTab.windowId }
      : { currentWindow: true };
    const raw = await api.tabs.query(q);
    if (!raw || !raw.length) return [];
    return raw.slice(0, 16).map((t, idx) => ({
      index: idx + 1,
      id: typeof t.id === "number" ? t.id : (idx + 1),
      active: Boolean(t.active),
      title: String(t.title || "").slice(0, 92),
      url: String(t.url || "").slice(0, 156),
    }));
  } catch (_) {
    return [];
  }
}

async function findMatchingTab(queryStr) {
  const raw = await api.tabs.query({});
  if (!raw || !raw.length) return null;
  const q = String(queryStr || "").trim();
  if (!q) return null;
  const num = Number(q);
  if (Number.isInteger(num) && num >= 1) {
    /* Match 1-based tab index in current window first, then exact tab.id */
    const curWin = await api.tabs.query({ currentWindow: true });
    if (curWin && num <= curWin.length) return curWin[num - 1];
    const byId = raw.find((t) => t.id === num);
    if (byId) return byId;
  }
  const ql = q.toLowerCase();
  const qSingleWord = !/\s/.test(ql);
  /* Prefer non-active matching tab when switching, then any matching tab */
  let best = null;
  let bestScore = -1;
  for (const t of raw) {
    const tl = String(t.title || "").toLowerCase();
    const ul = String(t.url || "").toLowerCase();
    let host = "";
    let hostFirst = "";
    try {
      const parsed = new URL(String(t.url || ""));
      host = parsed.hostname.toLowerCase().replace(/^www\./, "");
      hostFirst = host.split(".")[0] || "";
    } catch (_) {}

    /* Universal subdomain-app guard: when user asks for a single-word root brand/domain
     * (e.g. "google") do NOT jump to a distinct subdomain web app (e.g. "gemini.google.com",
     * "docs.google.com", "mail.google.com") whose primary subdomain differs from the query! */
    const isDistinctSubdomainApp =
      qSingleWord && hostFirst && hostFirst !== ql && host.includes("." + ql + ".");

    let sc = 0;
    if (tl === ql || ul === ql || (host && (host === ql || hostFirst === ql))) sc = 100;
    else if (isDistinctSubdomainApp) sc = 0;
    else if (tl.length >= 6 && ql.includes(tl)) sc = 85;
    else if (tl.includes(ql) || ul.includes(ql)) sc = 70;
    else {
      /* Universal bidirectional token overlap (zero hardcoded browser names; handles OS window
       * title suffixes and voice typos cleanly across every browser & OS). */
      const splitRe = /[\s./_\-\u2014\u2013|•:,]+/;
      const qToks = ql.split(splitRe).filter((w) => w.length >= 3);
      const tToks = tl.split(splitRe).filter((w) => w.length >= 3);
      let qHits = 0;
      for (const w of qToks) {
        if (tl.includes(w) || ul.includes(w)) qHits++;
      }
      let tHits = 0;
      for (const w of tToks) {
        if (ql.includes(w)) tHits++;
      }
      const qRatio = qToks.length > 0 ? qHits / qToks.length : 0;
      const tRatio = tToks.length > 0 ? tHits / tToks.length : 0;
      const bestRatio = Math.max(qRatio, tRatio);
      if (bestRatio >= 0.34 && (qHits > 0 || tHits > 0)) {
        sc = Math.round(60 * bestRatio);
      }
    }
    if (sc > 0 && !t.active) sc += 5;
    if (sc > bestScore) { bestScore = sc; best = t; }
  }
  return bestScore > 0 ? best : null;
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

async function waitForTabComplete(tabId, timeoutMs) {
  const limit = Math.max(500, Math.min(Number(timeoutMs) || 8000, 20000));
  try {
    const cur = await api.tabs.get(tabId);
    if (cur && cur.status === "complete") return cur;
  } catch (_) {
    return null;
  }
  return new Promise((resolve) => {
    let done = false;
    const finish = async () => {
      if (done) return;
      done = true;
      api.tabs.onUpdated.removeListener(onUpd);
      clearTimeout(timer);
      try { resolve(await api.tabs.get(tabId)); } catch (_) { resolve(null); }
    };
    const onUpd = (id, info) => {
      if (id === tabId && info && info.status === "complete") finish();
    };
    api.tabs.onUpdated.addListener(onUpd);
    const timer = setTimeout(finish, limit);
  });
}

async function openOrReuseBackgroundTab(url, reuse) {
  const cleanUrl = String(url || "").trim();
  if (!cleanUrl.startsWith("http://") && !cleanUrl.startsWith("https://")) {
    return { ok: false, error: "invalid url" };
  }
  let targetHost = "";
  let targetPath = "";
  try {
    const u = new URL(cleanUrl);
    targetHost = u.hostname.toLowerCase().replace(/^www\./, "");
    targetPath = u.pathname || "/";
  } catch (_) {
    return { ok: false, error: "malformed url" };
  }

  if (reuse) {
    const all = await api.tabs.query({});
    let best = null;
    let bestScore = 0;
    for (const t of all) {
      if (!t || typeof t.id !== "number" || !t.url) continue;
      try {
        const tu = new URL(t.url);
        const th = tu.hostname.toLowerCase().replace(/^www\./, "");
        if (th !== targetHost) continue;
        let sc = 10;
        if (targetPath !== "/" && (tu.pathname || "").startsWith(targetPath)) sc = 30;
        else if (t.url === cleanUrl) sc = 40;
        if (!t.active) sc += 2; /* Prefer already-background tab so user's view stays untouched */
        if (sc > bestScore) { bestScore = sc; best = t; }
      } catch (_) {}
    }
    if (best) {
      /* Reuse silently — DO NOT activate tab or focus window! */
      if (best.status !== "complete") await waitForTabComplete(best.id, 6000);
      return { ok: true, tab_id: best.id, url: best.url || cleanUrl, reused: true };
    }
  }

  /* Open silently in background (`active: false`) — ZERO focus steal! */
  const created = await api.tabs.create({ url: cleanUrl, active: false });
  if (!created || typeof created.id !== "number") {
    return { ok: false, error: "failed to create background tab" };
  }
  const ready = await waitForTabComplete(created.id, 9000);
  return {
    ok: true,
    tab_id: created.id,
    url: (ready && ready.url) || created.url || cleanUrl,
    reused: false,
  };
}

async function resolveTargetTab(req) {
  if (req && typeof req.tab_id === "number" && req.tab_id > 0) {
    try {
      const specific = await api.tabs.get(req.tab_id);
      if (specific && typeof specific.id === "number") return specific;
    } catch (_) {
      return null;
    }
  }
  return getActiveTab();
}

async function handleRpc(req) {
  const id = req && typeof req.id === "number" ? req.id : 0;
  const op = req && typeof req.op === "string" ? req.op : "";
  if (!id || !op) return;

  try {
    if (op === "bg_tab") {
      const res = await openOrReuseBackgroundTab(req.url, Boolean(req.reuse));
      res.id = id;
      sendJson(res);
      return;
    }

    if (op === "switch_tab") {
      const q = typeof req.query === "string" ? req.query : "";
      const match = await findMatchingTab(q);
      if (!match || typeof match.id !== "number") {
        sendJson({ id, ok: false, error: "no matching tab for: " + q });
        return;
      }
      await api.tabs.update(match.id, { active: true });
      if (api.windows && typeof match.windowId === "number") {
        try { await api.windows.update(match.windowId, { focused: true }); } catch (_) {}
      }
      sendJson({ id, ok: true, url: match.url || "", title: match.title || "" });
      return;
    }

    if (op === "new_tab") {
      const url = typeof req.url === "string" ? req.url.trim() : "";
      const opts = { active: req.active === false ? false : true };
      if (url && (url.startsWith("http://") || url.startsWith("https://"))) opts.url = url;
      const created = await api.tabs.create(opts);
      sendJson({ id, ok: true, tab_id: created ? created.id : 0, url: (created && created.url) || url });
      return;
    }

    if (op === "close_tab") {
      const q = typeof req.query === "string" ? req.query.trim() : "";
      const target = (typeof req.tab_id === "number" && req.tab_id > 0)
        ? await resolveTargetTab(req)
        : (q ? await findMatchingTab(q) : await getActiveTab());
      if (!target || typeof target.id !== "number") {
        sendJson({ id, ok: false, error: "no tab to close" });
        return;
      }
      await api.tabs.remove(target.id);
      sendJson({ id, ok: true });
      return;
    }

    const tab = await resolveTargetTab(req);
    if (!tab || typeof tab.id !== "number") {
      sendJson({ id, ok: false, error: "no target tab" });
      return;
    }

    if (op === "navigate") {
      const url = typeof req.url === "string" ? req.url : "";
      if (!url.startsWith("http://") && !url.startsWith("https://")) {
        sendJson({ id, ok: false, error: "invalid url" });
        return;
      }
      await api.tabs.update(tab.id, { url });
      if (typeof req.tab_id === "number" && req.tab_id > 0) {
        await waitForTabComplete(tab.id, 8000);
      }
      sendJson({ id, ok: true, tab_id: tab.id, url });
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
    if (op === "observe") {
      const tabs = await listWindowTabs(tab);
      const host = await detectBridgeHost();
      if (res && typeof res === "object" && res.ok) {
        res.id = id;
        res.host = host;
        res.tabs = tabs;
        if (!res.url && tab.url) res.url = tab.url;
        if (!res.title && tab.title) res.title = tab.title;
        sendJson(res);
      } else {
        /* Restricted/SSL-error/internal browser page: still return URL, title, and open tabs! */
        sendJson({
          id,
          ok: true,
          host,
          restricted: true,
          url: tab.url || "",
          title: tab.title || "",
          tabs,
          elements: [],
        });
      }
      return;
    }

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

function isValidToken(tok) {
  return typeof tok === "string" && TOKEN_RE.test(tok);
}

async function loadPairingToken() {
  try {
    if (!api.storage || !api.storage.local) return "";
    const got = await api.storage.local.get(TOKEN_KEY);
    const tok = got ? got[TOKEN_KEY] : "";
    return isValidToken(tok) ? tok : "";
  } catch (_) {
    return "";
  }
}

async function storePairingToken(tok) {
  if (!isValidToken(tok)) return false;
  try {
    if (!api.storage || !api.storage.local) return false;
    await api.storage.local.set({ [TOKEN_KEY]: tok });
    return true;
  } catch (_) {
    return false;
  }
}

/* Messages originating from the native host itself (not RPCs from Rosie). */
function handleNativeControl(msg) {
  if (msg && msg.event === "pair_token") {
    storePairingToken(String(msg.token || ""));
    return true;
  }
  return false;
}

async function connectWebSocket() {
  if (nativePort) return;
  if (wsConnecting) return;
  if (ws && (ws.readyState === WebSocket.OPEN || ws.readyState === WebSocket.CONNECTING)) {
    return;
  }
  wsConnecting = true;
  let token = "";
  try {
    token = await loadPairingToken();
  } finally {
    wsConnecting = false;
  }
  /* C-01: NEVER connect unauthenticated. Without a stored pairing token, stay idle until the
   * native host provisions one or the user pastes it in the popup (storage.onChanged). */
  if (!token) return;
  if (nativePort) return;
  if (ws && (ws.readyState === WebSocket.OPEN || ws.readyState === WebSocket.CONNECTING)) {
    return;
  }
  try {
    const sock = new WebSocket(BRIDGE_URL + "?token=" + encodeURIComponent(token));
    ws = sock;

    sock.addEventListener("open", async () => {
      const host = await detectBridgeHost();
      if (ws === sock && sock.readyState === WebSocket.OPEN) {
        sock.send(JSON.stringify({ event: "hello", client: "rosie-mv3-bridge", client_id: "rosie-mv3-bridge", host, token }));
      }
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

function closeWebSocket() {
  if (!ws) return;
  const sock = ws;
  ws = null;
  try { sock.close(); } catch (_) {}
}

function connect() {
  if (nativePort) return;
  if (ws && (ws.readyState === WebSocket.OPEN || ws.readyState === WebSocket.CONNECTING)) {
    return;
  }

  /* 1) Preferred: authenticated Native Messaging host */
  if (api.runtime && typeof api.runtime.connectNative === "function") {
    try {
      const port = api.runtime.connectNative(NATIVE_HOST);
      nativePort = port;
      closeWebSocket();
      (async () => {
        const host = await detectBridgeHost();
        if (nativePort === port) {
          sendJson({ event: "hello", client: "rosie-mv3-bridge", client_id: "rosie-mv3-bridge", host });
        }
      })();
      port.onMessage.addListener((msg) => {
        if (!msg || typeof msg !== "object") return;
        if (handleNativeControl(msg)) return;
        /* Native transport is authenticated: drop any parallel WS fallback socket. */
        if (ws) closeWebSocket();
        handleRpc(msg);
      });
      port.onDisconnect.addListener(() => {
        if (nativePort === port) nativePort = null;
        /* Native host unavailable: fall back to WS ONLY if a pairing token is stored. */
        connectWebSocket();
      });
      return;
    } catch (_) {
      nativePort = null;
    }
  }

  /* 2) Fallback: token-authenticated localhost WebSocket */
  connectWebSocket();
}

/* Popup (`popup.js`) pairing: store a pasted token & report status. */
if (api.runtime && api.runtime.onMessage && typeof api.runtime.onMessage.addListener === "function") {
  api.runtime.onMessage.addListener((message, sender, sendResponse) => {
    if (!message || typeof message !== "object") return false;
    if (sender && sender.tab) return false; /* only extension pages, never content scripts */
    if (message.type === "rosie_pair_set") {
      (async () => {
        const ok = await storePairingToken(String(message.token || "").trim());
        if (ok) {
          closeWebSocket();
          connect();
        }
        sendResponse({ ok });
      })();
      return true;
    }
    if (message.type === "rosie_pair_clear") {
      (async () => {
        try { if (api.storage && api.storage.local) await api.storage.local.remove(TOKEN_KEY); } catch (_) {}
        closeWebSocket();
        sendResponse({ ok: true });
      })();
      return true;
    }
    if (message.type === "rosie_pair_status") {
      (async () => {
        const tok = await loadPairingToken();
        sendResponse({
          ok: true,
          paired: Boolean(tok),
          transport: nativePort ? "native" : ((ws && ws.readyState === WebSocket.OPEN) ? "websocket" : "none"),
        });
      })();
      return true;
    }
    return false;
  });
}

/* Reconnect as soon as a pairing token is provisioned / changed. */
if (api.storage && api.storage.onChanged && typeof api.storage.onChanged.addListener === "function") {
  api.storage.onChanged.addListener((changes, area) => {
    if (area === "local" && changes && changes[TOKEN_KEY]) {
      closeWebSocket();
      connect();
    }
  });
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
