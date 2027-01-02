/* EP.SpriteUI: the lazy pixel-editor panel for sprite(r"""...""", id) blocks (docs/planning/plan_SPRITE_EDITOR.md 2.7, 2.9,
 * 2.10, 3). It is loaded on first use by the hook part in ide_sprite.js, builds its DOM on the first open and reuses it.
 *
 * The cart text stays the only truth. Every finished operation (a stroke, a fill, a flip, ...) is compared with the text
 * and written with exactly one ext.apply(bodyStart, bodyEnd, newBody, open, open, 'sprite') call, so each operation is one
 * undo step and the usual live reload runs. A new sprite is one ext.apply(at, at, text, end, end, 'sprite-new').
 *
 * Page rules (3.9): no HTML strings anywhere (every cart-derived string goes through textContent, title or an aria
 * attribute or the canvas), class names come from the fixed lists below, inline styles are numeric px only, and nothing here
 * touches the DOM or a timer at load time. Classic script, ASCII only. */
(function () {
  'use strict';
  var win = window;
  var EP = (win.EP = win.EP || {});

  var CLEAR = 255, MAX_DIM = 32;
  var GREY_A = '#9a9a9a', GREY_B = '#c8c8c8';             // the clear checker: fixed neutral greys (2.10)
  var TOOLS = [['pen', 'Pen', 'P'], ['erase', 'Erase', 'X'], ['fill', 'Fill', 'G'], ['line', 'Line', 'L'], ['rect', 'Rect', 'R'], ['pick', 'Pick', 'I']];
  var DEF_NAMES = ['0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'];

  // ---- small helpers -------------------------------------------------------------------------------------------------
  function now() { return win.performance && win.performance.now ? win.performance.now() : Date.now(); }
  function clamp(v, lo, hi) { return v < lo ? lo : v > hi ? hi : v; }
  function S() { return EP.Sprite; }
  function leadOf(s) { var i = 0; while (i < s.length && (s.charCodeAt(i) === 32 || s.charCodeAt(i) === 9)) i++; return s.slice(0, i); }

  // ---- state (one panel per page) ---------------------------------------------------------------------------------------
  var st = null;                 // created by the first open()
  var hooked = null;             // the ext whose edit and buffer events this panel listens to

  function newState() {
    return {
      ext: null, opts: null, doc: null, opener: null, how: '',
      built: false, open: false, closing: false,
      root: null, els: {}, tools: {}, swatches: [], editBtns: [],
      block: null, g: null, snap: null, op: null, info: null, bad: false, ro: false,
      line: 0, idText: '',
      tool: 'pen', prevTool: 'pen', color: 10, filled: false, mx: false, my: false, gridOn: true,
      zoom: 8, ox: 0, oy: 0, sw: 0, sh: 0, dpr: 1, hover: null, cur: { on: false, x: 0, y: 0 },
      pal: [], names: DEF_NAMES.slice(), tok: { text: '#888888', accent: '#d4401c', bg: '#ffffff' },
      pointers: new Map(), gest: null, pan: null, lp: null, deadPid: -1,
      note: '', hoverText: '', chip: '', shownStatus: null, lastAnnounce: 0,
      writing: false, stepping: false, raf: 0, timers: { desc: 0, tick: 0, focus: 0, cursor: 0 },
      needFit: false, whKey: '', pvG: null, pvBg: null, bodyNl: 0,
      form: null, formOpen: false, hadBlock: false,
      stats: { openMs: 0, describeMs: 0, formMs: 0, drawMs: 0, writeMs: 0, syncMs: 0 }
    };
  }

  // ---- DOM building -----------------------------------------------------------------------------------------------------
  function el(tag, cls, text) {
    var e = st.doc.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined && text !== null) e.textContent = text;
    return e;
  }
  function button(cls, text, label, onclick) {
    var b = el('button', cls, text);
    b.type = 'button';
    if (label) b.setAttribute('aria-label', label);
    if (onclick) b.addEventListener('click', onclick);
    return b;
  }
  function numInput(cls, label) {
    var i = el('input', cls);
    i.type = 'number';
    i.setAttribute('inputmode', 'numeric');
    i.setAttribute('aria-label', label);
    return i;
  }
  function clearKids(n) { while (n.firstChild) n.removeChild(n.firstChild); }

  function build() {
    var E = st.els, doc = st.doc, i;
    var root = el('div', 'ide-spr');
    root.setAttribute('role', 'dialog');
    root.setAttribute('aria-label', 'Sprite editor');
    root.tabIndex = -1;
    root.hidden = true;
    st.root = root;

    // header
    var head = el('div', 'ide-spr-head');
    E.title = el('span', 'ide-spr-title', '');
    E.newBtn = button('ide-spr-btn', 'New', 'New sprite', function () { if (st.ro) return; if (st.opts.newSprite) { close('tab'); st.opts.newSprite(); } else showForm(); });
    E.closeBtn = button('ide-spr-btn', 'Close', 'Close the sprite editor', function () { close('user'); });
    head.appendChild(E.title); head.appendChild(E.newBtn); head.appendChild(E.closeBtn);
    root.appendChild(head);

    // tools row
    var tools = el('div', 'ide-spr-tools');
    tools.setAttribute('role', 'toolbar');
    tools.setAttribute('aria-label', 'Sprite tools');
    function addTool(key, text, label, fn, edits) {
      var b = button('ide-spr-btn', text, label, fn);
      st.tools[key] = b;
      if (edits) st.editBtns.push(b);
      tools.appendChild(b);
      return b;
    }
    function sep() { var s = el('span', 'ide-spr-sep'); s.setAttribute('aria-hidden', 'true'); tools.appendChild(s); }
    TOOLS.forEach(function (t) {
      var b = addTool('tool-' + t[0], t[1], t[1] + ' tool (' + t[2] + ')', function () { setTool(t[0]); }, true);
      b.setAttribute('aria-pressed', 'false');
    });
    addTool('filled', 'Filled', 'Filled rectangle on or off', function () { st.filled = !st.filled; refreshButtons(); say('filled rectangle ' + (st.filled ? 'on' : 'off')); }, false).setAttribute('aria-pressed', 'false');
    sep();
    addTool('mx', 'Mirror X', 'Mirror drawing in x (M)', function () { toggleMirror(false); }, false).setAttribute('aria-pressed', 'false');
    addTool('my', 'Mirror Y', 'Mirror drawing in y (Shift+M)', function () { toggleMirror(true); }, false).setAttribute('aria-pressed', 'false');
    sep();
    addTool('fliph', 'Flip H', 'Flip horizontally (H)', function () { doFlip('h'); }, true);
    addTool('flipv', 'Flip V', 'Flip vertically (V)', function () { doFlip('v'); }, true);
    addTool('rot', 'Rotate', 'Rotate 90 degrees clockwise (T)', function () { doRotate(); }, true);
    sep();
    addTool('shl', '<', 'Shift left', function () { doShift(-1, 0); }, true);
    addTool('shr', '>', 'Shift right', function () { doShift(1, 0); }, true);
    addTool('shu', '^', 'Shift up', function () { doShift(0, -1); }, true);
    addTool('shd', 'v', 'Shift down', function () { doShift(0, 1); }, true);
    sep();
    addTool('grid', 'Grid', 'Grid on or off (#)', function () { toggleGrid(); }, false).setAttribute('aria-pressed', 'true');
    addTool('zout', '-', 'Zoom out', function () { zoomBy(-1); }, false);
    E.zoomText = el('span', 'ide-spr-zoom', 'Zoom');
    tools.appendChild(E.zoomText);
    addTool('zin', '+', 'Zoom in', function () { zoomBy(1); }, false);
    root.appendChild(tools);

    // main: stage + side
    var main = el('div', 'ide-spr-main');
    var stage = el('div', 'ide-spr-stage');
    var cv = el('canvas', 'ide-spr-cv');
    cv.tabIndex = 0;
    cv.setAttribute('role', 'application');
    cv.setAttribute('aria-roledescription', 'pixel canvas');
    cv.setAttribute('aria-label', 'Sprite');
    stage.appendChild(cv);
    var side = el('div', 'ide-spr-side');
    E.pv1 = el('canvas', 'ide-spr-pv'); E.pv1.setAttribute('aria-hidden', 'true');
    E.pv4 = el('canvas', 'ide-spr-pv'); E.pv4.setAttribute('aria-hidden', 'true');
    E.pvBg = el('select', 'ide-spr-sel');
    E.pvBg.setAttribute('aria-label', 'Preview background');
    var o0 = el('option', '', 'checker'); o0.value = 'checker'; E.pvBg.appendChild(o0);
    for (i = 0; i < 16; i++) { var o = el('option', '', i.toString(16)); o.value = String(i); E.pvBg.appendChild(o); }
    E.pvBg.addEventListener('change', function () { schedule(); });
    side.appendChild(E.pv1); side.appendChild(E.pv4); side.appendChild(E.pvBg);
    main.appendChild(stage); main.appendChild(side);
    root.appendChild(main);
    E.stage = stage; E.cv = cv;

    // palette
    var pal = el('div', 'ide-spr-pal');
    pal.setAttribute('role', 'toolbar');
    pal.setAttribute('aria-label', 'Colours');
    for (i = 0; i < 16; i++) {
      (function (n) {
        var b = button('sw-btn pal-' + n, null, 'Colour ' + n.toString(16), function () { setColor(n); });
        b.appendChild(el('b', '', n.toString(16)));
        b.appendChild(el('small', '', ''));
        b.setAttribute('aria-pressed', 'false');
        st.swatches.push(b);
        pal.appendChild(b);
      })(i);
    }
    var clr = button('sw-btn ide-spr-clear', null, 'Clear (transparent)', function () { setColor(CLEAR); });
    clr.appendChild(el('b', '', '.'));
    clr.appendChild(el('small', '', 'CLEAR'));
    clr.setAttribute('aria-pressed', 'false');
    st.swatches.push(clr);
    pal.appendChild(clr);
    E.cur = el('span', 'ide-spr-cur', '');
    pal.appendChild(E.cur);
    root.appendChild(pal);

    // footer
    var foot = el('div', 'ide-spr-foot');
    E.wIn = numInput('ide-spr-num', 'Width'); E.hIn = numInput('ide-spr-num', 'Height');
    E.resizeBtn = button('ide-spr-btn', 'Resize', 'Resize the sprite (crop or extend from the top left)', function () { doResize(); });
    E.clearBtn = button('ide-spr-btn', 'Clear', 'Clear every pixel', function () { doClear(); });
    E.undoBtn = button('ide-spr-btn', 'Undo', 'Undo this sprite change', function () { doStep(false); });
    E.redoBtn = button('ide-spr-btn', 'Redo', 'Redo this sprite change', function () { doStep(true); });
    E.padBtn = button('ide-spr-btn ide-spr-pad', '', 'Pad rows', function () { doPad(); });
    E.padBtn.hidden = true;
    E.status = el('p', 'ide-spr-status', '');
    E.status.setAttribute('aria-live', 'polite');
    foot.appendChild(E.wIn); foot.appendChild(el('span', 'ide-spr-x', 'x')); foot.appendChild(E.hIn); foot.appendChild(E.resizeBtn);
    foot.appendChild(E.clearBtn); foot.appendChild(E.undoBtn); foot.appendChild(E.redoBtn); foot.appendChild(E.padBtn);
    foot.appendChild(E.status);
    st.editBtns.push(E.resizeBtn, E.clearBtn);
    root.appendChild(foot);

    buildForm();
    root.appendChild(st.form.el);

    wire();
  }

  function buildForm() {
    var F = { el: null }, f = el('form', 'ide-spr-new');
    f.setAttribute('novalidate', '');
    f.hidden = true;
    F.head = el('h3', 'ide-spr-newh', 'New sprite'); F.head.tabIndex = -1;
    f.appendChild(F.head);
    function field(text, input) { var l = el('label', 'ide-spr-field'); l.appendChild(el('span', '', text)); l.appendChild(input); f.appendChild(l); return l; }
    F.w = numInput('ide-spr-num', 'Width'); F.h = numInput('ide-spr-num', 'Height'); F.id = numInput('ide-spr-num', 'Sprite id');
    field('W', F.w); field('H', F.h);
    var presets = el('div', 'ide-spr-presets');
    [['8x8', 8, 8], ['16x16', 16, 16], ['32x32', 32, 32]].forEach(function (p) {
      presets.appendChild(button('ide-spr-btn', p[0], 'Size ' + p[0], function () { F.w.value = String(p[1]); F.h.value = String(p[2]); replan(); }));
    });
    F.same = button('ide-spr-btn', 'same as this sprite', null, function () { if (st.g) { F.w.value = String(st.g.w); F.h.value = String(st.g.h); replan(); } });
    presets.appendChild(F.same);
    f.appendChild(presets);
    field('Id', F.id);
    F.fill = el('select', 'ide-spr-sel');
    F.fill.setAttribute('aria-label', 'Fill');
    var oc = el('option', '', 'clear'); oc.value = String(CLEAR); F.fill.appendChild(oc);
    for (var i = 0; i < 16; i++) { var o = el('option', '', ''); o.value = String(i); F.fill.appendChild(o); }
    field('Fill', F.fill);
    F.where = el('fieldset', 'ide-spr-where');
    F.where.setAttribute('role', 'radiogroup');
    F.where.setAttribute('aria-label', 'Where to insert');
    f.appendChild(F.where);
    F.notes = el('p', 'ide-spr-notes');
    F.notes.setAttribute('aria-live', 'polite');
    f.appendChild(F.notes);
    var row = el('div', 'ide-spr-formbtns');
    F.create = el('button', 'ide-spr-btn ide-spr-create', 'Create');
    F.create.type = 'submit';
    F.cancel = button('ide-spr-btn', 'Cancel', 'Cancel', function () { cancelForm(); });
    row.appendChild(F.create); row.appendChild(F.cancel);
    f.appendChild(row);
    F.el = f;
    F.plan = null; F.text = ''; F.idx = null; F.blocks = null; F.used = null; F.off = 0; F.where_ = '';
    st.form = F;
    f.addEventListener('submit', function (ev) { ev.preventDefault(); if (F.create.disabled) return; createSprite(); });
    f.addEventListener('keydown', function (ev) {
      if (ev.key === 'Escape') { ev.preventDefault(); ev.stopPropagation(); cancelForm(); }
    });
    [F.w, F.h, F.id].forEach(function (i) { i.addEventListener('input', replan); });
    F.fill.addEventListener('change', replan);
  }

  function wire() {
    var root = st.root, E = st.els, cv = E.cv;
    root.addEventListener('keydown', onKey);
    // a click on a panel button must not move focus off the canvas (3.1 focus guard); inputs and selects keep theirs
    function keepFocus(ev) {
      var n = ev.target;
      while (n && n !== root) {
        if (n.tagName === 'BUTTON') { ev.preventDefault(); return; }
        if (n.tagName === 'INPUT' || n.tagName === 'SELECT') return;
        n = n.parentNode;
      }
    }
    root.addEventListener('pointerdown', keepFocus);
    root.addEventListener('mousedown', keepFocus);
    // a click on a blank panel area focuses the tabindex -1 root: hand the keyboard to the canvas so arrows and keys work
    root.addEventListener('focusin', function (ev) {
      if (ev.target === root && st.open && !st.closing && !st.formOpen && !st.bad && st.g) focusMain();
    });
    root.addEventListener('focusout', function (ev) {
      if (!st.open || st.closing || ev.relatedTarget) return;
      if (st.timers.focus) return;
      st.timers.focus = win.requestAnimationFrame(function () { st.timers.focus = 0; if (st.open && !st.closing) refocus(true); });
    });
    cv.addEventListener('pointerdown', onPointerDown);
    cv.addEventListener('pointermove', onPointerMove);
    cv.addEventListener('pointerup', onPointerUp);
    cv.addEventListener('pointercancel', onPointerCancel);
    cv.addEventListener('lostpointercapture', onPointerCancel);
    cv.addEventListener('pointerleave', function () { st.hover = null; st.hoverText = ''; refreshStatus(); schedule(); });
    cv.addEventListener('contextmenu', function (ev) { ev.preventDefault(); });
    cv.addEventListener('wheel', onWheel, { passive: false });
    E.wIn.addEventListener('keydown', onFieldKey); E.hIn.addEventListener('keydown', onFieldKey);
    if (win.ResizeObserver) { try { new win.ResizeObserver(function () { if (st.open) { fitCanvas(); if (st.fitted && st.g) fitZoom(); schedule(); } }).observe(E.stage); } catch (e) { /* no observer: the window resize listener covers it */ } }
    win.addEventListener('resize', function () { if (st && st.open) { fitCanvas(); if (st.fitted && st.g) fitZoom(); schedule(); } });
    // theme tokens are read again when the theme changes (2.10)
    var de = st.doc.documentElement;
    if (win.MutationObserver && de) { try { new win.MutationObserver(function () { readTokens(); schedule(); }).observe(de, { attributes: true, attributeFilter: ['data-theme'] }); } catch (e2) { /* optional */ } }
    if (win.matchMedia) {
      try { var mq = win.matchMedia('(prefers-color-scheme: dark)'); if (mq && mq.addEventListener) mq.addEventListener('change', function () { readTokens(); schedule(); }); } catch (e3) { /* optional */ }
    }
  }
  function onFieldKey(ev) { if (ev.key === 'Escape') onKey(ev); }

  // ---- tokens, palette --------------------------------------------------------------------------------------------------
  function readTokens() {
    if (!st || !st.root || !win.getComputedStyle) return;
    var cs = win.getComputedStyle(st.root);
    function tok(name, def) { var v = cs && cs.getPropertyValue ? String(cs.getPropertyValue(name) || '').trim() : ''; return v || def; }
    st.tok = { text: tok('--ed-text', st.tok.text), accent: tok('--accent', st.tok.accent), bg: tok('--ed-bg', st.tok.bg) };
  }
  function rgbOf(css) {
    var m = /rgba?\(\s*(\d+)[ ,]+(\d+)[ ,]+(\d+)/.exec(css || '');
    return m ? 'rgb(' + m[1] + ',' + m[2] + ',' + m[3] + ')' : '#808080';
  }
  function loadPalette() {
    var p = st.opts && st.opts.palette ? st.opts.palette() : null, i;
    st.pal = [];
    if (p && p.names && p.names.length >= 16) st.names = p.names.slice(0, 16); else st.names = DEF_NAMES.slice();
    if (p && p.rgba && p.rgba.length >= 64) {
      for (i = 0; i < 16; i++) st.pal.push('rgb(' + p.rgba[i * 4] + ',' + p.rgba[i * 4 + 1] + ',' + p.rgba[i * 4 + 2] + ')');
    } else {
      for (i = 0; i < 16; i++) {                                     // the module is not loaded: read the swatch classes once
        var cs = win.getComputedStyle ? win.getComputedStyle(st.swatches[i]) : null;
        st.pal.push(rgbOf(cs ? cs.backgroundColor : ''));
      }
    }
    st.pvG = null;                                       // the palette may have changed: repaint the previews
    for (i = 0; i < 16; i++) {
      var b = st.swatches[i], nm = st.names[i] || '';
      b.lastChild.textContent = nm;
      b.setAttribute('aria-label', 'Colour ' + i.toString(16) + ' ' + nm);
    }
    var F = st.form;
    for (i = 0; i < 16; i++) F.fill.children[i + 1].textContent = i.toString(16) + ' ' + (st.names[i] || '');
  }
  function colourName(v) { return v === CLEAR ? 'clear' : v.toString(16) + ' ' + (st.names[v] || ''); }

  // ---- view: fit, zoom, pan ---------------------------------------------------------------------------------------------
  function fitCanvas() {
    var E = st.els, sw = E.stage.clientWidth || 0, sh = E.stage.clientHeight || 0;
    if (!sw && !sh) return;                              // the stage is hidden (form or repair mode): keep the last measure
    st.sw = sw; st.sh = sh;
    st.dpr = Math.min(win.devicePixelRatio || 1, 2);
    E.cv.width = Math.max(1, Math.round(sw * st.dpr));
    E.cv.height = Math.max(1, Math.round(sh * st.dpr));
    if (st.needFit && st.g) { fitZoom(); return; }        // a zoom fit was asked for while the stage had no size
    clampView();
  }
  function fitZoom() {
    if (!st.g) return;
    var sw = st.sw || 256, sh = st.sh || 256;
    st.needFit = !st.sw || !st.sh;
    st.zoom = clamp(Math.floor(Math.min(sw / st.g.w, sh / st.g.h)), 1, 32);
    st.ox = st.oy = 0;
    st.centre = true; st.fitted = true;                 // until the user zooms: a stage that settles after the open (or is resized) refits it
    clampView();
  }
  function clampView() {
    if (!st.g) return;
    var w = st.g.w * st.zoom, h = st.g.h * st.zoom, z = st.zoom;
    if (st.centre || w <= st.sw) st.ox = Math.round((st.sw - w) / 2); else st.ox = clamp(st.ox, -(w - z), st.sw - z);
    if (st.centre || h <= st.sh) st.oy = Math.round((st.sh - h) / 2); else st.oy = clamp(st.oy, -(h - z), st.sh - z);
    if (w > st.sw || h > st.sh) st.centre = false;
    if (st.centre) { st.ox = Math.round((st.sw - w) / 2); st.oy = Math.round((st.sh - h) / 2); }
  }
  function zoomAt(nz, px, py) {                       // keep the sprite point under (px, py) fixed
    nz = clamp(nz, 1, 32);
    if (nz === st.zoom) return;
    var u = (px - st.ox) / st.zoom, v = (py - st.oy) / st.zoom;
    st.zoom = nz; st.fitted = false;
    st.centre = false;
    st.ox = px - u * nz; st.oy = py - v * nz;
    clampView();
    refreshButtons(); schedule();
  }
  function zoomBy(d) {
    var px = st.sw / 2, py = st.sh / 2;
    if (st.cur.on && st.g) { px = st.ox + (st.cur.x + 0.5) * st.zoom; py = st.oy + (st.cur.y + 0.5) * st.zoom; }
    zoomAt(st.zoom + d, px, py);
  }
  function ensureVisible(x, y) {
    var z = st.zoom, l = st.ox + x * z, t = st.oy + y * z, moved = false;
    if (l < 0) { st.ox -= l; moved = true; } else if (l + z > st.sw) { st.ox -= l + z - st.sw; moved = true; }
    if (t < 0) { st.oy -= t; moved = true; } else if (t + z > st.sh) { st.oy -= t + z - st.sh; moved = true; }
    if (moved) { st.centre = false; clampView(); }
  }

  // ---- drawing ----------------------------------------------------------------------------------------------------------
  function schedule() { if (!st || st.raf || !st.open) return; st.raf = win.requestAnimationFrame(function () { st.raf = 0; draw(); }); }
  function checker(c, x, y, z) {
    var h = z / 2;
    c.fillStyle = GREY_A; c.fillRect(x, y, z, z);
    if (z >= 2) { c.fillStyle = GREY_B; c.fillRect(x + h, y, h, h); c.fillRect(x, y + h, h, h); }
  }
  function draw() {
    if (!st || !st.open || !st.g || st.bad) return;
    var t0 = now(), cv = st.els.cv, c = cv.getContext('2d');
    if (!c) return;
    var g = st.g, z = st.zoom, ox = st.ox, oy = st.oy, sw = st.sw, sh = st.sh, w = g.w, h = g.h, x, y;
    c.setTransform(st.dpr, 0, 0, st.dpr, 0, 0);
    c.clearRect(0, 0, sw, sh);
    var x0 = Math.max(0, Math.floor(-ox / z)), x1 = Math.min(w, Math.ceil((sw - ox) / z));
    var y0 = Math.max(0, Math.floor(-oy / z)), y1 = Math.min(h, Math.ceil((sh - oy) / z));
    for (y = y0; y < y1; y++) {
      for (x = x0; x < x1; x++) {
        var v = g.px[y * w + x];
        if (v === CLEAR) checker(c, ox + x * z, oy + y * z, z);
        else { c.fillStyle = st.pal[v] || '#808080'; c.fillRect(ox + x * z, oy + y * z, z, z); }
      }
    }
    if (st.gridOn && z >= 6) {
      c.strokeStyle = st.tok.text; c.lineWidth = 1;
      for (x = x0; x <= x1; x++) { c.globalAlpha = x % 8 === 0 ? 0.5 : 0.25; c.beginPath(); c.moveTo(ox + x * z + 0.5, Math.max(0, oy)); c.lineTo(ox + x * z + 0.5, Math.min(sh, oy + h * z)); c.stroke(); }
      for (y = y0; y <= y1; y++) { c.globalAlpha = y % 8 === 0 ? 0.5 : 0.25; c.beginPath(); c.moveTo(Math.max(0, ox), oy + y * z + 0.5); c.lineTo(Math.min(sw, ox + w * z), oy + y * z + 0.5); c.stroke(); }
      c.globalAlpha = 1;
    }
    c.strokeStyle = st.tok.accent; c.lineWidth = 1;
    c.strokeRect(ox - 0.5, oy - 0.5, w * z + 1, h * z + 1);
    if (st.mx || st.my) {
      c.setLineDash([4, 3]);
      if (st.mx) { c.beginPath(); c.moveTo(ox + (w * z) / 2, oy); c.lineTo(ox + (w * z) / 2, oy + h * z); c.stroke(); }
      if (st.my) { c.beginPath(); c.moveTo(ox, oy + (h * z) / 2); c.lineTo(ox + w * z, oy + (h * z) / 2); c.stroke(); }
      c.setLineDash([]);
    }
    if (st.hover && st.hover.x >= 0 && st.hover.y >= 0 && st.hover.x < w && st.hover.y < h) {
      c.strokeStyle = st.tok.text; c.lineWidth = 1;
      c.strokeRect(ox + st.hover.x * z + 0.5, oy + st.hover.y * z + 0.5, z - 1, z - 1);
    }
    if (st.cur.on) {
      var cx = ox + st.cur.x * z, cy = oy + st.cur.y * z;
      c.strokeStyle = st.tok.accent; c.lineWidth = 2; c.strokeRect(cx + 1, cy + 1, z - 2, z - 2);
      if (z >= 5) { c.lineWidth = 1; c.strokeStyle = '#000000'; c.strokeRect(cx + 2.5, cy + 2.5, z - 5, z - 5); c.strokeStyle = '#ffffff'; c.strokeRect(cx + 3.5, cy + 3.5, z - 7, z - 7); }
    }
    var bgv = st.els.pvBg.value;
    if (st.pvG !== g || st.pvBg !== bgv) {               // the previews change only with the grid or their background
      drawPreview(st.els.pv1, 1);
      drawPreview(st.els.pv4, 4);
      st.pvG = g; st.pvBg = bgv;
    }
    st.stats.drawMs = now() - t0;
  }
  function drawPreview(pv, k) {
    var g = st.g, c;
    if (pv.width !== g.w * k) pv.width = g.w * k;
    if (pv.height !== g.h * k) pv.height = g.h * k;
    c = pv.getContext('2d');
    if (!c) return;
    var bg = st.els.pvBg.value, x, y;
    for (y = 0; y < g.h; y++) {
      for (x = 0; x < g.w; x++) {
        var v = g.px[y * g.w + x];
        if (v === CLEAR) {
          if (bg === 'checker' || bg === '' || bg === undefined) checker(c, x * k, y * k, k);
          else { c.fillStyle = st.pal[Number(bg)] || '#808080'; c.fillRect(x * k, y * k, k, k); }
        } else { c.fillStyle = st.pal[v] || '#808080'; c.fillRect(x * k, y * k, k, k); }
      }
    }
  }

  // ---- status, title, buttons -------------------------------------------------------------------------------------------
  function say(msg) { st.note = msg; st.hoverText = ''; refreshStatus(); }
  function refreshStatus() {
    var main = st.hoverText || st.note, text = main + (st.chip ? (main ? '  |  ' : '') + st.chip : '');
    if (st.shownStatus !== text) { st.shownStatus = text; st.els.status.textContent = text; }
  }
  function tick() {
    var s = st.opts && st.opts.status ? st.opts.status() : null;
    st.chip = s && s.chip ? String(s.chip) : '';
    refreshStatus();
    refreshUndo();
  }
  function lineText() { return st.line ? String(st.line) : '?'; }
  function updateTitle() {
    var E = st.els;
    if (st.formOpen && !st.block) { E.title.textContent = 'New sprite'; return; }
    if (!st.block || !st.g) { E.title.textContent = st.block ? 'sprite ' + st.idText + ' (cannot open)' : ''; return; }
    var size = st.g.w + 'x' + st.g.h, info = st.info, t;
    if (!info) t = 'sprite ' + st.idText + ' ' + size + ' - line ' + lineText();
    else {
      var idp = info.id < 0 ? info.idText + ' id ?' : String(info.id) + (info.name ? ' ' + info.name : '');
      if (info.id >= 64) t = 'sprite: id ' + info.id + ' out of range 0..63 ' + size + ' - line ' + lineText() + (info.fn ? ' in ' + info.fn : '');
      else t = 'sprite ' + idp + ' ' + size + ' - line ' + lineText() + (info.fn ? ' in ' + info.fn : '');
    }
    if (info && info.dupLine) t += ' - also defined at ' + (info.dupPath ? info.dupPath + ' ' : '') + 'line ' + info.dupLine;
    E.title.textContent = t;
    var who = info && info.id >= 0 ? String(info.id) : st.idText;
    E.cv.setAttribute('aria-label', 'Sprite ' + who + ', ' + st.g.w + ' by ' + st.g.h + ' pixels. Arrows move, Space paints, 0-9 and a-f pick colours, Esc closes.');
  }
  function refreshButtons() {
    var T = st.tools, E = st.els, i;
    TOOLS.forEach(function (t) { T['tool-' + t[0]].setAttribute('aria-pressed', st.tool === t[0] ? 'true' : 'false'); });
    T.filled.setAttribute('aria-pressed', st.filled ? 'true' : 'false');
    T.mx.setAttribute('aria-pressed', st.mx ? 'true' : 'false');
    T.my.setAttribute('aria-pressed', st.my ? 'true' : 'false');
    T.grid.setAttribute('aria-pressed', st.gridOn ? 'true' : 'false');
    for (i = 0; i < 16; i++) st.swatches[i].setAttribute('aria-pressed', st.color === i ? 'true' : 'false');
    st.swatches[16].setAttribute('aria-pressed', st.color === CLEAR ? 'true' : 'false');
    E.cur.textContent = colourName(st.color);
    E.zoomText.textContent = st.zoom + 'x';
    var square = !!st.g && st.g.w === st.g.h;
    T.rot.disabled = !!st.ro || !st.g || !square;
    T.rot.setAttribute('aria-disabled', T.rot.disabled ? 'true' : 'false');
    if (st.g) {                                          // the size fields follow the grid only when its size changed
      var wh = st.g.w + 'x' + st.g.h;
      if (st.whKey !== wh) { st.whKey = wh; E.wIn.value = String(st.g.w); E.hIn.value = String(st.g.h); }
    }
    refreshUndo();
  }
  function readOnlyText() { return 'read-only: ' + ((st.ext.ta.dataset && st.ext.ta.dataset.readOnlyReason) || 'no game is loaded'); }
  function setReadOnly(on) {
    st.ro = !!on;
    st.editBtns.forEach(function (b) { b.disabled = st.ro; });
    st.els.newBtn.disabled = st.ro;
    st.els.wIn.disabled = st.ro; st.els.hIn.disabled = st.ro;
    if (st.ro) say(readOnlyText());
  }
  function refreshUndo() {
    var E = st.els, ext = st.ext, b = st.block, u = false, r = false;
    if (ext && ext.peek && b && !st.bad && !st.ro) {
      var p = ext.peek(false), q = ext.peek(true);
      u = !!p && p.kind === 'sprite' && b.body[0] <= p.at && p.at <= b.body[1];
      r = !!q && q.kind === 'sprite' && b.body[0] <= q.at && q.at <= b.body[1];
    }
    if (E.undoBtn.disabled !== !u) E.undoBtn.disabled = !u;
    if (E.redoBtn.disabled !== !r) E.redoBtn.disabled = !r;
  }
  function setTool(t) {
    if (st.op) cancelOp();
    if (t !== 'pick') st.prevTool = t;
    st.tool = t;
    refreshButtons();
    say('tool ' + t);
    schedule();
  }
  function setColor(v) { st.color = v; refreshButtons(); say('colour ' + colourName(v)); }
  function toggleMirror(yAxis) { if (yAxis) st.my = !st.my; else st.mx = !st.mx; refreshButtons(); say('mirror ' + (yAxis ? 'y ' : 'x ') + ((yAxis ? st.my : st.mx) ? 'on' : 'off')); schedule(); }
  function toggleGrid() { st.gridOn = !st.gridOn; refreshButtons(); say('grid ' + (st.gridOn ? 'on' : 'off')); schedule(); }

  // ---- operations: snapshot, preview, commit ----------------------------------------------------------------------------
  function cancelOp() {
    if (st.snap) st.g = st.snap;
    st.snap = null; st.op = null;
    schedule();
  }
  function colourFor(tool) { return tool === 'erase' ? CLEAR : st.color; }
  function mirrored(pts) { return st.mx || st.my ? S().mirror(pts, st.g.w, st.g.h, st.mx, st.my) : pts; }
  function inGrid(p) { return !!p && !!st.g && p.x >= 0 && p.y >= 0 && p.x < st.g.w && p.y < st.g.h; }
  function pickAt(p) {
    var v = S().get(st.g, p.x, p.y);
    if (v < 0) return;
    setColor(v);
    if (st.tool === 'pick') { st.tool = st.prevTool || 'pen'; refreshButtons(); }
  }
  function beginOp(tool, p, shift, kbd) {
    if (st.ro || !st.g) return;
    st.snap = S().clone(st.g);
    st.op = { tool: tool, start: p, last: p, shift: !!shift, kbd: !!kbd };
    if (tool === 'pen' || tool === 'erase') { st.g = S().paint(st.g, mirrored([[p.x, p.y]]), colourFor(tool)); }
    else if (tool === 'line' || tool === 'rect') previewShape(p);
    schedule();
  }
  function previewShape(p) {
    var op = st.op, pts = op.tool === 'line' ? S().line(op.start.x, op.start.y, p.x, p.y) : S().rect(op.start.x, op.start.y, p.x, p.y, st.filled || op.shift);
    st.g = S().paint(st.snap, mirrored(pts), st.color);
  }
  function moveOp(p) {
    var op = st.op;
    if (!op) return;
    if (op.tool === 'pen' || op.tool === 'erase') {
      if (p.x === op.last.x && p.y === op.last.y) return;
      st.g = S().paint(st.g, mirrored(S().line(op.last.x, op.last.y, p.x, p.y)), colourFor(op.tool));
    } else if (op.tool === 'line' || op.tool === 'rect') previewShape(p);
    op.last = p;
    schedule();
  }
  function endOp(p, shift) {
    var op = st.op;
    if (!op) return;
    var tool = op.tool;
    if (tool === 'pen' || tool === 'erase') { if (p) moveOp(p); }
    else if (tool === 'line' || tool === 'rect') { if (p) { op.last = p; if (shift) op.shift = true; previewShape(p); } }
    else if (tool === 'fill') {
      if (inGrid(p)) {
        var g = st.snap, global = !!(shift || op.shift), seeds = mirrored([[p.x, p.y]]);
        for (var i = 0; i < seeds.length; i++) g = S().flood(g, seeds[i][0], seeds[i][1], st.color, global);
        st.g = g;
      } else st.g = st.snap;
    } else if (tool === 'pick') { st.g = st.snap; if (inGrid(p)) pickAt(p); st.snap = null; st.op = null; schedule(); return; }
    var out = st.g;
    st.snap = null; st.op = null;
    commit(out);
  }
  function immediate(fn) { if (st.ro || !st.g || st.bad) return; if (st.op) cancelOp(); var g2 = fn(st.g); if (g2) commit(g2); }
  function doFlip(axis) { immediate(function (g) { return axis === 'h' ? S().flipH(g) : S().flipV(g); }); }
  function doRotate() {
    if (!st.g) return;
    if (st.g.w !== st.g.h) { say('Rotate needs a square sprite'); return; }
    immediate(function (g) { return S().rot90(g); });
  }
  function doShift(dx, dy) { immediate(function (g) { return S().shift(g, dx, dy); }); }
  function doClear() { immediate(function (g) { return S().make(g.w, g.h, CLEAR); }); }
  function doResize() {
    var E = st.els, ws = E.wIn.value.trim(), hs = E.hIn.value.trim();
    if (!/^\d+$/.test(ws) || !/^\d+$/.test(hs) || Number(ws) < 1 || Number(ws) > MAX_DIM || Number(hs) < 1 || Number(hs) > MAX_DIM) { say('W and H must be whole numbers from 1 to 32'); return; }
    immediate(function (g) { return S().resize(g, Number(ws), Number(hs)); });
  }
  function doStep(redo) {
    if (st.ro || !st.ext) return;
    if (st.op) cancelOp();
    var ext = st.ext;
    if ((redo ? st.els.redoBtn : st.els.undoBtn).disabled) return;
    st.stepping = true;
    try { if (redo) ext.redo(); else ext.undo(); } finally { st.stepping = false; }
    refocus(false);
  }

  // one write per finished operation (2.4)
  function commit(g2) {
    var ext = st.ext, b = st.block, t0 = now();
    if (!b || st.ro || ext.ta.readOnly) { resyncGrid(); return; }
    var text = ext.ta.value, wb = S().writeBack(text, b, g2);
    if (wb === null) { st.g = g2; schedule(); return; }
    if (wb.error) { say(wb.error); resyncGrid(); return; }
    st.g = g2;
    var before = text;
    st.writing = true;
    try { ext.apply(wb.start, wb.end, wb.text, b.open, b.open, 'sprite'); } finally { st.writing = false; }
    ext.flush();
    if (ext.ta.value === before) { resyncGrid(); say('the text was not changed'); return; }   // the editor refused the edit
    if (st.open && st.block) {
      var msg = wb.reformatted ? 'reformatted sprite ' + idLabel() + ' to one row per line' : 'written';
      var note = st.info && !st.info.stale ? S()._x.litNote(st.info.fn, st.info.lit) : '';
      say(note || msg);
    }
    refocus(false);
    refreshUndo();
    st.stats.writeMs = now() - t0;
  }
  function idLabel() { return st.info && st.info.id >= 0 ? String(st.info.id) : st.idText; }
  function resyncGrid() {                              // put the grid back from the text
    if (!st.block) return;
    var p = S().parse(st.ext.ta.value.slice(st.block.body[0], st.block.body[1]));
    if (p.ok) { st.g = { w: p.w, h: p.h, px: p.px }; refreshButtons(); schedule(); }
  }
  // focus guard (3.1): after a commit or an undo the textarea may have taken focus
  function refocus(force) {
    var d = st.doc;
    if (force || !st.root.contains(d.activeElement)) focusMain();
  }
  function focusMain() {
    if (st.formOpen) { focusForm(); return; }
    if (st.bad) { st.els.closeBtn.focus(); return; }
    try { st.els.cv.focus({ preventScroll: true }); } catch (e2) { st.els.cv.focus(); }
  }

  // ---- pointer input (3.3, 3.4, 3.7) ------------------------------------------------------------------------------------
  function cellOf(ev) {
    var r = st.els.cv.getBoundingClientRect();
    return { x: Math.floor((ev.clientX - r.left - st.ox) / st.zoom), y: Math.floor((ev.clientY - r.top - st.oy) / st.zoom), px: ev.clientX - r.left, py: ev.clientY - r.top };
  }
  function hoverReadout(p, ev) {
    if (ev && ev.pointerType === 'touch') { st.hover = null; st.hoverText = ''; return; }
    if (inGrid(p)) {
      st.hover = { x: p.x, y: p.y };
      var v = S().get(st.g, p.x, p.y);
      st.hoverText = 'x ' + p.x + ' y ' + p.y + ' - ' + colourName(v);
    } else { st.hover = null; st.hoverText = ''; }
    refreshStatus();
  }
  function gestureState() {
    var a = [], it = st.pointers.values(), n = it.next();
    while (!n.done && a.length < 2) { a.push(n.value); n = it.next(); }
    var mx = (a[0].x + (a[1] ? a[1].x : a[0].x)) / 2, my = (a[0].y + (a[1] ? a[1].y : a[0].y)) / 2;
    var d = a[1] ? Math.hypot(a[1].x - a[0].x, a[1].y - a[0].y) : 0;
    return { n: st.pointers.size, mx: mx, my: my, dist: d, z: st.zoom };
  }
  function clearLongPress() { if (st.lp) { win.clearTimeout(st.lp.timer); st.lp = null; } }
  function onPointerDown(ev) {
    var cv = st.els.cv;
    if (!st.g || st.bad) return;
    cv.focus({ preventScroll: true });
    try { if (cv.setPointerCapture) cv.setPointerCapture(ev.pointerId); } catch (e) { /* a synthetic event has no active pointer */ }
    st.pointers.set(ev.pointerId, { x: ev.clientX, y: ev.clientY });
    var p = cellOf(ev);
    if (st.pointers.size >= 2) {                        // a second finger: cancel the stroke, then pinch and pan
      cancelOp(); clearLongPress();
      st.gest = gestureState();
      ev.preventDefault();
      return;
    }
    if (st.gest) return;
    ev.preventDefault();
    if (ev.button === 1) { st.pan = { id: ev.pointerId, x: ev.clientX, y: ev.clientY, ox: st.ox, oy: st.oy }; return; }
    if (ev.button === 2 || ev.altKey) { if (inGrid(p)) pickAt(p); return; }
    if (ev.button > 2) return;
    st.cur.on = false;
    hoverReadout(p, ev);
    if (st.op && st.op.kbd) cancelOp();
    if (ev.pointerType === 'touch' || ev.pointerType === 'pen') {
      st.lp = { id: ev.pointerId, x: ev.clientX, y: ev.clientY, timer: 0 };
      st.lp.timer = win.setTimeout(function () {         // a long press picks the colour under the finger
        var q = st.lp; st.lp = null;
        if (!q || !st.pointers.has(q.id)) return;
        cancelOp(); st.deadPid = q.id;
        var pp = st.pointers.get(q.id), r = st.els.cv.getBoundingClientRect();
        var c = { x: Math.floor((pp.x - r.left - st.ox) / st.zoom), y: Math.floor((pp.y - r.top - st.oy) / st.zoom) };
        if (inGrid(c)) pickAt(c);
      }, 450);
    }
    st.deadPid = -1;
    beginOp(st.tool, p, ev.shiftKey, false);
  }
  function onPointerMove(ev) {
    if (!st.g || st.bad) return;
    var ptr = st.pointers.get(ev.pointerId);
    if (ptr) { ptr.x = ev.clientX; ptr.y = ev.clientY; }
    if (st.lp && st.lp.id === ev.pointerId && Math.hypot(ev.clientX - st.lp.x, ev.clientY - st.lp.y) >= 8) clearLongPress();
    var p = cellOf(ev);
    if (st.gest && st.pointers.size >= 1) {
      var g = gestureState();
      if (g.n !== st.gest.n) { st.gest = g; return; }   // the pointer count changed: new baseline
      if (g.n >= 2 && st.gest.dist > 0) {
        var r = st.els.cv.getBoundingClientRect(), nz = clamp(Math.round(st.gest.z * g.dist / st.gest.dist), 1, 32);
        zoomAt(nz, g.mx - r.left, g.my - r.top);
      }
      st.ox += g.mx - st.gest.mx; st.oy += g.my - st.gest.my;
      st.centre = false; clampView();
      st.gest.mx = g.mx; st.gest.my = g.my;
      schedule();
      return;
    }
    if (st.pan && st.pan.id === ev.pointerId) {
      st.ox = st.pan.ox + (ev.clientX - st.pan.x); st.oy = st.pan.oy + (ev.clientY - st.pan.y);
      st.centre = false; clampView(); schedule();
      return;
    }
    var h0 = st.hover;
    hoverReadout(p, ev);
    if (st.op && ptr && st.deadPid !== ev.pointerId) moveOp(p);
    var h1 = st.hover;
    if ((h0 ? h0.x + ',' + h0.y : '') !== (h1 ? h1.x + ',' + h1.y : '')) schedule();   // moveOp schedules its own redraw
  }
  function onPointerUp(ev) {
    var had = st.pointers.delete(ev.pointerId);
    if (!had) return;                                    // an unknown pointer id is a no-op
    clearLongPress();
    if (st.pan && st.pan.id === ev.pointerId) { st.pan = null; return; }
    if (st.gest) { if (st.pointers.size === 0) st.gest = null; else st.gest = gestureState(); return; }
    if (st.deadPid === ev.pointerId) { st.deadPid = -1; return; }
    try { if (st.els.cv.releasePointerCapture) st.els.cv.releasePointerCapture(ev.pointerId); } catch (e) { /* already released */ }
    if (st.op && !st.op.kbd) endOp(cellOf(ev), ev.shiftKey);
  }
  function onPointerCancel(ev) {                         // pointercancel and lostpointercapture are a cancel, never a commit
    if (!st.pointers.has(ev.pointerId)) return;
    st.pointers.delete(ev.pointerId);
    clearLongPress();
    if (st.pan && st.pan.id === ev.pointerId) st.pan = null;
    if (st.gest) { if (st.pointers.size === 0) st.gest = null; return; }
    if (st.op && !st.op.kbd) cancelOp();
  }
  function onWheel(ev) {
    if (!st.g || st.bad) return;
    ev.preventDefault();
    var r = st.els.cv.getBoundingClientRect();
    if (ev.ctrlKey) { zoomAt(st.zoom + (ev.deltaY < 0 ? 1 : -1), ev.clientX - r.left, ev.clientY - r.top); return; }
    if (st.g.w * st.zoom <= st.sw && st.g.h * st.zoom <= st.sh) return;
    st.ox -= ev.deltaX || 0; st.oy -= ev.deltaY || 0;
    st.centre = false; clampView(); schedule();
  }

  // ---- keyboard (2.9) ---------------------------------------------------------------------------------------------------
  function handled(ev) { ev.preventDefault(); ev.stopPropagation(); }
  function onKey(ev) {
    var t = ev.target, k = ev.key;
    if (ev.isComposing) return;
    if (k === 'Escape') {
      handled(ev);
      if (st.op) { cancelOp(); say('cancelled'); }
      else if (st.formOpen) cancelForm();
      else close('user');
      return;
    }
    if (t && (t.tagName === 'INPUT' || t.tagName === 'SELECT')) return;
    var mod = ev.ctrlKey || ev.metaKey;
    if (mod && !ev.altKey) {
      var lk = String(k).toLowerCase();
      if (lk === 'z') { handled(ev); if (ev.shiftKey) doStep(true); else doStep(false); return; }
      if (lk === 'y' && ev.ctrlKey) { handled(ev); doStep(true); return; }
      if (lk === 's') { handled(ev); if (st.opts && st.opts.compileNow) st.opts.compileNow(); return; }
      return;
    }
    if (ev.altKey || mod || t !== st.els.cv || st.formOpen || st.bad || !st.g) return;
    st.cur.on = true;
    var cur = st.cur, g = st.g, lower = String(k).toLowerCase(), used = true;
    if (ev.code === 'KeyM' && ev.shiftKey) toggleMirror(true);
    else if (/^[0-9a-fA-F]$/.test(k)) setColor(parseInt(k, 16));
    else if (k === '.') setColor(CLEAR);
    else if (k === '[' || k === ']') {
      var order = [], i;
      for (i = 0; i < 16; i++) order.push(i);
      order.push(CLEAR);
      var at = order.indexOf(st.color);
      setColor(order[(at + (k === ']' ? 1 : order.length - 1)) % order.length]);
    }
    else if (lower === 'p') setTool('pen');
    else if (lower === 'x') setTool('erase');
    else if (lower === 'g') setTool('fill');
    else if (lower === 'l') setTool('line');
    else if (lower === 'r') setTool('rect');
    else if (lower === 'i') setTool('pick');
    else if (lower === 'h') doFlip('h');
    else if (lower === 'v') doFlip('v');
    else if (lower === 't') doRotate();
    else if (lower === 'm') toggleMirror(false);
    else if (k === '#') toggleGrid();
    else if (k === '+' || k === '=') zoomBy(1);
    else if (k === '-') zoomBy(-1);
    else if (k.indexOf('Arrow') === 0) {
      var dx = k === 'ArrowLeft' ? -1 : k === 'ArrowRight' ? 1 : 0, dy = k === 'ArrowUp' ? -1 : k === 'ArrowDown' ? 1 : 0;
      if (ev.shiftKey) doShift(dx, dy);
      else {
        cur.x = clamp(cur.x + dx, 0, g.w - 1); cur.y = clamp(cur.y + dy, 0, g.h - 1);
        ensureVisible(cur.x, cur.y);
        if (st.op && st.op.kbd) moveOp({ x: cur.x, y: cur.y });
        announceCursor();
        schedule();
      }
    }
    else if (k === ' ' || k === 'Enter') { if (!(st.op && !st.op.kbd)) applyAtCursor(ev.shiftKey); }   // never write during a pointer drag
    else used = false;
    if (used) { handled(ev); if (k.indexOf('Arrow') !== 0) st.hoverText = ''; schedule(); }
  }
  // the cursor readout: at most 4 updates a second, and the last position always lands at the end of the window
  function cursorText() { return 'x ' + st.cur.x + ' y ' + st.cur.y + ' - ' + colourName(S().get(st.g, st.cur.x, st.cur.y)); }
  function announceCursor() {
    var tn = now(), wait = 250 - (tn - st.lastAnnounce);
    if (wait <= 0) {
      st.lastAnnounce = tn;
      if (st.timers.cursor) { win.clearTimeout(st.timers.cursor); st.timers.cursor = 0; }
      st.hoverText = cursorText(); refreshStatus();
    } else if (!st.timers.cursor) {
      st.timers.cursor = win.setTimeout(function () {
        st.timers.cursor = 0;
        if (!st.open || !st.g || !st.cur.on) return;
        st.lastAnnounce = now(); st.hoverText = cursorText(); refreshStatus();
      }, wait);
    }
  }
  function applyAtCursor(alt) {
    var c = { x: st.cur.x, y: st.cur.y }, tool = st.tool;
    if (tool === 'pen' || tool === 'erase') { beginOp(tool, c, false, true); endOp(null, false); }
    else if (tool === 'fill') { beginOp('fill', c, alt, true); endOp(c, alt); }
    else if (tool === 'pick') pickAt(c);
    else if (st.op && st.op.kbd) endOp(c, alt);
    else beginOp(tool, c, alt, true);
  }

  // ---- own and foreign edits, describe (3.6) ----------------------------------------------------------------------------
  function bodyNewlines(s) { var n = 0, i = s.indexOf('\n'); while (i >= 0) { n++; i = s.indexOf('\n', i + 1); } return n; }
  function onEdit(e) {
    if (!st || !st.open) return;
    if (st.writing && e.kind === 'sprite-new') return;          // the New code switches blocks itself
    var b = st.block, own = false;
    if (b && (st.writing || st.stepping)) own = b.body[0] <= e.at && e.at + e.del.length <= b.body[1];
    if (b) syncBlock(e, own);
    if (st.formOpen && !own && !(st.writing && e.kind === 'sprite-new')) replan(true);
    refreshUndo();
  }
  function dropBlock() { st.block = null; st.info = null; st.bad = false; st.hadBlock = false; st.root.classList.remove('ide-spr-badmode'); st.g = null; }
  function gone(why) { if (st.formOpen) { dropBlock(); updateTitle(); return; } close(why || 'gone'); }
  function syncBlock(e, own) {
    var ext = st.ext, b = st.block, open = b.open;
    if (e.at + e.del.length <= open) open += e.ins.length - e.del.length;
    ext.flush();
    var t0 = now(), text = ext.ta.value, nb = S().findAt(text, open, ext.lex);
    if (!nb || nb.open !== open) { gone('gone'); return; }
    var p = S().parse(text.slice(nb.body[0], nb.body[1]));
    if (!p.ok) {
      if (st.bad) { st.block = nb; showBad(p); return; }
      gone('gone'); return;
    }
    var g2 = { w: p.w, h: p.h, px: p.px }, wasBad = st.bad;
    if (wasBad) { st.bad = false; st.root.classList.remove('ide-spr-badmode'); st.els.padBtn.hidden = true; }
    var oldLen = b.body[1] - b.body[0], newLen = nb.body[1] - nb.body[0], sizeChanged = !st.g || st.g.w !== g2.w || st.g.h !== g2.h;
    var newNl = bodyNewlines(text.slice(nb.body[0], nb.body[1]));
    st.block = nb;
    st.line = S2lineOf(nb.call[0]);
    var differs = !st.g || !S().equal(st.g, g2);
    if (differs) { if (st.snap) { st.snap = null; st.op = null; } st.g = g2; }
    if (!own && st.info) st.info.stale = true;
    if (own && st.info && !st.info.stale) {              // the exact body-length delta (sprite bodies are ASCII), no index
      st.info.fnRange[1] += newLen - oldLen; st.info.lit += newLen - oldLen;
      if (st.info.dupLine && !st.info.dupPath && st.info.dupLine > b.line) st.info.dupLine += newNl - st.bodyNl;
    }
    st.bodyNl = newNl;
    if (!own) scheduleDescribe(300);
    if (sizeChanged || wasBad) { if (wasBad) fitCanvas(); fitZoom(); }
    refreshButtons(); updateTitle(); schedule();
    st.stats.syncMs = now() - t0;
  }
  function S2lineOf(off) { return EP.Sym.lineOf(st.ext.lineStarts(), off) + 1; }
  function scheduleDescribe(ms) {
    if (st.timers.desc) win.clearTimeout(st.timers.desc);
    st.timers.desc = win.setTimeout(runDescribe, ms);
  }
  function runDescribe() {
    st.timers.desc = 0;
    if (!st.open || !st.block) return;
    var t0 = now(), ext = st.ext;
    ext.flush();
    var text = ext.ta.value, idx = EP.Sym.indexFor(text), blocks = S().scanAll(text, idx.toks), b = st.block, i;
    for (i = 0; i < blocks.length; i++) if (blocks[i].open === b.open) { b = blocks[i]; break; }
    st.info = S().describe(text, b, idx, blocks);
    st.line = S2lineOf(b.call[0]);
    st.stats.describeMs = now() - t0;
    updateTitle();
    var note = S()._x.litNote(st.info.fn, st.info.lit);
    if (st.info.id >= 64) say('sprite: id ' + st.info.id + ' out of range 0..63');
    else if (note) say(note);
  }
  function onBuffer() { if (st && st.open) close('buffer'); }

  // ---- the New form (2.5) -----------------------------------------------------------------------------------------------
  function showForm() {
    if (!st.open || st.formOpen) return;
    var F = st.form, ext = st.ext, t0 = now(), i;
    if (st.op) cancelOp();
    ext.flush();
    F.text = ext.ta.value; F.off = ext.ta.selectionStart;
    F.idx = EP.Sym.indexFor(F.text);
    F.blocks = S().scanAll(F.text, F.idx.toks);
    F.used = S().usedIds(F.blocks, F.idx);
    var free = S()._x.lowestFreeId(F.used);
    st.formOpen = true; st.hadBlock = !!st.block;
    st.root.classList.add('ide-spr-formmode');
    F.el.hidden = false;
    if (st.block && st.g) { F.w.value = String(st.g.w); F.h.value = String(st.g.h); } else { F.w.value = '8'; F.h.value = '8'; }
    F.where_ = '';                                       // each form session starts on the engine's default placement
    st.els.newBtn.disabled = true;
    F.same.disabled = !(st.block && st.g);
    F.id.value = free >= 0 ? String(free) : '';
    F.fill.value = String(CLEAR);
    F.allUsed = free < 0;
    var ro = !!ext.ta.readOnly;
    [F.w, F.h, F.id, F.fill].forEach(function (x) { x.disabled = ro; });
    F.ro = ro;
    updateTitle();
    replan();
    st.stats.formMs = now() - t0;
    focusForm();
  }
  // a phone must not get the soft keyboard from a form that just appeared: focus the heading there
  function focusForm() {
    var F = st.form, coarse = false, t = F.w;
    try { coarse = !!(win.matchMedia && win.matchMedia('(pointer: coarse)').matches); } catch (e0) { coarse = false; }
    if (coarse) t = F.head;
    try { t.focus({ preventScroll: true }); } catch (e) { t.focus(); }
  }
  function formNotes(list) {
    var n = st.form.notes;
    clearKids(n);
    list.forEach(function (s) { n.appendChild(el('span', 'ide-spr-note', s)); });
  }
  function replan(refresh) {
    var F = st.form;
    if (!st.formOpen) return;
    if (refresh === true && F.text !== st.ext.ta.value) {            // a foreign edit: index again, keep the typed values
      st.ext.flush();                                    // insertPlan reads line starts from the highlighter: bring it up to date
      F.text = st.ext.ta.value; F.off = st.ext.ta.selectionStart;
      F.idx = EP.Sym.indexFor(F.text);
      F.blocks = S().scanAll(F.text, F.idx.toks);
      F.used = S().usedIds(F.blocks, F.idx);
    }
    var notes = [], bad = false, prev = F.where_;
    var ws = F.w.value.trim(), hs = F.h.value.trim(), ids = F.id.value.trim();
    var w = /^\d+$/.test(ws) ? Number(ws) : -1, h = /^\d+$/.test(hs) ? Number(hs) : -1;
    var id = /^\d+$/.test(ids) ? Number(ids) : -1;
    clearKids(F.where);
    F.plan = null; F.elsewhere = null;
    if (F.ro) { notes.push(readOnlyText()); bad = true; }
    if (!(w >= 1 && w <= MAX_DIM && h >= 1 && h <= MAX_DIM)) { notes.push('W and H must be whole numbers from 1 to 32'); bad = true; }
    if (F.allUsed) notes.push('all 64 sprite ids are used');
    if (!(id >= 0 && id <= 63)) { notes.push('pick a sprite id from 0 to 63'); bad = true; }
    else if (F.used[id]) {
      var at = S().whereId(id, F.blocks, F.idx, null);
      notes.push('id ' + id + ' is already defined at ' + (at && at.path ? at.path + ' ' : '') + 'line ' + (at ? at.line : '?') + (at && at.name ? ' (' + at.name + ')' : '') + '; the later sprite() call wins');
    }
    if (!bad) {
      var fill = Number(F.fill.value);
      var plan = S().insertPlan(F.text, F.off, st.ext.lex, F.idx, F.blocks, st.block, w, h, id, fill, {});
      if (plan.error) { notes.push(plan.error); bad = true; F.elsewhere = plan.elsewhere || null; }
      else {
        F.plan = plan;
        var pick = plan.pick;
        for (var i = 0; i < plan.options.length; i++) if (plan.options[i].where === prev) pick = i;
        plan.options.forEach(function (o, k) {
          var lab = el('label', 'ide-spr-opt'), rad = el('input', '');
          rad.type = 'radio'; rad.name = 'ide-spr-where'; rad.value = o.where;
          rad.checked = k === pick;
          rad.addEventListener('change', function () { F.where_ = o.where; showOptNotes(); });
          lab.appendChild(rad);
          lab.appendChild(el('span', '', o.label + ' - after line ' + o.line + (o.fn ? ' in fn ' + o.fn : '')));
          F.where.appendChild(lab);
        });
        F.where_ = plan.options[pick].where;
        F.notesBase = notes;
        showOptNotes();
        F.create.disabled = false;
        return;
      }
    }
    F.where_ = '';
    formNotes(notes);
    if (F.elsewhere && st.opts && st.opts.openFile) {
      var there = F.elsewhere, go = el('button', 'ide-spr-btn', 'Open ' + there.path + ' at ' + there.fn);
      go.type = 'button';
      go.addEventListener('click', function () { close('user'); st.opts.openFile(there.path, there.line, 0); });
      st.form.notes.appendChild(go);
    }
    F.create.disabled = true;
  }
  function chosenOption() {
    var F = st.form, o = F.plan && F.plan.options, i;
    if (!o) return null;
    for (i = 0; i < o.length; i++) if (o[i].where === F.where_) return o[i];
    return o[F.plan.pick] || null;
  }
  function showOptNotes() {
    var F = st.form, o = chosenOption();
    formNotes((F.notesBase || []).concat(o ? o.notes : []));
  }
  function cancelForm() {
    if (!st.formOpen) return;
    hideForm();
    if (!st.hadBlock || !st.block) { close('user'); return; }
    refreshButtons(); updateTitle(); schedule();
    focusMain();
  }
  function hideForm() {
    st.formOpen = false;
    st.form.el.hidden = true;
    st.root.classList.remove('ide-spr-formmode');
    st.els.newBtn.disabled = st.ro;
  }
  function createSprite() {
    var F = st.form, ext = st.ext, o = chosenOption();
    if (!o || F.create.disabled) return;
    if (ext.ta.readOnly) { formNotes([readOnlyText()]); return; }
    var text = ext.ta.value, t0 = now();
    if (text !== F.text) { replan(true); formNotes(['the game changed; the placement was refreshed, press Create again']); return; }
    var fn = F.idx.byName.get(o.fn), litBase = fn && fn.kind === 'fn' ? S().litBytes(text, fn.body, F.idx.toks) : 0;
    var bodyLen = S().utf8Len(o.text.slice(o.text.indexOf('r"""') + 4, o.text.lastIndexOf('"""')));
    var id = Number(F.id.value.trim()), dup = F.used[id] ? 1 : 0, dupLine = 0, dupPath = '', i;
    if (dup) {
      for (i = 0; i < F.blocks.length; i++) if (S().resolveId(F.blocks[i], F.idx).id === id) {
        dupLine = F.blocks[i].line;
        if (F.blocks[i].call[0] >= o.at) dupLine += bodyNewlines(o.text);   // the other definition lies below the insertion
        break;
      }
      if (!dupLine) { var far = S().whereId(id, [], F.idx, null); if (far) { dupLine = far.line; dupPath = far.path; } }
    }
    var fnRange = fn && fn.kind === 'fn' ? [fn.body[0], fn.body[1] + (fn.body[1] >= o.at ? o.text.length : 0)] : [0, 0];
    st.writing = true;
    try { ext.apply(o.at, o.at, o.text, o.end, o.end, 'sprite-new'); } finally { st.writing = false; }
    ext.flush();
    if (ext.ta.value === text) { formNotes(['the editor did not accept the new sprite']); return; }
    var nb = S().findAt(ext.ta.value, o.at + o.text.indexOf('sprite('), ext.lex);
    if (!nb) { hideForm(); close('gone'); return; }
    var p = S().parse(ext.ta.value.slice(nb.body[0], nb.body[1]));
    if (!p.ok) { hideForm(); close('gone'); return; }
    hideForm();
    st.root.classList.remove('ide-spr-badmode');
    st.bad = false; st.els.padBtn.hidden = true;
    st.block = nb; st.hadBlock = true; st.idText = nb.idText; st.line = S2lineOf(nb.call[0]);
    st.g = { w: p.w, h: p.h, px: p.px };
    st.bodyNl = bodyNewlines(ext.ta.value.slice(nb.body[0], nb.body[1]));
    var fnName = fn && fn.kind === 'fn' ? fn.name : '';
    st.info = { id: id, name: '', idText: nb.idText, dupLine: dupLine, dupPath: dupPath, fn: fnName, fnRange: fnRange, fnAnns: fn && fn.anns ? fn.anns.slice() : [], line: st.line, lit: litBase + bodyLen, stale: false };
    fitCanvas(); fitZoom(); refreshButtons(); updateTitle(); schedule();
    say('sprite ' + id + ' added at line ' + st.line + '; Undo in the code removes it');
    var warn = S()._x.litNote(fnName, st.info.lit);
    if (warn) say('sprite ' + id + ' added at line ' + st.line + '; ' + warn);
    focusMain();
    st.stats.writeMs = now() - t0;
  }

  // ---- the Pad rows repair (3.1) ----------------------------------------------------------------------------------------
  function showBad(p) {
    var E = st.els, body = st.ext.ta.value.slice(st.block.body[0], st.block.body[1]), pad = S().padRows(body);
    st.bad = true; st.g = null; st.bodyNl = bodyNewlines(body);
    st.root.classList.add('ide-spr-badmode');
    st.line = S2lineOf(st.block.call[0]);
    updateTitle();
    say(p.msg);
    st.padGrid = pad;
    if (pad) {
      var cropped = /wider than 32/.test(p.msg);
      E.padBtn.textContent = 'Pad rows to ' + pad.w + ' px' + (cropped ? ' (crop to 32)' : '');
      E.padBtn.setAttribute('aria-label', E.padBtn.textContent);
      E.padBtn.hidden = false;
    } else E.padBtn.hidden = true;
    refreshButtons();
  }
  function doPad() {
    if (!st.padGrid || !st.block || st.ro) return;
    var ext = st.ext, wb = S().writeBack(ext.ta.value, st.block, st.padGrid);
    if (wb === null) return;
    if (wb.error) { say(wb.error); return; }
    var b = st.block;
    st.writing = true;
    try { ext.apply(wb.start, wb.end, wb.text, b.open, b.open, 'sprite'); } finally { st.writing = false; }
    ext.flush();
    focusMain();
  }

  // ---- open and close ---------------------------------------------------------------------------------------------------
  function loadBlock(block) {
    var ext = st.ext, text = ext.ta.value;
    st.block = block; st.info = null; st.bad = false; st.idText = block.idText;
    st.els.padBtn.hidden = true;
    st.root.classList.remove('ide-spr-badmode');
    st.line = S2lineOf(block.call[0]);
    var p = S().parse(text.slice(block.body[0], block.body[1]));
    if (!p.ok) { showBad(p); return; }
    st.g = { w: p.w, h: p.h, px: p.px };
    st.bodyNl = bodyNewlines(text.slice(block.body[0], block.body[1]));
    st.cur.on = false; st.hover = null; st.hoverText = '';
    refreshButtons(); updateTitle();
  }
  function open(ctx) {
    var t0 = now(), ext = ctx.ext;
    if (!st) st = newState();
    var fresh = !st.built;
    st.ext = ext; st.opts = ctx.opts || {}; st.how = ctx.how || ''; st.opener = ctx.opener || null;
    st.doc = ext.ta.ownerDocument;
    if (fresh) {
      build();
      var wrap = (st.opts.spriteHost && st.opts.spriteHost()) || (ext.ta.closest ? ext.ta.closest('.editor-wrap') : null);
      if (!wrap) wrap = (ext.view && ext.view.parentNode) || ext.ta.parentNode;
      wrap.appendChild(st.root);
      st.built = true;
    }
    if (hooked !== ext) { hooked = ext; ext.on('edit', onEdit, 10); ext.on('buffer', onBuffer, 10); }
    // Find and Go to sit under the panel (z-index 7 against 8): a bar left open would keep its input hidden but focusable, and the
    // next keystrokes would land in the sprite text. Close both bars as the panel opens, and close the panel when the toolbar
    // asks for either one (the capture listener runs before the button's own toggle).
    if (EP.Find && EP.Find.closeBar) EP.Find.closeBar(false);
    if (EP.Nav && EP.Nav.closePicker) EP.Nav.closePicker(false);
    if (!st.barHook) {
      st.barHook = true;
      st.doc.addEventListener('click', function (ev) {
        var t = ev.target, b = t && t.closest ? t.closest('#btnFind, #btnGoto') : null;
        if (b && st.open && !st.closing) close('toolbar');
      }, true);
    }
    if (st.timers.tick) win.clearInterval(st.timers.tick);
    st.open = true; st.closing = false;
    if (st.formOpen) hideForm();
    st.root.hidden = false;
    if (st.opts.onSprites) st.opts.onSprites(true, st.how);
    readTokens();
    loadPalette();
    st.chip = ''; st.note = ''; st.shownStatus = null;
    setReadOnly(!!ext.ta.readOnly);
    st.pointers.clear(); st.gest = null; st.pan = null; st.op = null; st.snap = null; st.whKey = '';
    if (ctx.block) loadBlock(ctx.block);
    else { st.block = null; st.info = null; st.g = null; st.bad = false; st.hadBlock = false; }
    fitCanvas();
    if (st.g) fitZoom();
    refreshButtons();
    if (ctx.block) {
      if (st.g) draw();
      scheduleDescribe(0);
    } else showForm();
    if (st.ro) say(readOnlyText());
    st.timers.tick = win.setInterval(tick, 250);
    tick();
    focusMain();
    st.stats.openMs = now() - t0;
  }
  function close(reason) {
    if (!st || !st.open || st.closing) return;
    st.closing = true;
    if (st.op) cancelOp();
    clearLongPress();
    st.pointers.clear(); st.gest = null; st.pan = null;
    if (st.timers.desc) { win.clearTimeout(st.timers.desc); st.timers.desc = 0; }
    if (st.timers.tick) { win.clearInterval(st.timers.tick); st.timers.tick = 0; }
    if (st.timers.cursor) { win.clearTimeout(st.timers.cursor); st.timers.cursor = 0; }
    if (st.raf) { if (win.cancelAnimationFrame) win.cancelAnimationFrame(st.raf); st.raf = 0; }
    if (st.timers.focus) { if (win.cancelAnimationFrame) win.cancelAnimationFrame(st.timers.focus); st.timers.focus = 0; }
    var wasIn = st.root.contains(st.doc.activeElement), block = st.block, ext = st.ext;
    if (st.formOpen) hideForm();
    st.root.hidden = true;
    st.open = false;
    if (st.opts.onSprites) st.opts.onSprites(false, st.how, reason);
    if (wasIn || reason === 'user') returnFocus(block, ext);
    if ((reason === 'buffer' || reason === 'gone') && st.opts && st.opts.log) st.opts.log('sprite editor closed: the game text was replaced');
    st.closing = false;
  }
  function returnFocus(block, ext) {
    var o = st.opener, coarse = false;
    try { coarse = !!(win.matchMedia && win.matchMedia('(pointer: coarse)').matches); } catch (e) { coarse = false; }
    var btn = st.doc.getElementById ? st.doc.getElementById('btnSprite') : null;
    if (o === ext.ta && coarse) o = btn;                 // never raise the soft keyboard
    if (o === ext.ta) {
      if (block && st.block === block && ext.ta.value.length >= block.open) {
        try { ext.ta.setSelectionRange(block.open, block.open); } catch (e2) { /* ignore */ }
        if (ext.reveal) ext.reveal(block.open);
      }
      try { ext.ta.focus({ preventScroll: true }); } catch (e3) { ext.ta.focus(); }
    } else if (o && o.focus) o.focus();
    else if (btn) btn.focus();
  }

  EP.SpriteUI = {
    open: open,
    close: close,
    isOpen: function () { return !!(st && st.open); },
    refreshPalette: function () { if (st && st.open) { loadPalette(); schedule(); } },   // the game set other colours: show them (names and swatches)
    stats: function () { var o = {}, k; if (st) for (k in st.stats) o[k] = st.stats[k]; return o; },
    _state: function () { return st; }                  // test hook: the panel state (not part of the pinned API)
  };
})();
