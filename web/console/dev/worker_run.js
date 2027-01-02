// worker_run.js - the worker's side of worker_try.js: the console and the page's own drawing code, which asks for very little of a page (two canvases and an address).
'use strict';
let canvas = null, M = null, R = null, bits = 0, latched = 0, pressed = 0, size = { w: 480, h: 432, dpr: 1 }, count = null;
self.window = self;
const plain = function () { return { style: { setProperty: function () {} }, classList: { toggle: function () {} }, addEventListener: function () {}, appendChild: function () {}, parentNode: null }; };
self.document = { createElement: function (n) { return n === 'canvas' ? Object.assign(new OffscreenCanvas(160, 144), { style: {} }) : plain(); }, addEventListener: function () {}, querySelector: function () { return null; }, visibilityState: 'visible' };
self.onmessage = function (e) {
  const m = e.data;
  if (m.type === 'start') start(m).catch(function (x) { self.postMessage({ type: 'error', text: String((x && x.stack) || x) }); });
  else if (m.type === 'buttons') { latched |= m.bits & ~bits; bits = m.bits; if (count && !pressed) pressed = m.at; }
  else if (m.type === 'size') { size = m; if (R) resize(); }
  else if (m.type === 'numbers') { if (m.on) count = { frames: [], lag: [], ticks: [] }; else { self.postMessage({ type: 'numbers', frames: count.frames, lag: count.lag, ticks: count.ticks }); count = null; } }
};
const now = function () { return performance.timeOrigin + performance.now(); };
function resize() { self.devicePixelRatio = size.dpr; R.resize(size.w, size.h); self.postMessage({ type: 'css', w: canvas.style.width, h: canvas.style.height }); }
async function start(m) {
  canvas = m.canvas; size = m.size; self.devicePixelRatio = size.dpr;
  canvas.style = { setProperty: function () {} };
  const text = fetch(m.base + 'carts/' + m.cart + '.ember').then(function (r) { return r.text(); });
  importScripts(m.base + 'ember_console.js', m.base + 'display.js', m.base + 'display_presets.js', m.base + 'shader.js', m.base + 'render.js', m.base + 'cart_bundle.js');
  M = await self.createEmberConsole();
  R = EP.Render.create(canvas, plain(), { storage: { getItem: function () { return null; }, setItem: function () {}, removeItem: function () {} } });
  R.setPalette(M.HEAPU8.slice(M._ec_palette_rgba(), M._ec_palette_rgba() + 64), M.HEAPU8.slice(M._ec_palette_glow(), M._ec_palette_glow() + 32));
  resize();
  const b = new TextEncoder().encode(EP.CartBundle.unslim(await text));
  M._ec_set_seed(1); M._ec_set_backend(0);
  M.HEAPU8.set(b, M._ec_src_buffer(b.length));
  const rc = M._ec_load(b.length, 1);
  if (rc < 0) throw new Error('the game does not load: ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
  let last = performance.now(), acc = 0, shown = false, before = 0;
  const TICK = 1000 / 60;
  const frame = function (t) {
    acc += Math.min(t - last, 250); last = t;
    let steps = 0;
    while (acc >= TICK && steps < 4) {
      if (R.hostBeforeTick) R.hostBeforeTick(M);
      const a = performance.now(); M._ec_tick_ex(bits | latched, 0, 0, 0, 0); if (count) count.ticks.push(performance.now() - a);
      latched = 0; acc -= TICK; steps++;
    }
    if (steps === 4) acc = 0;
    if (R.hostTurn) R.hostTurn();
    R.clock(steps);
    const p = M._ec_framebuffer(), d = M._ec_display(), h = M.HEAPU8, lp = h[d + 2] ? M._ec_light_plane() : 0;
    const drew = R.draw(h.subarray(p, p + 23040), { level: h[d + 1], plane: lp ? h.subarray(lp, lp + 23040) : null }, M) === true;
    R.frame(t, drew);
    if (drew && !shown) { shown = true; requestAnimationFrame(function () { self.postMessage({ type: 'first', at: now() }); }); }
    if (count) { if (before) count.frames.push(t - before); if (steps && pressed) { count.lag.push(now() - pressed); pressed = 0; } }
    before = t;
    M._ec_wasm_step(4);
    requestAnimationFrame(frame);
  };
  requestAnimationFrame(frame);
}
