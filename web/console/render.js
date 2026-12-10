/* EP.Render: the lit display (docs/planning/plan_DISPLAY.md). Classic script. Needs display.js (EPD: the LUT, the GLSL,
   the 6-pass WebGL1 pipeline; a byte copy of tools/display/display.js) and display_presets.js (EPD_PRESETS).
   WebGL path: EPD.create. Fallback: a Canvas2D path that reads the same integer LUT (so it is byte-exact with the
   GL "off" look), a device-pixel canvas for its cell grid and a CSS vignette (#fxOverlay). screen = off | crisp | soft | glow. */
(function () {
  'use strict';
  const EP = (window.EP = window.EP || {});
  const EPD = window.EPD;
  const W = 160, H = 144;
  const SLEW = 8;                 // Calm: the shown level moves toward the cart's by at most this much per presented frame
  const RISE = 0.015;             // Calm: the shown mean light may rise by at most this per presented frame
  // the quality ladder (spec 8): slow = a rAF interval over SLOW_MS; RUN slow presented frames start an experiment of
  // TRIAL frames, kept at KEEP x the slow median or under SLOW_MS; a failure waits WAIT presented frames, doubling to WAIT_MAX
  const LADDER = { SLOW_MS: 20, RUN: 30, TRIAL: 30, KEEP: 0.8, STALL_MS: 250, WAIT: 600, WAIT_MAX: 9600 };

  function presets() { return window.EPD_PRESETS; }
  function lookOf(name) {
    const p = presets();
    return p.presets[name] || p.presets[p.default];
  }

  function median(a, n) {
    const b = Array.prototype.slice.call(a, 0, n).sort(function (x, y) { return x - y; });
    return (b[(n - 1) >> 1] + b[n >> 1]) / 2;
  }
  // The quality ladder as a pure state machine, so the tests can drive it frame by frame. It needs no idea of the
  // display's rate: it experiments. RUN consecutive presented frames slower than SLOW_MS step one level down, and the
  // median interval of the next TRIAL presented frames decides. KEEP x the slow run's median or better (20% faster),
  // or under SLOW_MS, keeps the step, and a further step may follow by the same rule. Otherwise the display or the
  // page is the limit, not our GPU work: the level is restored and no experiment starts for `backoff` presented
  // frames (WAIT, doubling on each failure up to WAIT_MAX). Frames that were not presented (redraw-on-change) and
  // stalls over STALL_MS do not count. reset() (a preset change) clears everything.
  function createLadder() {
    const run = new Float64Array(LADDER.RUN), trial = new Float64Array(LADDER.TRIAL);
    const L = {};
    function reset() {
      L.level = 0; L.state = 'watch'; L.run = 0; L.n = 0; L.from = 0; L.base = 0; L.last = 0;
      L.wait = 0; L.backoff = LADDER.WAIT; L.tried = 0; L.kept = 0; L.reverted = 0; L.counted = 0;
    }
    // One frame: d = its rAF interval, drew = it was presented, next(level) = the next level down that changes the
    // look (or -1). Returns true when the level changed.
    function frame(d, drew, next) {
      if (!drew || !(d > 0) || d > LADDER.STALL_MS) return false;
      L.counted++;
      if (L.state === 'trial') {
        trial[L.n++] = d;
        if (L.n < LADDER.TRIAL) return false;
        L.last = median(trial, LADDER.TRIAL); L.state = 'watch'; L.run = 0; L.n = 0;
        if (L.last < LADDER.SLOW_MS || L.last <= LADDER.KEEP * L.base) { L.kept++; return false; }
        L.level = L.from; L.reverted++;
        L.wait = L.backoff; L.backoff = Math.min(LADDER.WAIT_MAX, L.backoff * 2);
        return true;
      }
      if (L.wait > 0) { L.wait--; return false; }
      if (d <= LADDER.SLOW_MS) { L.run = 0; return false; }
      run[L.run++] = d;
      if (L.run < LADDER.RUN) return false;
      L.run = 0;
      const to = next(L.level);
      if (to < 0) return false;
      L.base = median(run, LADDER.RUN); L.from = L.level; L.level = to; L.state = 'trial'; L.n = 0; L.tried++;
      return true;
    }
    function status() {
      return { level: L.level, state: L.state, run: L.run, trial: L.n, from: L.from, base: L.base, last: L.last,
               wait: L.wait, backoff: L.backoff, tried: L.tried, kept: L.kept, reverted: L.reverted, counted: L.counted };
    }
    reset();
    return { frame: frame, reset: reset, status: status, get level() { return L.level; } };
  }
  // the ladder's levels for a look: 0 full, 1 level 2 dropped (k2 = 0), 2 bloom dropped; ladderNext skips a level that
  // changes nothing (Crisp has k2 = 0 already, so its one step is 0 -> 2). No look (screen off): no ladder.
  function ladderK(P, level) { return level === 0 ? [P.k1, P.k2] : level === 1 ? [P.k1, 0] : [0, 0]; }
  function ladderNext(P, level) {
    if (!P) return -1;
    const a = ladderK(P, level);
    for (let n = level + 1; n <= 2; n++) { const b = ladderK(P, n); if (b[0] !== a[0] || b[1] !== a[1]) return n; }
    return -1;
  }

  function create(canvas, overlayEl) {
    const forceNoGL = (location.hash === '#no-webgl');
    const parent = canvas.parentNode;
    let glCanvas = canvas;          // the canvas that holds (or held) the WebGL context
    let c2dCanvas = null;           // the 2D canvas (the original one when GL was never tried)
    let cur = canvas;               // the visible canvas
    let pipe = null;                // EPD.create(...) result while GL is live
    let mode = '2d';                // 'gl' | '2d'
    let screen = presets().default, floor = 0, calm = false;
    let target = 100, shown = 100, gain = 1, prevY = 0, primed = false;     // backlight: the cart's level, the shown level; Calm gain
    const lad = createLadder();                             // the quality ladder (level 0 full, 1 level 2 dropped, 2 bloom dropped)
    let lastRaf = 0, lastDrew = false;
    let s = 1, dpr = 1, cssW = 160, cssH = 144;
    let pal = new Uint8Array(64);
    for (let i = 0; i < 16; i++) pal[i * 4 + 3] = 255;
    const lastFb = new Uint8Array(W * H);
    const lastPlane = new Uint8Array(W * H);                // the light plane (0..100, 255 = ambient) while planeOn
    let planeOn = false;
    const lut32 = new Uint32Array(101 * 16);                // the 2D path with the plane: every level's colours
    let haveFb = false, dirty = true;
    let ctx2d = null, img = null, px32 = null;
    let gridEl = null;                                      // the 2D path's cell grid: a canvas of device pixels over the screen
    const lutBytes = new Uint8Array(16 * 256 * 4);          // the CPU copy, also used for the 2D path and Calm
    const row32 = new Uint32Array(16);
    const lum = new Float64Array(16);
    const hist = new Int32Array(16);
    const self = {
      isGL: false, setPalette: setPalette, draw: draw, resize: resize, invalidate: invalidate,
      setScreen: setScreen, setFloor: setFloor, setLevel: setLevel, setCalm: setCalm, frame: frame,
      get canvas() { return cur; }, get gl() { return pipe ? pipe.gl : null; }, get screen() { return screen; },
      get shown() { return shown; }, get plane() { return planeOn; }, get gain() { return gain; }, get ladder() { return lad.level; },
      status: function () {                                 // the GL state (none on the 2D path) and the ladder's
        const st = pipe ? pipe.status() : {};
        st.ladder = lad.status();
        return st;
      }
    };

    function copyAttrs(from, to) {
      to.className = from.className;
      const label = from.getAttribute('aria-label');
      if (label) to.setAttribute('aria-label', label);
      if (from.getAttribute('role')) to.setAttribute('role', from.getAttribute('role'));
    }

    // ---- the look -------------------------------------------------------------------------------
    function fxOn() { return screen !== 'off'; }
    function effectiveLook() {          // the preset's uniforms, trimmed by the quality ladder
      const P = lookOf(screen);
      if (lad.level === 0) return P;
      const k = ladderK(P, lad.level);
      return Object.assign({}, P, { k1: k[0], k2: k[1] });
    }
    function rebuildLut() {
      EPD.buildLut(pal, lookOf(screen), floor, lutBytes);
      if (pipe) pipe.setLook(effectiveLook(), floor);
    }

    // ---- 2D --------------------------------------------------------------------------------------
    function ensure2d() {
      if (c2dCanvas === null) {
        if (!glCanvas.__triedGL) { c2dCanvas = glCanvas; }          // never had a GL context
        else {
          c2dCanvas = document.createElement('canvas');
          copyAttrs(glCanvas, c2dCanvas);
          parent.insertBefore(c2dCanvas, glCanvas.nextSibling);
        }
        c2dCanvas.width = W; c2dCanvas.height = H;
      }
      if (!ctx2d) {
        ctx2d = c2dCanvas.getContext('2d', { alpha: false });
        img = ctx2d.createImageData(W, H);
        px32 = new Uint32Array(img.data.buffer);
      }
      return ctx2d;
    }
    function use2d() {
      ensure2d();
      pipe = null;
      mode = '2d'; self.isGL = false;
      if (glCanvas !== c2dCanvas) glCanvas.style.display = 'none';
      c2dCanvas.style.display = '';
      cur = c2dCanvas;
      rebuildLut();
      applySize();
      invalidate();
    }
    function draw2d() {
      if (!ctx2d) return;
      const sg = gain < 1 ? Math.sqrt(gain) : 1;                          // gain 1: the LUT bytes untouched
      const fill = function (dst, at, level) {
        const o = level * 16 * 4;
        for (let i = 0; i < 16; i++) {
          let r = lutBytes[o + i * 4], g = lutBytes[o + i * 4 + 1], b = lutBytes[o + i * 4 + 2];
          if (sg < 1) { r = Math.floor(r * sg + 0.5); g = Math.floor(g * sg + 0.5); b = Math.floor(b * sg + 0.5); }
          dst[at + i] = (r | (g << 8) | (b << 16) | (255 << 24)) >>> 0;
        }
      };
      if (planeOn) {                                                       // px32[i] = lut32[L * 16 + fb[i]], L = plane or backlight
        for (let l = 0; l <= 100; l++) fill(lut32, l * 16, l);
        const amb = shown * 16;
        for (let i = 0; i < W * H; i++) { const l = lastPlane[i]; px32[i] = lut32[(l > 100 ? amb : l * 16) + (lastFb[i] & 15)]; }
      } else {
        fill(row32, 0, shown);
        for (let i = 0; i < W * H; i++) px32[i] = row32[lastFb[i] & 15];
      }
      ctx2d.putImageData(img, 0, 0);
    }

    // ---- GL --------------------------------------------------------------------------------------
    function tryGL() {
      glCanvas.__triedGL = true;
      try { pipe = EPD.create(glCanvas); } catch (e) { pipe = null; }
      if (!pipe) return false;
      pipe.setPalette(pal);
      pipe.setLook(effectiveLook(), floor);
      mode = 'gl'; self.isGL = true; cur = glCanvas;
      return true;
    }

    // ---- sizing ----------------------------------------------------------------------------------
    function cssLen(n) { return (n / dpr) + 'px'; }        // n device px
    function applySize() {
      const w = cssLen(W * s), h = cssLen(H * s);
      [glCanvas, c2dCanvas, gridEl].forEach(function (c) {
        if (!c) return;
        c.style.width = w; c.style.height = h;
      });
      if (mode === 'gl') {
        if (glCanvas.width !== W * s || glCanvas.height !== H * s) { glCanvas.width = W * s; glCanvas.height = H * s; }
      } else if (c2dCanvas) {
        c2dCanvas.width = W; c2dCanvas.height = H;   // (re)setting clears; the caller redraws
        ctx2d = c2dCanvas.getContext('2d', { alpha: false });
        img = ctx2d.createImageData(W, H);
        px32 = new Uint32Array(img.data.buffer);
      }
      applyOverlay();
    }
    // The 2D path's cell gap and vignette, with the shader's sRGB factors (spec 5). The gap is drawn into a canvas of
    // W*s x H*s device pixels with the same box as the screen canvas: whatever the browser does to that box (snap it,
    // or resample it under an emulated pixel ratio), it does the same to both, so each line stays on the first device
    // column and row of its cell. (A CSS gradient lattice is laid out on its own: under DevTools' emulated ratio the
    // 160x144 canvas came out 1122 px wide at dpr 3, cells 7 or 8 px, and the 7-px lattice drifted off them.)
    function applyOverlay() {
      if (!overlayEl) return;
      const P = lookOf(screen), ge = EPD.gapEff(P.gap, s);
      const on = fxOn() && mode !== 'gl';
      overlayEl.style.width = cssLen(W * s); overlayEl.style.height = cssLen(H * s);
      overlayEl.style.setProperty('--vig-a', (1 - Math.sqrt(1 - P.vig / 2)).toFixed(4));
      overlayEl.classList.toggle('on', on && P.vig > 0);
      drawGrid(on ? ge : 0);
    }
    function drawGrid(ge) {
      if (!gridEl && ge > 0) {
        gridEl = document.createElement('canvas');
        gridEl.className = 'fx-grid'; gridEl.setAttribute('aria-hidden', 'true');
        overlayEl.parentNode.insertBefore(gridEl, overlayEl);
      }
      if (!gridEl) return;
      gridEl.style.display = ge > 0 ? '' : 'none';
      if (!(ge > 0)) return;
      gridEl.style.width = cssLen(W * s); gridEl.style.height = cssLen(H * s);
      const cw = W * s, ch = H * s, a = (1 - Math.sqrt(1 - ge)).toFixed(4);
      if (gridEl.width === cw && gridEl.height === ch && gridEl.__a === a) return;
      gridEl.width = cw; gridEl.height = ch; gridEl.__a = a;
      const g = gridEl.getContext('2d');
      g.clearRect(0, 0, cw, ch);
      g.fillStyle = 'rgba(0,0,0,' + a + ')';
      for (let x = 0; x < W; x++) g.fillRect(x * s, 0, 1, ch);
      for (let y = 0; y < H; y++) g.fillRect(0, y * s, cw, 1);              // a crossing takes both, as in the shader
    }

    function resize(aw, ah) {
      dpr = window.devicePixelRatio || 1;
      s = Math.max(1, Math.floor(Math.min(aw * dpr / W, ah * dpr / H)));
      cssW = W * s / dpr; cssH = H * s / dpr;
      applySize();
      invalidate();
      return { s: s, cssW: cssW, cssH: cssH };
    }

    // ---- state ---------------------------------------------------------------------------------------
    function invalidate() { dirty = true; if (haveFb) present(false); }
    function setPalette(rgba64) {
      pal = new Uint8Array(64);
      pal.set(rgba64.subarray ? rgba64.subarray(0, 64) : rgba64);
      if (pipe) pipe.setPalette(pal);
      rebuildLut();
      invalidate();
    }
    function setScreen(name) {
      screen = (name === 'off' || presets().presets[name]) ? name : presets().default;
      lad.reset();                                           // the ladder resets on a preset change
      rebuildLut(); applyOverlay(); invalidate();
    }
    function setFloor(n) { floor = Math.max(0, Math.min(100, n | 0)); rebuildLut(); invalidate(); }
    function setLevel(n) {
      n = Math.max(0, Math.min(100, n | 0));
      if (n === target) return;
      target = n;
      if (!calm) shown = n;                                  // Calm slews (below); otherwise hard cuts stay hard
      dirty = true;                                          // the next draw() presents (and takes one slew step)
    }
    function setCalm(on) {
      calm = !!on;
      if (!calm) { shown = target; gain = 1; }
      prevY = 0; primed = false;
      invalidate();
    }

    // Calm: one pass over the frame for the mean light Y (16-bin histogram x the shown colours, gamma-2 light);
    // the gain keeps the shown Y from rising more than RISE per presented frame and recovers at the same rate.
    function limiter() {
      let y = 0;
      const lumAt = function (level, i) {
        const o = (level * 16 + i) * 4;
        const r = lutBytes[o] / 255, g = lutBytes[o + 1] / 255, b = lutBytes[o + 2] / 255;
        return 0.2126 * r * r + 0.7152 * g * g + 0.0722 * b * b;
      };
      if (planeOn) {                                      // each pixel at its own level
        for (let i = 0; i < W * H; i++) { const l = lastPlane[i]; y += lumAt(l > 100 ? shown : l, lastFb[i] & 15); }
      } else {
        hist.fill(0);
        for (let i = 0; i < W * H; i++) hist[lastFb[i] & 15]++;
        for (let i = 0; i < 16; i++) { lum[i] = lumAt(shown, i); y += hist[i] * lum[i]; }
      }
      y /= W * H;
      const cap = prevY + RISE;
      gain = primed && y > cap && y > 0 ? cap / y : 1;   // the first frame after Calm turns on is not a rise
      prevY = y * gain; primed = true;
    }

    function present(advance) {         // advance: a draw() frame, the only one that takes a slew step or moves the gain
      dirty = false;
      if (calm && advance) {
        if (shown !== target) shown = shown < target ? Math.min(target, shown + SLEW) : Math.max(target, shown - SLEW);
        limiter();
      }
      if (mode === 'gl') {
        if (!pipe || pipe.gl.isContextLost()) return;
        pipe.draw({ fb: lastFb, level: shown, plane: planeOn ? lastPlane : null, s: s, fx: fxOn(), glow: calm ? 0.5 : 1, gain: gain });
      } else draw2d();
    }

    // The app's per-frame call. fb: the 160x144 index bytes. Draws only when something changed (spec 7.4): the
    // framebuffer bytes, the level, the prefs or the size; Calm keeps drawing while its slew or gain is moving.
    // Returns true when a frame was presented.
    function draw(fb, disp) {
      if (disp) setLevel(disp.level);                        // the cart's display block (app.js display())
      let changed = false;
      const plane = disp && disp.plane ? disp.plane : null;
      if (!!plane !== planeOn) { planeOn = !!plane; changed = true; if (!plane) lastPlane.fill(255); }
      if (plane && plane !== lastPlane) {
        for (let i = 0; i < W * H; i++) { const v = plane[i]; if (lastPlane[i] !== v) { lastPlane[i] = v; changed = true; } }
      }
      if (fb !== lastFb) {
        for (let i = 0; i < W * H; i++) { const v = fb[i]; if (lastFb[i] !== v) { lastFb[i] = v; changed = true; } }
      }
      const first = !haveFb;
      haveFb = true;
      if (!(changed || first || dirty || (calm && (shown !== target || gain < 1)))) return false;
      present(true);
      return true;
    }

    // The app calls this on every animation frame: now = the rAF time, drew = draw() returned true. It feeds the
    // quality ladder (createLadder) while the GL path draws a look. A presented frame's interval is the one that
    // follows it (until this rAF): a slow GPU delays the frame after the work, so the interval after a skipped frame
    // says nothing about the GPU even when the next frame is presented.
    function frame(now, drew) {
      const d = now - lastRaf, prev = lastDrew;
      lastRaf = now; lastDrew = drew;
      if (mode !== 'gl' || !fxOn()) return;
      if (lad.frame(d, prev, function (l) { return ladderNext(lookOf(screen), l); })) { rebuildLut(); invalidate(); }
    }

    // ---- boot ------------------------------------------------------------------------------------
    glCanvas.addEventListener('webglcontextlost', function (ev) {
      ev.preventDefault();
      use2d();
    });
    glCanvas.addEventListener('webglcontextrestored', function () {
      try {
        if (tryGL()) {
          glCanvas.style.display = '';
          if (c2dCanvas && c2dCanvas !== glCanvas) c2dCanvas.style.display = 'none';
          applySize();
          invalidate();
        }
      } catch (e) { /* stay on 2D */ }
    });

    rebuildLut();
    if (forceNoGL || !tryGL()) {
      if (!forceNoGL && glCanvas.__triedGL) {
        // The canvas now belongs to a (failed) WebGL context: swap in a clean 2D canvas.
        c2dCanvas = null;
      }
      use2d();
    } else {
      applySize();
    }
    return self;
  }

  EP.Render = {
    create: create,
    // pure helpers, shared with the tests (console/tests/display_lut_test.cjs)
    buildLut: function (pal, preset, floor, out) { return EPD.buildLut(pal, preset, floor, out); },
    gapEff: function (gap, s) { return EPD.gapEff(gap, s); },
    gauss9: function (sigma) { return EPD.gauss9(sigma); },
    LADDER: LADDER, createLadder: createLadder, ladderNext: ladderNext,
    presets: function () { return presets(); }
  };
})();
