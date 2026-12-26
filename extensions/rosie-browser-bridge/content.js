/* Rosie Universal Semantic UI Bridge v2 — Content Script (9-Verb DOM Executor).
 *
 * Site-agnostic (ZERO hardcoded site selectors): works on any web app, SPA, open Shadow DOM,
 * same-origin iframe, or form using standard ARIA roles, semantic HTML tags, focus state,
 * native value setters, and MutationObserver DOM-settle waiting.
 */
(() => {
  if (window.__rosieBridgeInstalled) return;
  window.__rosieBridgeInstalled = true;

  const api = typeof browser !== "undefined" ? browser : chrome;
  const elemMap = new Map();
  let nextElemId = 1;

  const INTERACTIVE_SELECTOR = [
    "input:not([type='hidden'])",
    "textarea",
    "[contenteditable='true']",
    "[contenteditable='']",
    "button",
    "a[href]",
    "select",
    "[role='button']",
    "[role='textbox']",
    "[role='searchbox']",
    "[role='combobox']",
    "[role='tab']",
    "[role='link']",
    "[role='checkbox']",
    "[role='menuitem']"
  ].join(",");

  function isEditableEl(el) {
    if (!el || el.nodeType !== 1) return false;
    const tag = (el.tagName || "").toLowerCase();
    if (tag === "textarea") return !el.disabled && !el.readOnly;
    if (tag === "input") {
      const t = (el.type || "text").toLowerCase();
      const nonText = ["button", "submit", "reset", "checkbox", "radio", "hidden", "image", "file", "range", "color"];
      return !nonText.includes(t) && !el.disabled && !el.readOnly;
    }
    if (el.isContentEditable) return true;
    const role = (el.getAttribute("role") || "").toLowerCase();
    return role === "textbox" || role === "searchbox" || role === "combobox";
  }

  function classifyRole(el) {
    const aria = (el.getAttribute("role") || "").toLowerCase();
    if (aria === "searchbox" || aria === "textbox" || aria === "combobox") return "input";
    if (aria === "button") return "button";
    if (aria === "link") return "link";
    if (aria === "tab") return "tab";
    if (aria === "checkbox" || aria === "switch" || aria === "radio") return "checkbox";
    if (aria === "menuitem") return "menu";
    if (aria === "option" || aria === "listitem") return "list";

    const tag = (el.tagName || "").toLowerCase();
    if (isEditableEl(el)) return "input";
    if (tag === "button") return "button";
    if (tag === "a" && el.hasAttribute("href")) return "link";
    if (tag === "select") return "input";
    if (tag === "input") {
      const t = (el.type || "").toLowerCase();
      if (t === "checkbox" || t === "radio") return "checkbox";
      if (t === "submit" || t === "button" || t === "reset") return "button";
    }
    return "button";
  }

  function elementLabel(el) {
    const aria = el.getAttribute("aria-label") || el.getAttribute("placeholder") || el.getAttribute("title");
    if (aria && aria.trim()) return aria.trim().slice(0, 96);
    if (el.id) {
      try {
        const root = typeof el.getRootNode === "function" ? el.getRootNode() : document;
        const scope = root && typeof root.querySelector === "function" ? root : document;
        const lbl = scope.querySelector(`label[for="${CSS.escape(el.id)}"]`);
        if (lbl && lbl.innerText && lbl.innerText.trim()) return lbl.innerText.trim().slice(0, 96);
      } catch (_) {}
    }
    const txt = (el.innerText || el.textContent || el.getAttribute("name") || "").replace(/\s+/g, " ").trim();
    return txt.slice(0, 96);
  }

  function isVisibleRect(el, offX, offY) {
    const win = (el.ownerDocument && el.ownerDocument.defaultView) || window;
    const r = el.getBoundingClientRect();
    if (r.width < 6 || r.height < 6) return null;
    const left = r.left + offX;
    const top = r.top + offY;
    const right = left + r.width;
    const bottom = top + r.height;
    if (bottom < 0 || right < 0 || top > window.innerHeight || left > window.innerWidth) {
      return null;
    }
    const st = win.getComputedStyle(el);
    if (!st || st.display === "none" || st.visibility === "hidden" || parseFloat(st.opacity) < 0.05) {
      return null;
    }
    return { left, top, width: r.width, height: r.height };
  }

  function deepActiveElement() {
    let el = document.activeElement;
    for (let depth = 0; el && depth < 12; depth++) {
      if (el.shadowRoot && el.shadowRoot.activeElement) {
        el = el.shadowRoot.activeElement;
        continue;
      }
      if ((el.tagName || "").toLowerCase() === "iframe") {
        try {
          if (el.contentDocument && el.contentDocument.activeElement) {
            el = el.contentDocument.activeElement;
            continue;
          }
        } catch (_) {}
      }
      break;
    }
    return el;
  }

  function isInMainLandmark(el) {
    if (!el || typeof el.closest !== "function") return false;
    try {
      return Boolean(el.closest("main, [role='main'], article"));
    } catch (_) {
      return false;
    }
  }

  /* Recursively walk main DOM, open Shadow DOM roots, and accessible same-origin iframes.
   * Filter to visible in-viewport nodes BEFORE capping so hidden nav menus never crowd out
   * visible main-content links or controls. */
  function collectInteractive(root, offX, offY, out, seen, depth) {
    if (!root || depth > 6 || out.length >= 512) return;
    let matches = [];
    try {
      matches = root.querySelectorAll(INTERACTIVE_SELECTOR);
    } catch (_) {
      matches = [];
    }
    for (const el of matches) {
      if (out.length >= 512) break;
      if (seen.has(el)) continue;
      seen.add(el);
      const rect = isVisibleRect(el, offX, offY);
      if (!rect) continue;
      out.push({ el, offX, offY, rect });
    }

    let allNodes = [];
    try {
      allNodes = root.querySelectorAll("*");
    } catch (_) {
      allNodes = [];
    }
    for (const node of allNodes) {
      if (out.length >= 512) break;
      if (node.shadowRoot) {
        collectInteractive(node.shadowRoot, offX, offY, out, seen, depth + 1);
      }
      if ((node.tagName || "").toLowerCase() === "iframe") {
        try {
          const idoc = node.contentDocument;
          if (idoc) {
            const ir = node.getBoundingClientRect();
            collectInteractive(idoc, offX + ir.left, offY + ir.top, out, seen, depth + 1);
          }
        } catch (_) {
          /* Cross-origin iframe — safely skipped */
        }
      }
    }
  }

  function observeDom() {
    elemMap.clear();
    nextElemId = 1;

    const active = deepActiveElement();
    const activeEditable = isEditableEl(active);
    let focusedElemId = 0;

    const candidates = [];
    collectInteractive(document, 0, 0, candidates, new Set(), 0);
    const elements = [];

    /* Universal W3C semantic priority: editable inputs (3) > main/article landmark elements (2) > chrome (1) */
    const tierOf = (el) => (isEditableEl(el) ? 3 : (isInMainLandmark(el) ? 2 : 1));
    candidates.sort((a, b) => tierOf(b.el) - tierOf(a.el));

    for (const item of candidates) {
      if (elements.length >= 64) break;
      const rect = item.rect || isVisibleRect(item.el, item.offX, item.offY);
      if (!rect) continue;

      const el = item.el;
      const id = nextElemId++;
      const focused = (el === active);
      const editable = isEditableEl(el);
      if (focused) focusedElemId = id;

      elemMap.set(id, el);
      const val = editable ? String(el.value !== undefined ? el.value : (el.innerText || "")).slice(0, 96) : "";
      elements.push({
        id,
        role: classifyRole(el),
        label: elementLabel(el),
        value: val,
        x: Math.round(rect.left),
        y: Math.round(rect.top),
        w: Math.round(rect.width),
        h: Math.round(rect.height),
        focused,
        editable,
        checked: Boolean(el.checked || el.getAttribute("aria-checked") === "true"),
        selected: Boolean(el.getAttribute("aria-selected") === "true")
      });
    }

    return {
      ok: true,
      url: location.href,
      title: document.title || "",
      width: window.innerWidth,
      height: window.innerHeight,
      active_editable: activeEditable,
      focused_elem: focusedElemId,
      elements
    };
  }

  function resolveElement(elemId, labelHint) {
    if (elemId && elemMap.has(elemId)) {
      const el = elemMap.get(elemId);
      if (el && el.isConnected) return el;
    }
    if (labelHint && typeof labelHint === "string" && labelHint.trim()) {
      const needle = labelHint.trim().toLowerCase();
      for (const el of elemMap.values()) {
        if (!el || !el.isConnected) continue;
        if (elementLabel(el).toLowerCase().includes(needle)) return el;
      }
      /* Fresh scan fallback if elemMap was stale */
      const fresh = [];
      collectInteractive(document, 0, 0, fresh, new Set(), 0);
      for (const item of fresh) {
        if (item.el && item.el.isConnected && elementLabel(item.el).toLowerCase().includes(needle)) {
          return item.el;
        }
      }
    }
    return null;
  }

  function clickElement(elemId, labelHint) {
    const el = resolveElement(elemId, labelHint);
    if (!el) return { ok: false, error: "element not found" };
    el.scrollIntoView({ block: "center", inline: "nearest" });
    el.focus();
    el.dispatchEvent(new MouseEvent("mousedown", { bubbles: true, cancelable: true }));
    el.dispatchEvent(new MouseEvent("mouseup", { bubbles: true, cancelable: true }));
    el.click();
    return { ok: true, active_editable: isEditableEl(deepActiveElement()) };
  }

  function setNativeValue(el, text) {
    if (el.isContentEditable) {
      el.focus();
      el.textContent = text;
      el.dispatchEvent(new InputEvent("input", { bubbles: true, inputType: "insertText", data: text }));
      return;
    }
    const win = (el.ownerDocument && el.ownerDocument.defaultView) || window;
    const tag = (el.tagName || "").toLowerCase();
    const proto = tag === "textarea"
      ? (win.HTMLTextAreaElement || HTMLTextAreaElement).prototype
      : (tag === "select"
        ? (win.HTMLSelectElement || HTMLSelectElement).prototype
        : (win.HTMLInputElement || HTMLInputElement).prototype);
    const desc = Object.getOwnPropertyDescriptor(proto, "value");
    if (desc && desc.set) desc.set.call(el, text);
    else el.value = text;
    el.dispatchEvent(new Event("input", { bubbles: true }));
    el.dispatchEvent(new Event("change", { bubbles: true }));
  }

  function typeElement(elemId, text, submit) {
    const el = elemId ? resolveElement(elemId, "") : deepActiveElement();
    if (!isEditableEl(el)) return { ok: false, error: "target is not editable" };
    el.scrollIntoView({ block: "center", inline: "nearest" });
    el.focus();
    setNativeValue(el, String(text || ""));

    if (submit) {
      const kd = new KeyboardEvent("keydown", { key: "Enter", code: "Enter", keyCode: 13, which: 13, bubbles: true, cancelable: true });
      const kp = new KeyboardEvent("keypress", { key: "Enter", code: "Enter", keyCode: 13, which: 13, bubbles: true, cancelable: true });
      const ku = new KeyboardEvent("keyup", { key: "Enter", code: "Enter", keyCode: 13, which: 13, bubbles: true, cancelable: true });
      el.dispatchEvent(kd);
      el.dispatchEvent(kp);
      el.dispatchEvent(ku);
      if (el.form) {
        if (typeof el.form.requestSubmit === "function") el.form.requestSubmit();
        else el.form.submit();
      }
    }
    return { ok: true, value: String(text || "").slice(0, 96) };
  }

  function collectVisibleText(root, acc, depth) {
    if (!root || depth > 4) return;
    try {
      /* Prefer W3C semantic main content landmark (`<main>`, `[role="main"]`, `<article>`)
       * so page reads capture real content instead of leading header/navigation menus! */
      let pickedMain = false;
      if (root.querySelector) {
        const mainEl = root.querySelector("main, [role='main'], article");
        if (mainEl && mainEl.innerText && mainEl.innerText.trim().length >= 80) {
          acc.push(mainEl.innerText);
          pickedMain = true;
        }
      }
      if (!pickedMain) {
        if (root.body && root.body.innerText) {
          acc.push(root.body.innerText);
        } else if (root.textContent) {
          acc.push(root.textContent);
        }
      }
      const iframes = root.querySelectorAll ? root.querySelectorAll("iframe") : [];
      for (const f of iframes) {
        try {
          if (f.contentDocument) collectVisibleText(f.contentDocument, acc, depth + 1);
        } catch (_) {}
      }
    } catch (_) {}
  }

  function readVisibleText() {
    const parts = [];
    collectVisibleText(document, parts, 0);
    const raw = parts.join("\n");
    const clean = raw.replace(/\n{3,}/g, "\n\n").trim().slice(0, 2000);
    return { ok: true, url: location.href, title: document.title || "", text: clean };
  }

  function waitDomSettle(timeoutMs, quietMs) {
    return new Promise((resolve) => {
      const target = document.body || document.documentElement;
      if (!target) {
        resolve({ ok: true, settled: true });
        return;
      }
      let done = false;
      let quietTimer = null;
      let hardTimer = null;
      const obs = new MutationObserver(() => {
        if (quietTimer) clearTimeout(quietTimer);
        quietTimer = setTimeout(() => finish(true), quietMs);
      });
      function finish(settled) {
        if (done) return;
        done = true;
        obs.disconnect();
        if (quietTimer) clearTimeout(quietTimer);
        if (hardTimer) clearTimeout(hardTimer);
        resolve({ ok: true, settled });
      }
      obs.observe(target, { childList: true, subtree: true, characterData: true, attributes: true });
      quietTimer = setTimeout(() => finish(true), quietMs);
      hardTimer = setTimeout(() => finish(false), timeoutMs);
    });
  }

  function waitForText(needle, timeoutMs) {
    const limit = Math.max(250, Math.min(Number(timeoutMs) || 3000, 15000));
    const q = String(needle || "").trim().toLowerCase();
    if (!q) return waitDomSettle(limit, 220);

    const hasMatch = () => readVisibleText().text.toLowerCase().includes(q);
    if (hasMatch()) return Promise.resolve({ ok: true, matched: needle });

    return new Promise((resolve) => {
      const target = document.body || document.documentElement;
      if (!target) {
        resolve({ ok: false, error: "no document body" });
        return;
      }
      let done = false;
      let hardTimer = null;
      const obs = new MutationObserver(() => {
        if (hasMatch()) finish(true);
      });
      function finish(found) {
        if (done) return;
        done = true;
        obs.disconnect();
        if (hardTimer) clearTimeout(hardTimer);
        resolve(found ? { ok: true, matched: needle } : { ok: false, error: "wait text timeout" });
      }
      obs.observe(target, { childList: true, subtree: true, characterData: true, attributes: true });
      hardTimer = setTimeout(() => finish(hasMatch()), limit);
    });
  }

  function fillForm(fields, submitElem, submitLabel) {
    if (!Array.isArray(fields) || fields.length === 0) {
      return { ok: false, error: "no fields" };
    }
    let filled = 0;
    for (const f of fields) {
      if (!f || typeof f !== "object") continue;
      const el = resolveElement(Number(f.elem) || 0, typeof f.label === "string" ? f.label : "");
      if (!el || !isEditableEl(el)) continue;
      el.scrollIntoView({ block: "center", inline: "nearest" });
      el.focus();
      setNativeValue(el, String(f.text || ""));
      filled++;
    }
    let submitted = false;
    if ((Number(submitElem) > 0) || (typeof submitLabel === "string" && submitLabel.trim())) {
      const res = clickElement(Number(submitElem) || 0, submitLabel || "");
      submitted = Boolean(res && res.ok);
    }
    return { ok: filled > 0, filled, submitted };
  }

  function dispatchMessage(msg) {
    const op = msg && msg.op;
    if (op === "wait") {
      return waitForText(msg.text, msg.timeout_ms).catch((err) => ({
        ok: false,
        error: String(err || "wait error"),
      }));
    }
    try {
      if (op === "observe") return observeDom();
      if (op === "click") return clickElement(msg.elem, msg.label);
      if (op === "type") return typeElement(msg.elem, msg.text, Boolean(msg.submit));
      if (op === "scroll") {
        const dy = (Number(msg.dy) || 4) * 140;
        window.scrollBy({ top: dy, behavior: "instant" });
        return { ok: true };
      }
      if (op === "read") return readVisibleText();
      if (op === "back") {
        window.history.back();
        return { ok: true };
      }
      if (op === "fill_form") {
        return fillForm(msg.fields, msg.submit_elem, msg.submit_label);
      }
      return { ok: false, error: "unknown op" };
    } catch (err) {
      return { ok: false, error: String(err || "content error") };
    }
  }

  /* Firefox MV3 (`browser.*`) expects a returned Promise; Chromium (`chrome.*`) uses sendResponse(). */
  if (typeof browser !== "undefined" && browser.runtime && browser.runtime.onMessage) {
    browser.runtime.onMessage.addListener((msg) => Promise.resolve(dispatchMessage(msg)));
  } else {
    api.runtime.onMessage.addListener((msg, _sender, sendResponse) => {
      const out = dispatchMessage(msg);
      if (out && typeof out.then === "function") {
        out.then((res) => sendResponse(res)).catch((err) => sendResponse({ ok: false, error: String(err) }));
        return true;
      }
      sendResponse(out);
      return false;
    });
  }
})();
