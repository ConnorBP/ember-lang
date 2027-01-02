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

  // What the Plus shell's own controls add to pad_caps (bits 0 and 1 the sticks, 2 X and Y, 3 shoulders, 4 triggers, 6 stick clicks): only for a player who can only touch
  // (a coarse primary pointer and no key pressed at the game yet) or who has really used a stick or an extra button of the shell since the page opened. A desktop player with a
  // keyboard and a mouse gets none of them from the shell merely being on (a cart can switch it on by itself).
  const PLUS_CAPS = 1 | 2 | 4 | 8 | 16 | 64;
  function plusPadCaps(o) {
    if (!o || o.shell !== 'plus') return 0;
    if (o.used) return PLUS_CAPS;
    return o.coarse && !o.keySeen ? PLUS_CAPS : 0;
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

  // ---- the sideways layout (a phone held wider than high, in app mode or in a wide embed frame) ----
  // A wide handheld that fills the safe area: the game screen in the middle, as large as the height allows in whole device pixels per game cell
  // (the renderer's rule), left hand: L2 L1 at the top edge, left stick, D-pad, L3, SELECT; right hand: R2 R1, X Y A B, right stick, R3, START.
  // Pure: wideLayout() takes the viewport and gives every rectangle in CSS px relative to the safe-area box (left, top = the insets). Tested in plus_shell_test.cjs.
  const WIDE = {
    MARGIN_X: 6, MARGIN_Y: 4,         // body to the edge of the safe area
    BODY_PAD_Y: 4,                    // bezel to the body's top and bottom edge
    BEZ_X: 4, BEZ_TOP: 8, BEZ_BOT: 5, // the bezel round the game screen (the LED sits in the top strip)
    SH: [40, 44], SH_W_MAX: 88,       // L1 L2 R1 R2: height (min, preferred), widest
    STICK: [96, 108], DPAD: [92, 100], FACE: [44, 50],   // diameter or side (min, preferred)
    ZW: 40, ZH: 40, ZC: 40,           // tap zones of SELECT START (wide, high) and of L3 R3 and the ? button
    GAP: 4, PAD_OUT: 6, PAD_IN: 3,
    LINE_MIN: 72,                     // a narrower line of a link's game says nothing: on a small phone it stands there only when the phone is upright
    LOW: 44,                          // on a phone: the room under the lower row for screen and sound (left) and the code (right), in the inner column beside the picture, and for the line of a link's game
    HAND_MIN: 160,                    // the picture leaves each hand at least this
    MIN_SCREEN_W: 160,                // a smaller game screen is not worth a wide layout: the upright one is used
    SCREEN_W: 160, SCREEN_H: 144,
    BRAND_H: 30
  };
  // ---- the upright layout: the wings' width ----
  // The Plus shell is as wide as the classic one at the same size (--sw). Its game screen must not come out smaller, so the wings (L1 L2 R1 R2, beside the body) give up
  // width as the whole device pixels of the classic screen need it: the classic well is 79.2% of the shell, the Plus well 88% of the body (the shell less two wings).
  const UP = { CLASSIC_WELL: 0.792, WELL_SHARE: 0.88, WING_MIN: 16, WING_MAX: 46 };
  function uprightWing(plusW, dpr) {
    const d = dpr > 0 ? dpr : 1;
    if (!(plusW > 0)) return { wing: UP.WING_MIN, cells: 1, need: 160, ok: false };
    const classic = Math.round(plusW * UP.CLASSIC_WELL);                         // what the renderer measures of the classic well
    const cells = Math.max(1, Math.floor(classic * d / 160 + 1e-9));
    const need = Math.ceil(160 * cells / d) + 1;                                  // CSS px the Plus well needs for the same cells (one px for rounding)
    const room = Math.floor((plusW - need / UP.WELL_SHARE) / 2 * 10) / 10;       // the widest wing that leaves it
    const cap = Math.min(UP.WING_MAX, Math.max(30, plusW * 0.11));
    return { wing: Math.max(UP.WING_MIN, Math.min(cap, room)), cells: cells, need: need, ok: room >= UP.WING_MIN };
  }
  const lerp = function (pair, t) { return pair[0] + (pair[1] - pair[0]) * t; };
  const lineAt = function (x, y, w, h) { return w >= WIDE.LINE_MIN ? { x: x, y: y, w: w, h: h } : null; };

  // One hand, in its own coordinates (x = 0 at the outer edge, y = 0 at the top edge), sized by sc in 0..1 between the minimum and preferred sizes.
  // Returns { rects, h } or null when it does not fit hw x hh. right: true for the right hand (rows differ; x is mirrored by the caller).
  function handRects(hw, hh, right, sc, fab) {
    const W = WIDE, sh = Math.round(lerp(W.SH, sc)), st = Math.round(lerp(W.STICK, sc)), dp = Math.round(lerp(W.DPAD, sc)), fc = Math.round(lerp(W.FACE, sc));
    const off = Math.ceil((fc + 0.6) / Math.SQRT2), dia = 2 * off + fc;           // a diamond: neighbours (at 45 degrees) clear each other by half a pixel
    const bw = Math.min(W.SH_W_MAX, Math.floor((hw - W.PAD_OUT - W.PAD_IN - W.GAP) / 2));
    if (bw < 40) return null;
    const rows = right ? [dia, st] : [st, dp];
    const rowW = right ? [dia + W.GAP + W.ZW, st + W.GAP + W.ZC] : [st + W.GAP + W.ZC, dp + W.GAP + W.ZW];
    if (Math.max.apply(null, rowW) + W.PAD_OUT + W.PAD_IN > hw) return null;
    const bottom = fab ? W.LOW : W.GAP + 2;
    const used = sh + rows[0] + rows[1] + bottom;
    const slack = hh - used - 2 * W.GAP;
    if (slack < 0) return null;
    const gap = W.GAP + Math.min(14, Math.floor(slack / 2));
    const y1 = sh + gap, y2 = y1 + rows[0] + gap;
    const rects = {};
    let code = null, line = null;                                                  // the Code button; where the line of a link's game may stand
    const put = function (id, x, y, w, h, dw, dh) { rects[id] = { x: x, y: y, w: w, h: h, dw: dw || w, dh: dh || h }; };
    const x0 = function (w) { return W.PAD_OUT + Math.max(0, Math.floor((hw - W.PAD_OUT - W.PAD_IN - w) * 0.45)); };
    const inner = function (gx, gw) { return gx + gw - W.ZW; };                // the inner column (toward the screen) of a row group of width gw at gx
    put(right ? 'btnR2' : 'btnL2', W.PAD_OUT, 0, bw, sh);
    put(right ? 'btnR1' : 'btnL1', W.PAD_OUT + bw + W.GAP, 0, bw, sh);
    if (right) {
      const gx = x0(rowW[0]);
      const cx = gx + dia / 2, cy = y1 + dia / 2;
      put('btnX', cx - fc / 2, cy - off - fc / 2, fc, fc);
      put('btnB', cx - fc / 2, cy + off - fc / 2, fc, fc);
      put('btnA', cx - off - fc / 2, cy - fc / 2, fc, fc);        // x runs from the outer edge inwards: on the right hand the outer side is the right one, where A sits upright too
      put('btnY', cx + off - fc / 2, cy - fc / 2, fc, fc);
      put('btnStart', gx + dia + W.GAP, cy - W.ZH / 2, W.ZW, W.ZH, 38, 13);
      const sx = x0(rowW[1]);
      put('stickR', sx, y2, st, st);
      put('btnR3', sx + st + W.GAP, y2 + 2, W.ZC, W.ZC, 34, 20);
      put('btnMute', sx + st + W.GAP, y2 + st - W.ZC - 2, W.ZC, W.ZC, 28, 28);
      if (fab) code = { x: sx + st + W.GAP, y: y2 + st + 2, w: W.ZC, h: W.ZC };
    } else {
      const sx = x0(rowW[0]);
      put('stickL', sx, y1, st, st);
      put('btnL3', sx + st + W.GAP, y1 + st / 2 - W.ZC / 2, W.ZC, W.ZC, 34, 20);
      const dx = x0(rowW[1]);
      put('dpad', dx, y2, dp, dp);
      put('btnSelect', dx + dp + W.GAP, y2 + 2, W.ZW, W.ZH, 38, 13);
      put('infoBtn', dx + dp + W.GAP + (W.ZW - W.ZC) / 2, y2 + dp - W.ZC - 2, W.ZC, W.ZC, 28, 28);
      if (fab) { put('btnFx', dx + dp + W.GAP + (W.ZW - W.ZC) / 2, y2 + dp + 2, W.ZC, W.ZC, 28, 28); line = lineAt(W.PAD_OUT + 4, hh - W.ZC - 2, dx + dp - W.PAD_OUT - 4 - W.GAP, W.ZC); }
    }
    void inner;
    return { rects: rects, bottom: y2 + rows[1] + (fab ? W.LOW : 0), h: hh, code: code, line: line };
  }

  // The same for the classic handheld: on the left the D-pad with SELECT under it and two small buttons (screen and sound, keys) over it, on the right A and B with START under them and
  // the speaker and the code over them. The thumbs lie a little under the middle; what leaves the game is out of their reach.
  const PLAIN = { HAND_MIN: 144, PAD_OUT: 16, PAD_IN: 10, TOP: 8, SMALL: 44, DPAD: [104, 160], FACE: [54, 78], FACE_GAP: 10, DROP: 0.5, PILL_W: 64, PILL_H: 44, BOTTOM: 6, CLEAR: 14 };
  function plainRects(hw, hh, right, sc, fab) {
    const P = PLAIN, W = WIDE, room = hw - P.PAD_OUT - P.PAD_IN, rects = {};
    function put(id, x, y, w, h, dw, dh) { rects[id] = { x: Math.round(x), y: Math.round(y), w: w, h: h, dw: dw === undefined ? w : dw, dh: dh === undefined ? h : dh }; }
    const top = P.TOP + P.SMALL, below = hh - P.BOTTOM - P.PILL_H, mid = (top + below) / 2 + 6;
    let bottom, code = null, line = null;
    if (right) {
      const f = Math.round(lerp(P.FACE, sc)), w = 2 * f + P.FACE_GAP, h = Math.round(f * (1 + P.DROP));
      if (w > room || h + 2 * P.CLEAR > below - top) return null;
      const x = P.PAD_OUT + (room - w) / 2, y = mid - h / 2;
      put('btnA', x, y, f, f); put('btnB', x + f + P.FACE_GAP, y + f * P.DROP, f, f);
      put('btnMute', P.PAD_OUT, P.TOP, P.SMALL, P.SMALL, 30, 30);
      put('btnStart', hw - P.PAD_IN - P.PILL_W, below, P.PILL_W, P.PILL_H, 48, 15);
      if (fab) code = { x: P.PAD_OUT + P.SMALL + W.GAP, y: P.TOP, w: P.SMALL, h: P.SMALL };
      bottom = below + P.PILL_H;
    } else {
      const d = Math.round(lerp(P.DPAD, sc));
      if (d > room || d + 2 * P.CLEAR > below - top) return null;
      put('dpad', P.PAD_OUT + (room - d) / 2, mid - d / 2, d, d);
      put('btnFx', P.PAD_OUT, P.TOP, P.SMALL, P.SMALL, 30, 30); put('infoBtn', P.PAD_OUT + P.SMALL + W.GAP, P.TOP, P.SMALL, P.SMALL, 30, 30);
      put('btnSelect', hw - P.PAD_IN - P.PILL_W, below, P.PILL_W, P.PILL_H, 48, 15);
      if (fab) line = lineAt(P.PAD_OUT, below, hw - P.PAD_IN - P.PILL_W - 16 - P.PAD_OUT, P.PILL_H);
      bottom = below + P.PILL_H;
    }
    return { rects: rects, bottom: bottom, h: hh, code: code, line: line };
  }

  // v: { w, h: the viewport; t, r, b, l: safe-area insets; dpr; fab: a phone, with a Code button and room for the line of a link's game; plain: the classic handheld }.
  // Returns null when the viewport is not for the wide layout, else { area: {w, h}, body, bezel, screen: {w, h, cells}, rects: {id: {x, y, w, h, dw, dh}}, brand }.
  function wideLayout(v) {
    const W = WIDE, hands = v && v.plain ? plainRects : handRects;
    if (!v || !(v.w > v.h)) return null;
    const ins = { t: v.t || 0, r: v.r || 0, b: v.b || 0, l: v.l || 0 }, dpr = v.dpr > 0 ? v.dpr : 1;
    const aw = v.w - ins.l - ins.r, ah = v.h - ins.t - ins.b;
    const body = { x: W.MARGIN_X, y: W.MARGIN_Y, w: aw - 2 * W.MARGIN_X, h: ah - 2 * W.MARGIN_Y };
    const maxH = body.h - 2 * W.BODY_PAD_Y - W.BEZ_TOP - W.BEZ_BOT;
    let cells = Math.floor(Math.min(maxH * dpr / W.SCREEN_H, (body.w - 2 * (v.plain ? PLAIN.HAND_MIN : W.HAND_MIN)) * dpr / W.SCREEN_W));
    const css = function (n, cell) { return Math.ceil(n * cells / dpr - 1e-9); };
    for (; cells >= 1; cells--) {
      const sw = css(W.SCREEN_W), sht = css(W.SCREEN_H);
      if (sw < W.MIN_SCREEN_W) return null;
      if (sht > maxH) continue;
      const bezW = sw + 2 * W.BEZ_X, bezH = sht + W.BEZ_TOP + W.BEZ_BOT, hw = Math.floor((body.w - bezW) / 2);
      for (let k = 20; k >= 0; k--) {
        const sc = k / 20;
        const L = hands(hw, body.h, false, sc, v.fab), R = hands(hw, body.h, true, sc, v.fab);
        if (!L || !R) continue;
        const bezel = { x: body.x + hw, y: body.y + Math.floor((body.h - bezH) / 2), w: bezW, h: bezH };
        if (v.plain && body.h - 2 * W.BODY_PAD_Y - bezH >= W.BRAND_H) bezel.y = body.y + W.BODY_PAD_Y + Math.floor((body.h - 2 * W.BODY_PAD_Y - bezH - W.BRAND_H) / 2);      // the name stands under the picture: both together are in the middle
        const rects = {};
        Object.keys(L.rects).forEach(function (id) { const r = L.rects[id]; rects[id] = { x: body.x + r.x, y: body.y + r.y, w: r.w, h: r.h, dw: r.dw, dh: r.dh }; });
        const rx = body.x + body.w - hw;
        Object.keys(R.rects).forEach(function (id) { const r = R.rects[id]; rects[id] = { x: rx + hw - r.x - r.w, y: body.y + r.y, w: r.w, h: r.h, dw: r.dw, dh: r.dh }; });
        const slack = body.h - 2 * W.BODY_PAD_Y - bezH;
        let brand = slack >= W.BRAND_H ? { x: bezel.x, y: bezel.y + bezH + 2, w: bezW, h: W.BRAND_H } : null;
        if (!brand && body.h - L.bottom >= W.BRAND_H + 10 + W.GAP && hw >= 130) brand = { x: body.x + W.PAD_OUT, y: body.y + body.h - W.BRAND_H - 10, w: hw - W.PAD_OUT - W.PAD_IN, h: W.BRAND_H };   // else under the left hand
        return { area: { w: aw, h: ah }, body: body, bezel: bezel, screen: { w: sw, h: sht, cells: cells, x: bezel.x + W.BEZ_X, y: bezel.y + W.BEZ_TOP }, rects: rects, brand: brand, hand: hw, scale: sc,
fab: R.code ? { x: rx + hw - R.code.x - R.code.w, y: body.y + R.code.y, w: R.code.w, h: R.code.h } : null,
          line: L.line ? { x: body.x + L.line.x, y: body.y + L.line.y, w: L.line.w, h: L.line.h } : null };
      }
    }
    return null;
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
    const touchIds = new Set();      // the pointers that are fingers and went down on a stick or a button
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
        if (ev.pointerType === 'touch') touchIds.add(ev.pointerId);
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
        if (ev.pointerType === 'touch') touchIds.add(ev.pointerId);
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
      const hadStick = activeStickPtr[0] !== null || activeStickPtr[1] !== null;
      btnPtrs.clear();
      touchIds.clear();
      plusBits = 0;
      activeStickPtr[0] = null;
      activeStickPtr[1] = null;
      resetStickVisual(0);
      resetStickVisual(1);
      renderButtonActive();
      if (hadBtns && onButtonChange) onButtonChange(0, -1, false);
      if (hadStick && onStickChange) onStickChange(-1, null);   // the page is told that the sticks are back in the middle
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


    // ---- the sideways layout: wideLayout()'s rectangles onto the page's elements (inline left, top, width and height; the shell gets the class pw) ----
    const WIDE_IDS = ['stickL', 'stickR', 'dpad', 'btnA', 'btnB', 'btnX', 'btnY', 'btnL1', 'btnL2', 'btnR1', 'btnR2', 'btnL3', 'btnR3', 'btnSelect', 'btnStart', 'infoBtn', 'btnMute', 'btnFx'];
    let wideOn = false;
    function wideEl(id) { return (shellEl && shellEl.querySelector('#' + id)) || (doc ? doc.getElementById(id) : null); }
    function setBox(node, r, vars) {
      const st = node.style;
      st.left = r.x + 'px'; st.top = r.y + 'px'; st.width = r.w + 'px'; st.height = r.h + 'px';
      if (vars) { st.setProperty('--dw', r.dw + 'px'); st.setProperty('--dh', r.dh + 'px'); }
    }
    function clearBox(node) {
      ['left', 'top', 'width', 'height', 'right', 'bottom'].forEach(function (k) { node.style[k] = ''; });
      node.style.removeProperty('--dw'); node.style.removeProperty('--dh');
    }
    function setWide(L, tops) {
      if (!shellEl) return false;
      const bezel = shellEl.querySelector('.bezel'), well = shellEl.querySelector('.well'), brand = shellEl.querySelector('.brand');
      if (!!L !== wideOn) clear();     // a rotation moves every control under the thumbs: what was held is released
      if (!L) {
        if (wideOn || shellEl.classList.contains('pw')) {
          shellEl.classList.remove('pw', 'pw-nobrand');
          ['left', 'top', 'width', 'height'].forEach(function (k) { shellEl.style[k] = ''; });
          ['--pw-bx', '--pw-by', '--pw-bw', '--pw-bh'].forEach(function (k) { shellEl.style.removeProperty(k); });
          WIDE_IDS.forEach(function (id) { const e = wideEl(id); if (e) clearBox(e); });
          if (bezel) clearBox(bezel);
          if (well) { well.style.width = ''; well.style.height = ''; }
          if (brand) clearBox(brand);
        }
        wideOn = false;
        return false;
      }
      const t = tops || { l: 0, t: 0 };
      wideOn = true;
      shellEl.classList.add('pw');
      shellEl.classList.toggle('pw-nobrand', !L.brand);
      const st = shellEl.style;
      st.left = t.l + 'px'; st.top = t.t + 'px'; st.width = L.area.w + 'px'; st.height = L.area.h + 'px';
      st.setProperty('--pw-bx', L.body.x + 'px'); st.setProperty('--pw-by', L.body.y + 'px'); st.setProperty('--pw-bw', L.body.w + 'px'); st.setProperty('--pw-bh', L.body.h + 'px');
      WIDE_IDS.forEach(function (id) { const e = wideEl(id); if (e && L.rects[id]) setBox(e, L.rects[id], true); else if (e) clearBox(e); });
      if (bezel) setBox(bezel, L.bezel);
      if (well) { well.style.width = L.screen.w + 'px'; well.style.height = L.screen.h + 'px'; }
      if (brand && L.brand) setBox(brand, L.brand);
      return true;
    }
    function isWide() { return wideOn; }
    function setWing(px) {                  // the upright shell's wing width in CSS px (null: the stylesheet's own)
      if (!shellEl) return;
      if (px == null) shellEl.style.removeProperty('--wing-w');
      else shellEl.style.setProperty('--wing-w', (Math.round(px * 10) / 10) + 'px');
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
      // A browser can lose the pointerup of a finger (a swipe from the edge, a busy page): when no finger is on the glass any more, nothing that a finger held stays held.
      // (The classic pad settles its fingers in the same way, app.js reconcileTouches.)
      const onTouchSync = function (ev) {
        if (!ev || !ev.touches || ev.touches.length) return;
        touchIds.forEach(function (id) { releaseStickPointer(id); releaseButtonPointer(id); });
        touchIds.clear();
      };
      listen(win, 'touchend', onTouchSync, { capture: true, passive: true });
      listen(win, 'touchcancel', onTouchSync, { capture: true, passive: true });
      listen(win, 'blur', clear);
    }

    setShell(opts.initialShell || (shellEl && shellEl.classList.contains('shell-plus') ? 'plus' : 'pocket'), true);

    return {
      poll: poll,
      clear: clear,
      setShell: setShell,
      getShell: getShell,
      setWide: setWide,
      setWing: setWing,
      isWide: isWide,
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
    plusPadCaps: plusPadCaps,
    PLUS_CAPS: PLUS_CAPS,
    WIDE: WIDE,
    wideLayout: wideLayout,
    handsFit: function (hw, hh, fab, plain) { const f = plain ? plainRects : handRects; return !!(f(hw, hh, false, 0, fab) && f(hw, hh, true, 0, fab)); },      // do the smallest buttons fit beside the picture?
    uprightWing: uprightWing,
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
