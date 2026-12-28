/* Rosie Semantic UI Bridge — MV3 Pairing Popup (strict CSP, async/await only). */
const api = typeof browser !== "undefined" ? browser : chrome;

async function sendBg(msg) {
  if (typeof browser !== "undefined" && browser.runtime && typeof browser.runtime.sendMessage === "function") {
    return await browser.runtime.sendMessage(msg);
  }
  return await new Promise((resolve) => {
    api.runtime.sendMessage(msg, (resp) => {
      if (api.runtime.lastError) {
        resolve({ ok: false, error: api.runtime.lastError.message });
      } else {
        resolve(resp || { ok: false });
      }
    });
  });
}

function setMessage(text, isErr) {
  const el = document.getElementById("msg");
  if (!el) return;
  el.textContent = text;
  el.className = isErr ? "msg err" : "msg";
}

async function refreshStatus() {
  const statusEl = document.getElementById("status");
  if (!statusEl) return;
  try {
    const res = await sendBg({ type: "rosie_pair_status" });
    if (!res || !res.ok) {
      statusEl.textContent = "Status unavailable";
      return;
    }
    const mode = res.transport === "native"
      ? "Connected (Native Messaging)"
      : (res.transport === "websocket"
        ? "Connected (Authenticated WebSocket)"
        : (res.paired ? "Disconnected (Token stored, waiting for Rosie)" : "Disconnected (Pairing token required)"));
    statusEl.textContent = mode;
  } catch (err) {
    statusEl.textContent = "Status error: " + String(err || "unknown");
  }
}

document.addEventListener("DOMContentLoaded", async () => {
  const tokenInput = document.getElementById("token");
  const saveBtn = document.getElementById("saveBtn");
  const clearBtn = document.getElementById("clearBtn");

  if (saveBtn) {
    saveBtn.addEventListener("click", async () => {
      const tok = tokenInput ? tokenInput.value.trim() : "";
      if (!tok) {
        setMessage("Paste a valid bridge token first.", true);
        return;
      }
      const res = await sendBg({ type: "rosie_pair_set", token: tok });
      if (res && res.ok) {
        if (tokenInput) tokenInput.value = "";
        setMessage("Pairing token saved securely.", false);
      } else {
        setMessage("Invalid token format (expected 16-64 safe chars).", true);
      }
      await refreshStatus();
    });
  }

  if (clearBtn) {
    clearBtn.addEventListener("click", async () => {
      await sendBg({ type: "rosie_pair_clear" });
      if (tokenInput) tokenInput.value = "";
      setMessage("Stored pairing token cleared.", false);
      await refreshStatus();
    });
  }

  await refreshStatus();
});
