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
    "input:not([type='hidden']):not([type='password'])",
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

  /* C-04: Credential / payment / OTP inputs whose values must NEVER be read or transmitted. */
  const SENSITIVE_AUTOCOMPLETE_RE = /(^|\s)(current-password|new-password|password|cc-number|cc-csc|cc-exp|cc-exp-month|cc-exp-year|one-time-code|webauthn)(\s|$)/i;
  const SENSITIVE_NAME_RE = /(^|[^a-z])(pass(word|wd|code|phrase)?|pwd|cvv|cvc|csc|otp|totp|2fa|mfa|ssn|secret|card[-_ ]?number|cc[-_]?(num|number|csc)|security[-_ ]?code|one[-_ ]?time[-_ ]?code)([^a-z]|$)/i;

  function isSensitiveInput(el) {
    if (!el || el.nodeType !== 1 || typeof el.getAttribute !== "function") return false;
    const tag = (el.tagName || "").toLowerCase();
    if (tag === "input") {
      const t = String(el.type || el.getAttribute("type") || "").toLowerCase();
      if (t === "password") return true;
    }
    const ac = String(el.getAttribute("autocomplete") || "").toLowerCase();
    if (ac && SENSITIVE_AUTOCOMPLETE_RE.test(ac)) return true;
    if (tag === "input" || tag === "textarea" || el.isContentEditable ||
        (el.getAttribute("role") || "").toLowerCase() === "textbox") {
      const hints = [
        el.getAttribute("name"),
        el.getAttribute("id"),
        el.getAttribute("aria-label"),
        el.getAttribute("placeholder"),
        el.getAttribute("data-testid"),
      ].filter(Boolean).join(" ");
      if (hints && SENSITIVE_NAME_RE.test(hints)) return true;
    }
    return false;
  }

  /* True when `el` itself is a sensitive credential/payment input (or a host whose own value
   * is sensitive). Container `innerText` never includes form-control values, so only the
   * element's own value channel needs redaction. */
  function isSensitiveContext(el) {
    return isSensitiveInput(el);
  }

  function isEditableEl(el) {
    if (!el || el.nodeType !== 1) return false;
    /* C-04: password / payment / OTP inputs are NEVER treated as editable or readable. */
    if (isSensitiveInput(el)) return false;
    const tag = (el.tagName || "").toLowerCase();
    if (tag === "textarea") return !el.disabled && !el.readOnly;
    if (tag === "input") {
      const t = (el.type || "text").toLowerCase();
      const nonText = ["password", "button", "submit", "reset", "checkbox", "radio", "hidden", "image", "file", "range", "color"];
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
      if (isSensitiveInput(el)) continue; /* C-04: never surface credential inputs */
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
    const activeSensitive = isSensitiveInput(active);
    const activeEditable = !activeSensitive && isEditableEl(active);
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
      if (isSensitiveInput(el)) continue; /* C-04 defense-in-depth */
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
      redacted: activeSensitive,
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
      const doc = el.ownerDocument || document;
      /* Universal rich-editor path (ProseMirror, Lexical, DraftJS, Slate, Quill):
       * selectAll + execCommand("insertText") triggers framework input handlers cleanly! */
      let applied = false;
      try {
        if (typeof doc.execCommand === "function") {
          const sel = (doc.defaultView || window).getSelection && (doc.defaultView || window).getSelection();
          if (sel && typeof doc.createRange === "function") {
            const range = doc.createRange();
            range.selectNodeContents(el);
            sel.removeAllRanges();
            sel.addRange(range);
          }
          applied = Boolean(doc.execCommand("insertText", false, text));
        }
      } catch (_) {
        applied = false;
      }
      if (!applied) {
        el.textContent = text;
        el.dispatchEvent(new InputEvent("input", { bubbles: true, inputType: "insertText", data: text }));
      }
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
    if (isSensitiveInput(el)) return { ok: false, redacted: true, error: "sensitive input redacted" };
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

    const hasMatch = () => {
      const titleL = String(document.title || "").toLowerCase();
      return titleL.includes(q) || readVisibleText().text.toLowerCase().includes(q);
    };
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

  /* ---------- Protocol v3: Semantic Anchor Engine (Immune to Rotating CSS Classes!) ---------- */

  function elementLandmark(el) {
    if (!el || typeof el.closest !== "function") return "";
    const lm = el.closest("dialog, [role='dialog'], main, [role='main'], form, nav, [role='navigation'], article, header, footer, aside");
    if (!lm) return "";
    const role = (lm.getAttribute("role") || "").toLowerCase();
    if (role) return role;
    return (lm.tagName || "").toLowerCase();
  }

  function elementTestId(el) {
    if (!el || !el.getAttribute) return "";
    const attrs = ["data-testid", "data-test-id", "data-qa", "data-cy", "name"];
    for (const k of attrs) {
      const v = (el.getAttribute(k) || "").trim();
      /* Reject hashed/random-looking generated tokens (e.g. ":r1a:", "x1i10hfl") */
      if (v && v.length >= 2 && v.length <= 80 && !/^[:_]?r[0-9a-z]+:?$/i.test(v)) {
        return v;
      }
    }
    return "";
  }

  function elementNearText(el) {
    if (!el || !el.parentElement) return "";
    let cur = el.parentElement;
    for (let up = 0; cur && up < 3; up++, cur = cur.parentElement) {
      const peers = cur.querySelectorAll("button, [role='button'], label, h1, h2, h3, [aria-label]");
      for (const p of peers) {
        if (p === el || el.contains(p)) continue;
        const lbl = elementLabel(p);
        if (lbl && lbl.length >= 2 && lbl.length <= 48) return lbl;
      }
    }
    return "";
  }

  /* Universal W3C semantic target promotion (zero site-specific rules!):
   * - Inside any contenteditable/textbox host (ProseMirror, Lexical, DraftJS, Slate):
   *   walk up to the outermost editable root so clicking child <p>/<span> captures the real editor.
   * - Inside any interactive control (<button>, <a href>, [role=button/tab/menuitem/link/...]):
   *   promote child <svg>/<path>/<span>/<img> up to the semantic interactive control! */
  function promoteSemanticTarget(el) {
    if (!el || el.nodeType !== 1) return el;
    const EDITABLE_HOST_SEL = "[contenteditable='true'], [contenteditable=''], [role='textbox'], [role='searchbox'], [role='combobox'], textarea, input";
    const CONTROL_HOST_SEL = "button, a[href], summary, select, [role='button'], [role='link'], [role='tab'], [role='menuitem'], [role='checkbox'], [role='switch'], [role='radio'], [role='option']";
    if (typeof el.closest === "function") {
      const edHost = el.closest(EDITABLE_HOST_SEL);
      if (edHost) {
        let top = edHost;
        while (top.parentElement && typeof top.parentElement.closest === "function") {
          const outer = top.parentElement.closest(EDITABLE_HOST_SEL);
          if (!outer || outer === top) break;
          top = outer;
        }
        return top;
      }
      const ctrlHost = el.closest(CONTROL_HOST_SEL);
      if (ctrlHost) return ctrlHost;
    }
    return el;
  }

  function isSemanticNodeVisible(el) {
    if (!el || !el.isConnected) return false;
    const r = el.getBoundingClientRect();
    if (r.width < 2 || r.height < 2) return false;
    const win = (el.ownerDocument && el.ownerDocument.defaultView) || window;
    let cur = el;
    for (let depth = 0; cur && cur.nodeType === 1 && depth < 8; depth++, cur = cur.parentElement) {
      if (cur.getAttribute && cur.getAttribute("aria-hidden") === "true") return false;
      try {
        const st = win.getComputedStyle(cur);
        if (st && (st.display === "none" || st.visibility === "hidden" ||
                   st.visibility === "collapse" || parseFloat(st.opacity) < 0.05)) {
          return false;
        }
      } catch (_) {}
    }
    return true;
  }

  function buildSemanticAnchor(rawEl) {
    const el = promoteSemanticTarget(rawEl);
    if (!el || el.nodeType !== 1 || isSensitiveInput(el)) return null;
    const ariaRole = (el.getAttribute("role") || "").trim().toLowerCase();
    const tag = (el.tagName || "").toLowerCase();
    const role = ariaRole || (isEditableEl(el) ? "textbox" : (tag === "a" ? "link" : (tag === "button" ? "button" : tag)));
    const ariaLabel = (
      el.getAttribute("aria-label") ||
      el.getAttribute("placeholder") ||
      el.getAttribute("title") ||
      ""
    ).trim().slice(0, 120);
    const rawText = (el.innerText || el.textContent || "").replace(/\s+/g, " ").trim().slice(0, 120);
    return {
      role: role.slice(0, 30),
      aria_label: ariaLabel,
      test_id: elementTestId(el).slice(0, 90),
      text_hint: ariaLabel ? "" : rawText,
      landmark: elementLandmark(el).slice(0, 30),
      near_text: elementNearText(el).slice(0, 90),
      contenteditable: Boolean(el.isContentEditable),
      nth: 0,
    };
  }

  function collectAllSemanticNodes(root, out, seen, depth) {
    if (!root || depth > 6 || out.length >= 1500) return;
    const sel = INTERACTIVE_SELECTOR + ", article, [role='article'], [role='listitem'], [role='row'], [role='region'], [data-testid], p, h1, h2, h3, div[dir='auto']";
    let list = [];
    try { list = root.querySelectorAll(sel); } catch (_) { list = []; }
    for (const el of list) {
      if (out.length >= 1500) break;
      if (seen.has(el)) continue;
      seen.add(el);
      if (isSensitiveInput(el)) continue; /* C-04: anchors never resolve to credential inputs */
      if (!isSemanticNodeVisible(el)) continue;
      out.push(el);
    }
    let hosts = [];
    try { hosts = root.querySelectorAll("*"); } catch (_) { hosts = []; }
    for (const node of hosts) {
      if (out.length >= 1500) break;
      if (node.shadowRoot) collectAllSemanticNodes(node.shadowRoot, out, seen, depth + 1);
      if ((node.tagName || "").toLowerCase() === "iframe") {
        try {
          if (node.contentDocument) collectAllSemanticNodes(node.contentDocument, out, seen, depth + 1);
        } catch (_) {}
      }
    }
  }

  function scoreAnchorCandidate(el, a) {
    if (!el || !el.isConnected) return 0;
    const roleWant = String(a.role || "").trim().toLowerCase();
    const labelWant = String(a.aria_label || "").trim().toLowerCase();
    const tidWant = String(a.test_id || "").trim().toLowerCase();
    const txtWant = String(a.text_hint || "").trim().toLowerCase();
    const lmWant = String(a.landmark || "").trim().toLowerCase();
    const nearWant = String(a.near_text || "").trim().toLowerCase();

    let score = 0;
    if (tidWant) {
      const tid = elementTestId(el).toLowerCase();
      if (tid === tidWant) score += 120;
      else if (tid && tid.includes(tidWant)) score += 60;
    }
    if (labelWant) {
      const lbl = elementLabel(el).toLowerCase();
      if (lbl === labelWant) score += 100;
      else if (lbl && lbl.includes(labelWant)) score += 65;
      else if (lbl && labelWant.includes(lbl) && lbl.length >= 4) score += 40;
    }
    if (roleWant) {
      const ariaR = (el.getAttribute("role") || "").toLowerCase();
      const clsR = classifyRole(el);
      const tag = (el.tagName || "").toLowerCase();
      const matchRole =
        ariaR === roleWant ||
        clsR === roleWant ||
        tag === roleWant ||
        (roleWant === "textbox" && isEditableEl(el)) ||
        (roleWant === "input" && isEditableEl(el));
      if (matchRole) score += 35;
      else if (roleWant === "textbox" || roleWant === "input") return 0;
    }
    if (a.contenteditable) {
      if (el.isContentEditable) score += 45;
      else if (isEditableEl(el)) score += 15;
      else return 0;
    }
    if (txtWant) {
      const txt = (el.innerText || el.textContent || "").replace(/\s+/g, " ").trim().toLowerCase();
      if (txt === txtWant) score += 80;
      else if (txt && txt.includes(txtWant)) score += 50;
    }
    if (lmWant) {
      const lm = elementLandmark(el).toLowerCase();
      if (lm === lmWant) score += 25;
    }
    if (nearWant && score > 0) {
      const nt = elementNearText(el).toLowerCase();
      if (nt && nt.includes(nearWant)) score += 30;
    }
    return score;
  }

  function resolveSemanticAnchor(anchor) {
    if (!anchor || typeof anchor !== "object") return null;
    const nodes = [];
    collectAllSemanticNodes(document, nodes, new Set(), 0);
    const scored = [];
    for (const el of nodes) {
      const sc = scoreAnchorCandidate(el, anchor);
      if (sc >= 35) scored.push({ el, sc });
    }
    if (scored.length === 0) return null;

    const maxSc = scored.reduce((m, x) => (x.sc > m ? x.sc : m), 0);
    const topBand = scored.filter((x) => x.sc >= maxSc - 10);
    const nth = Number(anchor.nth) || 0;
    if (nth < 0) {
      /* -1 selects the last matching element in DOM order (e.g. latest DM / Claude response!) */
      const idx = topBand.length + nth;
      return topBand[Math.max(0, Math.min(topBand.length - 1, idx))].el;
    }
    if (nth > 0) {
      const idx = Math.min(topBand.length - 1, nth - 1);
      return topBand[idx].el;
    }
    scored.sort((a, b) => b.sc - a.sc);
    return scored[0].el;
  }

  function dispatchSyntheticKey(target, keySpec) {
    const el = target || deepActiveElement() || document.body;
    if (!el) return false;
    const raw = String(keySpec || "Enter").trim();
    const parts = raw.split("+").map((p) => p.trim()).filter(Boolean);
    let ctrlKey = false, shiftKey = false, altKey = false, metaKey = false;
    let mainKey = "Enter";
    for (const p of parts) {
      const pl = p.toLowerCase();
      if (pl === "ctrl" || pl === "control") ctrlKey = true;
      else if (pl === "shift") shiftKey = true;
      else if (pl === "alt") altKey = true;
      else if (pl === "meta" || pl === "super" || pl === "cmd") metaKey = true;
      else mainKey = (pl === "return" || pl === "enter") ? "Enter" : (pl === "esc" ? "Escape" : p);
    }
    const init = {
      key: mainKey,
      code: mainKey === "Enter" ? "Enter" : (mainKey === "Escape" ? "Escape" : mainKey),
      keyCode: mainKey === "Enter" ? 13 : (mainKey === "Escape" ? 27 : 0),
      which: mainKey === "Enter" ? 13 : (mainKey === "Escape" ? 27 : 0),
      ctrlKey, shiftKey, altKey, metaKey,
      bubbles: true, cancelable: true,
    };
    el.dispatchEvent(new KeyboardEvent("keydown", init));
    el.dispatchEvent(new KeyboardEvent("keypress", init));
    el.dispatchEvent(new KeyboardEvent("keyup", init));
    return true;
  }

  function anchorClick(anchor) {
    const el = resolveSemanticAnchor(anchor);
    if (!el) return { ok: false, error: "semantic anchor not found" };
    try { el.scrollIntoView({ block: "center", inline: "nearest" }); } catch (_) {}
    try { el.focus(); } catch (_) {}
    el.dispatchEvent(new MouseEvent("mousedown", { bubbles: true, cancelable: true }));
    el.dispatchEvent(new MouseEvent("mouseup", { bubbles: true, cancelable: true }));
    el.click();
    return { ok: true, active_editable: isEditableEl(deepActiveElement()) };
  }

  function anchorType(anchor, text, submit) {
    if (matchesSensitiveAnchor(anchor)) {
      return { ok: false, redacted: true, error: "sensitive input redacted" };
    }
    const el = resolveSemanticAnchor(anchor);
    if (isSensitiveInput(el)) return { ok: false, redacted: true, error: "sensitive input redacted" };
    if (!el || !isEditableEl(el)) return { ok: false, error: "semantic input anchor not found" };
    try { el.scrollIntoView({ block: "center", inline: "nearest" }); } catch (_) {}
    el.focus();
    setNativeValue(el, String(text || ""));
    if (submit) {
      dispatchSyntheticKey(el, "Enter");
      if (el.form) {
        try {
          if (typeof el.form.requestSubmit === "function") el.form.requestSubmit();
          else el.form.submit();
        } catch (_) {}
      }
    }
    return { ok: true, value: String(text || "").slice(0, 96) };
  }

  function matchesSensitiveAnchor(anchor) {
    if (!anchor || typeof anchor !== "object") return false;
    const labelWant = String(anchor.aria_label || "").trim().toLowerCase();
    const tidWant = String(anchor.test_id || "").trim().toLowerCase();
    const txtWant = String(anchor.text_hint || "").trim().toLowerCase();
    if ((labelWant && SENSITIVE_NAME_RE.test(labelWant)) ||
        (tidWant && SENSITIVE_NAME_RE.test(tidWant)) ||
        (txtWant && SENSITIVE_NAME_RE.test(txtWant))) {
      return true;
    }
    let list = [];
    try {
      list = document.querySelectorAll("input, textarea, [contenteditable='true'], [role='textbox']");
    } catch (_) {
      list = [];
    }
    for (const el of list) {
      if (!isSensitiveInput(el)) continue;
      if (tidWant && elementTestId(el).toLowerCase() === tidWant) return true;
      if (labelWant) {
        const lbl = elementLabel(el).toLowerCase();
        if (lbl && (lbl === labelWant || lbl.includes(labelWant))) return true;
      }
    }
    return false;
  }

  function anchorExtract(anchor) {
    if (!anchor || (!anchor.role && !anchor.aria_label && !anchor.test_id && !anchor.text_hint && !anchor.landmark)) {
      return readVisibleText();
    }
    if (matchesSensitiveAnchor(anchor)) {
      return { ok: false, redacted: true, text: "", error: "sensitive field redacted", url: location.href, title: document.title || "" };
    }
    const el = resolveSemanticAnchor(anchor);
    if (!el) {
      return { ok: false, error: "extract anchor not found" };
    }
    /* C-04: never read `el.value` (or nested values) of password / payment / OTP inputs. */
    if (isSensitiveContext(el)) {
      return { ok: false, redacted: true, text: "", error: "sensitive field redacted", url: location.href, title: document.title || "" };
    }
    const raw = (el.value !== undefined && isEditableEl(el))
      ? String(el.value)
      : String(el.innerText || el.textContent || "");
    const clean = raw.replace(/\n{3,}/g, "\n\n").trim().slice(0, 3500);
    return { ok: clean.length > 0, text: clean, url: location.href, title: document.title || "" };
  }

  /* Wild-Rose Shadow-DOM In-Page "Show Me" Element Picker (zero page CSS pollution!). */
  function startWildRoseElementPicker(promptText, timeoutMs) {
    const limit = Math.max(5000, Math.min(Number(timeoutMs) || 30000, 90000));
    return new Promise((resolve) => {
      const host = document.createElement("div");
      host.setAttribute("data-rosie-picker", "1");
      host.style.cssText = "position:fixed;inset:0;z-index:2147483647;pointer-events:none;";
      const shadow = host.attachShadow({ mode: "open" });

      const style = document.createElement("style");
      style.textContent =
        ".box{position:fixed;border:2px solid #e3576d;background:rgba(227,87,109,0.14);" +
        "border-radius:8px;box-shadow:0 0 18px rgba(227,87,109,0.45);transition:all 45ms ease-out;pointer-events:none;display:none;}" +
        ".pill{position:fixed;bottom:24px;left:50%;transform:translateX(-50%);padding:10px 18px;" +
        "border-radius:999px;background:rgba(16,17,22,0.92);color:#f7f7fa;font:500 13px/1.3 system-ui,sans-serif;" +
        "border:1px solid rgba(227,87,109,0.55);box-shadow:0 8px 28px rgba(0,0,0,0.45);pointer-events:none;white-space:nowrap;}" +
        ".tag{color:#ff8fa3;font-weight:600;margin-right:8px;}";
      const box = document.createElement("div");
      box.className = "box";
      const pill = document.createElement("div");
      pill.className = "pill";
      const tag = document.createElement("span");
      tag.className = "tag";
      tag.textContent = "Rosie Picker";
      const msg = document.createElement("span");
      msg.textContent = (promptText && String(promptText).trim())
        ? `${String(promptText).trim()} — click target (Esc to cancel)`
        : "Click the element to teach Rosie (Esc to cancel)";
      pill.appendChild(tag);
      pill.appendChild(msg);
      shadow.appendChild(style);
      shadow.appendChild(box);
      shadow.appendChild(pill);
      (document.documentElement || document.body).appendChild(host);

      let done = false;
      let hovered = null;
      let rafPending = false;
      let timer = null;

      function cleanup() {
        window.removeEventListener("mousemove", onMove, true);
        window.removeEventListener("click", onClick, true);
        window.removeEventListener("keydown", onKey, true);
        if (timer) clearTimeout(timer);
        if (host.parentNode) host.parentNode.removeChild(host);
      }

      function finish(res) {
        if (done) return;
        done = true;
        cleanup();
        resolve(res);
      }

      function updateBox() {
        rafPending = false;
        if (!hovered || done) return;
        const r = hovered.getBoundingClientRect();
        if (r.width < 2 || r.height < 2) { box.style.display = "none"; return; }
        box.style.display = "block";
        box.style.left = `${Math.round(r.left)}px`;
        box.style.top = `${Math.round(r.top)}px`;
        box.style.width = `${Math.round(r.width)}px`;
        box.style.height = `${Math.round(r.height)}px`;
      }

      function onMove(ev) {
        const raw = document.elementFromPoint(ev.clientX, ev.clientY);
        if (!raw || raw === host || host.contains(raw)) return;
        hovered = promoteSemanticTarget(raw);
        if (!rafPending) {
          rafPending = true;
          requestAnimationFrame(updateBox);
        }
      }

      function onClick(ev) {
        ev.preventDefault();
        ev.stopPropagation();
        ev.stopImmediatePropagation();
        const el = document.elementFromPoint(ev.clientX, ev.clientY) || hovered;
        const anchor = buildSemanticAnchor(el);
        if (!anchor) {
          finish({ ok: false, error: "no element picked" });
          return;
        }
        finish({ ok: true, url: location.href, title: document.title || "", anchor });
      }

      function onKey(ev) {
        if (ev.key === "Escape") {
          ev.preventDefault();
          ev.stopPropagation();
          finish({ ok: false, error: "cancelled" });
        }
      }

      window.addEventListener("mousemove", onMove, true);
      window.addEventListener("click", onClick, true);
      window.addEventListener("keydown", onKey, true);
      timer = setTimeout(() => finish({ ok: false, error: "picker timeout" }), limit);
    });
  }

  async function dispatchMessage(msg) {
    const op = msg && msg.op;
    try {
      if (op === "wait") {
        return await waitForText(msg.text, msg.timeout_ms);
      }
      if (op === "wait_calm") {
        const q = String(msg.text || "").trim();
        const tmo = Math.max(500, Math.min(Number(msg.timeout_ms) || 15000, 60000));
        const quiet = Math.max(150, Math.min(Number(msg.quiet_ms) || 1200, 10000));
        return q ? await waitForText(q, tmo) : await waitDomSettle(tmo, quiet);
      }
      if (op === "pick_element") {
        return await startWildRoseElementPicker(msg.prompt, msg.timeout_ms);
      }
      if (op === "observe") return observeDom();
      if (op === "click") return clickElement(msg.elem, msg.label);
      if (op === "type") return typeElement(msg.elem, msg.text, Boolean(msg.submit));
      if (op === "anchor_click") return anchorClick(msg.anchor);
      if (op === "anchor_type") return anchorType(msg.anchor, msg.text, Boolean(msg.submit));
      if (op === "anchor_key") {
        const el = msg.anchor ? resolveSemanticAnchor(msg.anchor) : null;
        if (el) { try { el.focus(); } catch (_) {} }
        return { ok: dispatchSyntheticKey(el, msg.key) };
      }
      if (op === "anchor_extract") return anchorExtract(msg.anchor);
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
    browser.runtime.onMessage.addListener((msg) => dispatchMessage(msg));
  } else {
    api.runtime.onMessage.addListener((msg, _sender, sendResponse) => {
      (async () => {
        try {
          sendResponse(await dispatchMessage(msg));
        } catch (err) {
          sendResponse({ ok: false, error: String(err) });
        }
      })();
      return true;
    });
  }
})();
