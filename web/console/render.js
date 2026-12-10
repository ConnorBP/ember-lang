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
  const SLOW_MS = 20, SLOW_RUN = 30;   // ladder: 30 consecutive slow presented frames step the quality down
  const CAD_WIN = 120, SLOW_X = 1.5;   // a frame is slow only if its interval is also over 1.5 x the fastest of the last 120

  function presets() { return window.EPD_PRESETS; }
  function lookOf(name) {
    const p = presets();
    return p.presets[name] || p.presets[p.default];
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
    let ladder = 0, slowRun = 0, lastRaf = 0, cadN = 0;               // 0 full, 1 level 2 dropped, 2 bloom dropped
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
    const cad = new Float64Array(CAD_WIN);                  // recent rAF intervals (the display's cadence)
    const self = {
      isGL: false, setPalette: setPalette, draw: draw, resize: resize, invalidate: invalidate,
      setScreen: setScreen, setFloor: setFloor, setLevel: setLevel, setCalm: setCalm, frame: frame,
      get canvas() { return cur; }, get gl() { return pipe ? pipe.gl : null; }, get screen() { return screen; },
      get shown() { return shown; }, get plane() { return planeOn; }, get gain() { return gain; }, get ladder() { return ladder; },
      status: function () { return pipe ? pipe.status() : null; }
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
      if (ladder === 0) return P;
      return Object.assign({}, P, ladder >= 2 ? { k1: 0, k2: 0 } : { k2: 0 });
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
      ladder = 0; slowRun = 0;                               // the ladder resets on a preset change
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

    // The app calls this on every animation frame: now = the rAF time, drew = draw() returned true. The ladder
    // (spec 8): 30 consecutive presented frames whose rAF interval is over 20 ms AND over 1.5 x the fastest recent
    // interval drop level 2, then the bloom. The second test keeps a steady 30 Hz display (every interval 33 ms)
    // from reading as a slow GPU: only a frame that is slow against the display's own cadence counts.
    function frame(now, drew) {
      const d = now - lastRaf; lastRaf = now;
      if (d > 0 && d <= 250) cad[cadN++ % CAD_WIN] = d;      // a stall or a hidden tab is not the cadence
      if (!drew || mode !== 'gl' || !fxOn() || ladder >= 2) return;
      if (d > 250) return;                                   // a stall or a hidden tab, not a slow GPU
      let mn = 1e9;
      for (let i = 0, n = Math.min(cadN, CAD_WIN); i < n; i++) if (cad[i] < mn) mn = cad[i];
      if (d > SLOW_MS && d > SLOW_X * mn) { if (++slowRun >= SLOW_RUN) { slowRun = 0; ladder++; rebuildLut(); invalidate(); } }
      else slowRun = 0;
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
    presets: function () { return presets(); }
  };
})();
