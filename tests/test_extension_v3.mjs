#!/usr/bin/env node
/* Real MV3 Extension v3 End-to-End Test Harness (ZERO external npm deps!).
 *
 * Loads the REAL `extensions/rosie-browser-bridge/background.js` and `content.js` into a
 * faithful in-memory DOM + MV3 WebExtension API sandbox and verifies:
 *   1) Silent Background Tab Lane (`bg_tab` opens with `active: false` & reuses without focusing!)
 *   2) Semantic Anchor Engine survives 100% rotating CSS class names (Instagram/Meta style!)
 *   3) `nth: -1` extracts the latest incoming DM bubble accurately
 *   4) Wild-Rose Element Picker (`pick_element`) strips obfuscated `:r1a:` IDs & random classes!
 */
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import vm from "node:vm";

const extDir = path.resolve(import.meta.dirname, "../extensions/rosie-browser-bridge");
const bgCode = fs.readFileSync(path.join(extDir, "background.js"), "utf8");
const contentCode = fs.readFileSync(path.join(extDir, "content.js"), "utf8");

/* ---------- Minimal Faithful DOM Sandbox for content.js ---------- */

class MockEl {
  constructor(tag, attrs = {}, text = "") {
    this.nodeType = 1;
    this.tagName = tag.toUpperCase();
    this.attrs = { ...attrs };
    this.innerText = text;
    this.textContent = text;
    this.value = attrs.value;
    this.children = [];
    this.parentElement = null;
    this.isConnected = true;
    this.isContentEditable = attrs.contenteditable === "true" || attrs.contenteditable === "";
    this.clicked = 0;
    this.focused = false;
    this.events = [];
    this.rect = { left: 20, top: 20, width: 160, height: 34 };
    this.style = { cssText: "" };
    this.shadowRoot = null;
  }
  appendChild(ch) {
    ch.parentElement = this;
    this.children.push(ch);
    return ch;
  }
  removeChild(ch) {
    this.children = this.children.filter((c) => c !== ch);
    ch.parentElement = null;
  }
  get parentNode() { return this.parentElement; }
  get id() { return this.attrs.id || ""; }
  get type() { return this.attrs.type || "text"; }
  getAttribute(k) { return Object.prototype.hasOwnProperty.call(this.attrs, k) ? this.attrs[k] : null; }
  setAttribute(k, v) { this.attrs[k] = String(v); }
  hasAttribute(k) { return Object.prototype.hasOwnProperty.call(this.attrs, k); }
  getBoundingClientRect() { return this.rect; }
  scrollIntoView() {}
  focus() { this.focused = true; this._doc.activeElement = this; }
  click() { this.clicked++; }
  dispatchEvent(ev) { this.events.push(ev); return true; }
  contains(other) {
    let cur = other;
    while (cur) { if (cur === this) return true; cur = cur.parentElement; }
    return false;
  }
  attachShadow() {
    const sr = new MockEl("shadow-root");
    sr._doc = this._doc;
    this.shadowRoot = sr;
    return sr;
  }
  matchesOne(sel) {
    const s = sel.trim();
    if (!s) return false;
    if (s === "*") return true;
    const tag = this.tagName.toLowerCase();
    if (s === "input:not([type='hidden'])") return tag === "input" && this.type !== "hidden";
    if (s === "input:not([type='hidden']):not([type='password'])") {
      return tag === "input" && this.type !== "hidden" && this.type !== "password";
    }
    if (s === "a[href]") return tag === "a" && this.hasAttribute("href");
    if (s === "div[dir='auto']") return tag === "div" && this.getAttribute("dir") === "auto";
    const attrM = s.match(/^\[([a-z0-9_-]+)(?:='([^']*)')?\]$/i);
    if (attrM) {
      const k = attrM[1], v = attrM[2];
      return v === undefined ? this.hasAttribute(k) : this.getAttribute(k) === v;
    }
    return tag === s.toLowerCase();
  }
  matches(selList) {
    return selList.split(",").some((part) => this.matchesOne(part));
  }
  closest(selList) {
    let cur = this;
    while (cur) {
      if (cur.matches(selList)) return cur;
      cur = cur.parentElement;
    }
    return null;
  }
  querySelectorAll(selList) {
    const out = [];
    const walk = (n) => {
      for (const ch of n.children) {
        if (ch.matches(selList)) out.push(ch);
        walk(ch);
      }
    };
    walk(this);
    return out;
  }
  querySelector(selList) { return this.querySelectorAll(selList)[0] || null; }
}

function buildInstagramDom(cssSalt) {
  const doc = { title: "Instagram • Direct", activeElement: null };
  const bindDoc = (el) => { el._doc = doc; return el; };
  const body = bindDoc(new MockEl("body"));
  const main = bindDoc(new MockEl("main", { class: `xmain_${cssSalt}` }));
  body.appendChild(main);

  const msg1 = bindDoc(new MockEl("div", { role: "listitem", class: `xbub_${cssSalt}_1` }, "Old greeting from yesterday"));
  const msg2 = bindDoc(new MockEl("div", { role: "listitem", class: `xbub_${cssSalt}_2` }, "Hey! Is the blue jacket available?"));
  main.appendChild(msg1);
  main.appendChild(msg2);

  const composer = bindDoc(new MockEl("div", { class: `xcomp_${cssSalt}` }));
  const inputBox = bindDoc(new MockEl("div", {
    id: ":r1a:", /* React generated volatile ID — picker MUST ignore! */
    role: "textbox",
    "aria-label": "Message...",
    contenteditable: "true",
    class: `x1i10hfl_${cssSalt} xjbqb8w_${cssSalt}`,
  }, ""));
  const sendBtn = bindDoc(new MockEl("button", { class: `xsend_${cssSalt}` }, "Send"));
  composer.appendChild(inputBox);
  composer.appendChild(sendBtn);
  main.appendChild(composer);

  doc.body = body;
  doc.documentElement = body;
  doc.querySelectorAll = (s) => body.querySelectorAll(s);
  doc.querySelector = (s) => body.querySelector(s);
  doc.createElement = (t) => bindDoc(new MockEl(t));
  doc.elementFromPoint = () => inputBox;
  return { doc, inputBox, sendBtn, msg2 };
}

function runContentScript(dom) {
  const listeners = new Map();
  let messageHandler = null;
  const ctx = vm.createContext({
    window: {
      innerWidth: 1920,
      innerHeight: 1080,
      scrollBy() {},
      history: { back() {} },
      getComputedStyle: () => ({ display: "block", visibility: "visible", opacity: "1" }),
      addEventListener(ev, fn) { listeners.set(ev, fn); },
      removeEventListener(ev) { listeners.delete(ev); },
      HTMLInputElement: class {},
      HTMLTextAreaElement: class {},
      HTMLSelectElement: class {},
    },
    document: dom.doc,
    location: { href: "https://www.instagram.com/direct/inbox/" },
    MouseEvent: class { constructor(t, o) { this.type = t; Object.assign(this, o); } },
    KeyboardEvent: class { constructor(t, o) { this.type = t; Object.assign(this, o); } },
    InputEvent: class { constructor(t, o) { this.type = t; Object.assign(this, o); } },
    Event: class { constructor(t, o) { this.type = t; Object.assign(this, o); } },
    MutationObserver: class { observe() {} disconnect() {} },
    requestAnimationFrame: (fn) => fn(),
    setTimeout,
    clearTimeout,
    CSS: { escape: (s) => s },
    browser: {
      runtime: {
        onMessage: { addListener(fn) { messageHandler = fn; } },
      },
    },
  });
  ctx.window.window = ctx.window;
  vm.runInContext(contentCode, ctx);
  return { send: (msg) => Promise.resolve(messageHandler(msg)), listeners };
}

/* ---------- Test 1: Picker captures clean Semantic Anchor & survives rotated CSS classes ---------- */
const domV1 = buildInstagramDom("alpha111");
const csV1 = runContentScript(domV1);

const pickPromise = csV1.send({ op: "pick_element", prompt: "Select DM input", timeout_ms: 5000 });
/* Simulate user clicking the input box */
const onClick = csV1.listeners.get("click");
assert.ok(onClick, "picker must register capture click listener");
onClick({ clientX: 50, clientY: 30, preventDefault() {}, stopPropagation() {}, stopImmediatePropagation() {} });
const picked = await pickPromise;

assert.equal(picked.ok, true);
assert.equal(picked.anchor.role, "textbox");
assert.equal(picked.anchor.aria_label, "Message...");
assert.equal(picked.anchor.test_id, "", "must strip React volatile :r1a: id!");
assert.equal(picked.anchor.landmark, "main");
assert.equal(picked.anchor.near_text, "Send");
assert.equal(picked.anchor.contenteditable, true);

/* Now completely rotate EVERY CSS class name on Instagram (`omega999`)! */
const domV2 = buildInstagramDom("omega999");
const csV2 = runContentScript(domV2);

const extRes = await csV2.send({
  op: "anchor_extract",
  anchor: { role: "listitem", landmark: "main", nth: -1 },
});
assert.equal(extRes.ok, true);
assert.equal(extRes.text, "Hey! Is the blue jacket available?");

const typeRes = await csV2.send({
  op: "anchor_type",
  anchor: picked.anchor,
  text: "Yes, still in stock!",
  submit: false,
});
assert.equal(typeRes.ok, true);
assert.equal(domV2.inputBox.textContent, "Yes, still in stock!");

const clickRes = await csV2.send({
  op: "anchor_click",
  anchor: { role: "button", text_hint: "Send", landmark: "main" },
});
assert.equal(clickRes.ok, true);
assert.equal(domV2.sendBtn.clicked, 1);

/* ---------- Test 2: background.js Silent Background Tab Lane (ZERO Focus Steal!) ---------- */
let focusSteals = 0;
let tabActivated = 0;
const fakeTabs = [
  { id: 1, windowId: 10, active: true, status: "complete", title: "My Game Wiki", url: "https://wiki.example.com" },
  { id: 7, windowId: 10, active: false, status: "complete", title: "Instagram", url: "https://www.instagram.com/direct/inbox/" },
];
let nextTabId = 20;
const bgOutbox = [];
let portOnMsg = null;

const bgCtx = vm.createContext({
  console,
  URL,
  setTimeout,
  clearTimeout,
  navigator: { userAgent: "Mozilla/5.0 Gecko/20100101 Firefox/162.0" },
  browser: {
    runtime: {
      getBrowserInfo: async () => ({ name: "Firefox" }),
      connectNative: () => ({
        postMessage: (m) => bgOutbox.push(m),
        onMessage: { addListener: (fn) => { portOnMsg = fn; } },
        onDisconnect: { addListener: () => {} },
      }),
      onInstalled: { addListener: () => {} },
      onStartup: { addListener: () => {} },
    },
    alarms: { create() {}, onAlarm: { addListener() {} } },
    windows: {
      update: async (_id, opts) => { if (opts && opts.focused) focusSteals++; },
    },
    tabs: {
      query: async (q) => {
        if (q && q.active) return fakeTabs.filter((t) => t.active);
        return [...fakeTabs];
      },
      get: async (id) => fakeTabs.find((t) => t.id === id) || null,
      create: async (opts) => {
        if (opts.active) tabActivated++;
        const nt = { id: nextTabId++, windowId: 10, active: Boolean(opts.active), status: "complete", title: "", url: opts.url || "" };
        fakeTabs.push(nt);
        return nt;
      },
      update: async (id, opts) => {
        if (opts && opts.active) tabActivated++;
        const t = fakeTabs.find((x) => x.id === id);
        if (t && opts.url) t.url = opts.url;
        return t;
      },
      sendMessage: async (tabId, msg) => ({ ok: true, routed_tab_id: tabId, op: msg.op }),
      onUpdated: { addListener() {}, removeListener() {} },
    },
    scripting: { executeScript: async () => {} },
  },
});
vm.runInContext(bgCode, bgCtx);
await new Promise((r) => setTimeout(r, 15));

/* Reuse existing background Instagram tab -> returns tab_id=7 with ZERO focus steal! */
bgOutbox.length = 0;
portOnMsg({ id: 10, op: "bg_tab", url: "https://www.instagram.com/direct/inbox/", reuse: true });
await new Promise((r) => setTimeout(r, 15));
assert.equal(bgOutbox[0].ok, true);
assert.equal(bgOutbox[0].tab_id, 7);
assert.equal(bgOutbox[0].reused, true);

/* Open brand-new Claude tab silently in background (`active: false`)! */
bgOutbox.length = 0;
portOnMsg({ id: 11, op: "bg_tab", url: "https://claude.ai/new", reuse: true });
await new Promise((r) => setTimeout(r, 15));
assert.equal(bgOutbox[0].ok, true);
assert.equal(bgOutbox[0].tab_id, 20);
assert.equal(bgOutbox[0].reused, false);

/* Route anchor_extract directly to background tab_id=7 without touching active tab 1! */
bgOutbox.length = 0;
portOnMsg({ id: 12, op: "anchor_extract", tab_id: 7, anchor: { role: "listitem", nth: -1 } });
await new Promise((r) => setTimeout(r, 15));
assert.equal(bgOutbox[0].ok, true);
assert.equal(bgOutbox[0].routed_tab_id, 7);

assert.equal(focusSteals, 0, "background workflow MUST NEVER steal window focus!");
assert.equal(tabActivated, 0, "background workflow MUST NEVER steal active tab!");

/* ---------- Test 3 (M58): Universal W3C Picker Promotion, Visibility Filtering & Title Wait ---------- */
{
  const doc = { title: "Example Domain", activeElement: null };
  const bind = (el) => { el._doc = doc; return el; };
  const body = bind(new MockEl("body"));
  const main = bind(new MockEl("main"));
  body.appendChild(main);

  /* 3a) Nested <path> inside <svg> inside <button aria-label="Like this video"> (YouTube/SPA icon button) */
  const likeBtn = bind(new MockEl("button", { "aria-label": "Like this video" }, ""));
  const svg = bind(new MockEl("svg", {}, ""));
  const pathEl = bind(new MockEl("path", {}, ""));
  svg.appendChild(pathEl);
  likeBtn.appendChild(svg);
  main.appendChild(likeBtn);

  /* 3b) Inner <p> inside ProseMirror/Lexical contenteditable textbox */
  const pmHost = bind(new MockEl("div", {
    role: "textbox",
    "aria-label": "Message Claude",
    contenteditable: "true",
  }, ""));
  const pmPara = bind(new MockEl("p", {}, ""));
  pmHost.appendChild(pmPara);
  main.appendChild(pmHost);

  /* 3c) Hidden ghost "Send" button (visibility:hidden) shadowing real visible "Send" button */
  const ghostDrawer = bind(new MockEl("div", { "aria-hidden": "true" }, ""));
  const ghostSend = bind(new MockEl("button", {}, "Send"));
  ghostSend.style.visibility = "hidden";
  ghostDrawer.appendChild(ghostSend);
  main.appendChild(ghostDrawer);

  const realSend = bind(new MockEl("button", {}, "Send"));
  main.appendChild(realSend);

  let hoveredEl = pathEl;
  doc.body = body;
  doc.documentElement = body;
  doc.querySelectorAll = (s) => body.querySelectorAll(s);
  doc.querySelector = (s) => body.querySelector(s);
  doc.createElement = (t) => bind(new MockEl(t));
  doc.elementFromPoint = () => hoveredEl;
  doc.createRange = () => ({ selectNodeContents() {} });
  doc.execCommand = (cmd, _ui, val) => {
    if (cmd === "insertText" && doc.activeElement) {
      doc.activeElement.textContent = String(val);
      return true;
    }
    return false;
  };

  const listeners = new Map();
  let messageHandler = null;
  const ctx = vm.createContext({
    window: {
      innerWidth: 1920,
      innerHeight: 1080,
      scrollBy() {},
      history: { back() {} },
      getSelection: () => ({ removeAllRanges() {}, addRange() {} }),
      getComputedStyle: (el) => ({
        display: el.style.display || "block",
        visibility: el.style.visibility || "visible",
        opacity: el.style.opacity || "1",
      }),
      addEventListener(ev, fn) { listeners.set(ev, fn); },
      removeEventListener(ev) { listeners.delete(ev); },
      HTMLInputElement: class {},
      HTMLTextAreaElement: class {},
      HTMLSelectElement: class {},
    },
    document: doc,
    location: { href: "https://claude.ai/new" },
    MouseEvent: class { constructor(t, o) { this.type = t; Object.assign(this, o); } },
    KeyboardEvent: class { constructor(t, o) { this.type = t; Object.assign(this, o); } },
    InputEvent: class { constructor(t, o) { this.type = t; Object.assign(this, o); } },
    Event: class { constructor(t, o) { this.type = t; Object.assign(this, o); } },
    MutationObserver: class { observe() {} disconnect() {} },
    requestAnimationFrame: (fn) => fn(),
    setTimeout,
    clearTimeout,
    CSS: { escape: (s) => s },
    browser: { runtime: { onMessage: { addListener(fn) { messageHandler = fn; } } } },
  });
  ctx.window.window = ctx.window;
  vm.runInContext(contentCode, ctx);
  const send = (msg) => Promise.resolve(messageHandler(msg));

  /* Clicking inner <path> promotes to enclosing <button> & anchor_click hits real button */
  hoveredEl = pathEl;
  const p1 = send({ op: "pick_element", prompt: "Like", timeout_ms: 5000 });
  listeners.get("click")({ clientX: 30, clientY: 30, preventDefault() {}, stopPropagation() {}, stopImmediatePropagation() {} });
  const r1 = await p1;
  assert.equal(r1.ok, true);
  assert.equal(r1.anchor.role, "button", "SVG <path> must promote to enclosing <button>");
  assert.equal(r1.anchor.aria_label, "Like this video");
  const c1 = await send({ op: "anchor_click", anchor: r1.anchor });
  assert.equal(c1.ok, true);
  assert.equal(likeBtn.clicked, 1);

  /* Clicking inner <p> inside ProseMirror promotes to contenteditable host & types via insertText */
  hoveredEl = pmPara;
  const p2 = send({ op: "pick_element", prompt: "Prompt", timeout_ms: 5000 });
  listeners.get("click")({ clientX: 30, clientY: 30, preventDefault() {}, stopPropagation() {}, stopImmediatePropagation() {} });
  const r2 = await p2;
  assert.equal(r2.ok, true);
  assert.equal(r2.anchor.role, "textbox");
  assert.equal(r2.anchor.contenteditable, true, "ProseMirror <p> must promote to contenteditable host");
  const t2 = await send({ op: "anchor_type", anchor: r2.anchor, text: "Hello Claude!", submit: false });
  assert.equal(t2.ok, true);
  assert.equal(pmHost.textContent, "Hello Claude!");

  /* Hidden ghost button MUST be skipped so visible "Send" button is clicked */
  const c3 = await send({ op: "anchor_click", anchor: { role: "button", text_hint: "Send", landmark: "main" } });
  assert.equal(c3.ok, true);
  assert.equal(ghostSend.clicked, 0, "hidden ghost button MUST NOT be clicked!");
  assert.equal(realSend.clicked, 1, "visible Send button MUST be clicked!");

  /* wait_calm matches document.title even when body text does not repeat the title */
  const w4 = await send({ op: "wait_calm", needle: "Example Domain", quiet_ms: 10, timeout_ms: 500 });
  assert.equal(w4.ok, true, "wait_calm must match document.title!");
}

/* ---------- Test 4 (C-04): Password, Credit Card & OTP Inputs Strictly Excluded & Never Read ---------- */
{
  const doc = { title: "Secure Sign In & Checkout", activeElement: null };
  const bind = (el) => { el._doc = doc; return el; };
  const body = bind(new MockEl("body"));
  const form = bind(new MockEl("form"));
  body.appendChild(form);

  const userInput = bind(new MockEl("input", {
    type: "text",
    name: "username",
    "aria-label": "Username",
    value: "alice@example.com",
  }));
  const pwInput = bind(new MockEl("input", {
    type: "password",
    name: "password",
    "aria-label": "Password",
    "data-testid": "login-pass",
  }));
  const acPwInput = bind(new MockEl("input", {
    type: "text",
    autocomplete: "section-auth current-password",
    "aria-label": "Account Secret Phrase",
    "data-testid": "ac-pass",
  }));
  const ccNumInput = bind(new MockEl("input", {
    type: "text",
    autocomplete: "section-pay cc-number",
    "aria-label": "Card Number",
    "data-testid": "cc-num",
  }));
  const ccCscInput = bind(new MockEl("input", {
    type: "text",
    autocomplete: "cc-csc",
    "aria-label": "Security Code",
    "data-testid": "cc-csc",
  }));
  const otpInput = bind(new MockEl("input", {
    type: "text",
    autocomplete: "one-time-code",
    "aria-label": "Verification Code",
    "data-testid": "otp-code",
  }));
  const submitBtn = bind(new MockEl("button", {}, "Sign In"));

  let secretValueReads = 0;
  const secrets = [
    [pwInput, "Hunter2!TopSecret"],
    [acPwInput, "MyCurrentPassphrase99"],
    [ccNumInput, "4111-2222-3333-4444"],
    [ccCscInput, "987"],
    [otpInput, "654321"],
  ];
  for (const [el, secretVal] of secrets) {
    Object.defineProperty(el, "value", {
      configurable: true,
      get() {
        secretValueReads++;
        return secretVal;
      },
      set() {
        throw new Error("MUST NEVER mutate sensitive input value!");
      },
    });
  }

  form.appendChild(userInput);
  form.appendChild(pwInput);
  form.appendChild(acPwInput);
  form.appendChild(ccNumInput);
  form.appendChild(ccCscInput);
  form.appendChild(otpInput);
  form.appendChild(submitBtn);

  doc.body = body;
  doc.documentElement = body;
  doc.querySelectorAll = (s) => body.querySelectorAll(s);
  doc.querySelector = (s) => body.querySelector(s);
  doc.createElement = (t) => bind(new MockEl(t));
  doc.elementFromPoint = () => pwInput;

  const cs = runContentScript({ doc });

  /* Focus the password input: observeDom MUST report active_editable=false, redacted=true,
   * exclude ALL sensitive inputs from elements[], and NEVER read any sensitive .value! */
  doc.activeElement = pwInput;
  const obs = await cs.send({ op: "observe" });
  assert.equal(obs.ok, true);
  assert.equal(obs.active_editable, false, "focused password input MUST NOT report active_editable=true!");
  assert.equal(obs.redacted, true, "focused password input MUST report redacted=true!");
  assert.equal(obs.elements.length, 2, "only Username + Sign In should be observed!");
  assert.equal(obs.elements[0].label, "Username");
  assert.equal(obs.elements[0].value, "alice@example.com");
  assert.equal(obs.elements[1].label, "Sign In");

  const obsJson = JSON.stringify(obs);
  for (const [, secretVal] of secrets) {
    assert.equal(obsJson.includes(secretVal), false, `observeDom leaked secret: ${secretVal}`);
  }

  /* type on focused password input MUST fail with redacted=true (isEditableEl=false) */
  const typePw = await cs.send({ op: "type", elem: 0, text: "overwrite", submit: false });
  assert.equal(typePw.ok, false, "typing into focused password input must be rejected!");
  assert.equal(typePw.redacted, true);

  /* anchor_extract on every sensitive input MUST fail, emit redacted=true / empty text, and NEVER read .value */
  for (const anchor of [
    { role: "textbox", aria_label: "Password" },
    { test_id: "login-pass" },
    { test_id: "ac-pass" },
    { aria_label: "Card Number" },
    { test_id: "cc-csc" },
    { test_id: "otp-code" },
  ]) {
    const ext = await cs.send({ op: "anchor_extract", anchor });
    assert.equal(ext.ok, false, `anchor_extract must fail for sensitive anchor ${JSON.stringify(anchor)}`);
    assert.equal(ext.redacted, true, `anchor_extract must emit redacted=true for ${JSON.stringify(anchor)}`);
    assert.equal(ext.text, "", `anchor_extract must emit empty text for ${JSON.stringify(anchor)}`);
  }

  /* anchor_type on sensitive input MUST also fail */
  const atPw = await cs.send({ op: "anchor_type", anchor: { test_id: "cc-num" }, text: "0000" });
  assert.equal(atPw.ok, false, "anchor_type must refuse sensitive credit-card input");

  /* Wild-Rose picker on password input MUST refuse to anchor it */
  const pickPw = cs.send({ op: "pick_element", prompt: "Pick", timeout_ms: 5000 });
  cs.listeners.get("click")({ clientX: 30, clientY: 30, preventDefault() {}, stopPropagation() {}, stopImmediatePropagation() {} });
  const pickedPw = await pickPw;
  assert.equal(pickedPw.ok, false, "element picker must refuse password inputs!");

  assert.equal(secretValueReads, 0, "sensitive input .value getter MUST NEVER be read even once!");
}

/* ---------- Test 5 (C-01): WS Fallback Requires Auth Token & Native Host Provisioning ---------- */
{
  function createBgHarness({ nativeFails = false, initialStorage = {} } = {}) {
    const store = { ...initialStorage };
    const wsConnections = [];
    const storageListeners = [];
    let runtimeOnMsg = null;
    let nativeDisconnect = null;
    let nativeOnMsg = null;
    const nativeOutbox = [];

    class FakeWebSocket {
      static CONNECTING = 0;
      static OPEN = 1;
      static CLOSING = 2;
      static CLOSED = 3;
      constructor(url) {
        this.url = url;
        this.readyState = FakeWebSocket.OPEN;
        this.sent = [];
        this.closed = false;
        this.listeners = new Map();
        wsConnections.push(this);
      }
      addEventListener(ev, fn) { this.listeners.set(ev, fn); }
      send(data) { this.sent.push(data); }
      close() {
        this.closed = true;
        this.readyState = FakeWebSocket.CLOSED;
      }
      emit(ev, payload) {
        const fn = this.listeners.get(ev);
        if (fn) return fn(payload);
      }
    }

    const ctx = vm.createContext({
      console,
      URL,
      encodeURIComponent,
      WebSocket: FakeWebSocket,
      setTimeout,
      clearTimeout,
      navigator: { userAgent: "Mozilla/5.0 Chrome/135.0.0.0" },
      chrome: {
        storage: {
          local: {
            get: async (k) => (typeof k === "string" ? { [k]: store[k] } : { ...store }),
            set: async (obj) => {
              const changes = {};
              for (const [k, v] of Object.entries(obj)) {
                changes[k] = { oldValue: store[k], newValue: v };
                store[k] = v;
              }
              for (const fn of storageListeners) fn(changes, "local");
            },
            remove: async (k) => {
              delete store[k];
            },
          },
          onChanged: { addListener: (fn) => storageListeners.push(fn) },
        },
        runtime: {
          connectNative: () => {
            if (nativeFails) throw new Error("native host not installed");
            return {
              postMessage: (m) => nativeOutbox.push(m),
              onMessage: { addListener: (fn) => { nativeOnMsg = fn; } },
              onDisconnect: { addListener: (fn) => { nativeDisconnect = fn; } },
            };
          },
          onMessage: { addListener: (fn) => { runtimeOnMsg = fn; } },
          onInstalled: { addListener: () => {} },
          onStartup: { addListener: () => {} },
        },
        alarms: { create() {}, onAlarm: { addListener() {} } },
        tabs: {
          query: async () => [],
          onUpdated: { addListener() {}, removeListener() {} },
        },
        scripting: { executeScript: async () => {} },
      },
    });
    vm.runInContext(bgCode, ctx);
    return {
      store,
      wsConnections,
      nativeOutbox,
      triggerNativeDisconnect: () => nativeDisconnect && nativeDisconnect(),
      emitNativeMessage: (m) => nativeOnMsg && nativeOnMsg(m),
      sendPopupMessage: (msg, sender = {}) => new Promise((resolve) => {
        const handled = runtimeOnMsg(msg, sender, resolve);
        if (!handled) resolve({ unhandled: true });
      }),
    };
  }

  /* 5a) Native messaging unavailable & NO stored pairing token -> MUST NEVER open unauthenticated WS! */
  const hNoTok = createBgHarness({ nativeFails: true, initialStorage: {} });
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(hNoTok.wsConnections.length, 0, "WS fallback MUST NEVER connect without a pairing token!");

  /* Content script MUST NOT be able to invoke popup pairing handlers */
  const fromTab = await hNoTok.sendPopupMessage(
    { type: "rosie_pair_set", token: "a".repeat(64) },
    { tab: { id: 99 } }
  );
  assert.equal(fromTab.unhandled, true, "content script must not be allowed to set pairing token!");
  assert.equal(hNoTok.wsConnections.length, 0);

  /* 5b) User pastes valid 64-char hex token in popup -> WS connects WITH ?token= and hello token! */
  const tokHex = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
  const pairRes = await hNoTok.sendPopupMessage({ type: "rosie_pair_set", token: tokHex });
  assert.equal(pairRes.ok, true);
  await new Promise((r) => setTimeout(r, 20));
  assert.ok(hNoTok.wsConnections.length >= 1, "WS fallback must connect once valid token is stored");
  const sock = hNoTok.wsConnections[hNoTok.wsConnections.length - 1];
  assert.equal(sock.url, `ws://127.0.0.1:7879/bridge?token=${tokHex}`);
  await sock.emit("open");
  assert.equal(sock.sent.length, 1);
  const hello = JSON.parse(sock.sent[0]);
  assert.equal(hello.event, "hello");
  assert.equal(hello.token, tokHex);

  /* Clearing token via popup removes stored token and closes WS socket */
  const clrRes = await hNoTok.sendPopupMessage({ type: "rosie_pair_clear" });
  assert.equal(clrRes.ok, true);
  assert.equal(hNoTok.store.rosieBridgeToken, undefined);
  assert.equal(sock.closed, true);

  /* 5c) Native host provisions pairing token over stdio -> persisted in storage, used ONLY if native drops */
  const hNat = createBgHarness({ nativeFails: false, initialStorage: {} });
  await new Promise((r) => setTimeout(r, 15));
  assert.equal(hNat.wsConnections.length, 0, "native messaging active -> must not open WS fallback");
  const provTok = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";
  hNat.emitNativeMessage({ event: "pair_token", token: provTok });
  await new Promise((r) => setTimeout(r, 15));
  assert.equal(hNat.store.rosieBridgeToken, provTok);
  assert.equal(hNat.wsConnections.length, 0, "WS must remain closed while nativePort is active");

  /* Once native disconnects, WS fallback reconnects using the native-provisioned token */
  hNat.triggerNativeDisconnect();
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(hNat.wsConnections.length, 1);
  assert.equal(hNat.wsConnections[0].url, `ws://127.0.0.1:7879/bridge?token=${provTok}`);
}

console.log("PASS: MV3 Extension v3 E2E (Rotating CSS Anchors + Wild-Rose Picker + Silent BG Tab Lane + M58 W3C + C-01 Auth + C-04 Password Redaction)");
