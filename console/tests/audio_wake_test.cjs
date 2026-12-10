#!/usr/bin/env node
// audio_wake_test.cjs <REPO>   the audio sleep-and-return rules (the "audio wake" block of web/console/app.js, spec 4.B.12)
// The block's own text, cut from app.js by its two marker lines, runs in a vm that holds only Promise and String, against
// the real web/console/audio.js (in a second vm) and a stateful fake AudioContext that can be suspended, interrupted,
// closed and frozen (a 'running' context whose clock stands still). The fake window keeps real listener lists (one entry
// per function and capture flag, as the DOM does) and marks a dispatch of a gesture event as user activation; under
// the 'strict' policy resume() only takes effect inside one (a touch pointerdown is not one), as on phones.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const WEB = path.join(REPO, 'web', 'console');
const APP = fs.readFileSync(path.join(WEB, 'app.js'), 'latin1');
const AUDIO = fs.readFileSync(path.join(WEB, 'audio.js'), 'utf8');
const BEGIN = '// ---- audio wake (spec 4.B.12): begin ----', END = '// ---- audio wake: end ----';

let failures = 0;
async function section(name, fn) {
  try { const r = await fn(); console.log('ok ' + name + (r ? ' ' + r : '')); }
  catch (e) { failures++; console.log('FAIL ' + name + ': ' + ((e && e.message) || e)); }
}
function assert(c, what) { if (!c) throw new Error(what); }
const flush = () => new Promise((r) => setImmediate(r));

function blockText() {
  const a = APP.indexOf(BEGIN), b = APP.indexOf(END);
  if (a < 0 || b < a || APP.indexOf(BEGIN, a + 1) >= 0 || APP.indexOf(END, b + 1) >= 0) throw new Error('app.js lacks exactly one pair of audio wake marker lines');
  return APP.slice(a, b + END.length);
}

// world(policy): a fake window, document, clock and AudioContext class; policy 'open' (resume works once the page has
// had a gesture, as in Chromium) or 'strict' (resume works only inside a gesture handler); renew sets env.renewOnReturn
function world(policy, renew) {
  const w = { t: 0, inGesture: false, gestured: false, ctxs: [], policy, hidden: false, log: [] };
  const GEST = ['pointerup', 'touchend', 'click', 'keydown'];         // a touch pointerdown is no activation (risk 22)
  const ls = new Map();
  w.win = {
    addEventListener(t, f, o) { const cap = !!(o && (o === true || o.capture)); const l = ls.get(t) || []; if (!l.some((x) => x.f === f && x.cap === cap)) l.push({ f, cap }); ls.set(t, l); },
    removeEventListener(t, f, o) { const cap = !!(o && (o === true || o.capture)); const l = ls.get(t) || []; ls.set(t, l.filter((x) => !(x.f === f && x.cap === cap))); },
  };
  w.count = (t) => (ls.get(t) || []).length;
  w.dispatch = (t, ev) => {
    const act = GEST.includes(t);
    w.inGesture = act; if (act) w.gestured = true;
    try { for (const x of (ls.get(t) || []).slice()) x.f(Object.assign({ type: t }, ev || {})); } finally { w.inGesture = false; }
  };
  w.doc = { get hidden() { return w.hidden; } };
  w.note = { hidden: true };
  function param(v) { return { value: v, setValueAtTime() {}, linearRampToValueAtTime() {}, exponentialRampToValueAtTime() {} }; }
  class Ctx {
    constructor() {
      this.id = w.ctxs.length; w.ctxs.push(this);
      this._state = (policy === 'open' ? w.gestured : w.inGesture) ? 'running' : 'suspended';
      this._t = 0; this.frozen = false; this.ls = []; this.nodes = 0; this.stops = 0; this.sampleRate = 48000; this.destination = {};
    }
    get state() { return this._state; }
    get currentTime() { return this._t; }
    tick(sec) { if (this._state === 'running' && !this.frozen) this._t += sec; }
    addEventListener(t, f) { if (t === 'statechange') this.ls.push(f); }
    set(s) { if (this._state === s) return; this._state = s; for (const f of this.ls) f(); }
    resume() {
      w.log.push('resume#' + this.id + (w.inGesture ? ' in gesture' : ''));
      if (this._state === 'closed' || this._state === 'interrupted') return Promise.reject(new Error(this._state));
      const ok = policy === 'open' ? w.gestured : w.inGesture;
      if (!ok) return new Promise(() => {});                           // Chromium keeps a refused resume pending
      return Promise.resolve().then(() => { if (this._state === 'suspended') this.set('running'); });
    }
    suspend() { if (this._state === 'running') this.set('suspended'); return Promise.resolve(); }
    close() { this.set('closed'); return Promise.resolve(); }
    node() { this.nodes++; const c = this; return { connect() {}, disconnect() {}, gain: param(1), frequency: param(440), playbackRate: param(1), start() {}, stop() { c.stops++; }, setPeriodicWave() {} }; }
    createGain() { return this.node(); }
    createDynamicsCompressor() { return this.node(); }
    createOscillator() { return this.node(); }
    createBufferSource() { return this.node(); }
    createBiquadFilter() { return this.node(); }
    createPeriodicWave() { this.nodes++; return {}; }
    createBuffer(ch, len) { const d = new Float32Array(len); return { getChannelData() { return d; } }; }
  }
  // the real audio.js, in its own vm
  const sb = { console, Math, Float32Array, Promise, AudioContext: Ctx };
  sb.window = sb;
  vm.createContext(sb);
  vm.runInContext(AUDIO, sb, { filename: 'audio.js' });
  let wake = null;
  w.audio = sb.EP.Audio.create({ onState() { if (wake) wake.onState(); } });
  // the block, in a vm that holds only Promise and String (it may reach nothing of app.js)
  const g = vm.createContext({ Promise, String });
  const install = vm.runInContext(blockText() + '\n;installAudioWake;', g, { filename: 'app.js (audio wake)' });
  w.muted = false;
  wake = install({ audio: w.audio, win: w.win, doc: w.doc, note: w.note, muted: () => w.muted, now: () => w.t, renewOnReturn: !!renew });
  w.wake = wake;
  w.ctx = () => w.ctxs[w.ctxs.length - 1];
  w.pass = (ms) => { w.t += ms; for (const c of w.ctxs) c.tick(ms / 1000); };   // wall time passes; running clocks move
  w.tap = async (t) => { w.dispatch(t || 'click'); await flush(); };
  w.press = async () => { w.dispatch('pointerdown'); w.dispatch('pointerup'); w.dispatch('click'); await flush(); };
  // the app's Sound handler: unlock, flip mute unless the note was up when the press began, refresh the note
  w.soundClick = async () => { w.dispatch('pointerdown'); w.dispatch('pointerup'); w.inGesture = true; w.gestured = true;
    try { if (wake.soundClick()) w.muted = !w.muted; wake.note(); } finally { w.inGesture = false; } await flush(); };
  wake.start();
  return w;
}
const armed = (w) => w.count('pointerup');

