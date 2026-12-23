/* Ember Pocket dev mock (spec 4.B.11). Dev-only: loaded only with the #mock hash, never published.
 * Implements every export of the C ABI (spec 2.15) over its own heap so every page flow can be
 * exercised without the real module.
 *
 * Source triggers:
 *   ERROR     -> parse error at that line and column (load returns -1)
 *   rectt(    -> sema error "unknown function 'rectt'" (hint flow)
 *   TRAP      -> traps 60 ticks after the load (and again 60 ticks after each Resume)
 *   ENTRYTRAP -> the cold start traps in @entry
 *   DECLINE   -> @entry declines to start (warn record, IDLE)
 *   RESETG    -> a hot swap reports the first `global` as reset
 *   RESETMANY -> a hot swap reports 40 resets (32 records arrive; the status line adds "and 8 more")
 *   CRASH     -> ec_tick throws a wasm RuntimeError 30 ticks after the load
 *   #mock-bl  (location hash) -> the mock also sweeps the backlight 100 -> 30 -> 100 over 240 ticks, with the palette bars lit (light plane on)
 * Controls: d-pad moves the square, A queues a tone, B saves (slot 0 += 1).
 */
(function () {
  'use strict';

  const W = 160, H = 144;
  const FB = 0x1000, PAL = 0x8000, SRC = 0x100000, SRC_MAX = 1048576;
  const DIAG = 0x60000, DIAG_MAX = 16384, LOG = 0x64000, LOG_MAX = 8192;
  const GLOWB = 0x6a000;   // 32 bytes: the console palette's glow (16) and warmth (16), as ec_palette_glow()
  const AUD = 0x66000, SAVES = 0x67000, DISP = 0x68000, LP = 0x69000, SAVE_N = 64, CARTS = 0x70000, CART_STRIDE = 0x2000;
  const PALETTE = ['0b0e14', '151b27', '212a3a', '323e53', '4b5a70', '71819a', 'a5b2c4', 'dde5ee',
    '3e1316', '8e1d19', 'd4401c', 'f47b1b', 'ffb53d', 'ffe38b', 'fff8e7', '4b9bc9'];

  const MOCK_CARTS = [
    { id: 'last_ember', src: [
      '// MOCK cart "last_ember": the dev mock draws a test card, not the game.',
      '// Type a trigger word (see the header of dev/mock_console.js) to try the flows.',
      'global hz: i64 = 0;',
      'global score: i64 = 0;',
      '@entry fn start() -> i64 {',
      '    return 1;',
      '}',
      '@on_tick fn tick() {',
      '    cls(1);',
      '}',
      ''].join('\n') },
    { id: 'hello', src: [
      '// MOCK cart "hello".',
      '@entry fn start() {',
      '}',
      '@on_tick fn tick() {',
      '    cls(2);',
      '}',
      ''].join('\n') },
    { id: 'homefire', src: [
      '// MOCK cart "homefire": a placeholder; the dev mock draws a test card, not the game.',
      '@entry fn start() {',
      '}',
      '@on_tick fn tick() {',
      '    cls(3);',
      '}',
      ''].join('\n') }
  ];

  function make() {
    const buf = new ArrayBuffer(SRC + SRC_MAX);
    const HEAPU8 = new Uint8Array(buf);
    const HEAP32 = new Int32Array(buf);
    const enc = new TextEncoder();
    const dec = new TextDecoder();

    function UTF8ToString(p, len) {
      if (len === undefined) { len = 0; while (HEAPU8[p + len]) len++; }
      return dec.decode(HEAPU8.subarray(p, p + len));
    }
    function putText(p, max, s) {
      const b = enc.encode(s);
      const n = Math.min(b.length, max - 1);
      HEAPU8.set(b.subarray(0, n), p);
      HEAPU8[p + n] = 0;
      return n;
    }

    // palette
    for (let i = 0; i < 16; i++) {
      HEAPU8[PAL + i * 4] = parseInt(PALETTE[i].slice(0, 2), 16);
      HEAPU8[PAL + i * 4 + 1] = parseInt(PALETTE[i].slice(2, 4), 16);
      HEAPU8[PAL + i * 4 + 2] = parseInt(PALETTE[i].slice(4, 6), 16);
      HEAPU8[PAL + i * 4 + 3] = 255;
    }
    for (let i = 9; i <= 14; i++) HEAPU8[GLOWB + i] = (i - 8) * 16;                                   // the console palette's marks *1..*6
    for (let i = 9; i <= 14; i++) HEAPU8[GLOWB + 16 + i] = 255;                                        // ... all warm

    // carts
    const cartLen = [];
    MOCK_CARTS.forEach((c, i) => {
      cartLen[i] = putText(CARTS + i * CART_STRIDE, CART_STRIDE, c.src);
    });

    let srcCap = 0, hostSeed = 0xC0FFEE;
    let mod = null;            // { src, hasTick, codeOps, literalBytes, trapLine, trapAt, crash, entryTrapLine }
    let status = 2, trapPhase = 0, trapLineNow = 0;
    let frame = 0, btnNow = 0, btnPrev = 0;
    let build = 0, lastRc = 0, kept = 0, added = 0, reset = 0;
    let units = 0, maxUnits = 0, setupUnits = 0;
    let diag = '', diagLen = 0, logText = '', logLen = 0, audioCount = 0, dirty = 0;
    let sqx = 76, sqy = 100;
    let nextLimits = [2000000, 10000000, 256];

    function setDiag(s) { diag = s; diagLen = putText(DIAG, DIAG_MAX, s); }
    function setLog(s) { logText = s; logLen = putText(LOG, LOG_MAX, s); }
    function clean(s) { return String(s).replace(/[\t\r\n]/g, ' '); }
    function rec(kind, line, col, msg) { return kind + '\t' + line + '\t' + col + '\t' + clean(msg) + '\n'; }

    function fnv() {
      let h = 2166136261;
      for (let i = 0; i < W * H; i++) { h ^= HEAPU8[FB + i]; h = Math.imul(h, 16777619) >>> 0; }
      return (h & 0x7fffffff) >>> 0;
    }
    function px(x, y, c) { if (x >= 0 && y >= 0 && x < W && y < H) HEAPU8[FB + y * W + x] = c; }
    function rect(x, y, w, h, c) { for (let j = 0; j < h; j++) for (let i = 0; i < w; i++) px(x + i, y + j, c); }
    function draw() {
      HEAPU8.fill(1, FB, FB + W * H);
      for (let i = 0; i < 16; i++) rect(i * 10, 8, 10, 40, i);                 // palette bars
      for (let i = 0; i < 6; i++) rect(14 + i * 22, 60, 16, 22, 9 + i);         // fire ramp (glow test)
      rect(0, 130, W, 14, 3);                                                   // ground
      for (let x = 0; x < W; x += 4) px(x, 129, 6);
      const t = frame % 40;                                                     // a spark that moves
      rect(10 + t * 3, 90 + (t & 3), 3, 3, 13);
      rect(sqx, sqy, 8, 8, 12);                                                 // the d-pad square
      rect(sqx + 1, sqy + 1, 6, 6, 11);
      // 1px border so the integer scaling is easy to judge
      for (let x = 0; x < W; x++) { px(x, 0, 7); px(x, H - 1, 7); }
      for (let y = 0; y < H; y++) { px(0, y, 7); px(W - 1, y, 7); }
    }
    draw();
    HEAPU8[DISP] = 1; HEAPU8[DISP + 1] = 100; HEAPU8.fill(255, LP, LP + W * H);                                     // the display block: layout 1, backlight 100
    const sweepBl = location.hash === '#mock-bl';
    if (sweepBl) { HEAPU8[DISP + 2] = 1; for (let y = 8; y < 48; y++) HEAPU8.fill(100, LP + y * W, LP + y * W + W); }   // #mock-bl: the palette bars are lights

    const M = {
      HEAPU8, HEAP32, UTF8ToString,
      _ec_abi_version() { return 1; },
      _ec_width() { return W; },
      _ec_height() { return H; },
      _ec_palette_rgba() { return PAL; },
      _ec_palette_glow() { return GLOWB; },
      // the 16-byte display block (docs/planning/plan_DISPLAY.md 2): [1] is the backlight. #mock-bl sweeps it 100 -> 30
      // -> 100 over 240 ticks (a stand-in for a cart calling backlight()), so the shell can be checked without a cart.
      _ec_display() { return DISP; },
      _ec_light_plane() { return LP; },                   // 23,040 bytes; on only under #mock-bl
      _ec_framebuffer() { return FB; },
      _ec_src_buffer(len) {
        if (len < 0 || len > SRC_MAX) return 0;
        srcCap = len;
        return SRC;
      },
      _ec_load(len, flags) {
        diag = '';
        audioCount = 0;
        if (len < 0 || len > srcCap) { setDiag(rec('load', 0, 0, 'bad source length')); lastRc = -1; return -1; }
        const src = dec.decode(HEAPU8.subarray(SRC, SRC + len));
        const lines = src.split('\n');
        let out = '', errs = 0;
        lines.forEach((ln, i) => {
          let k = ln.indexOf('ERROR');
          if (k >= 0) { out += rec('parse', i + 1, k + 1, 'mock parse error: unexpected token ERROR'); errs++; }
          k = ln.indexOf('rectt(');
          if (k >= 0) { out += rec('sema', i + 1, k + 1, "unknown function 'rectt'"); errs++; }
        });
        if (errs) { setDiag(out); lastRc = -1; return -1; }
        const lineOf = (needle) => lines.findIndex((l) => l.indexOf(needle) >= 0) + 1;
        const hasTick = /@on_tick/.test(src);
        const cold = (flags & 1) !== 0 || !mod || (mod.entryTrapped === true);
        const globals = lines.filter((l) => /^\s*global\s/.test(l)).length;
        const codeLines = lines.filter((l) => /\S/.test(l) && !/^\s*\/\//.test(l));
        const literalBytes = (src.match(/"[^"\n]*"/g) || []).reduce((n, lit) => n + lit.length - 2, 0);
        mod = { src, hasTick, codeOps: 6 * codeLines.length, literalBytes, trapLine: lineOf('TRAP'), trapAt: 60, crash: src.indexOf('CRASH') >= 0,
                entryTrapped: false };
        if (!hasTick) out += rec('warn', 0, 0, 'no @on_tick function: nothing runs each frame');
        build++;
        kept = added = reset = 0;
        trapPhase = 0; trapLineNow = 0; maxUnits = 0;
        status = hasTick ? 0 : 2;
        if (!cold) {
          kept = globals;
          if (src.indexOf('RESETG') >= 0) {
            const gl = lines.findIndex((l) => /^\s*global\s/.test(l));
            reset = 1; kept = Math.max(0, kept - 1);
            out += rec('reset', gl + 1, 1, 'hz');
          }
          if (src.indexOf('RESETMANY') >= 0) {             // 40 resets: 32 records arrive, ec_stat(9) is 40 (spec 2.13)
            for (let i = 0; i < 32; i++) out += rec('reset', 3, 1, 'g' + i);
            reset = 40; kept = Math.max(0, kept - 1);
          }
        }
        setDiag(out);
        if (cold) {
          frame = 0; btnNow = btnPrev = 0; sqx = 76; sqy = 100; mod.trapAt = 60; HEAPU8[DISP + 1] = 100;
          if (src.indexOf('ENTRYTRAP') >= 0) {
            const ln = lineOf('ENTRYTRAP');
            status = 1; trapPhase = 1; trapLineNow = ln; mod.entryTrapped = true;
            setDiag(out + rec('trap', ln, 1, '@entry: mock trap: bounds check failed'));
            draw(); lastRc = -2; return -2;
          }
          if (src.indexOf('DECLINE') >= 0) {
            const ln = lineOf('DECLINE') || 1;
            status = 2; trapPhase = 0;
            setDiag(out + rec('warn', ln, 1, '@entry returned 0: the program declined to start'));
            lastRc = -2; return -2;
          }
          draw(); lastRc = 0; return 0;
        }
        lastRc = 1; return 1;
      },
      _ec_tick_ex(buttons) { return this._ec_tick(buttons & 0x3FFF); },
      _ec_tick(buttons) {
        audioCount = 0;
        if (!mod || status === 2) return 2;
        if (status === 1) return 1;
        btnPrev = btnNow; btnNow = buttons & 0x3FFF;
        frame++;
        if (sweepBl) { const t = (frame % 240) / 120; HEAPU8[DISP + 1] = Math.round(100 - 70 * (t < 1 ? t : 2 - t)); }
        if (mod.crash && frame >= 30) throw new WebAssembly.RuntimeError('mock: unreachable executed');
        const pressed = btnNow & ~btnPrev;
        if (btnNow & 1) sqx -= 2;
        if (btnNow & 2) sqx += 2;
        if (btnNow & 4) sqy -= 2;
        if (btnNow & 8) sqy += 2;
        sqx = Math.max(1, Math.min(W - 9, sqx));
        sqy = Math.max(50, Math.min(H - 9, sqy));
        if (pressed & 16) {
          const o = AUD >> 2;
          HEAP32[o] = 0; HEAP32[o + 1] = 440; HEAP32[o + 2] = 880; HEAP32[o + 3] = 120; HEAP32[o + 4] = 9;
          audioCount = 1;
        }
        if (pressed & 32) {
          HEAP32[(SAVES >> 2)] = HEAP32[(SAVES >> 2)] + 1; dirty = 1;
          setLog(logText + 'mock save: slot 0 = ' + HEAP32[(SAVES >> 2)] + '\n');
        }
        draw();
        units = 1200 + (frame % 50) * 7; if (units > maxUnits) maxUnits = units;
        if (mod.trapLine && frame >= mod.trapAt) {
          status = 1; trapPhase = 3; trapLineNow = mod.trapLine;
          setDiag(diag + rec('trap', mod.trapLine, 1, "@on_tick: budget exceeded (work charged by native 'rect')"));
          return 1;
        }
        return 0;
      },
      _ec_resume() {
        if (status === 1 && trapPhase !== 1) {
          setDiag(diag.split('\n').filter((r) => r && r.indexOf('trap\t') !== 0).map((r) => r + '\n').join(''));
          status = mod && mod.hasTick ? 0 : 2; trapPhase = 0; trapLineNow = 0;
          if (mod) mod.trapAt = frame + 60;
        }
        return status;
      },
      _ec_reset() {
        if (!mod) { setDiag(rec('load', 0, 0, 'nothing to reset')); return 2; }
        diag = '';
        build++; frame = 0; btnNow = btnPrev = 0; sqx = 76; sqy = 100; mod.trapAt = 60; HEAPU8[DISP + 1] = 100;
        status = mod.hasTick ? 0 : 2; trapPhase = 0; trapLineNow = 0; maxUnits = 0; kept = added = reset = 0;
        setDiag('');
        draw(); lastRc = 0; return 0;
      },
      _ec_set_seed(s) { hostSeed = s | 0; },
      _ec_set_limits(a, b, c) {
        if (a > 0) nextLimits[0] = a; if (b > 0) nextLimits[1] = b;
        if (c > 0) nextLimits[2] = Math.max(1, Math.min(1024, c));
      },
      _ec_diag_ptr() { return DIAG; },
      _ec_diag_len() { return diagLen; },
      _ec_log_ptr() { return LOG; },
      _ec_log_len() { return logLen; },
      _ec_log_clear() { setLog(''); },
      _ec_audio_ptr() { return AUD; },
      _ec_audio_count() { return audioCount; },
      _ec_audio_music() { return audioCount; },                // the mock plays no music: every record is the cart's
      _ec_save_count() { return SAVE_N; },
      _ec_saves() { return SAVES; },
      _ec_saves_dirty() { const d = dirty; dirty = 0; return d; },
      _ec_stat(which) {
        switch (which) {
          case 0: return frame & 0x7fffffff;
          case 1: return units;
          case 2: return maxUnits;
          case 3: return fnv();
          case 4: return status;
          case 5: return nextLimits[0];
          case 6: return lastRc;
          case 7: return kept;
          case 8: return added;
          case 9: return reset;
          case 10: return build;
          case 11: return trapLineNow;
          case 12: return trapPhase;
          case 13: return setupUnits;
          case 14: return mod ? mod.codeOps : 0;
          case 15: return mod ? mod.literalBytes : 0;
          default: return 0;
        }
      },
      _ec_cart_count() { return MOCK_CARTS.length; },
      _ec_cart_name_ptr(i) {
        // names live after the sources: 0x80000 + i * 64
        const p = 0x80000 + (i | 0) * 64;
        if (i >= 0 && i < MOCK_CARTS.length) putText(p, 64, MOCK_CARTS[i].id); else HEAPU8[p] = 0;
        return p;
      },
      _ec_cart_name_len(i) { return i >= 0 && i < MOCK_CARTS.length ? MOCK_CARTS[i].id.length : 0; },
      _ec_cart_src_ptr(i) { return CARTS + (i | 0) * CART_STRIDE; },
      _ec_cart_src_len(i) { return i >= 0 && i < MOCK_CARTS.length ? cartLen[i] : 0; },
      _mock: true
    };
    return M;
  }

  window.createEmberConsole = function () {
    return new Promise(function (resolve) { setTimeout(function () { resolve(make()); }, 40); });
  };
})();
