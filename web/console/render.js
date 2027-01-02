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
  const PAL_STEP = 16;            // Calm: each channel of the shown palette (and glow byte) moves toward the cart's by at most this much per presented frame
  const RISE = 0.015;             // Calm: the shown mean light may rise by at most this per presented frame
  // ---- Calm: the colour guard (docs/planning/plan_CALM_COLOUR.md) --------------------------------------------------
  // The brightness limiter below cannot see a screen that flips between two colours of the same light (a red and a green
  // cls()). The guard watches the mean colour of every 8x8 cell (20 x 18 cells), integers only, and lets the picture reverse
  // its colour over a large part of the screen (>= 1/8 of the cells) at most BUDGET times in any WINDOW cart frames (three
  // flashes a second: WCAG 2.3.1), and a reversal that involves a saturated red at most BUDGET_RED times. A picture that
  // would be one reversal too many is held back: the screen keeps the last allowed picture until a slot is free. The C++
  // twin is ColourGuard in console/display/display_core.cpp; the numbers and the order of every step must match.
  const CG = {
    CELL: 8, CW: 20, CH: 18, N: 360,
    STEP: 1536, STEP_RED: 768,    // a cell has moved when a channel of its 64-pixel sum (7 bit gamma values, 0..8128) is this far from its anchor (24/127 and 12/127)
    AREA_DIV: 8,                  // large = at least N / AREA_DIV cells reverse in one picture
    HIST: 8, TOL: 768,            // a cell remembers its last HIST anchors; a move that lands within TOL (12/127) of one of them, on every channel, is a RETURN (a cycle of 3 to HIST + 1 colours)
    WINDOW: 60, BUDGET: 6, BUDGET_RED: 4
  };
  function createColourGuard(opts) {
    const measureOnly = !!(opts && opts.measureOnly);       // the scan tool: never holds, only measures
    const N = CG.N, CW = CG.CW;
    const sr = new Int32Array(N), sg = new Int32Array(N), sb = new Int32Array(N);       // the candidate picture's cell sums
    const ar = new Int32Array(N), ag = new Int32Array(N), ab = new Int32Array(N);       // the anchors: each cell's sums when it last moved
    const dr = new Int32Array(N), dg = new Int32Array(N), db = new Int32Array(N);       // the direction of its last move
    const HIST = CG.HIST, hr = new Int32Array(N * HIST), hg = new Int32Array(N * HIST), hb = new Int32Array(N * HIST);    // each cell's earlier anchors (a ring: hp the next slot, hc how many are valid)
    const hp = new Uint8Array(N), hc = new Uint8Array(N);
    const fl = new Uint8Array(N);                                                       // this picture: 0 still, 1 moved, 2 reversed, +4 red
    const lvrow = new Int32Array(256);
    const pk = new Int32Array(101 * 16), pkPal = new Uint8Array(64);                    // (level, index) -> three 7 bit channels, 10 bits each
    const evAll = new Int32Array(CG.BUDGET), evRed = new Int32Array(CG.BUDGET_RED);     // the frames of the allowed reversals, newest at the head
    let hAll = 0, hRed = 0, frame = 0, primed = false, pkOk = false, held = 0;
    function resetEvents() { evAll.fill(-1000000); evRed.fill(-1000000); hAll = 0; hRed = 0; }
    resetEvents();
    function entry(pal, l, i) {
      const o = i * 4;
      return ((((pal[o] * l + 50) / 100 | 0) >> 1) << 20) | ((((pal[o + 1] * l + 50) / 100 | 0) >> 1) << 10) | (((pal[o + 2] * l + 50) / 100 | 0) >> 1);
    }
    function sums(fb, plane, pal, level) {                  // one pass: the cell sums of this picture
      if (plane) {
        let same = pkOk;
        for (let i = 0; same && i < 64; i++) if (pkPal[i] !== pal[i]) same = false;
        if (!same) { for (let l = 0; l <= 100; l++) for (let i = 0; i < 16; i++) pk[l * 16 + i] = entry(pal, l, i); pkPal.set(pal); pkOk = true; }
      } else {
        for (let i = 0; i < 16; i++) pk[i] = entry(pal, level, i);
      }
      if (plane) for (let l = 0; l < 256; l++) lvrow[l] = (l > 100 ? level : l) * 16;   // a plane value's row in pk: 255 (and anything over 100) is the backlight level
      sr.fill(0); sg.fill(0); sb.fill(0);
      for (let y = 0; y < 144; y++) {
        const row = y * 160, c0 = (y >> 3) * CW;
        for (let cx = 0; cx < CW; cx++) {
          const b = row + cx * 8;
          let a = 0;
          if (plane) {
            a = pk[lvrow[plane[b]] + (fb[b] & 15)] + pk[lvrow[plane[b + 1]] + (fb[b + 1] & 15)] + pk[lvrow[plane[b + 2]] + (fb[b + 2] & 15)] + pk[lvrow[plane[b + 3]] + (fb[b + 3] & 15)] +
                pk[lvrow[plane[b + 4]] + (fb[b + 4] & 15)] + pk[lvrow[plane[b + 5]] + (fb[b + 5] & 15)] + pk[lvrow[plane[b + 6]] + (fb[b + 6] & 15)] + pk[lvrow[plane[b + 7]] + (fb[b + 7] & 15)];
          } else {
            a = pk[fb[b] & 15] + pk[fb[b + 1] & 15] + pk[fb[b + 2] & 15] + pk[fb[b + 3] & 15] +
                pk[fb[b + 4] & 15] + pk[fb[b + 5] & 15] + pk[fb[b + 6] & 15] + pk[fb[b + 7] & 15];
          }
          const c = c0 + cx;
          sr[c] += a >> 20; sg[c] += (a >> 10) & 1023; sb[c] += a & 1023;
        }
      }
    }
    function satRed(r, g, b) { const R = r * r, S = R + g * g + b * b; return S > 0 && 5 * R >= 4 * S; }
    function plainRed(r, g, b) { const R = r * r, S = R + g * g + b * b; return S > 0 && 5 * R < 3 * S; }   // clearly not red
    function adopt() {                                      // the picture is shown: anchors and directions follow the cells that moved
      for (let c = 0; c < N; c++) {
        if (fl[c] === 0) continue;
        const o = c * HIST + hp[c]; hr[o] = ar[c]; hg[o] = ag[c]; hb[o] = ab[c]; hp[c] = (hp[c] + 1) % HIST; if (hc[c] < HIST) hc[c]++;
        dr[c] = sr[c] - ar[c]; dg[c] = sg[c] - ag[c]; db[c] = sb[c] - ab[c];
        ar[c] = sr[c]; ag[c] = sg[c]; ab[c] = sb[c];
      }
    }
    return {
      // the cart frames run (not display refreshes), presented or not: the clock of the budget
      tick: function (n) { frame += n === undefined ? 1 : n; },
      // a launch, Reset, reboot or Calm on: the next picture is the reference and no history is kept
      reset: function () { primed = false; resetEvents(); held = 0; pkOk = false; fl.fill(0); hp.fill(0); hc.fill(0); },
      // pal: the 16 shown colours (rgba bytes); fb: 23040 index bytes; plane: the light plane or null; level: the backlight 0..100.
      // true = show it, false = hold the last one back.
      check: function (fb, plane, pal, level) {
        sums(fb, plane, pal, level);
        if (!primed) {
          ar.set(sr); ag.set(sg); ab.set(sb); dr.fill(0); dg.fill(0); db.fill(0); primed = true; return true;
        }
        let rev = 0, redRev = 0;
        for (let c = 0; c < N; c++) {
          const ex = sr[c] - ar[c], ey = sg[c] - ag[c], ez = sb[c] - ab[c];
          const m = Math.max(ex < 0 ? -ex : ex, ey < 0 ? -ey : ey, ez < 0 ? -ez : ez);
          let f = 0;
          if (m >= CG.STEP_RED) {
            const red = (satRed(ar[c], ag[c], ab[c]) && plainRed(sr[c], sg[c], sb[c])) || (satRed(sr[c], sg[c], sb[c]) && plainRed(ar[c], ag[c], ab[c]));
            if (m >= CG.STEP || red) {
              f = 1;
              let back = ex * dr[c] + ey * dg[c] + ez * db[c] < 0;
              for (let j = 0, n = hc[c]; !back && j < n; j++) {      // a return to one of the earlier colours of this cell: a cycle of three or more
                const o = c * HIST + j;
                if (sr[c] - hr[o] < CG.TOL && hr[o] - sr[c] < CG.TOL && sg[c] - hg[o] < CG.TOL && hg[o] - sg[c] < CG.TOL && sb[c] - hb[o] < CG.TOL && hb[o] - sb[c] < CG.TOL) back = true;
              }
              if (back) { f = 2; rev++; if (red) { f |= 4; redRev++; } }
            }
          }
          fl[c] = f;
        }
        const large = rev * CG.AREA_DIV >= N;
        if (large && !measureOnly) {
          const needRed = redRev * CG.AREA_DIV >= N;
          const okAll = frame - evAll[hAll] >= CG.WINDOW;        // the oldest of the last BUDGET allowed reversals has left the window
          const okRed = !needRed || frame - evRed[hRed] >= CG.WINDOW;
          if (!(okAll && okRed)) { held++; return false; }
          evAll[hAll] = frame; hAll = (hAll + 1) % CG.BUDGET;
          if (needRed) { evRed[hRed] = frame; hRed = (hRed + 1) % CG.BUDGET_RED; }
        }
        adopt();
        return true;
      },
      get held() { return held; },
      // measuring only (the scan tool): the last picture's reversing cells, 0 when nothing was measured
      get lastReversals() { let n = 0; for (let c = 0; c < N; c++) if (fl[c] & 2) n++; return n; },
      get lastRedReversals() { let n = 0; for (let c = 0; c < N; c++) if (fl[c] & 4) n++; return n; }
    };
  }

  // the quality ladder's numbers (spec 8; createLadder says how they are used)
  const LADDER = {
    WINDOW: 30,                     // the watch window, and each measurement (trial, refine, probe), in counted intervals
    TRIM: 3, HITCH_X: 2.5,          // a window's statistic: the mean without up to TRIM of its largest intervals, each
                                    // over HITCH_X x the window's median (a hitch decides nothing; a double vsync does)
    WARMUP: 60,                     // counted intervals after a reset that no window and no clock sees (the cold load)
    MIN_MS: 20, FLOOR_X: 1.25,      // T = max(MIN_MS, FLOOR_X x F)
    MARGIN_MS: 2.5, MARGIN_X: 0.15, // a trial is kept when the cheap level's window b <= c - max(MARGIN_MS, MARGIN_X x c),
                                    // c = the fresh window back at the level the trial started from (the A/B/A check)
    FAST_MS: 18,                    // refine and probe keep a mean < FAST_MS
    DECAY_N: 10,                    // F decays to the median of the last DECAY_N watch blocks (WINDOW intervals each) when all are below F / FLOOR_X
    GIVEUP: 3,                      // after GIVEUP failed trials in a row no trial starts until a reset or forgive (steps up still run)
    REFINE_X: 1.1,                  // level 1 is kept at a mean <= REFINE_X x the trial's
    PROBE_X: 1.15,                  // a step up is kept at a mean <= max(FAST_MS, PROBE_X x the level's last window)
    STALL_MS: 250,                  // a longer interval (a stall, a hidden tab) is not counted
    WAIT: 600, WAIT_MAX: 9600,      // the back-off after a failed trial, in counted frames
    PROBE: 1800, PROBE_MAX: 14400   // the step-up clock, in counted frames
  };

  function presets() { return window.EPD_PRESETS; }
  function lookOf(name) {
    const p = presets();
    return p.presets[name] || p.presets[p.default];
  }

  // The quality ladder (spec 8) as a pure state machine, fed one presented frame's interval at a time, so the tests
  // can drive it with traces. Levels: 0 the full look, 1 without the level-2 halo (k2 = 0, no P4/P5), 2 without the
  // bloom; `levels` holds the ones that change the look (ladderLevels). It learns the screen's own rate:
  //   Every window decision uses the window's TRIMMED mean: its WINDOW counted intervals without up to TRIM hitches (the
  //   largest ones, each over HITCH_X x the window's median), so a hitch starts and decides nothing but a double vsync
  //   (33 ms at 60 Hz) is a frame like any other. The first WARMUP counted intervals after a reset go to no
  //   window and no clock.
  //   watch   the last WINDOW counted intervals. Their trimmed mean over T = max(MIN_MS, FLOOR_X x F) starts a trial
  //           unless a back-off wait runs. F, the learned floor, starts at 0 and only a failed trial raises it. It decays
  //           slowly: every WINDOW counted intervals in watch is a block (non-overlapping), and when the last DECAY_N
  //           blocks are ALL below F / FLOOR_X, F becomes their MEDIAN (so one block that straddles the end of a slowdown
  //           cannot leave a high floor). CPU jank near F never decays it; a false floor from a passing slowdown is gone
  //           after about DECAY_N x WINDOW fast intervals. No trial starts at the cheapest level (probes do start there),
  //           and none after GIVEUP failed trials in a row (`failedRun`; a kept trial or any reset zeroes it): the
  //           ladder rests (status.resting) until sync() resets it or forgive() is called. Probes (step ups) still run.
  //   trial   the cheapest level for WINDOW intervals -> b. The window that started it was chosen because it was
  //           slow, so it is no yardstick; the check below makes a fresh one.
  //   check   back at the level the trial started from, for WINDOW intervals -> c, an unselected window. The cheaper
  //           level is kept when b <= c - max(MARGIN_MS, MARGIN_X x c): refine (or watch at the cheapest level), and the
  //           step-up clock starts. Otherwise the display or the page was the limit: the level stays, F = max(F, c) so
  //           that cadence never starts a trial again, and no trial for `backoff` counted frames (WAIT, doubling on
  //           each failed trial up to WAIT_MAX).
  //   refine  level 1, when the look has it between the trial's start and the cheapest level, for WINDOW intervals:
  //           kept at <= REFINE_X x b or < FAST_MS, else back to the cheapest level.
  //   probe   below level 0, once `probe` counted frames have passed (the clock starts when a trial is kept and
  //           restarts when a step up is kept; PROBE, doubling after each failed probe up to PROBE_MAX), one level up
  //           for WINDOW intervals: kept at <= max(FAST_MS, PROBE_X x the level's last window mean), else one back. A
  //           step up that reaches level 0 also starts the current back-off wait (not doubled), so no trial follows it at once.
  // Each level change clears the window and the blocks. Frames not presented (redraw-on-change) and intervals over
  // STALL_MS are not counted and break nothing. sync() resets it all when the look, the scale, the canvas size or the
  // GL context changes; nothing else does (a cart switch only forgives). The waits only double; a success does not shorten them.
  // forgive(reason) zeroes failedRun and nothing else (not F, not the back-off wait, not the level): the page calls it when
  // a cart is cold loaded or switched (its CPU profile may differ) and when the tab becomes visible again (the GPU's
  // load may have come from outside the page). The console's GPU work is the same for every cart, so nothing else is
  // forgotten; status().forgave is the last reason.
  function createLadder(levels) {
    const N = LADDER.WINDOW, win = new Float64Array(N), tw = new Float64Array(N), tmp = new Float64Array(N), bw = new Float64Array(N), L = {};
    let key = null;
    L.forgave = '';
    function reset(lv) {
      L.levels = (lv || L.levels || [0]).slice();
      L.level = L.levels[0]; L.state = L.levels.length > 1 ? 'watch' : 'off';
      L.F = 0; L.n = 0; L.at = 0; L.mean = 0; L.m = 0; L.warm = LADDER.WARMUP;
      L.base = 0; L.from = L.level; L.trialMean = 0; L.checkMean = 0; L.bn = 0; L.hist = []; L.refineMean = 0; L.probeBase = 0; L.probeMean = 0;
      L.wait = 0; L.backoff = LADDER.WAIT; L.probe = 0; L.probeWait = LADDER.PROBE;
      L.failedRun = 0; L.tried = 0; L.kept = 0; L.reverted = 0; L.refined = 0; L.probes = 0; L.raised = 0; L.counted = 0;
    }
    function threshold() { return Math.max(LADDER.MIN_MS, LADDER.FLOOR_X * L.F); }
    function go(level, state) { L.level = level; L.state = state; L.n = 0; L.at = 0; L.m = 0; L.bn = 0; L.hist.length = 0; }
    // a window's statistic: the mean of its N intervals without up to TRIM hitches (the largest, each over HITCH_X x the median)
    function trimmed(a) {
      tmp.set(a); tmp.sort();
      const med = (tmp[(N - 1) >> 1] + tmp[N >> 1]) / 2;
      let k = N;
      while (k > N - LADDER.TRIM && tmp[k - 1] > LADDER.HITCH_X * med) k--;
      let s = 0;
      for (let i = 0; i < k; i++) s += tmp[i];
      return s / k;
    }
    // One frame: d = the interval after it (ms), drew = it was presented. Returns true when the level changed.
    function frame(d, drew) {
      if (!drew || !(d > 0) || d > LADDER.STALL_MS) return false;
      L.counted++;
      if (L.state === 'off') return false;
      if (L.warm > 0) { L.warm--; return false; }
      const was = L.level, top = L.levels[0], low = L.levels[L.levels.length - 1];
      if (L.wait > 0) L.wait--;
      if (L.level !== top && L.probe > 0) L.probe--;
      if (L.state === 'watch') {
        bw[L.bn++] = d;
        if (L.bn === N) {                                                 // a watch block: F decays when the last DECAY_N all sit below it
          L.bn = 0; L.hist.push(trimmed(bw));
          if (L.hist.length > LADDER.DECAY_N) L.hist.shift();
          if (L.F > 0 && L.hist.length === LADDER.DECAY_N) {
            const h = L.hist.slice().sort(function (a, b) { return a - b; }), D = h.length;
            if (h[D - 1] < L.F / LADDER.FLOOR_X) L.F = (h[(D - 1) >> 1] + h[D >> 1]) / 2;
          }
        }
        win[L.at] = d; L.at = (L.at + 1) % N;
        if (L.n < N) L.n++;
        if (L.n < N) return false;
        L.mean = trimmed(win);
        if (L.mean > threshold() && L.wait === 0 && L.level !== low && L.failedRun < LADDER.GIVEUP) {
          L.base = L.mean; L.from = L.level; L.tried++;
          go(low, 'trial');
        } else if (L.level !== top && L.probe === 0) {
          L.probeBase = L.mean; L.from = L.level; L.probes++;
          go(L.levels[L.levels.indexOf(L.level) - 1], 'probe');
        }
        return L.level !== was;
      }
      tw[L.m] = d;
      if (++L.m < N) return false;
      const m = trimmed(tw);
      if (L.state === 'trial') {
        L.trialMean = m;                                                  // b: the cheapest level's window; now the fresh check
        go(L.from, 'check');
      } else if (L.state === 'check') {
        L.checkMean = m;
        if (L.trialMean <= m - Math.max(LADDER.MARGIN_MS, LADDER.MARGIN_X * m)) {   // the GPU was the limit
          L.kept++; L.failedRun = 0; L.probe = L.probeWait;
          const mid = L.levels.filter(function (l) { return l > L.from && l < low; });
          if (mid.length) go(mid[0], 'refine'); else go(low, 'watch');
        } else {                                                          // the display or the page was
          L.reverted++; L.failedRun++; L.F = Math.max(L.F, m);
          L.wait = L.backoff; L.backoff = Math.min(LADDER.WAIT_MAX, L.backoff * 2);
          go(L.from, 'watch');
        }
      } else if (L.state === 'refine') {
        L.refineMean = m;
        if (m <= LADDER.REFINE_X * L.trialMean || m < LADDER.FAST_MS) { L.refined++; go(L.level, 'watch'); }
        else go(low, 'watch');
      } else {                                                            // probe
        L.probeMean = m;
        if (m <= Math.max(LADDER.FAST_MS, LADDER.PROBE_X * L.probeBase)) {
          L.raised++;
          if (L.level === top) { L.probe = 0; L.wait = L.backoff; } else L.probe = L.probeWait;   // back at the top: no trial at once
          go(L.level, 'watch');
        } else {
          L.probeWait = Math.min(LADDER.PROBE_MAX, L.probeWait * 2); L.probe = L.probeWait;
          go(L.from, 'watch');
        }
      }
      return L.level !== was;
    }
    // o: { look, levels, s, w, h, gen }: the look's name and levels, the scale, the canvas CSS size, the GL context's
    // generation. A change of any resets the ladder (returns true).
    function sync(o) {
      const k = [o.look, o.levels.join(','), o.s, o.w, o.h, o.gen].join('|');
      if (k === key) return false;
      key = k; reset(o.levels);
      return true;
    }
    function forgive(reason) { L.failedRun = 0; L.forgave = String(reason || ''); }
    function status() {
      return { level: L.level, state: L.state, levels: L.levels.slice(), F: L.F, T: threshold(), mean: L.mean, n: L.n,
               base: L.base, from: L.from, trialMean: L.trialMean, checkMean: L.checkMean, refineMean: L.refineMean, probeBase: L.probeBase,
               probeMean: L.probeMean, m: L.m, wait: L.wait, backoff: L.backoff, probe: L.probe, probeWait: L.probeWait,
               tried: L.tried, kept: L.kept, reverted: L.reverted, refined: L.refined, probes: L.probes, raised: L.raised,
               counted: L.counted, warm: L.warm, failedRun: L.failedRun, resting: L.failedRun >= LADDER.GIVEUP, forgave: L.forgave };
    }
    reset(levels || [0]);
    return { frame: frame, sync: sync, reset: reset, forgive: forgive, status: status, get level() { return L.level; } };
  }
  // the ladder's levels for a look: 0 full, 1 level 2 dropped (k2 = 0), 2 bloom dropped, each kept only when it changes
  // the look (Crisp has k2 = 0 already, so its levels are 0 and 2). No look (screen off): level 0 only, no ladder.
  function ladderK(P, level) { return level === 0 ? [P.k1, P.k2] : level === 1 ? [P.k1, 0] : [0, 0]; }
  function ladderLevels(P) {
    const out = [0];
    if (!P) return out;
    for (let n = 1; n <= 2; n++) {
      const a = ladderK(P, out[out.length - 1]), b = ladderK(P, n);
      if (b[0] !== a[0] || b[1] !== a[1]) out.push(n);
    }
    return out;
  }

  // watchVisibility(doc, forgive): calls forgive('visible') when the page becomes visible again after being hidden
  function watchVisibility(doc, forgive) {
    let wasHidden = false;
    if (!doc || !doc.addEventListener) return;
    doc.addEventListener('visibilitychange', function () {
      if (doc.visibilityState === 'hidden') wasHidden = true;
      else if (doc.visibilityState === 'visible' && wasHidden) { wasHidden = false; forgive('visible'); }
    });
  }

  // opts.storage: where the run time limit of the shaders keeps its record (EPS.Guard); none given: localStorage. A framed copy gives one that lasts as long as the page
  function create(canvas, overlayEl, opts) {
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
    let lastRaf = 0, lastDrew = false, ctxGen = 0;          // ctxGen: bumped on each context loss and restore
    let s = 1, dpr = 1, cssW = 160, cssH = 144;
    let pal = new Uint8Array(64);                           // the 16 colours shown now (a Calm slew moves them toward palT)
    for (let i = 0; i < 16; i++) pal[i * 4 + 3] = 255;
    let glow = new Uint8Array(EPD.DEFAULT_GLOW);            // their glow (16) and warmth (16): ec_palette_glow
    const palT = new Uint8Array(64), glowT = new Uint8Array(EPD.DEFAULT_GLOW);   // what the cart asked for
    palT.set(pal);
    const lastFb = new Uint8Array(W * H);
    let clocked = false;                                    // clock() was called since the last draw(): a host that never calls it gets one frame a draw()
    const guard = createColourGuard();                      // Calm: holds back a picture that reverses too much colour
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
      isGL: false, setPalette: setPalette, syncPalette: syncPalette, draw: draw, resize: resize, invalidate: invalidate,
      setScreen: setScreen, setFloor: setFloor, setLevel: setLevel, setCalm: setCalm, clock: function (n) { guard.tick(n); clocked = true; }, frame: frame, forgive: forgive,
      get canvas() { return cur; }, get gl() { return pipe ? pipe.gl : null; }, get screen() { return screen; },
      get shown() { return shown; }, get held() { return guard.held; }, get plane() { return planeOn; }, get gain() { return gain; }, get ladder() { return lad.level; },
      get palMoving() { return palMoving(); }, get glow() { return glow; }, get pal() { return pal; },
      // what the player is to be told about the shader guard: '' | 'stopped' | 'context' | 'slow' | 'refused' (texts: EPS.notices); shadeRetry() is TRY AGAIN
      shadeNotice: function () { return shadeErr ? 'refused' : eps ? eps.paceNotice() : ''; },
      shadeRetry: function () {
        const had = !!shadeErr;
        shadeErr = ''; fuseOn = true;
        if (eps && !had) { eps.paceRetry(); } else { eps = null; epsTried = false; pacedKey = ''; }   // a refused build: the pipeline is made again and every program is built again
        dirty = true;
      },
      shadeInfo: function () { return { fused: fusedLast, on: fuseOn, error: shadeErr, pace: eps ? eps.paceState() : null, see: eps ? eps.seeStat() : null }; },
      setSeeSkip: function (on) { if (eps) eps.setSeeSkip(on); },   // tests: the walk pass of vox_see left out while its input stays (default on)
      setChipAim: function (on) { EPS.chipAim = !!on; },   // tests: the coarse start made by the chip (default on where the module has it)
      // the shaders' run time limit must not count what the page does itself: hostTurn() at the start of an animation frame, hostBusy(ms) after each tick
      hostTurn: function () { if (eps) eps.pacePoll(true); }, hostBusy: function (ms) { if (eps) eps.paceBusy(ms); },
      hostBeforeTick: hostBeforeTick, shadeTick: shadeTick,   // before(): the app tells the renderer about each tick (see shadeDraw)
      readLast: function () { return eps ? eps.readLast() : null; }, readBack: function () { return eps ? eps.readBack() : null; }, readGrid: function (k) { return eps ? eps.readGrid(k) : null; }, setGridControl: function (on) { if (eps) eps.setGridControl(on); }, setLastControl: function (on) { if (eps) eps.setLastControl(on); },   // tests
      setFlatUnder: function (on) { if (eps) eps.setFlatUnder(on); },   // tests: off draws a call over a flat picture the long way, for the comparison
      setFuse: function (on) { fuseOn = !!on; },            // tests: off draws the separate passes, for the comparison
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
    function rebuildLut() {                                 // one table build per change: the GL pipeline takes this one
      EPD.buildLut(pal, lookOf(screen), floor, lutBytes, glow);
      if (pipe) pipe.setLook(effectiveLook(), floor, lutBytes);
    }
    // The ladder starts over when the look, the scale, the canvas size or the GL context changes (each can change
    // the cost of a frame or the screen it is shown on); the palette, the floor, Calm and a cart switch do not.
    // Returns true when that moved the level.
    function syncLadder() {
      const was = lad.level;
      lad.sync({ look: screen, levels: fxOn() ? ladderLevels(lookOf(screen)) : [0], s: s, w: cssW, h: cssH, gen: ctxGen });
      return lad.level !== was;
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
      pipe.setPalette(pal, glow, true);
      pipe.setLook(effectiveLook(), floor, lutBytes);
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
      if (syncLadder()) rebuildLut();                       // a new scale or size starts the ladder over
      applySize();
      invalidate();
      return { s: s, cssW: cssW, cssH: cssH };
    }

    // ---- state ---------------------------------------------------------------------------------------
    function invalidate() { dirty = true; if (haveFb) present(false); }
    // start-up and reboot: the colours are adopted at once, and the frame is drawn now when there is one (a cart's own
    // colours change through syncPalette instead, which only marks the next frame)
    function setPalette(rgba64, glow32) {
      pal = new Uint8Array(64);
      pal.set(rgba64.subarray ? rgba64.subarray(0, 64) : rgba64);
      glow = new Uint8Array(glow32 ? (glow32.subarray ? glow32.subarray(0, 32) : glow32) : EPD.DEFAULT_GLOW);
      palT.set(pal); glowT.set(glow);
      if (pipe) pipe.setPalette(pal, glow, true);
      rebuildLut();
      invalidate();
    }
    function sameBytes(a, b, n) { for (let i = 0; i < n; i++) if (a[i] !== b[i]) return false; return true; }
    function palMoving() { return !sameBytes(pal, palT, 64) || !sameBytes(glow, glowT, 32); }
    // The cart's colours, read from the core every frame just before draw() (ec_palette_rgba, ec_palette_glow). A change is
    // not drawn here: it marks the next frame, and that frame's own draw shows it (one draw and one table build per change).
    // snap: a cart launch, Reset or reboot, which must not fade in from the launcher's colours. With Calm on a change
    // moves each channel at most PAL_STEP per presented frame; with Calm off it is adopted at once, as a cls() is.
    // Returns true when the colours differ from the last ones sent.
    function syncPalette(rgba64, glow32, snap) {
      const g = glow32 || EPD.DEFAULT_GLOW;
      if (snap) guard.reset();                              // a launch, Reset or reboot: no history of the last cart
      if (sameBytes(palT, rgba64, 64) && sameBytes(glowT, g, 32) && (!snap || !palMoving())) return false;
      palT.set(rgba64.subarray ? rgba64.subarray(0, 64) : rgba64);
      glowT.set(g.subarray ? g.subarray(0, 32) : g);
      if (!calm || snap) {
        pal.set(palT); glow.set(glowT);
        if (pipe) pipe.setPalette(pal, glow, true);
        rebuildLut();
      }
      dirty = true;
      return true;
    }
    function slewBytes(cur, tgt, n, skipAlpha) {            // each byte moves toward its target by at most PAL_STEP
      for (let i = 0; i < n; i++) {
        if (skipAlpha && (i & 3) === 3) continue;
        const d = tgt[i] - cur[i];
        cur[i] += d > PAL_STEP ? PAL_STEP : d < -PAL_STEP ? -PAL_STEP : d;
      }
    }
    function setScreen(name) {
      screen = (name === 'off' || presets().presets[name]) ? name : presets().default;
      syncLadder();                                          // a preset change starts the ladder over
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
      if (!calm) {
        shown = target; gain = 1;
        if (palMoving()) { pal.set(palT); glow.set(glowT); if (pipe) pipe.setPalette(pal, glow, true); rebuildLut(); }
      }
      prevY = 0; primed = false;
      guard.reset();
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
        if (palMoving()) {                                  // the colours take their step before the limiter reads them
          slewBytes(pal, palT, 64, true); slewBytes(glow, glowT, 32, false);
          if (pipe) pipe.setPalette(pal, glow, true);
          rebuildLut();
        }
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
    // ---- the cart's @shader functions on the GPU (web/console/shader.js, plan_GPU_SHADERS 4.6) ----------
    // With a WebGL2 context the core is told to leave the shader pixels as holes (ec_shade_host) and this draws them. Any
    // other state (WebGL1, 2D, a shader that does not compile, a lost context) takes the core's own CPU picture.
    let pacedKey = '';   // the pace is off while window.EPS_PACE_OFF is set (tests)
    let eps = null, epsState = null, epsTried = false, hostOn = false, shadeM = null, shadeErr = '', fuseOn = true, fusedLast = false;
    let modGen = 0;   // goes up when the module is another one (the app makes a fresh module after a crash): its epochs start again, so the chip's grids and picture before are told apart by both
    function setHost(M, on) {
      if (!M || typeof M._ec_shade_host !== 'function') return;
      if (shadeM !== M) modGen++;
      if (on !== hostOn || shadeM !== M) { M._ec_shade_host(on ? 1 : 0); hostOn = on; shadeM = M; }
    }
    // The chip's side is given up with an answer (a shader it will not build, too many programs): a clean end. The run time limit's marker goes, or the next start of the cart would take it
    // for one that stopped the machine, and so do the programs.
    function dropEps() {
      if (eps) { try { eps.paceStop(); eps.clearPrograms(); } catch (e) { /* a context that is gone has neither */ } }
      eps = null;
    }
    // before(): a cart that reads the picture of the tick before needs the picture of EVERY tick on the chip (plan_GPU_SHADERS 10.11). The app calls hostBeforeTick
    // before a tick, so that the core does not work the picture out on the processor, and shadeTick after a tick that another tick follows before the frame is drawn.
    function hostBeforeTick(M) {
      if (!M || typeof M._ec_shade_host !== 'function') return;
      const ok = mode === 'gl' && pipe && pipe.gl2 && !pipe.gl.isContextLost() && window.EPS && typeof M._ec_shade_count === 'function';
      if (ok && !eps && !epsTried) { epsTried = true; try { eps = EPS.create(pipe.gl); } catch (e) { eps = null; } epsState = EPS.newState(); }
      // (not for a cart the run time limit has turned off: its ticks must end on the processor's side, which then makes the fills and keeps the picture before)
      if (ok && eps && !shadeErr && !(pacedKey && eps.paceOff()) && typeof M._ec_shader_count === 'function' && M._ec_shader_count() > 0) setHost(M, true);
    }
    function shadeTick(M, disp) {
      if (typeof M._ec_shade_each_tick !== 'function' || !M._ec_shade_each_tick() || !eps || !hostOn) return false;
      return shadeDraw(M, disp, true);
    }
    function shadeDraw(M, disp, offscreen) {                // true when it drew the shader frame (offscreen: drawn and kept, not presented)
      const ok = mode === 'gl' && pipe && pipe.gl2 && !pipe.gl.isContextLost() && window.EPS && typeof M._ec_shade_count === 'function';
      if (!ok) { setHost(M, false); return false; }
      if (!eps && !epsTried) {
        epsTried = true;
        try { eps = EPS.create(pipe.gl); } catch (e) { eps = null; }
        epsState = EPS.newState();
      }
      if (!eps) { setHost(M, false); return false; }
      setHost(M, true);
      const n = M._ec_shade_count();
      let paced = false;
      // the run time limit (shader.js, plan_GPU_SHADERS 10.1): one record for each set of shaders on this driver; a locked or off cart draws its CPU version
      if (n > 0 && !(typeof window !== 'undefined' && window.EPS_PACE_OFF)) {
        const pk = EPS.cartKey(M);
        if (pk && pk !== pacedKey) { pacedKey = pk; eps.paceStart(pk, { storage: opts && opts.storage, limits: typeof window !== 'undefined' ? window.EPS_PACE_LIMITS : undefined }); }
        eps.paceFrameStart();
        if (eps.paceOff()) { setHost(M, false); if (shadeActive) { shadeActive = false; pipe.setOverride(null, null); dirty = true; } return false; }
        paced = true;
      } else if (n > 0 && pacedKey) { pacedKey = ''; eps.paceStop(); }
      const each = typeof M._ec_shade_each_tick === 'function' && M._ec_shade_each_tick() !== 0, epoch = modGen * 16777216 + (typeof M._ec_shade_epoch === 'function' ? M._ec_shade_epoch() : 0);
      const reads = typeof M._ec_shade_reads_before === 'function' ? M._ec_shade_reads_before() !== 0 : each;   // before() keeps the picture; a grid cart only needs a draw every tick
      // grids a shader fills (plan 10.12): after every tick the fills run in order on the chip, then the picture reads the result. The core counts a fill once
      // (ec_shade_fill_count is 0 until the next tick), so a frame drawn again does not fill twice. If the chip cannot, the core works the grids out itself.
      if (typeof M._ec_shade_grid_count === 'function' && M._ec_shade_grid_count() === 0 && eps.hasGrids && eps.hasGrids()) eps.gridFrame(epoch, [], []);   // a cart without grids holds no grid textures
      if (typeof M._ec_shade_grid_count === 'function' && M._ec_shade_grid_count() > 0) {
        let gerr = '';
        try {
          const gi = EPS.grids(M);
          let r = eps.gridFrame(epoch, gi.w, gi.h);
          if (r === true) {
            const nf = M._ec_shade_fill_count();
            if (nf > 0) {
              const fcalls = EPS.frame(M, eps, epsState, { fills: true });
              if (epsState.error) r = epsState.error;
              for (let f = 0; r === true && f < fcalls.length; f++) r = eps.fillGrid(M._ec_shader_info(M._ec_shade_info(1048576 + f, 0), 10), fcalls[f]);
              if (r === true) M._ec_shade_fills_done();
            }
          }
          if (r !== true) gerr = String(r);
        } catch (e) { gerr = String(e); }
        if (gerr) { shadeErr = gerr; dropEps(); setHost(M, false); pipe.setOverride(null, null); shadeActive = false; dirty = true; return false; }
      }
      // (asked after the fills: a picture the run time limit leaves out must not leave out the tick's fills, or the grids would depend on the frame rate)
      if (paced && eps.paceSkip() && shadeActive) return true;   // the picture before stays
      if (n <= 0) {
        if (reads && M._ec_shade_has_last()) { const fp0 = M._ec_framebuffer(), lp0 = M._ec_light_plane(); eps.keepPlain({ fb: M.HEAPU8.subarray(fp0, fp0 + W * H), lp: disp && disp.plane ? M.HEAPU8.subarray(lp0, lp0 + W * H) : null, plane: !!(disp && disp.plane), keepLast: true, epoch: epoch }); }
        else if (!reads) eps.keepPlain({ keepLast: false });
        if (shadeActive) { shadeActive = false; pipe.setOverride(null, null); dirty = true; }
        return false;
      }
      let calls;
      try { calls = EPS.frame(M, eps, epsState); } catch (e) { shadeErr = String(e); calls = null; }
      if (!calls || epsState.error) { shadeErr = shadeErr || epsState.error; dropEps(); setHost(M, false); pipe.setOverride(null, null); return false; }
      const fp = M._ec_framebuffer(), lp = M._ec_light_plane();
      const fb = M.HEAPU8.subarray(fp, fp + W * H), pl = disp && disp.plane ? M.HEAPU8.subarray(lp, lp + W * H) : null;
      // The fused pass (plan_GPU_SHADERS 7.3 D): the display draws it where it would draw its first pass, so the palette and the table of this
      // frame are settled. Calm reads the merged picture back before the level is known, so it takes the separate passes.
      const t = eps.render({ fb: fb, lp: pl, plane: !!pl, calls: calls, vox: epsState.vox, away: epsState.away, keepLast: reads, epoch: epoch,
                             defer: fuseOn && !calm && typeof pipe.fuseTargets === 'function' ? pipe.fuseTargets() : null });
      if (offscreen) return true;
      fusedLast = typeof t.fuse === 'function';
      pipe.setOverride(t.idx, t.lvl, t.fuse);
      shadeActive = true;
      if (calm) {                                           // the limiter and the slew read the picture on the CPU
        const r = eps.readBack();
        if (haveFb && !guard.check(r.idx, pl ? r.lvl : null, pal, shown)) return HELD;   // the guard holds this picture back (the GPU textures are drawn again by the next one)
        lastFb.set(r.idx); if (pl) { planeOn = true; lastPlane.set(r.lvl); }
      }
      return true;
    }
    let shadeActive = false;
    const HELD = 2;
    function draw(fb, disp, M) {
      if (!clocked) guard.tick(1);
      clocked = false;
      const sd = M ? shadeDraw(M, disp) : false;
      if (sd === HELD) return false;
      if (sd) {                        // a shader frame: always presented, the picture moves with `frame`
        if (disp) setLevel(disp.level);
        const pl = !!(disp && disp.plane);
        if (pl !== planeOn) planeOn = pl;
        haveFb = true;
        present(true);
        if (eps) eps.paceFrameEnd();
        return true;
      }
      if (shadeActive) { shadeActive = false; if (pipe) pipe.setOverride(null, null); dirty = true; }
      if (disp) setLevel(disp.level);                        // the cart's display block (app.js display())
      let changed = false;
      const plane = disp && disp.plane ? disp.plane : null;
      if (calm && haveFb) {                                  // the colour guard looks at the picture before it is adopted
        let differs = !!plane !== planeOn;
        if (!differs && plane && plane !== lastPlane) for (let i = 0; i < W * H; i++) if (lastPlane[i] !== plane[i]) { differs = true; break; }
        if (!differs && fb !== lastFb) for (let i = 0; i < W * H; i++) if (lastFb[i] !== fb[i]) { differs = true; break; }
        if (differs && !guard.check(fb, plane, pal, shown)) return false;
      }
      if (!!plane !== planeOn) { planeOn = !!plane; changed = true; if (!plane) lastPlane.fill(255); }
      if (plane && plane !== lastPlane) {
        for (let i = 0; i < W * H; i++) { const v = plane[i]; if (lastPlane[i] !== v) { lastPlane[i] = v; changed = true; } }
      }
      if (fb !== lastFb) {
        for (let i = 0; i < W * H; i++) { const v = fb[i]; if (lastFb[i] !== v) { lastFb[i] = v; changed = true; } }
      }
      const first = !haveFb;
      haveFb = true;
      if (!(changed || first || dirty || (calm && (shown !== target || gain < 1 || palMoving())))) return false;
      present(true);
      return true;
    }

    // The app calls this on every animation frame: now = the rAF time, drew = draw() returned true. It feeds the
    // quality ladder (createLadder) while the GL path draws a look. A presented frame's interval is the one that
    // follows it (until this rAF): a slow GPU delays the frame after the work, so the interval after a skipped frame
    // says nothing about the GPU even when the next frame is presented, and it is not fed.
    function frame(now, drew) {
      const d = now - lastRaf, prev = lastDrew;
      lastRaf = now; lastDrew = drew;
      if (eps) eps.pacePoll();
      if (mode !== 'gl' || !fxOn()) return;
      if (lad.frame(d, prev)) { rebuildLut(); invalidate(); }
    }

    // forgive(reason): the ladder may try again after giving up (see createLadder). The app calls it when a cart is cold
    // loaded or switched; the page calls it when the tab becomes visible again.
    function forgive(reason) {
      lad.forgive(reason); guard.reset();
      if (eps) eps.paceForget();   // (nor is the picture that was out while the page was hidden, or a cart loaded, a slow one)
      if (reason === 'cart') {
        pacedKey = ''; shadeErr = '';
        if (epsState) { epsState.prog = []; epsState.hash = []; epsState.error = ''; epsState.buildKey = ''; }
        if (eps && pipe && pipe.gl && !pipe.gl.isContextLost()) { eps.paceStop(); eps.clearPrograms(); }
        if (!eps) epsTried = false;   // a previous refusal dropped eps: let the next cart try again
        if (shadeActive) { shadeActive = false; if (pipe) pipe.setOverride(null, null); dirty = true; }
      }
    }
    if (typeof document !== 'undefined') watchVisibility(document, forgive);

    // The programs and textures of a lost context are dead: drop them (a new context makes its own on the next shader frame) and
    // tell the core to draw the shader pixels itself while there is no GL.
    function resetShade() {
      eps = null; epsState = null; epsTried = false; shadeErr = ''; shadeActive = false; pacedKey = '';   // (the next pipeline starts the cart's run time limit afresh)
      if (shadeM && typeof shadeM._ec_shade_host === 'function') shadeM._ec_shade_host(0);
      if (shadeM && typeof shadeM._ec_shade_forget === 'function') shadeM._ec_shade_forget();       // before(): the picture before died with the context, on both sides
      if (shadeM && typeof shadeM._ec_vox_gpu_reset === 'function') shadeM._ec_vox_gpu_reset();   // the copies of the block world died with the context: send them again
      hostOn = false;
    }

    // ---- boot ------------------------------------------------------------------------------------
    glCanvas.addEventListener('webglcontextlost', function (ev) {
      ev.preventDefault();
      resetShade();
      ctxGen++; syncLadder();                                // a lost or restored context starts the ladder over
      use2d();
    });
    glCanvas.addEventListener('webglcontextrestored', function () {
      resetShade();
      ctxGen++; syncLadder();
      try {
        if (tryGL()) {
          glCanvas.style.display = '';
          if (c2dCanvas && c2dCanvas !== glCanvas) c2dCanvas.style.display = 'none';
          applySize();
          invalidate();
        }
      } catch (e) { /* stay on 2D */ }
    });

    syncLadder();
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
    buildLut: function (pal, preset, floor, out, glow) { return EPD.buildLut(pal, preset, floor, out, glow); },
    gapEff: function (gap, s) { return EPD.gapEff(gap, s); },
    gauss9: function (sigma) { return EPD.gauss9(sigma); },
    PAL_STEP: PAL_STEP, DEFAULT_GLOW: EPD.DEFAULT_GLOW,
    CG: CG, createColourGuard: createColourGuard,
    LADDER: LADDER, createLadder: createLadder, ladderLevels: ladderLevels, watchVisibility: watchVisibility,
    presets: function () { return presets(); }
  };
})();
