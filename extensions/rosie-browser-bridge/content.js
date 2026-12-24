/* Rosie Universal Semantic UI Bridge — Content Script (6-Verb DOM Executor).
 *
 * Site-agnostic (ZERO hardcoded site selectors): works on any web app, SPA, Shadow DOM,
 * or form using standard ARIA roles, semantic HTML tags, focus state, and native value setters.
 */
(() => {
  if (window.__rosieBridgeInstalled) return;
  window.__rosieBridgeInstalled = true;

  const api = typeof browser !== "undefined" ? browser : chrome;
  const elemMap = new Map();
  let nextElemId = 1;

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
      const lbl = document.querySelector(`label[for="${CSS.escape(el.id)}"]`);
      if (lbl && lbl.innerText && lbl.innerText.trim()) return lbl.innerText.trim().slice(0, 96);
    }
    const txt = (el.innerText || el.textContent || el.getAttribute("name") || "").replace(/\s+/g, " ").trim();
    return txt.slice(0, 96);
  }

  function isVisible(el) {
    const r = el.getBoundingClientRect();
    if (r.width < 6 || r.height < 6) return false;
    if (r.bottom < 0 || r.right < 0 || r.top > window.innerHeight || r.left > window.innerWidth) {
      return false;
    }
    const st = window.getComputedStyle(el);
    if (!st || st.display === "none" || st.visibility === "hidden" || parseFloat(st.opacity) < 0.05) {
      return false;
    }
    return true;
  }

  function deepActiveElement() {
    let el = document.activeElement;
    while (el && el.shadowRoot && el.shadowRoot.activeElement) {
      el = el.shadowRoot.activeElement;
    }
    return el;
  }

  function observeDom() {
    elemMap.clear();
    nextElemId = 1;

    const active = deepActiveElement();
    const activeEditable = isEditableEl(active);
    let focusedElemId = 0;

    const selector = [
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

    const candidates = Array.from(document.querySelectorAll(selector));
    const elements = [];

    /* Prioritize editable inputs first so dense pages never crowd out search/form fields */
    candidates.sort((a, b) => (isEditableEl(b) ? 1 : 0) - (isEditableEl(a) ? 1 : 0));

    for (const el of candidates) {
      if (elements.length >= 64) break;
      if (!isVisible(el)) continue;

      const r = el.getBoundingClientRect();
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
        x: Math.round(r.left),
        y: Math.round(r.top),
        w: Math.round(r.width),
        h: Math.round(r.height),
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
    const proto = el.tagName.toLowerCase() === "textarea"
      ? HTMLTextAreaElement.prototype
      : HTMLInputElement.prototype;
    const desc = Object.getOwnPropertyDescriptor(proto, "value");
    if (desc && desc.set) desc.set.call(el, text);
    else el.value = text;
    el.dispatchEvent(new Event("input", { bubbles: true }));
    el.dispatchEvent(new Event("change", { bubbles: true }));
  }

  function typeElement(elemId, text, submit) {
    let el = elemId ? resolveElement(elemId, "") : deepActiveElement();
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

  function readVisibleText() {
    const raw = (document.body && document.body.innerText) ? document.body.innerText : "";
    const clean = raw.replace(/\n{3,}/g, "\n\n").trim().slice(0, 2000);
    return { ok: true, url: location.href, title: document.title || "", text: clean };
  }

  api.runtime.onMessage.addListener((msg, _sender, sendResponse) => {
    try {
      const op = msg && msg.op;
      if (op === "observe") {
        sendResponse(observeDom());
      } else if (op === "click") {
        sendResponse(clickElement(msg.elem, msg.label));
      } else if (op === "type") {
        sendResponse(typeElement(msg.elem, msg.text, Boolean(msg.submit)));
      } else if (op === "scroll") {
        const dy = (Number(msg.dy) || 4) * 140;
        window.scrollBy({ top: dy, behavior: "instant" });
        sendResponse({ ok: true });
      } else if (op === "read") {
        sendResponse(readVisibleText());
      } else {
        sendResponse({ ok: false, error: "unknown op" });
      }
    } catch (err) {
      sendResponse({ ok: false, error: String(err || "content error") });
    }
    return false;
  });
})();
