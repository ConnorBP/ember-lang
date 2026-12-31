// host.mjs - mountHost: the canvas, WebGL2, input, sound and the fixed-step loop of the browser host (plan_EMBER_WINDOW.md section 5).
// Nothing here runs at import time and nothing touches the page until mountHost is called, so Node can import it.
import { STATUS } from '../web/ember_window_const.mjs';
import { viewBox, planFrame } from './view.mjs';
import { InputState, keepKeyFromBrowser, keepWheelFromBrowser, keepButtonFromBrowser, notchesOf } from './input.mjs';
import { holdNaturalSize, placeOf, pointIn } from './place.mjs';
import { Renderer } from './render.mjs';
import { AudioPlayer } from './audio_player.gen.mjs';

const GIVE_UP_MS = 10000;     // a lost WebGL context that does not come back for this long ends the run's drawing for good
const PICTURE_MOST = 256;
const OPTIONS = ['images', 'onFinish', 'onError', 'onHidden', 'onFocus', 'onStep', 'sound', 'volume', 'filterModules', 'borderColor', 'autoFocus', 'clock', 'pixelRatio'];

const inLetters = (name) => name.toLowerCase().replace(/(ed|s)$/, '');       // onfinish, onFinished, image

// What a page gets wrong the first time, said in words; an option of another name is let through (it may be the page's own) unless it is one of ours in other letters.
function checkArguments(canvas, run, options) {
  if (!canvas || typeof canvas.getContext !== 'function' || !canvas.ownerDocument) throw new TypeError('mountHost(canvas, run, options): canvas is not a <canvas> element of the page (' + (canvas === null ? 'null: is it there already when the script runs?' : typeof canvas) + ')');
  if (!run || typeof run.step !== 'function' || typeof run.draw !== 'function') throw new TypeError('mountHost(canvas, run, options): run is not what engine.start() gave');
  for (const name of Object.keys(options)) {
    const meant = OPTIONS.includes(name) ? undefined : OPTIONS.find((o) => inLetters(o) === inLetters(name));
    if (meant) throw new TypeError(`mountHost: there is no option '${name}'; it is written '${meant}'`);
  }
}

function lastLine(run, kinds) {
  let list = [];
  try { list = run.diagnostics(); } catch (e) { return { text: '', line: 0, column: 0 }; }
  for (let i = list.length - 1; i >= 0; i--) if (kinds.includes(list[i].kind)) return { text: list[i].text, line: list[i].line, column: list[i].column };
  return { text: '', line: 0, column: 0 };
}

function pictureSize(src) {
  if (src && src.data && src.width) return [src.width, src.height];
  return [src.naturalWidth || src.videoWidth || src.width || 0, src.naturalHeight || src.videoHeight || src.height || 0];
}

