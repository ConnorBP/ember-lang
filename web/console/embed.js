/* EP.Embed: the page's embed mode, for framing the console in another site. Pure: the page hands in the query and the cart ids.
 *   parse(search) -> null (a normal page) or { view, shell, muted, cart, frame, link }
 * The query: embed=1 turns the mode on (also true, yes, on, or a bare embed; anything else leaves it off); cart=<name> picks the
 * cart; view=game (the screen only) or view=code (the screen and the editor); shell=1 (also full, true, yes, on) shows the whole
 * handheld instead of the bare screen; border=full is the same as shell=1, and border=handheld is reserved (the bare screen for now)
 * and, when given, wins over shell; muted=1 (also true, yes, on) starts with sound off, otherwise sound is on as on the normal
 * page; link=0 hides the link that opens the cart on the full page; frame=WxH lays the page out at that size when it is not in an iframe. */
(function () {
  'use strict';
  const EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};
  const FRAME_MIN = 64, FRAME_MAX = 8192;
  const CODE_MIN_W = 320, TINY_W = 360, TINY_H = 240, COMPACT_EDITOR_W = 640;
  const EDITOR_MIN_W = 320, EDITOR_MIN_H = 120, WORK_CHROME_H = 130;
  const SCREEN_COLS = 160, SCREEN_ASPECT = 160 / 144, SIDE_SHARE = 0.5, STACK_SHARE = 0.45, SIDE_MIN_RATIO = 1.25;
  const SHELL_SCREEN_SHARE = 0.792, SHELL_ASPECT = 1.33, SHELL_MARGIN = 12, SHELL_MIN_SCREEN_W = 160;   // generated from console/shell/shell_spec.json (tools/shell/gen_shell_spec.cjs)

  function parseFrame(text) {
    const m = /^(\d{1,5})x(\d{1,5})$/i.exec(text || '');
    if (!m) return null;
    const w = +m[1], h = +m[2];
    return w < FRAME_MIN || h < FRAME_MIN || w > FRAME_MAX || h > FRAME_MAX ? null : { w: w, h: h };
  }

  const isOn = function (text) { return /^(1|true|yes|on)$/i.test(text || ''); };

  function parse(search) {
    const q = new URLSearchParams(search);
    const on = q.get('embed');
    if (on === null || !/^(1|true|yes|on)?$/i.test(on)) return null;
    const view = (q.get('view') || '').toLowerCase();
    const border = (q.get('border') || '').toLowerCase();
    const con = (q.get('console') || '').trim().toLowerCase();
    const out = {
      view: view === 'code' || view === 'full' || view === 'both' ? 'code' : 'game',
      shell: border === 'full' ? true : border === 'handheld' ? false : /^(1|full|true|yes|on)$/i.test(q.get('shell') || ''),
      muted: isOn(q.get('muted')),
      cart: q.get('cart') || '',
      frame: parseFrame(q.get('frame')),
      link: !/^(0|false|no|off)$/i.test(q.get('link') || '')
    };
    if (con === 'plus' || con === 'pocket') out.console = con;
    return out;
  }

  const cartKey = function (s) { return String(s).trim().toLowerCase().replace(/[\s-]+/g, '_'); };

  // ids: the runtime's cart ids. found is false when nothing matches; id is then the fallback, ids[0].
  function resolveCart(requested, ids) {
    const want = cartKey(requested);
    if (!want) return { id: ids[0], found: true };
    for (let i = 0; i < ids.length; i++) if (cartKey(ids[i]) === want) return { id: ids[i], found: true };
    return { id: ids[0], found: false };
  }

  // The layout for a frame of w x h CSS pixels: 'game' (screen only), 'side' (screen left, editor right) or 'stack' (screen above the
  // editor). A code view with no room for the screen at one device pixel per cell plus a usable editor falls back to 'game'.
  // tiny: no room for the sound and open buttons over the screen. compact: the editor is too narrow for the whole toolbar, which drops its secondary buttons.
  // screenW: the screen box's CSS width, a whole number of device pixels per cell (dpr: the device pixel ratio) rounded up to a
  // whole CSS pixel, which is what the renderer measures.
  // shell: true when the whole handheld is shown (asked for with the shell argument and roomy enough, else the bare screen);
  // shellW is then its CSS width, sized so that its screen box is screenW.
  function plan(view, w, h, dpr, wantShell) {
    return (wantShell && planShell(view, w, h, dpr)) || planBare(view, w, h, dpr);
  }

  function planBare(view, w, h, dpr) {
    const tiny = w < TINY_W || h < TINY_H;
    const game = { layout: 'game', tiny: tiny, compact: false, screenW: w, shell: false, shellW: 0 };
    if (view !== 'code' || w < CODE_MIN_W) return game;
    const fit = function (layout, avail) {
      let cells = Math.floor(avail * dpr / SCREEN_COLS);
      const box = function () { return Math.ceil(SCREEN_COLS * cells / dpr); };
      while (cells >= 1 && box() > w) cells--;
      if (cells < 1) return null;
      const editorW = layout === 'side' ? w - box() : w;
      return { layout: layout, tiny: tiny, compact: editorW < COMPACT_EDITOR_W, screenW: box(), shell: false, shellW: 0 };
    };
    const side = function () {
      if (h - WORK_CHROME_H < EDITOR_MIN_H) return null;
      const p = fit('side', Math.min(h * SCREEN_ASPECT, w * SIDE_SHARE, w - EDITOR_MIN_W));
      return p && p.screenW + EDITOR_MIN_W <= w ? p : null;
    };
    const stack = function () {
      return fit('stack', Math.min(w, (h - WORK_CHROME_H - EDITOR_MIN_H) * SCREEN_ASPECT, h * STACK_SHARE * SCREEN_ASPECT));
    };
    return (w >= h * SIDE_MIN_RATIO ? side() || stack() : stack() || side()) || game;
  }

  // The largest handheld inside availW x availH: the most whole device pixels per screen cell. null when its screen would be
  // under SHELL_MIN_SCREEN_W, too small to play with the buttons.
  function fitShell(availW, availH, dpr) {
    const geometry = function (cells) {
      const screenW = Math.ceil(SCREEN_COLS * cells / dpr);
      return { screenW: screenW, shellW: Math.ceil(screenW / SHELL_SCREEN_SHARE) + 1 };
    };
    let cells = Math.floor(Math.min(availW * SHELL_SCREEN_SHARE, availH * SHELL_SCREEN_SHARE / SHELL_ASPECT) * dpr / SCREEN_COLS);
    while (cells >= 1) {
      const g = geometry(cells);
      if (g.shellW <= availW && g.shellW * SHELL_ASPECT <= availH) return g.screenW >= SHELL_MIN_SCREEN_W ? g : null;
      cells--;
    }
    return null;
  }

  function planShell(view, w, h, dpr) {
    const shellPlan = function (layout, g, editorW) {
      return { layout: layout, tiny: false, compact: layout !== 'game' && editorW < COMPACT_EDITOR_W, screenW: g.screenW, shell: true, shellW: g.shellW };
    };
    const room = 2 * SHELL_MARGIN;
    if (view !== 'code') {
      const g = fitShell(w - room, h - room, dpr);
      return g && shellPlan('game', g, 0);
    }
    const side = function () {
      if (h - WORK_CHROME_H < EDITOR_MIN_H) return null;
      const g = fitShell(Math.min(w * SIDE_SHARE, w - EDITOR_MIN_W) - room, h - room, dpr);
      return g && shellPlan('side', g, w - g.shellW - room);
    };
    const stack = function () {
      const g = fitShell(w - room, h - WORK_CHROME_H - EDITOR_MIN_H - room, dpr);
      return g && shellPlan('stack', g, w);
    };
    return w >= h * SIDE_MIN_RATIO ? side() || stack() : stack() || side();
  }

  EP.Embed = { parse: parse, parseFrame: parseFrame, resolveCart: resolveCart, plan: plan };
  if (typeof module === 'object' && module && module.exports) module.exports = EP.Embed;
})();
