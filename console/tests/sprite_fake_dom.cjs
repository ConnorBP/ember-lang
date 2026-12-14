// sprite_fake_dom.cjs: a small fake DOM and a fake editor ext for node tests of the sprite panel (ide_sprite_ui.js).
// It is not a browser: it has just what the panel touches (elements with bubbling events, focus, rects, a recording
// 2D context, controllable timers) plus makeExt(), which wraps the REAL EP.Lex.Highlighter and EP.History so that
// ext.apply, ext.undo and ext.peek behave like the editor's (one history step per apply, the trimmed diff in the edit
// event, emitted synchronously). Usage: const env = makeEnv(); vm.createContext(env.global); load scripts; makeExt(env, EP, text).
// ASCII only.
'use strict';

function makeEnv() {
  const timers = [], rafs = [];
  let tid = 0, now = 0;
  const doc = { _els: [] };
  const win = {};                       // the vm global: window === this object
  const G = win;
  G.window = G;
  G.performance = { now: () => now };
  G.devicePixelRatio = 1;
  G.innerWidth = 1000; G.innerHeight = 800;
  G.setTimeout = (fn, ms) => { const id = ++tid; timers.push({ id, fn, at: now + (ms || 0), every: 0 }); return id; };
  G.setInterval = (fn, ms) => { const id = ++tid; timers.push({ id, fn, at: now + ms, every: ms }); return id; };
  G.clearTimeout = (id) => { const i = timers.findIndex((t) => t.id === id); if (i >= 0) timers.splice(i, 1); };
  G.clearInterval = G.clearTimeout;
  G.requestAnimationFrame = (fn) => { const id = ++tid; rafs.push({ id, fn }); return id; };
  G.cancelAnimationFrame = (id) => { const i = rafs.findIndex((t) => t.id === id); if (i >= 0) rafs.splice(i, 1); };
  G.matchMedia = (q) => ({ matches: !!env.coarse && /coarse/.test(q), addEventListener() {}, removeEventListener() {} });
  G.getComputedStyle = (e) => ({
    backgroundColor: e && e._bg ? e._bg : 'rgb(10, 20, 30)',
    getPropertyValue: (n) => (env.tokens && env.tokens[n]) || '',
  });
  const winL = {};
  G.addEventListener = (t, f) => { (winL[t] = winL[t] || []).push(f); };
  G.removeEventListener = () => {};
  G.fireWindow = (t, ev) => (winL[t] || []).forEach((f) => f(ev || {}));

  function runTimers(ms) {                              // advance the clock; timeouts due are run, intervals repeat
    const end = now + ms;
    for (;;) {
      let best = null;
      for (const t of timers) if (t.at <= end && (!best || t.at < best.at)) best = t;
      if (!best) break;
      now = Math.max(now, best.at);
      if (best.every) best.at += best.every; else timers.splice(timers.indexOf(best), 1);
      best.fn();
    }
    now = end;
  }
  function flushRaf() { const q = rafs.splice(0); q.forEach((r) => r.fn(now)); return q.length; }

  class Event {
    constructor(type, init) {
      this.type = type; this.bubbles = true; this.cancelable = true; this.defaultPrevented = false; this._stop = false;
      Object.assign(this, init || {});
    }
    preventDefault() { this.defaultPrevented = true; }
    stopPropagation() { this._stop = true; }
  }

  class Node {
    constructor(tag) {
      this.tagName = String(tag).toUpperCase(); this.children = []; this.parentNode = null; this._attrs = {}; this._l = {};
      this._text = ''; this.className = ''; this.hidden = false; this.disabled = false; this.tabIndex = -1; this.value = '';
      this.checked = false; this.type = ''; this.name = ''; this.id = ''; this.width = 300; this.height = 150;
      this.clientWidth = 0; this.clientHeight = 0; this.rect = { left: 0, top: 0, width: 0, height: 0 };
      this.ownerDocument = document; this.readOnly = false; this.selectionStart = 0; this.selectionEnd = 0;
      this.classList = {
        add: (c) => { const a = this.className.split(' ').filter(Boolean); if (a.indexOf(c) < 0) a.push(c); this.className = a.join(' '); },
        remove: (c) => { this.className = this.className.split(' ').filter((x) => x && x !== c).join(' '); },
        contains: (c) => this.className.split(' ').indexOf(c) >= 0,
      };
      this.captured = new Set();
      if (this.tagName === 'CANVAS') this._ctx = makeCtx();
    }
    get firstChild() { return this.children[0] || null; }
    get lastChild() { return this.children[this.children.length - 1] || null; }
    get textContent() { return this.children.length ? this.children.map((c) => c.textContent).join('') : this._text; }
    set textContent(v) { this.children.forEach((c) => { c.parentNode = null; }); this.children = []; this._text = String(v); }
    appendChild(c) { if (c.parentNode) c.parentNode.removeChild(c); c.parentNode = this; this.children.push(c); return c; }
    removeChild(c) { const i = this.children.indexOf(c); if (i >= 0) { this.children.splice(i, 1); c.parentNode = null; } return c; }
    setAttribute(k, v) { this._attrs[k] = String(v); if (k === 'id') this.id = String(v); if (k === 'class') this.className = String(v); }
    getAttribute(k) { return k in this._attrs ? this._attrs[k] : null; }
    hasAttribute(k) { return k in this._attrs; }
    addEventListener(t, f) { (this._l[t] = this._l[t] || []).push(f); }
    removeEventListener(t, f) { const a = this._l[t]; if (a) { const i = a.indexOf(f); if (i >= 0) a.splice(i, 1); } }
    dispatchEvent(ev) {
      ev.target = ev.target || this;
      for (let n = this; n && !ev._stop; n = n.parentNode) {
        ev.currentTarget = n;
        (n._l[ev.type] || []).slice().forEach((f) => f.call(n, ev));
        if (!ev.bubbles) break;
      }
      return !ev.defaultPrevented;
    }
    contains(n) { for (; n; n = n.parentNode) if (n === this) return true; return false; }
    closest(sel) { for (let n = this; n; n = n.parentNode) if (sel[0] === '.' && n.classList && n.classList.contains(sel.slice(1))) return n; return null; }
    focus() {
      if (document.activeElement === this) return;
      const old = document.activeElement;
      if (old && old !== document.body) { old.dispatchEvent(new Event('focusout', { relatedTarget: this })); }
      document.activeElement = this;
      this.dispatchEvent(new Event('focusin', { relatedTarget: old }));
    }
    blur() {
      if (document.activeElement !== this) return;
      this.dispatchEvent(new Event('focusout', { relatedTarget: null }));
      document.activeElement = document.body;
    }
    getBoundingClientRect() { return { left: this.rect.left, top: this.rect.top, width: this.rect.width, height: this.rect.height, right: this.rect.left + this.rect.width, bottom: this.rect.top + this.rect.height }; }
    setPointerCapture(id) { this.captured.add(id); }
    releasePointerCapture(id) { this.captured.delete(id); }
    // textarea helpers
    setSelectionRange(a, b) { this.selectionStart = a; this.selectionEnd = b === undefined ? a : b; }
    setRangeText(t, s, e) { this.value = this.value.slice(0, s) + t + this.value.slice(e); }
    // find helpers for tests
    all(pred, out) { out = out || []; if (pred(this)) out.push(this); this.children.forEach((c) => c.all(pred, out)); return out; }
    byClass(c) { return this.all((n) => n.classList.contains(c)); }
  }

  function makeCtx() {
    const log = { fillRect: 0, strokeRect: 0, clearRect: 0, calls: 0, fills: [] };
    const c = { log };
    ['fillRect', 'strokeRect', 'clearRect'].forEach((m) => { c[m] = (...a) => { log[m]++; log.calls++; if (m === 'fillRect') log.fills.push([c.fillStyle, ...a]); }; });
    ['beginPath', 'moveTo', 'lineTo', 'stroke', 'setLineDash', 'setTransform', 'save', 'restore', 'fill'].forEach((m) => { c[m] = () => { log.calls++; }; });
    return c;
  }
  Node.prototype.getContext = function () { return this._ctx || null; };

  const document = {
    body: null, head: null, documentElement: null, activeElement: null,
    createElement: (t) => new Node(t),
    getElementById: (id) => { const f = (n) => { if (n.id === id) return n; for (const c of n.children) { const r = f(c); if (r) return r; } return null; }; return f(document.body) || f(document.documentElement); },
    addEventListener() {}, removeEventListener() {},
  };
  document.documentElement = new Node('html');
  document.body = new Node('body');
  document.documentElement.appendChild(document.body);
  document.activeElement = document.body;
  G.document = document;
  G.Event = Event;

  const env = { global: G, document, Node, Event, runTimers, flushRaf, tokens: null, coarse: false, timers, rafs, now: () => now };
  return env;
}

