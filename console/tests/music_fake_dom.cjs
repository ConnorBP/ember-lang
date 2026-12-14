// music_fake_dom.cjs: a small fake DOM for the node tests of the Music panel (ide_music.js). Its name is its own, so it
// cannot collide with the sprite editor's sprite_fake_dom.cjs.
// It is not a browser: it keeps a tree, attributes, listeners and a recording canvas context, which is all the
// panel needs. Everything that could parse markup (innerHTML and friends) throws, so a test fails if the panel
// ever uses it. Listeners are tracked in one registry, so a test can assert that none are left after destroy().
'use strict';

function createDom() {
  const registry = new Set();          // live listeners: {t, ty, fn}
  const doc = { _l: [], hidden: false, activeElement: null, execLog: [], execResult: true };
  const win = {};

  function addL(t, ty, fn) { const rec = { t: t, ty: ty, fn: fn }; t._l.push(rec); registry.add(rec); }
  function removeL(t, ty, fn) {
    for (let i = 0; i < t._l.length; i++) {
      if (t._l[i].ty === ty && t._l[i].fn === fn) { registry.delete(t._l[i]); t._l.splice(i, 1); return; }
    }
  }

  class Ctx2d {
    constructor() { this.fills = []; this.texts = []; this.strokes = 0; this.fillStyle = ''; this.strokeStyle = ''; this.globalAlpha = 1; this.font = ''; }
    setTransform() {}
    fillRect(x, y, w, h) { this.fills.push({ x: x, y: y, w: w, h: h, style: this.fillStyle, alpha: this.globalAlpha }); }
    strokeRect() { this.strokes++; }
    fillText(t, x, y) { this.texts.push({ t: String(t), x: x, y: y, style: this.fillStyle }); }
    reset() { this.fills = []; this.texts = []; this.strokes = 0; }
  }

  class El {
    constructor(tag) {
      this.tagName = String(tag).toUpperCase();
      this.ownerDocument = doc;
      this.children = [];
      this.parentNode = null;
      this._attrs = {};
      this._l = [];
      this._text = '';
      this.className = '';
      this.style = {};
      this.hidden = false;
      this.disabled = false;
      this.checked = false;
      this.type = '';
      this.title = '';
      this.tabIndex = -1;
      this.scrollLeft = 0;
      this.clientWidth = 0;
      this._value = '';
      this._valueSet = false;
      if (this.tagName === 'CANVAS') this._ctx = new Ctx2d();
    }
    get firstChild() { return this.children.length ? this.children[0] : null; }
    get textContent() { return this.children.length ? this.children.map((c) => c.textContent).join('') : this._text; }
    set textContent(v) { this.children.forEach((c) => { c.parentNode = null; }); this.children = []; this._text = String(v); }
    get value() {
      if (this.tagName === 'SELECT') {
        if (this._valueSet) return this._value;
        return this.children.length ? this.children[0].value : '';
      }
      return this._value;
    }
    set value(v) {
      v = String(v);
      if (this.tagName === 'SELECT') {
        this._valueSet = true;
        this._value = this.children.some((c) => c.value === v) ? v : '';
      } else this._value = v;
    }
    get innerHTML() { throw new Error('innerHTML was read'); }
    set innerHTML(v) { throw new Error('innerHTML was written'); }
    get outerHTML() { throw new Error('outerHTML was read'); }
    set outerHTML(v) { throw new Error('outerHTML was written'); }
    insertAdjacentHTML() { throw new Error('insertAdjacentHTML was called'); }
    appendChild(c) {
      if (c.parentNode) c.parentNode.removeChild(c);
      c.parentNode = this; this.children.push(c); this._text = ''; return c;
    }
    removeChild(c) {
      const i = this.children.indexOf(c);
      if (i < 0) throw new Error('removeChild: not a child');
      this.children.splice(i, 1); c.parentNode = null; return c;
    }
    contains(n) { for (; n; n = n.parentNode) if (n === this) return true; return false; }
    setAttribute(k, v) { this._attrs[k] = String(v); }
    getAttribute(k) { return Object.prototype.hasOwnProperty.call(this._attrs, k) ? this._attrs[k] : null; }
    removeAttribute(k) { delete this._attrs[k]; }
    addEventListener(ty, fn) { addL(this, ty, fn); }
    removeEventListener(ty, fn) { removeL(this, ty, fn); }
    focus() { doc.activeElement = this; }
    select() { this._selected = true; }
    getBoundingClientRect() { return { left: 0, top: 0, width: 0, height: 0 }; }
    getContext(k) { return k === '2d' ? this._ctx : null; }
  }

  doc.createElement = function (tag) { return new El(tag); };
  doc.addEventListener = function (ty, fn) { addL(doc, ty, fn); };
  doc.removeEventListener = function (ty, fn) { removeL(doc, ty, fn); };
  doc.execCommand = function (c) { doc.execLog.push(c); return doc.execResult; };
  doc.defaultView = win;
  doc.parentNode = null;

  // ---- the window: requestAnimationFrame is a queue the test drives by hand ----
  const rafQ = [];
  let rafId = 0;
  win.requestAnimationFrame = function (fn) { rafQ.push({ id: ++rafId, fn: fn }); return rafId; };
  win.cancelAnimationFrame = function (id) { const i = rafQ.findIndex((r) => r.id === id); if (i >= 0) rafQ.splice(i, 1); };
  win.getComputedStyle = function () {
    const tokens = win._tokens || { '--text': '#202020', '--accent': '#d4401c', '--ed-bg': '#f6f7f9', '--mono': 'monospace' };
    return { getPropertyValue: (n) => tokens[n] || '' };
  };
  win.matchMedia = function (q) { return { matches: !!(win._coarse && /coarse/.test(q)) }; };
  win.devicePixelRatio = 1;
  win.navigator = { clipboard: null };

  function fire(target, type, props) {
    const ev = Object.assign({ type: type, target: target, defaultPrevented: false, propagationStopped: false,
      preventDefault() { this.defaultPrevented = true; }, stopPropagation() { this.propagationStopped = true; } }, props || {});
    for (let n = target; n && !ev.propagationStopped; n = n.parentNode) {          // a stopped event reaches no further node
      ev.currentTarget = n;
      (n._l || []).slice().forEach((r) => { if (r.ty === type) r.fn.call(n, ev); });
    }
    return ev;
  }
  // run the frame callbacks queued right now with timestamp ts; returns how many ran
  function frame(ts) {
    const q = rafQ.splice(0, rafQ.length);
    q.forEach((r) => r.fn(ts));
    return q.length;
  }
  function findAll(root, pred, out) {
    out = out || [];
    if (pred(root)) out.push(root);
    root.children.forEach((c) => findAll(c, pred, out));
    return out;
  }
  function find(root, pred) { return findAll(root, pred)[0] || null; }
  function byClass(root, cls) { return findAll(root, (e) => (' ' + e.className + ' ').indexOf(' ' + cls + ' ') >= 0); }
  function button(root, text) { return find(root, (e) => e.tagName === 'BUTTON' && e.textContent === text); }
  // the control inside the label <span class="mk-fl">text</span>
  function labelled(root, text) {
    const lab = find(root, (e) => e.tagName === 'LABEL' && e.children.length && e.children[0].textContent === text);
    return lab ? lab.children[1] : null;
  }
  // a checkbox whose label text is text
  function checkbox(root, text) {
    const lab = find(root, (e) => e.tagName === 'LABEL' && e.children.length === 2 && e.children[1].textContent === text && e.children[0].tagName === 'INPUT');
    return lab ? lab.children[0] : null;
  }

  return {
    document: doc, window: win, El: El, fire: fire, frame: frame, findAll: findAll, find: find, byClass: byClass, button: button,
    labelled: labelled, checkbox: checkbox,
    pendingFrames: () => rafQ.length,
    listenerCount: () => registry.size,
    docListenerCount: () => doc._l.length,
    newEl: (tag) => new El(tag)
  };
}

module.exports = { createDom };
