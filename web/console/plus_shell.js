/* EP.PlusShell: Ember Pocket Plus (EP-16+) shell mode helpers and dual-stick multi-touch controller.
 * Pure helpers above create() are tested in console/tests/plus_shell_test.cjs. */
(function (root) {
  'use strict';

  const STICK_DEADZONE_RAW = 4096;
  const STICK_DEADZONE_NORM = STICK_DEADZONE_RAW / 32767;
  const HEADER_SCAN_LINES = 32;

  const PLUS_BUTTONS = [
    { id: 'btnX', bit: 8 },
    { id: 'btnY', bit: 9 },
    { id: 'btnL1', bit: 10 },
    { id: 'btnR1', bit: 11 },
    { id: 'btnL2', bit: 12 },
    { id: 'btnR2', bit: 13 },
    { id: 'btnL3', bit: 18 },
    { id: 'btnR3', bit: 19 }
  ];

  // Strict shell name normalization: accepts 'plus' or 'pocket' (case-insensitive trim), defaults to 'pocket'.
  function normalizeShell(val) {
    if (typeof val !== 'string') return 'pocket';
    const s = val.trim().toLowerCase();
    return s === 'plus' ? 'plus' : 'pocket';
  }

  // Strictly returns 'plus', 'pocket', or '' for optional values (no default coercion).
  function strictShell(val) {
    if (typeof val !== 'string') return '';
    const s = val.trim().toLowerCase();
    return s === 'plus' || s === 'pocket' ? s : '';
  }

  // Scans the first 32 lines of cart source for `// @cart.shell: plus|pocket`.
  // Returns 'plus', 'pocket', or '' if absent/invalid.
  function parseShellHeader(src) {
    if (typeof src !== 'string' || !src) return '';
    const lines = src.split(/\r?\n/, HEADER_SCAN_LINES);
    for (let i = 0; i < lines.length; i++) {
      const m = /^\s*\/\/\s*@cart\.shell\s*:\s*([A-Za-z0-9_-]+)\s*$/.exec(lines[i]);
      if (m) return strictShell(m[1]);
    }
    return '';
  }

  // Precedence: override ('plus'|'pocket') > marketShell > parseShellHeader(sourceText) > 'pocket'.
  function resolveShell(opts) {
    opts = opts || {};
    const ov = strictShell(opts.override);
    if (ov) return ov;
    const mk = strictShell(opts.marketShell);
    if (mk) return mk;
    const hd = parseShellHeader(opts.sourceText);
    if (hd) return hd;
    return 'pocket';
  }

  // Pinned integer axis scaling matching web/console/app.js stickAxisValue(r, dz): -127..127, 127 at full travel.
  function stickAxisValue(r, dz) {
    let a = Math.abs(r);
    if (a > 32767) a = 32767;
    if (a <= dz) return 0;
    const v = Math.floor(((a - dz) * 127 + Math.floor((32767 - dz) / 2)) / (32767 - dz));
    return r < 0 ? -v : v;
  }

  // Clamped circular analog stick math.
  // dx, dy: pointer offset from stick center in CSS px.
  // radius: max visual travel radius in CSS px.
  // deadzone: optional normalized deadzone (0..0.95); defaults to STICK_DEADZONE_RAW / 32767 (~0.125).
  // Returns { nx, ny, x, y } where nx, ny are -1..1 puck offsets and x, y are -127..127 integer axis values.
  function stickVec(dx, dy, radius, deadzone) {
    const r = Number(radius);
    const fx = Number(dx);
    const fy = Number(dy);
    if (!Number.isFinite(r) || r <= 0 || !Number.isFinite(fx) || !Number.isFinite(fy)) {
      return { nx: 0, ny: 0, x: 0, y: 0 };
    }
    let nx = fx / r;
    let ny = fy / r;
    const dist = Math.hypot(nx, ny);
    if (dist > 1) {
      nx /= dist;
      ny /= dist;
    }
    let dzNorm = STICK_DEADZONE_NORM;
    if (deadzone !== undefined && deadzone !== null && deadzone !== '') {
      const dzNum = Number(deadzone);
      dzNorm = Number.isFinite(dzNum) ? Math.max(0, Math.min(0.95, dzNum)) : STICK_DEADZONE_NORM;
    }
    const dzRaw = dzNorm === 0 ? 0 : Math.round(dzNorm * 32767);
    const rx = Math.round(nx * 32767);
    const ry = Math.round(ny * 32767);
    return {
      nx: nx,
      ny: ny,
      x: stickAxisValue(rx, dzRaw),
      y: stickAxisValue(ry, dzRaw)
    };
  }

  function create(opts) {
    opts = opts || {};
    const doc = opts.document || (typeof document !== 'undefined' ? document : null);
    const win = opts.window || (typeof window !== 'undefined' ? window : null);
    const shellEl = opts.shellEl || (doc ? doc.getElementById('shell') : null);
    const stickLEl = opts.stickLEl || (doc ? doc.getElementById('stickL') : null);
    const stickREl = opts.stickREl || (doc ? doc.getElementById('stickR') : null);
    const deadzone = opts.deadzone;
    const onButtonChange = typeof opts.onButtonChange === 'function' ? opts.onButtonChange : null;
    const onShellChange = typeof opts.onShellChange === 'function' ? opts.onShellChange : null;
    const onStickChange = typeof opts.onStickChange === 'function' ? opts.onStickChange : null;

    let currentShell = 'pocket';
    let plusBits = 0;
    const axes = [0, 0, 0, 0];
    const btnPtrs = new Map();       // pointerId -> { el, bit }
    const activeStickPtr = [null, null];
    const stickStates = [
      { el: stickLEl, axisBase: 0, cx: 0, cy: 0, travel: 0 },
      { el: stickREl, axisBase: 2, cx: 0, cy: 0, travel: 0 }
    ];
    const cleanups = [];

    function listen(target, type, fn, options) {
      if (!target || typeof target.addEventListener !== 'function') return;
      target.addEventListener(type, fn, options);
      cleanups.push(function () { target.removeEventListener(type, fn, options); });
    }

    function updateBrandLabels(mode) {
      if (!shellEl) return;
      const isPlus = mode === 'plus';
      const wmModel = shellEl.querySelector('.wm-model');
      if (wmModel) wmModel.textContent = isPlus ? 'EP-16+' : 'EP-16';
      const wmPocket = shellEl.querySelector('.wm-pocket');
      if (wmPocket) wmPocket.textContent = isPlus ? 'PLUS' : 'POCKET';
      const stripeSub = shellEl.querySelector('.stripe-name span');
      if (stripeSub) stripeSub.textContent = isPlus ? 'PLUS' : 'POCKET';
    }

    function recomputePlusBits() {
      let b = 0;
      btnPtrs.forEach(function (entry) { b |= (1 << entry.bit); });
      plusBits = b;
      return b;
    }

    function renderButtonActive() {
      const b = plusBits;
      if (!doc) return;
      for (let i = 0; i < PLUS_BUTTONS.length; i++) {
        const spec = PLUS_BUTTONS[i];
        const el = (shellEl && shellEl.querySelector('#' + spec.id)) || doc.getElementById(spec.id);
        if (el) el.classList.toggle('is-active', ((b >> spec.bit) & 1) === 1);
      }
    }

    function resetStickVisual(idx) {
      const st = stickStates[idx];
      axes[st.axisBase] = 0;
      axes[st.axisBase + 1] = 0;
      if (!st.el) return;
      st.el.classList.remove('is-active');
      if (st.el.style && typeof st.el.style.setProperty === 'function') {
        st.el.style.setProperty('--px', '0px');
        st.el.style.setProperty('--py', '0px');
      }
    }

    function updateStickFromPoint(idx, clientX, clientY) {
      const st = stickStates[idx];
      const v = stickVec(clientX - st.cx, clientY - st.cy, st.travel, deadzone);
      axes[st.axisBase] = v.x;
      axes[st.axisBase + 1] = v.y;
      if (st.el && st.el.style && typeof st.el.style.setProperty === 'function') {
        const px = Math.round(v.nx * st.travel * 100) / 100;
        const py = Math.round(v.ny * st.travel * 100) / 100;
        st.el.style.setProperty('--px', px + 'px');
        st.el.style.setProperty('--py', py + 'px');
      }
      if (onStickChange) onStickChange(idx, v);
    }

    function measureStick(idx) {
      const st = stickStates[idx];
      if (!st.el || typeof st.el.getBoundingClientRect !== 'function') {
        st.cx = 0; st.cy = 0; st.travel = 0;
        return;
      }
      const well = (st.el.querySelector && st.el.querySelector('.stick-well')) || st.el;
      const puck = st.el.querySelector && st.el.querySelector('.stick-puck');
      const wr = well.getBoundingClientRect();
      st.cx = wr.left + wr.width / 2;
      st.cy = wr.top + wr.height / 2;
      const pr = puck ? puck.getBoundingClientRect() : null;
      const wellR = Math.min(wr.width, wr.height) / 2;
      const puckR = pr && pr.width > 0 ? Math.min(pr.width, pr.height) / 2 : wellR * 0.42;
      st.travel = Math.max(4, wellR - puckR * 0.62);
    }

    function releaseStickPointer(pointerId) {
      let changed = false;
      for (let i = 0; i < 2; i++) {
        if (activeStickPtr[i] === pointerId) {
          activeStickPtr[i] = null;
          resetStickVisual(i);
          changed = true;
        }
      }
      if (changed && onStickChange) onStickChange(-1, null);
    }

    function releaseButtonPointer(pointerId) {
      const prev = btnPtrs.get(pointerId);
      if (!prev) return;
      btnPtrs.delete(pointerId);
      const nextBits = recomputePlusBits();
      renderButtonActive();
      if (onButtonChange) onButtonChange(nextBits, prev.bit, false);
    }

    function wireStick(idx) {
      const st = stickStates[idx];
      const el = st.el;
      if (!el) return;
      listen(el, 'pointerdown', function (ev) {
        if (ev.pointerType === 'mouse' && ev.button !== 0) return;
        if (currentShell !== 'plus') return;
        if (ev.cancelable) ev.preventDefault();
        if (shellEl && typeof shellEl.focus === 'function') {
          try { shellEl.focus({ preventScroll: true }); } catch (e) { /* ignore */ }
        }
        try { el.setPointerCapture(ev.pointerId); } catch (e) { /* ignore */ }
        activeStickPtr[idx] = ev.pointerId;
        measureStick(idx);
        el.classList.add('is-active');
        updateStickFromPoint(idx, ev.clientX, ev.clientY);
      });
      listen(el, 'pointermove', function (ev) {
        if (activeStickPtr[idx] !== ev.pointerId) return;
        if (ev.cancelable) ev.preventDefault();
        updateStickFromPoint(idx, ev.clientX, ev.clientY);
      });
      const onEnd = function (ev) {
        if (activeStickPtr[idx] === ev.pointerId) releaseStickPointer(ev.pointerId);
      };
      listen(el, 'pointerup', onEnd);
      listen(el, 'pointercancel', onEnd);
      listen(el, 'lostpointercapture', onEnd);
      listen(el, 'contextmenu', function (ev) { ev.preventDefault(); });
      listen(el, 'touchstart', function (ev) { if (ev.cancelable) ev.preventDefault(); }, { passive: false });
      listen(el, 'touchmove', function (ev) { if (ev.cancelable) ev.preventDefault(); }, { passive: false });
    }

    function wireButton(spec) {
      if (!doc) return;
      const el = (shellEl && shellEl.querySelector('#' + spec.id)) || doc.getElementById(spec.id);
      if (!el) return;
      listen(el, 'pointerdown', function (ev) {
        if (ev.pointerType === 'mouse' && ev.button !== 0) return;
        if (currentShell !== 'plus') return;
        if (ev.cancelable) ev.preventDefault();
        if (shellEl && typeof shellEl.focus === 'function') {
          try { shellEl.focus({ preventScroll: true }); } catch (e) { /* ignore */ }
        }
        try { el.setPointerCapture(ev.pointerId); } catch (e) { /* ignore */ }
        btnPtrs.set(ev.pointerId, { el: el, bit: spec.bit });
        const nextBits = recomputePlusBits();
        renderButtonActive();
        if (onButtonChange) onButtonChange(nextBits, spec.bit, true);
      });
      const onEnd = function (ev) {
        releaseButtonPointer(ev.pointerId);
      };
      listen(el, 'pointerup', onEnd);
      listen(el, 'pointercancel', onEnd);
      listen(el, 'lostpointercapture', onEnd);
      listen(el, 'contextmenu', function (ev) { ev.preventDefault(); });
      listen(el, 'touchstart', function (ev) { if (ev.cancelable) ev.preventDefault(); }, { passive: false });
      listen(el, 'touchmove', function (ev) { if (ev.cancelable) ev.preventDefault(); }, { passive: false });
    }

    function clear() {
      const hadBtns = btnPtrs.size > 0;
      btnPtrs.clear();
      plusBits = 0;
      activeStickPtr[0] = null;
      activeStickPtr[1] = null;
      resetStickVisual(0);
      resetStickVisual(1);
      renderButtonActive();
      if (hadBtns && onButtonChange) onButtonChange(0, -1, false);
    }

    function setShell(mode, silent) {
      const next = normalizeShell(mode);
      const changed = next !== currentShell;
      currentShell = next;
      if (shellEl) {
        shellEl.classList.toggle('shell-plus', next === 'plus');
        shellEl.setAttribute('data-console-shell', next);
      }
      updateBrandLabels(next);
      if (next !== 'plus') clear();
      if (changed && !silent && onShellChange) onShellChange(next);
      return next;
    }

    function getShell() {
      return currentShell;
    }

    function poll() {
      return {
        bits: plusBits,
        axes: [axes[0], axes[1], axes[2], axes[3]]
      };
    }

    function destroy() {
      clear();
      while (cleanups.length) {
        const fn = cleanups.pop();
        try { fn(); } catch (e) { /* ignore */ }
      }
    }

    wireStick(0);
    wireStick(1);
    for (let i = 0; i < PLUS_BUTTONS.length; i++) wireButton(PLUS_BUTTONS[i]);

    if (win) {
      listen(win, 'pointermove', function (ev) {
        for (let i = 0; i < 2; i++) {
          if (activeStickPtr[i] === ev.pointerId) updateStickFromPoint(i, ev.clientX, ev.clientY);
        }
      }, true);
      const onWinEnd = function (ev) {
        releaseStickPointer(ev.pointerId);
        releaseButtonPointer(ev.pointerId);
      };
      listen(win, 'pointerup', onWinEnd, true);
      listen(win, 'pointercancel', onWinEnd, true);
      listen(win, 'blur', clear);
    }

    setShell(opts.initialShell || (shellEl && shellEl.classList.contains('shell-plus') ? 'plus' : 'pocket'), true);

    return {
      poll: poll,
      clear: clear,
      setShell: setShell,
      getShell: getShell,
      destroy: destroy
    };
  }

  const PlusShell = {
    STICK_DEADZONE_RAW: STICK_DEADZONE_RAW,
    STICK_DEADZONE_NORM: STICK_DEADZONE_NORM,
    PLUS_BUTTONS: PLUS_BUTTONS,
    normalizeShell: normalizeShell,
    parseShellHeader: parseShellHeader,
    resolveShell: resolveShell,
    stickAxisValue: stickAxisValue,
    stickVec: stickVec,
    create: create
  };

  if (root) {
    root.EP = root.EP || {};
    root.EP.PlusShell = PlusShell;
  }
  if (typeof module !== 'undefined' && module.exports) {
    module.exports = PlusShell;
  }
})(typeof window !== 'undefined' ? window : (typeof globalThis !== 'undefined' ? globalThis : null));