/** Browser only. See ember_window_host.d.ts. */
export function mountHost(canvas, run, options = {}) {
  checkArguments(canvas, run, options);
  const doc = canvas.ownerDocument, win = doc.defaultView;
  const clock = options.clock || { now: () => win.performance.now(), request: (cb) => win.requestAnimationFrame(cb), cancel: (id) => win.cancelAnimationFrame(id) };
  const ratioOf = () => { const r = options.pixelRatio ? options.pixelRatio() : win.devicePixelRatio; return r > 0 && Number.isFinite(r) ? r : 1; };
  const told = new Set();
  // Every callback of the page's goes through here. What it throws is the page's own error: it goes to the page's window, not into the loop, where it would pass for
  // a crash of the engine. And a callback may destroy the host, and the run with it: whoever calls this looks at `destroyed` afterwards.
  const tell = (name, ...args) => { if (options[name]) try { options[name](...args); } catch (e) { win.setTimeout(() => { throw e; }, 0); } };
  const error = (kind, status, text, line = 0, column = 0) => tell('onError', { kind, status, text, line, column });
  const tellOnce = (key, kind, status, text, line, column) => { if (told.has(key)) return; told.add(key); error(kind, status, text, line, column); };

  const input = new InputState();
  let view = run.view();
  let renderer = null, audio = null;
  let destroyed = false, paused = false, tabHidden = false, stopped = false, dead = false;
  let frameId = 0, last = null, carry = 0, alpha = 255, lostSince = -1;
  let deviceBox = null, observer = null, style = null, first = true;
  let at = null;                         // the pointer in the window (clientX, clientY); where that is on the canvas is asked when a step needs it
  const restore = [];                    // listeners to take away again
  const on = (target, type, fn, opts) => { target.addEventListener(type, fn, opts); restore.push(() => target.removeEventListener(type, fn, opts)); };

  if (!canvas.hasAttribute('tabindex')) canvas.setAttribute('tabindex', '0');
  canvas.style.touchAction = 'none';

  // ---- pictures and sprites -------------------------------------------------------------------------------------------------
  function spriteDefs() {
    const defs = [];
    for (const s of run.sprites()) {
      if (s.pixels) { defs.push({ id: s.id, width: s.width, height: s.height, pixels: s.pixels.slice() }); continue; }
      const src = options.images && s.name !== null ? options.images[s.name] : undefined;
      let size = src ? pictureSize(src) : [0, 0];
      if (!src) tellOnce('image:' + s.name, 'image', 0, 'the picture "' + s.name + '" was not given to the host');
      else if (!size[0] || !size[1] || size[0] > PICTURE_MOST || size[1] > PICTURE_MOST) { tellOnce('image:' + s.name, 'image', 0, 'the picture "' + s.name + '" is ' + size[0] + ' x ' + size[1] + ' (1 to 256 each way)'); size = [0, 0]; }
      if (size[0]) defs.push({ id: s.id, width: size[0], height: size[1], source: src });
      else { const px = new Uint8Array(8 * 8 * 4); for (let i = 0; i < 64; i++) { px[i * 4] = 255; px[i * 4 + 1] = 0; px[i * 4 + 2] = 220; px[i * 4 + 3] = 255; } defs.push({ id: s.id, width: 8, height: 8, pixels: px }); }
    }
    return defs;
  }

  try {
    renderer = new Renderer(canvas);
    renderer.setSprites(spriteDefs());
    if (renderer.lost) lostSince = clock.now();
  } catch (e) {
    renderer = null; stopped = true;
    error('webgl', 0, String(e && e.message || e));
  }

  // ---- sound ----------------------------------------------------------------------------------------------------------------
  if (options.sound !== false && renderer) {
    try {
      audio = AudioPlayer.create({
        evenTicks: true, musicFirst: true,
        loadScript: () => new Promise((resolve, reject) => {
          if (!options.filterModules) { reject(new Error('no filterModules')); return; }
          const el = doc.createElement('script'); el.src = options.filterModules; el.onload = () => resolve(); el.onerror = () => reject(new Error('the filter modules did not load'));
          doc.head.appendChild(el);
        }),
        onLog: () => {},
      });
      audio.setVolume(options.volume === undefined ? 0.7 : options.volume);
    } catch (e) { audio = null; }
  }
  // Browsers let sound begin only while they count the page as used: a click or a key does that, but not Escape, and not the first touch of a finger. So it is tried at
  // every occasion until it runs, and not where the browser says beforehand that it would refuse. (A page's "Play" button counts: focus() and resume() are occasions.)
  function unlockAudio() {
    if (!audio || paused || tabHidden || audio.running()) return;
    const use = win.navigator.userActivation;
    if (use && !use.isActive) return;
    try { audio.unlock(false); } catch (e) { /* the next occasion */ }
  }
  function playSounds() {
    if (!audio) return;
    const s = run.sounds();
    if (!s || !s.records || s.records.length === 0) return;
    const recs = s.records.slice();
    let filters, mix;
    for (let i = 0; i < recs.length; i += 5) if ((recs[i] >> 22) & 3) { filters = s.filters.slice(); break; }
    if (s.mix && ((s.mix[0] >= 0 && s.mix[2] > 0) || s.mix[8] > 0 || s.mix[11] > 0)) mix = s.mix.slice();
    audio.play(recs, run.steps(), s.musicFrom, filters, mix);
  }

  // ---- the size of the canvas ------------------------------------------------------------------------------------------------
  function layout() {
    if (style === null && canvas.isConnected) { holdNaturalSize(canvas, win); style = win.getComputedStyle(canvas); }
    const place = style === null ? { width: 0, height: 0 } : placeOf(canvas, style);
    const cssW = place.width, cssH = place.height, ratio = ratioOf() * (place.zoom || 1);
    let bw = Math.max(1, Math.round(cssW * ratio)), bh = Math.max(1, Math.round(cssH * ratio));
    if (deviceBox && Math.abs(deviceBox.w - cssW * ratio) < 2 && Math.abs(deviceBox.h - cssH * ratio) < 2) { bw = deviceBox.w; bh = deviceBox.h; }
    if (cssW > 0 && cssH > 0 && (canvas.width !== bw || canvas.height !== bh)) { canvas.width = bw; canvas.height = bh; }
    if (at && cssW > 0 && cssH > 0) input.moveTo(...pointIn(place, at[0], at[1]));
    return { cssW, cssH, box: viewBox(view, cssW, cssH) };
  }
  if (typeof win.ResizeObserver === 'function') {
    try {
      observer = new win.ResizeObserver((entries) => {
        const e = entries[entries.length - 1], b = e && e.devicePixelContentBoxSize && e.devicePixelContentBoxSize[0];
        if (b) deviceBox = { w: b.inlineSize, h: b.blockSize };
      });
      try { observer.observe(canvas, { box: 'device-pixel-content-box' }); } catch (e) { observer.observe(canvas); }
    } catch (e) { observer = null; }
  }

  // ---- events -----------------------------------------------------------------------------------------------------------------
  const pointer = (e) => {
    if (e.pointerType === 'touch' && !e.isPrimary) return;       // a second finger is not a second mouse
    at = [e.clientX, e.clientY]; input.pointer(0, 0, e.buttons, e.button);       // (layout() says where on the canvas that is, before a step looks)
  };
  const focusCame = () => { if (input.focused) return; input.setFocus(true); unlockAudio(); if (!first) tell('onFocus', true); };
  on(canvas, 'keydown', (e) => {
    if (e.isTrusted) focusCame();       // who gets the keys has the focus, also when the browser has forgotten to say so (seen in Firefox)
    if (keepKeyFromBrowser(e.code, e.ctrlKey, e.altKey, e.metaKey, e.key)) e.preventDefault();
    input.keyDown(e.code, e.repeat);
    unlockAudio();
  });
  on(canvas, 'keyup', (e) => {
    if (keepKeyFromBrowser(e.code, e.ctrlKey, e.altKey, e.metaKey, e.key)) e.preventDefault();
    input.keyUp(e.code);
  });
  on(canvas, 'focus', focusCame);
  on(canvas, 'blur', () => { if (input.focused) { input.setFocus(false); if (!first) tell('onFocus', false); } });
  on(canvas, 'pointerdown', (e) => {
    canvas.focus({ preventScroll: true });
    try { canvas.setPointerCapture(e.pointerId); } catch (err) { /* a pointer that is gone */ }
    pointer(e);
    unlockAudio();
  });
  on(canvas, 'pointermove', pointer);
  on(canvas, 'pointerup', (e) => { pointer(e); unlockAudio(); });
  on(canvas, 'pointercancel', () => { input.releaseAll(); });
  on(canvas, 'pointerleave', (e) => { let cap = false; try { cap = canvas.hasPointerCapture(e.pointerId); } catch (err) { /* none */ } if (!cap) { at = [e.clientX, e.clientY]; input.pointerLeft(); } });
  // back and forward would leave the page in the middle of a run, the middle button would scroll it or paste: they are the game's while it has the focus
  for (const type of ['mousedown', 'mouseup', 'auxclick']) on(canvas, type, (e) => { if (input.focused && keepButtonFromBrowser(e.button)) e.preventDefault(); });
  on(canvas, 'wheel', (e) => {
    if (!input.focused) return;
    input.wheel(notchesOf(e));
    if (keepWheelFromBrowser(e.ctrlKey, e.metaKey)) e.preventDefault();
  }, { passive: false });
  on(canvas, 'contextmenu', (e) => { if (input.focused) e.preventDefault(); });
  on(canvas, 'webglcontextlost', (e) => { e.preventDefault(); if (renderer) renderer.contextLost(); lostSince = clock.now(); });
  on(canvas, 'webglcontextrestored', () => { if (renderer) { try { renderer.contextRestored(); lostSince = -1; } catch (err) { error('webgl', 0, String(err && err.message || err)); stopped = true; } } });
  on(doc, 'visibilitychange', () => {
    const h = doc.visibilityState === 'hidden';
    if (h === tabHidden) return;
    tabHidden = h;
    if (h) { input.releaseAll(); if (audio) audio.suspend(); } else { last = null; if (audio && !paused) audio.resume(); }
    tell('onHidden', h);
  });
  // The canvas may have the focus already (the next run on the same one), or get it now: onFocus tells it with the first frame, when the page has its host in hand.
  if (doc.activeElement === canvas && doc.hasFocus()) input.setFocus(true);
  if (options.autoFocus) canvas.focus({ preventScroll: true });
  unlockAudio();

  // ---- the loop ---------------------------------------------------------------------------------------------------------------
  function stop(status) {
    stopped = true;
    if (status === STATUS.FINISHED) {
      alpha = 255;
      tell('onFinish', { finishReason: run.finishReason(), steps: run.steps(), results: run.results(), stateHash: run.stateHash() });
    } else {
      const d = lastLine(run, ['trap', 'sema', 'load', 'internal']);
      error('run', status, d.text || ('the run ended with status ' + status), d.line, d.column);
    }
  }

  function playSteps(count) {
    for (let i = 0; i < count && !stopped && !paused && !destroyed; i++) {
      const rec = input.sample(view, layoutNow.box, i === 0);
      const status = run.step(rec);
      if (status === STATUS.BAD_INPUT) { stop(status); break; }
      playSounds();
      tell('onStep', run.steps());
      if (destroyed) return;
      if (status !== STATUS.RUNNING) stop(status);
    }
  }

  let layoutNow = null;
  function frame(now) {
    frameId = 0;
    if (destroyed) return;
    frameId = clock.request(frame);
    try {
      if (first) {
        first = false;
        if (input.focused) { tell('onFocus', true); if (destroyed) return; }
        if (!stopped && run.status() !== STATUS.RUNNING) { stop(run.status()); if (destroyed) return; }       // a run that was over before it was mounted
      }
      layoutNow = layout();
      const idle = paused || tabHidden || stopped || dead;
      const elapsed = last === null ? 0 : (now - last) / 1000;
      last = now;
      if (!idle) {
        const plan = planFrame(carry, elapsed);
        carry = plan.carry; alpha = plan.alpha;
        playSteps(plan.steps);
        if (destroyed) return;
        if (stopped && run.status() === STATUS.FINISHED) alpha = 255;
      }
      if (!renderer || dead || layoutNow.cssW === 0 || layoutNow.cssH === 0 || tabHidden) return;
      if (renderer.lost) { if (lostSince >= 0 && clock.now() - lostSince > GIVE_UP_MS) { error('webgl', 0, 'the WebGL context was lost and did not come back'); stopped = true; lostSince = -1; } return; }
      const box = layoutNow.box;
      const vw = view.mode === 1 ? Math.min(32767, Math.max(view.width, Math.ceil(box.viewWidth - 1e-6))) : view.width;
      const vh = view.mode === 1 ? Math.min(32767, Math.max(view.height, Math.ceil(box.viewHeight - 1e-6))) : view.height;
      const pic = run.draw(alpha, vw, vh);
      let words = pic ? pic.words : new Uint32Array(0);
      if (!pic) { const d = lastLine(run, ['draw']); tellOnce('draw:' + d.line + ':' + d.column + ':' + d.text, 'draw', 0, d.text || '@on_draw trapped', d.line, d.column); if (destroyed) return; }
      renderer.render(words, { cssWidth: layoutNow.cssW, cssHeight: layoutNow.cssH, box, view, border: options.borderColor || 0 });
    } catch (e) {
      // anything that comes out of the engine is a crash of it (the core itself throws nothing)
      dead = true; stopped = true;
      error('engine', 0, String(e && e.message || e));
    }
  }
  frameId = clock.request(frame);

  const host = {
    pause() { if (paused || destroyed) return; paused = true; input.releaseAll(); if (audio) audio.suspend(); },
    resume() { if (!paused || destroyed) return; paused = false; last = null; if (audio && !tabHidden) { audio.resume(); unlockAudio(); } },
    get paused() { return paused; },
    setVolume(v) { if (audio) audio.setVolume(v); },
    setMuted(m) { if (audio) audio.setMuted(m); },
    focus() { canvas.focus({ preventScroll: true }); unlockAudio(); },
    destroy() {
      if (destroyed) return; destroyed = true;
      if (frameId) clock.cancel(frameId);
      for (const f of restore) f();
      if (observer) observer.disconnect();
      if (audio) { audio.close(); audio = null; }
      if (renderer) renderer.destroy();
    },
  };
  return host;
}