// the fake editor ext on the real highlighter and history. The page gets: .wrap (.editor-wrap), .ta, .ext, .log
function makeExt(env, EP, text, opts) {
  opts = opts || {};
  const doc = env.document, N = env.Node;
  const wrap = new N('div'); wrap.className = 'editor-wrap'; doc.body.appendChild(wrap);
  const view = new N('div'); wrap.appendChild(view);
  const ta = new N('textarea'); view.appendChild(ta);
  const layer = new N('div'); view.appendChild(layer);
  ta.value = text; ta.clientWidth = 600; ta.clientHeight = 400;
  const hl = new EP.Lex.Highlighter(); hl.update(text);
  const h = EP.History.create(text);
  let version = 0, dirty = false;
  const handlers = { edit: [], caret: [], scroll: [], blur: [], keydown: [], beforeinput: [], buffer: [] };
  const log = { applies: [], reveals: [], undos: 0, redos: 0, compiles: 0, logs: [] };
  function emit(type, ev) {
    const l = handlers[type].slice().sort((a, b) => (b.prio - a.prio) || (a.seq - b.seq));
    for (const e of l) if (e.fn(ev) === true && type === 'keydown') return true;
    return false;
  }
  function touch() { version++; dirty = true; }
  function flush() { if (dirty) { hl.update(ta.value); dirty = false; } }
  const ext = {
    ta, view, layer, lex: hl,
    get version() { return version; },
    on(type, fn, prio) { if (!handlers[type]) throw new Error('unknown editor event ' + type); handlers[type].push({ fn, prio: prio || 0, seq: handlers[type].length }); },
    flush,
    lineStarts() { flush(); return hl.starts(); },
    metrics() { return { sx: 0, sy: 0, cw: ta.clientWidth, ch: ta.clientHeight }; },
    caretRect(off) { flush(); const st = hl.starts(); let L = 0; while (L + 1 < st.length && st[L + 1] <= off) L++; return { x: 0, y: L * 16, h: 16 }; },
    reveal(off) { log.reveals.push(off); },
    apply(start, end, t, selStart, selEnd, kind) {
      log.applies.push({ start, end, text: t, selStart, selEnd, kind });
      if (ta.readOnly) return;
      const before = { start: ta.selectionStart, end: ta.selectionEnd };
      if (selStart === undefined) selStart = start + t.length;
      if (selEnd === undefined) selEnd = selStart;
      ta.setRangeText(t, start, end);
      ta.setSelectionRange(selStart, selEnd);
      touch();
      if (opts.focusOnApply) ta.focus();
      if (!h.record(kind || 'cmd', ta.value, before, { start: selStart, end: selEnd }, env.now())) return;
      const d = h.lastDiff;
      emit('edit', { at: d.at, del: d.del, ins: d.ins, kind: kind || 'cmd' });
    },
    undo() { return step(false); }, redo() { return step(true); },
    canUndo() { return h.canUndo(); }, canRedo() { return h.canRedo(); },
    peek(redo) { return ta.value === h.text ? h.peek(!!redo) : null; },
  };
  function step(redo) {
    if (ta.readOnly) return false;
    const s = redo ? h.redo() : h.undo();
    if (!s) return false;
    const put = redo ? s.ins : s.del, gone = redo ? s.del : s.ins;
    ta.setRangeText(put, s.at, s.at + (redo ? s.del.length : s.ins.length));
    touch();
    if (redo) log.redos++; else log.undos++;
    emit('edit', { at: s.at, del: gone, ins: put, kind: redo ? 'redo' : 'undo' });
    return true;
  }
  // a foreign edit: typed text (kind 'type'), through the same history
  function typeAt(at, del, ins) { ext.apply(at, at + del, ins, at + ins.length, at + ins.length, 'type'); }
  function setBuffer(t) { ta.value = t; hl.update(t); dirty = false; touch(); emit('buffer', null); }
  return { wrap, view, ta, layer, ext, hl, h, log, emit, typeAt, setBuffer, handlers };
}

module.exports = { makeEnv, makeExt };
