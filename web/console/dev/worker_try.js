// worker_try.js - W-RUN-3 tried out: index.html?worker=1&cart=NAME (only here, in web/console/: dev/ is not published). The console, its game and the drawing run in a
// worker (worker_run.js) on the page's own screen (an OffscreenCanvas); the page keeps the keys, the buttons and nothing else: no editor, no sound, no saves, no Market.
// It is there to be measured (tools/perf/web_worker_try.mjs; the numbers and what a whole version would have to carry across are in docs/planning/plan_WEB_RUNTIME.md, 8).
(function () {
  'use strict';
  const KEYS = { ArrowUp: 1, KeyW: 1, ArrowDown: 2, KeyS: 2, ArrowLeft: 4, KeyA: 4, ArrowRight: 8, KeyD: 8, KeyZ: 16, KeyJ: 16, Space: 16, KeyX: 32, KeyK: 32, Enter: 64, ShiftLeft: 128, ShiftRight: 128 };
  const T = window.__worker = { first: 0, frames: null, lag: [] };
  const screen = document.getElementById('screen'), sign = document.getElementById('ovLoading');
  const w = new Worker('dev/worker_run.js'), off = screen.transferControlToOffscreen();
  const well = document.getElementById('screenWell');
  const size = function () {   // as app.js measures it (relayout)
    const cs = getComputedStyle(well), pad = function (a, b) { return parseFloat(cs[a]) + parseFloat(cs[b]); };
    return { type: 'size', w: well.clientWidth - pad('paddingLeft', 'paddingRight'), h: well.clientHeight - pad('paddingTop', 'paddingBottom'), dpr: window.devicePixelRatio || 1 };
  };
  w.postMessage({ type: 'start', canvas: off, cart: new URLSearchParams(location.search).get('cart') || 'hello', base: new URL('.', location.href).href, size: size() }, [off]);
  let held = 0;
  const send = function (bits, e) { if (bits !== held) { held = bits; w.postMessage({ type: 'buttons', bits: bits, at: performance.timeOrigin + e.timeStamp }); } };   // (the time of the press, not of its handler)
  document.addEventListener('keydown', function (e) { const b = KEYS[e.code]; if (b) { send(held | b, e); e.preventDefault(); } });
  document.addEventListener('keyup', function (e) { const b = KEYS[e.code]; if (b) send(held & ~b, e); });
  Array.prototype.forEach.call(document.querySelectorAll('[data-bit]'), function (b) {
    const bit = 1 << +b.dataset.bit;
    b.addEventListener('pointerdown', function (e) { e.preventDefault(); send(held | bit, e); });
    ['pointerup', 'pointercancel', 'lostpointercapture'].forEach(function (n) { b.addEventListener(n, function (e) { send(held & ~bit, e); }); });
  });
  window.addEventListener('resize', function () { w.postMessage(size()); });
  w.onmessage = function (e) {
    const m = e.data;
    if (m.type === 'first') { T.first = m.at - performance.timeOrigin; sign.hidden = true; }
    else if (m.type === 'css') { screen.style.width = m.w; screen.style.height = m.h; }
    else if (m.type === 'numbers') T.frames = m;
    else if (m.type === 'error') { console.error('worker: ' + m.text); T.error = m.text; }
  };
  w.onerror = function (e) { T.error = e.message + ' ' + e.filename + ':' + e.lineno; console.error('worker: ' + T.error); };
  T.ask = function (on) { w.postMessage({ type: 'numbers', on: on }); };
})();
