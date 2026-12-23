// music_model.cjs: the lifecycle model of the console's music natives (plan_MUSIC_KIT 2.6). Test-only; the page
// never loads it. It wraps the JS twin (EP.Music.createPlayer, unchanged since wave 0) and models what the six
// natives do to the core sequencer, so music_kit_test can compare the core's record streams with it.
//
//   const model = require('./music_model.cjs').createModel(EP.Music);
//   model.music(text) -> 1 | 0      model.stop()      model.pause(on)      model.volume(v)
//   model.duck(ms)                  model.pos()       model.tick(frame) -> [[wave, f0, f1, ms, vol], ...]
//
// `tick(frame)` is the sequencer run that follows @on_tick; call the natives of a tick first, then `tick`. The
// ghost rule of a hot swap is `stop()` (it keeps the volume and clears a running duck, as music_stop does).
'use strict';

function createModel(kit) {
  // P: the twin's player; it keeps the step, the tick, the arpeggio, the duck counter and the volume
  const m = { P: null, T: null, on: false, paused: false, mv: 15, last: -1 };
  const clamp = (v, a, b) => (v < a ? a : (v > b ? b : v));

  m.music = function (text) {
    const r = kit.parseText(text);
    if (r.error) return 0;                         // nothing changes: whatever played plays on
    const tune = r.tune;
    if (!m.on) {
      m.P = kit.createVaryPlayer ? kit.createVaryPlayer() : kit.createPlayer();   // fresh player: step 0, no duck
      m.P.volume(m.mv);
      m.last = -1;
      m.paused = false;
    } else if (!m.T || m.T.name !== tune.name) {
      // another name: step 0, no arpeggio, the duck keeps counting (the twin does this itself when it is called with
      // another id; a fresh player does it at once, which also covers A, then B, then A again within one tick)
      const duck = m.P.state.q;
      m.P = kit.createVaryPlayer ? kit.createVaryPlayer() : kit.createPlayer();
      m.P.volume(m.mv);
      m.P.quiet(duck);
      m.last = -1;
      m.paused = false;
    }
    m.T = tune;
    m.on = true;
    return 1;
  };
  m.stop = function () { m.on = false; m.paused = false; m.P = null; m.T = null; m.last = -1; };
  m.pause = function (on) { m.paused = (on !== 0) && m.on; };
  m.volume = function (v) { m.mv = clamp(Math.trunc(v), 0, 15); if (m.P) m.P.volume(m.mv); };
  m.duck = function (ms) {
    if (!m.on || m.paused) return;                 // a stopped or paused tune sounds no voice: nothing is stored
    m.P.quiet(Math.trunc(clamp(Math.trunc(ms), 0, 10000) * 3 / 50) + 1);
  };
  m.pos = function () { return m.on ? m.last : -1; };
  m.lane = function (lane, vol) { if (m.P && m.P.laneVol) m.P.laneVol(lane, vol); };
  m.filter = function (lane, cut, res) { if (m.P && m.P.filter) m.P.filter(lane, cut, res); };
  m.filters = function () { return m.P && m.P.filters ? m.P.filters(m.on) : new Array(24).fill(0); };
  m.tempo = function (tps) { if (m.P && m.P.tempo) m.P.tempo(tps); };
  m.transpose = function (semi, mode) { if (m.P && m.P.transpose) m.P.transpose(semi, mode); };
  m.vary = function (lane, ev, fb, ms) { if (m.P && m.P.setVary) m.P.setVary(lane, ev, fb, ms, m.T ? m.T.name : ''); };
  m.section = function (name, q) { return (m.on && m.P && m.P.section) ? (m.P.section(m.T, name, q !== 0) ? 1 : 0) : 0; };
  m.queue = function (text) {
    if (!m.on) return m.music(text);
    const r = kit.parseText(text);
    if (r.error) return 0;
    if (m.P && m.P.queue) m.P.queue(r.tune);
    return 1;
  };
  m.cue = function (text, q) {
    const r = kit.parseText(text);
    if (r.error) return 0;
    const had = m.on;
    if (!m.on) {
      m.P = kit.createVaryPlayer ? kit.createVaryPlayer() : kit.createPlayer();
      m.P.volume(m.mv);
      m.T = r.tune;
      m.on = true;
    }
    m.paused = false;
    if (m.P && m.P.cue) m.P.cue(r.tune, had, q !== 0);
    return 1;
  };
  m.tick = function (frame) {
    if (!m.on || m.paused) return [];
    const wasCue = !!(m.P && m.P.dyn && m.P.dyn.cueActive);
    const ev = m.P.call(frame, m.T);
    if (m.P.dyn && m.P.dyn.swappedTune) {
      m.T = m.P.dyn.swappedTune;
      m.P.dyn.swappedTune = null;
    }
    if (wasCue && m.P.dyn && !m.P.dyn.cueActive && !m.P.dyn.cueHadMain) {
      m.stop();
      return [];
    }
    // a step was played on this call exactly when the twin's tick counter reads 1 (it is (k + 1) % tps after a call)
    if (m.P.state.k === 1 && !(m.P.dyn && m.P.dyn.cueActive)) {
      const sv = (m.P.dyn && m.P.dyn.curSec > 0 && m.T.sections && m.T.sections[m.P.dyn.curSec - 1]) ? m.T.sections[m.P.dyn.curSec - 1] : m.T;
      const n = sv.chords.length * 16, s = m.P.state.s;
      m.last = s === 0 ? n - 1 : s - 1;
    }
    return ev.map((e) => e.slice(0, 5));
  };
  m.state = function () { return { on: m.on, paused: m.paused, mv: m.mv, duck: m.P ? m.P.state.q : 0, last: m.last }; };
  return m;
}

module.exports = { createModel };