(async () => {
  await section('boot', async () => {
    const w = world('open');
    assert(armed(w) === 1 && w.count('pointerdown') === 2 && w.count('keydown') === 2, 'five gesture handlers and the press marks');
    assert(w.ctxs.length === 0 && w.note.hidden, 'no context and no note before a gesture');
    await w.tap();
    assert(w.ctxs.length === 1 && w.audio.running() && armed(w) === 0 && w.note.hidden, 'first gesture: running, handlers off');
    return 'armed, first tap runs';
  });
  for (const pol of ['open', 'strict']) {
    await section('suspended_by_browser_' + pol, async () => {            // repro S2
      const w = world(pol); await w.tap(); w.pass(500);
      w.ctx().set('suspended');
      assert(armed(w) === 1 && !w.note.hidden, 'a suspend while visible arms the handlers and shows the note');
      await w.tap('keydown');
      assert(w.audio.running() && armed(w) === 0 && w.note.hidden, 'one key brings it back');
      return 'one key';
    });
    await section('hide_show_' + pol, async () => {                      // repro S3, S4
      const w = world(pol); await w.tap(); w.pass(500);
      w.hidden = true; w.wake.sleep(); await flush();
      w.hidden = false; w.wake.wake(); await flush();
      if (pol === 'open') assert(w.audio.running(), 'open: the visible handler resumes without a gesture');
      else {
        assert(!w.audio.running() && !w.note.hidden && armed(w) === 1, 'strict: still suspended, note up, armed');
        w.dispatch('pointerdown'); await flush();
        assert(!w.audio.running(), 'strict: a touch pointerdown is no activation');
        await w.tap('pointerup');
        assert(w.audio.running() && w.note.hidden, 'strict: pointerup resumes');
      }
      assert(armed(w) === 1, 'after a return the handlers stay on until the clock is judged');
      w.pass(1200); await w.tap('keydown');
      assert(armed(w) === 0 && w.ctxs.length === 1, 'a key 1.2 s on judges the clock moving: handlers off, same context');
      return pol;
    });
    await section('interrupted_' + pol, async () => {
      const w = world(pol); await w.tap(); w.pass(500);
      w.ctx().set('interrupted');
      assert(!w.audio.running() && armed(w) === 1 && !w.note.hidden, 'interrupted: not running, armed, note up');
      await w.tap();
      assert(w.ctx().state === 'interrupted', 'a tap during the interruption is refused');
      w.ctx().set('suspended'); await flush();
      if (pol === 'open') assert(w.audio.running(), 'open: the end of the interruption resumes without a gesture');
      else { assert(!w.audio.running() && !w.note.hidden, 'strict: suspended, note up'); await w.tap(); assert(w.audio.running(), 'strict: one tap resumes'); }
      return pol;
    });
  }
  await section('closed', async () => {
    const w = world('strict'); await w.tap();
    w.audio.play(Int32Array.from([1, 440, 440, 400, 10, 4, 300, 300, 400, 10])); const old = w.ctx();
    old.close(); await flush();
    assert(!w.audio.running() && armed(w) === 1 && !w.note.hidden, 'closed: armed, note up');
    await w.tap();
    assert(w.ctxs.length === 2 && w.ctx().state === 'running' && w.ctx().nodes === 2, 'one tap builds a new context (master and comp only)');
    const before = old.nodes; old.set('suspended');
    assert(w.audio.running() && w.note.hidden, 'a statechange of the dropped context is not heard');
    w.audio.play(Int32Array.from([1, 440, 440, 100, 10, 4, 300, 300, 100, 10]));
    assert(old.nodes === before && w.ctx().nodes === 2 + 2 + 3 + 1, 'play builds on the new context only, pulse wave and noise rebuilt there');
    return '2 contexts';
  });
  await section('stalled', async () => {
    const w = world('strict'); await w.tap(); w.pass(800);
    w.audio.play(Int32Array.from([0, 440, 440, 2000, 10, 2, 330, 330, 2000, 10])); const old = w.ctx();
    old.frozen = true;                                               // 'running', the clock stands still (WebKit 263627, 276016)
    w.dispatch('focus'); await flush();
    assert(w.audio.running() && armed(w) === 1, 'focus: armed while the clock is unjudged');
    w.pass(400); await w.tap();
    assert(w.ctxs.length === 1, 'a gesture under 1 s after the mark judges nothing');
    w.pass(800); await w.tap();
    assert(w.ctxs.length === 2 && w.ctx().state === 'running' && old.state === 'closed' && old.stops >= 2, 'stood still: one tap closes it, stops its voices, builds a new one');
    assert(armed(w) === 0 && w.note.hidden, 'handlers off after the renewal');
    w.ctx().frozen = true; w.hidden = true; w.wake.sleep(); w.hidden = false; w.wake.wake(); await flush(); await w.tap(); w.pass(1500); await w.tap();
    assert(w.ctxs.length === 3, 'a later return judges again');
    return 'renewed once per return';
  });
  await section('suspend_between_mark_and_judge', async () => {
    const w = world('open'); await w.tap(); w.pass(500);
    w.hidden = true; w.wake.sleep(); w.hidden = false; w.wake.wake(); await flush();   // back, running: marked
    w.pass(300); w.ctx().set('suspended'); w.pass(5000);                              // the browser suspends it while visible
    await w.tap(); w.pass(1200); await w.tap();
    assert(w.ctxs.length === 1 && armed(w) === 0, 'the window restarts at the resume: no renewal (' + w.ctxs.length + ' contexts)');
    return '1 context';
  });
  await section('close_between_mark_and_judge', async () => {
    const w = world('open'); await w.tap(); w.pass(3000);
    w.hidden = true; w.wake.sleep(); w.hidden = false; w.wake.wake(); await flush();   // marked on the old clock (about 3 s)
    w.pass(200); w.ctx().close(); await flush();
    await w.tap(); w.pass(1200); await w.tap();                                       // a tap rebuilds; the new clock starts at 0
    assert(w.ctxs.length === 2 && armed(w) === 0, 'exactly one new context for the close: ' + w.ctxs.length);
    return '2 contexts';
  });
  await section('never_on_a_moving_clock', async () => {
    let seed = 7; const rnd = () => { seed = (seed * 16807) % 2147483647; return seed / 2147483647; };
    const w = world('open'); await w.tap();
    for (let k = 0; k < 300; k++) {
      const rate = 0.26 + rnd() * 0.74;                                // any clock that moves at 26 % of wall time or more
      w.hidden = true; w.wake.sleep(); w.pass(rnd() * 5000);
      w.hidden = false; (k % 3 === 0 ? w.wake.wake() : w.dispatch(k % 3 === 1 ? 'focus' : 'pageshow', { persisted: true })); await flush();
      for (let j = 0; j < 4; j++) { const ms = rnd() * 4000; w.t += ms; w.ctx().tick(rate * ms / 1000); await w.tap(['keydown', 'pointerup', 'click'][j % 3]); }
    }
    assert(w.ctxs.length === 1, 'no renewal on a moving clock: ' + w.ctxs.length + ' contexts');
    w.pass(20000); w.dispatch('focus'); await flush(); w.t += 30000; await w.tap();
    assert(w.ctxs.length === 1, 'a gesture 30 s after the mark re-marks, never judges');
    return '300 returns, 1 context';
  });
  // renewOnReturn (iOS WebKit): the first gesture after a return builds a new context, with no wait and no clock test
  await section('renew_never_without_a_return', async () => {
    const w = world('strict', true);
    w.wake.wake(); await flush();                                   // a return before any context exists is not a return
    assert(w.ctxs.length === 0 && armed(w) === 1, 'no context at boot, handlers on');
    w.dispatch('pointerdown'); await flush();
    assert(w.ctxs.length === 1, 'the first gesture at boot builds the one context (no renewal)');
    await w.tap('touchend');
    assert(w.audio.running() && armed(w) === 0 && w.ctxs.length === 1, 'the touchend runs it, handlers off');
    await w.tap('click'); await w.tap('keydown'); w.pass(5000); await w.tap('click');
    assert(w.ctxs.length === 1, 'no return, no renewal: ' + w.ctxs.length);
    return '1 context';
  });
  await section('renew_on_return', async () => {
    const w = world('strict', true); w.dispatch('pointerdown'); await w.tap('touchend'); w.pass(500);
    const first = w.ctx();
    assert(w.audio.running() && w.ctxs.length === 1, 'running before the sleep');
    w.hidden = true; w.wake.sleep(); await flush();
    w.hidden = false; w.wake.wake(); w.dispatch('focus'); w.wake.wake(); await flush();   // visible, focus: one return
    assert(armed(w) === 1 && w.ctxs.length === 1, 'back: handlers on, no context built without a gesture');
    w.dispatch('pointerdown'); await flush();                      // a touch pointerdown: no activation (risk 22)
    assert(w.ctxs.length === 2 && w.ctx() !== first && first.state === 'closed', 'the first gesture builds one new context and drops the old');
    assert(w.ctx().state === 'suspended' && armed(w) === 1 && !w.note.hidden, 'the new context waits for an activation: handlers stay on, note up');
    await w.tap('touchend');
    assert(w.ctx().state === 'running' && w.audio.running() && w.note.hidden && armed(w) === 0, 'the touchend resumes the new context');
    assert(w.ctxs.length === 2, '2 contexts after the sequence: ' + w.ctxs.length);
    await w.tap('click'); await w.tap('pointerdown'); await w.tap('keydown');
    assert(w.ctxs.length === 2, 'later gestures renew nothing');
    // a second return renews once more, and a later gesture in the same return does not
    w.hidden = true; w.wake.sleep(); w.hidden = false; w.wake.wake(); await flush();
    w.dispatch('pointerdown'); await w.tap('touchend'); await w.tap('click');
    assert(w.ctxs.length === 3 && w.ctx().state === 'running', 'the next return renews once: ' + w.ctxs.length);
    return 'pointerdown then touchend: 2 contexts, running';
  });
  await section('renew_every_return_kind', async () => {
    const w = world('strict', true); w.dispatch('pointerdown'); await w.tap('touchend'); w.pass(500);
    w.dispatch('pageshow', { persisted: true }); await flush(); await w.tap('pointerup');
    assert(w.ctxs.length === 2, 'a bfcache pageshow is a return: ' + w.ctxs.length);
    w.ctx().set('interrupted'); w.ctx().set('suspended'); await flush();
    await w.tap('touchend');
    assert(w.ctxs.length === 3 && w.audio.running(), 'the end of an interruption is a return: ' + w.ctxs.length);
    w.ctx().set('suspended'); await w.tap('click');
    assert(w.ctxs.length === 3 && w.audio.running(), 'a plain suspend with no return resumes the same context');
    w.ctx().close(); await flush(); w.dispatch('focus'); await w.tap('touchend');
    assert(w.ctxs.length === 4 && w.audio.running(), 'a closed context on return still builds exactly one: ' + w.ctxs.length);
    return '4 contexts';
  });
  await section('renew_while_interrupted_at_return', async () => {
    for (const seq of [['pointerdown', 'pointerup', 'touchend'], ['keydown', 'keydown', 'keydown']]) {
      const w = world('strict', true); w.dispatch('pointerdown'); await w.tap('touchend'); w.pass(500);
      w.hidden = true; w.wake.sleep(); await flush();
      w.ctx().set('interrupted');
      w.hidden = false; w.wake.wake(); await flush();
      for (const t of seq) { await w.tap(t); w.pass(3000); }
      assert(w.ctxs.length === 2 && w.audio.running(), seq[0] + ': one renewal while the old context is interrupted: ' + w.ctxs.length);
    }
    return 'touch and keys: 2 contexts';
  });
  await section('sound_button_after_return_ios', async () => {
    const w = world('open', true); await w.tap(); w.pass(500);
    w.hidden = true; w.wake.sleep(); w.hidden = false; w.wake.wake(); await flush();
    assert(w.audio.running() && w.note.hidden, 'as reported: running after the return, no note');
    await w.soundClick();
    assert(w.ctxs.length === 2 && w.audio.running() && !w.muted, 'the first Sound tap after a return renews and does not mute');
    await w.soundClick();
    assert(w.muted, 'the next Sound tap mutes');
    return 'renew, then mute';
  });
  await section('renew_off_keeps_the_clock_rule', async () => {
    const w = world('strict', false); await w.tap(); w.pass(500);
    w.hidden = true; w.wake.sleep(); w.hidden = false; w.wake.wake(); await flush(); await w.tap('pointerup');
    w.pass(1200); await w.tap('keydown');
    assert(w.ctxs.length === 1, 'off: a return with a moving clock builds nothing: ' + w.ctxs.length);
    return '1 context';
  });
  await section('sound_button', async () => {
    const w = world('open'); await w.tap(); w.ctx().set('suspended');
    assert(!w.note.hidden, 'note up');
    await w.soundClick();
    assert(!w.muted && w.audio.running() && w.note.hidden, 'note up: the Sound click enables sound and does not mute');
    await w.soundClick();
    assert(w.muted && w.note.hidden, 'running: the Sound click mutes');
    w.ctx().set('suspended');
    assert(w.note.hidden && armed(w) === 1, 'muted: no note, still armed');
    await w.soundClick();
    assert(!w.muted && w.audio.running() && w.note.hidden, 'muted and suspended: the click unmutes and resumes, note refreshed');
    return 'enable, mute, unmute';
  });
  await section('pageshow_focus', async () => {
    const w = world('strict'); await w.tap(); w.pass(300);
    w.dispatch('pageshow', { persisted: false }); assert(armed(w) === 0, 'a first load pageshow does nothing');
    w.hidden = true; w.dispatch('focus'); assert(armed(w) === 0, 'focus while hidden does nothing'); w.hidden = false;
    w.ctx().set('suspended'); w.dispatch('pageshow', { persisted: true }); await flush();
    assert(armed(w) === 1 && w.log.filter((l) => l === 'resume#0').length >= 1, 'a bfcache pageshow resumes once and arms');
    for (let k = 0; k < 5; k++) { w.wake.wake(); w.ctx().set('interrupted'); w.ctx().set('suspended'); }
    assert(armed(w) === 1 && w.count('pointerdown') === 2, 'arming is idempotent');
    return 'ok';
  });
  await section('static', () => {
    const t = blockText();
    assert(!/[^\x09\x0a\x0d\x20-\x7e]/.test(t), 'the block is ASCII');
    for (const g of [BEGIN, END]) assert(APP.split('\n').includes('  ' + g), 'marker line: ' + g);
    assert(!/setTimeout|setInterval|performance|document\.|window\./.test(t.replace(/\/\/.*$/gm, '')), 'the block uses only env: no timers, no globals');
    return '';
  });
  console.log(failures ? 'audio_wake_test: FAIL' : 'audio_wake_test: PASS');
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.log('FAIL audio_wake_test: ' + ((e && e.stack) || e)); console.log('audio_wake_test: FAIL'); process.exit(1); });
