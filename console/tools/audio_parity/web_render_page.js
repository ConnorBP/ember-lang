/* web_render_page.js: the page half of web_render.cjs (docs/planning/plan_NATIVE_AUDIO_PARITY.md).
 *
 * web/console/audio.js is loaded unmodified. Its EP.Audio.create() builds its graph on `new window.AudioContext()`;
 * here that constructor returns a facade over an OfflineAudioContext, so the same playOne() graph renders offline:
 *   - state reads 'running' (audio.js play() returns early otherwise; an offline context reads 'suspended' while a
 *     suspend(t) callback runs), resume/suspend/close/addEventListener are no-ops,
 *   - currentTime and sampleRate are the offline context's, every create*() forwards to it,
 *   - destination is input 0 of a 2-input ChannelMerger: channel 0 = the compressor output (what is heard),
 *     channel 1 = a tap on audio.js's master GainNode (the first createGain(); pre-compressor), sample-aligned,
 *   - oscillator and buffer sources are wrapped only to log start(t) and to count steals (stop() with no argument
 *     before the scheduled stop time),
 *   - optional bypass: createDynamicsCompressor() returns a unity GainNode (measures the compressor's share).
 * Math.random is replaced by mulberry32(seed) before each render, so audio.js getNoise() fills its 1 s noise buffer
 * with a known sequence (the native port uses the same generator, so noise voices compare sample by sample).
 * The stream is played tick by tick: offline.suspend(T(tick)) -> audio.play(records, frame, musicFrom) -> resume(),
 * exactly the call app.js drainAudio() makes after each ec_tick (tick 0, the load window, passes no frame).
 * T(tick) = pad + (tick - fromTick) / 60; the offline context quantises suspends to 128 frames, as a live context's
 * currentTime is quantised too.
 * Results are POSTed to the driver: /result?name=<n>.wav (IEEE float, 2 channels) and /result?name=<n>.json. */
(function () {
  'use strict';
  const logEl = document.getElementById('log');
  function say(s) { logEl.textContent += '\n' + s; }

  function mulberry32(seed) {
    let a = seed | 0;
    return function () {
      a = (a + 0x6D2B79F5) | 0;
      let t = Math.imul(a ^ (a >>> 15), 1 | a);
      t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
      return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
    };
  }

  async function post(path, body, type) {
    const r = await fetch(path, { method: 'POST', body, headers: { 'content-type': type || 'application/octet-stream' } });
    if (!r.ok) throw new Error('POST ' + path + ' ' + r.status);
  }

  function wavFloat(channels, sr) {
    const nch = channels.length, n = channels[0].length;
    const buf = new ArrayBuffer(44 + n * nch * 4);
    const dv = new DataView(buf);
    const str = (o, s) => { for (let i = 0; i < s.length; i++) dv.setUint8(o + i, s.charCodeAt(i)); };
    str(0, 'RIFF'); dv.setUint32(4, 36 + n * nch * 4, true); str(8, 'WAVE');
    str(12, 'fmt '); dv.setUint32(16, 16, true); dv.setUint16(20, 3, true); dv.setUint16(22, nch, true);
    dv.setUint32(24, sr, true); dv.setUint32(28, sr * nch * 4, true); dv.setUint16(32, nch * 4, true); dv.setUint16(34, 32, true);
    str(36, 'data'); dv.setUint32(40, n * nch * 4, true);
    const f = new Float32Array(buf, 44);
    for (let i = 0; i < n; i++) for (let c = 0; c < nch; c++) f[i * nch + c] = channels[c][i];
    return buf;
  }

  function makeFacade(off, r, log) {
    const merger = off.createChannelMerger(2);
    merger.connect(off.destination);
    let gains = 0;
    function hook(n, kind) {
      const start = n.start.bind(n), stop = n.stop.bind(n);
      let stopAt = Infinity, startAt = 0;
      n.start = function (t) { startAt = t; log.starts.push([kind, Math.round(t * 1e7) / 1e7]); return start(t); };
      n.stop = function (t) {
        if (t === undefined) {
          // a steal is a stop() from inside play() (killVoice of the voice limit) while the note is still listed;
          // onended's killVoice also calls stop(), but the main thread's currentTime can lag the offline render
          // there, so only calls made during play() count. [time, kind, start, stop, audible: the note (stop time
          // minus its 20 ms tail) still sounding at the victim's cut]
          if (log.inPlay && off.currentTime < stopAt - 1e-9) {
            log.steals.push([Math.round(off.currentTime * 1e6) / 1e6, kind, Math.round(startAt * 1e6) / 1e6,
              Math.round(stopAt * 1e6) / 1e6, stopAt - 0.02 > off.currentTime ? 1 : 0]);
          }
          return stop();
        }
        stopAt = t;
        return stop(t);
      };
      return n;
    }
    return {
      get currentTime() { return off.currentTime; },
      get sampleRate() { return off.sampleRate; },
      get state() { return 'running'; },
      get audioWorklet() { return off.audioWorklet; },
      destination: merger,
      addEventListener() {}, removeEventListener() {},
      resume() { return Promise.resolve(); }, suspend() { return Promise.resolve(); }, close() { return Promise.resolve(); },
      createGain() {
        const g = off.createGain();
        if (gains++ === 0) g.connect(merger, 0, 1);         // audio.js's master: tap it pre-compressor
        return g;
      },
      createDynamicsCompressor() {
        if (r.bypassComp) return off.createGain();
        const c = off.createDynamicsCompressor();
        log.comp = c;
        return c;
      },
      createBiquadFilter() { return off.createBiquadFilter(); },
      createBuffer(a, b, c) { return off.createBuffer(a, b, c); },
      createPeriodicWave(re, im, o) { return off.createPeriodicWave(re, im, o); },
      createOscillator() { return hook(off.createOscillator(), 'osc'); },
      createBufferSource() { return hook(off.createBufferSource(), 'noise'); },
    };
  }

  async function renderStream(r) {
    const stream = await (await fetch(r.stream)).json();
    const sr = r.rate, pad = r.pad != null ? r.pad : 0.1;
    const from = r.fromTick != null ? r.fromTick : 0, to = r.toTick != null ? r.toTick : stream.ticks + 1;
    const rows = stream.events.filter((row) => row[0] >= from && row[0] < to);
    const len = Math.ceil((pad + (to - from) / 60 + (r.tail != null ? r.tail : 2.0)) * sr);
    const off = new OfflineAudioContext(2, len, sr);
    const log = { starts: [], steals: [], reduction: [], comp: null, plays: [], inPlay: false };
    const F = makeFacade(off, r, log);
    Math.random = mulberry32(r.seed != null ? r.seed : 0x45424d52);
    window.AudioContext = function () { return F; };
    if (!window.RealAudioWorkletNode) window.RealAudioWorkletNode = window.AudioWorkletNode;
    window.AudioWorkletNode = function (c, name, o) { return new window.RealAudioWorkletNode(off, name, o); };   // the lane filters' nodes belong to the offline context
    window.webkitAudioContext = undefined;
    const audio = EP.Audio.create({ evenTicks: !!r.evenTicks, musicFirst: !!r.musicFirst, filterQuality: r.fq !== undefined ? r.fq : 1,
      onLog: function (l) { say(l); } });
    audio.setVolume(r.volume != null ? r.volume : 0.7);
    if (!audio.unlock(false)) throw new Error('audio.js unlock failed');
    if ((stream.filters || stream.mixes) && !r.dry) await audio.prepareFilters();   // the lane nodes exist before the first note (a live page makes them as the tune loads)
    const mixTicks = Object.keys(stream.mixes || {}).map(Number).sort((a, b) => a - b);
    let mixI = 0, mix = null;
    let i = 0;
    const next = () => {
      if (i >= rows.length) return;
      const row = rows[i];
      let T = pad + (row[0] - from) / 60;
      if (r.clockStep) T = Math.ceil(T / r.clockStep - 1e-9) * r.clockStep;   // a live page's currentTime moves by the browser's audio buffer
      off.suspend(T).then(() => {
        const recs = new Int32Array(row.slice(3));
        log.plays.push([row[0], Math.round(off.currentTime * 1e7) / 1e7, log.starts.length]);
        log.inPlay = true;
        const flt = stream.filters && stream.filters[row[0]] && !r.dry ? new Int32Array(stream.filters[row[0]]) : undefined;
        while (mixI < mixTicks.length && mixTicks[mixI] <= row[0]) mix = new Int32Array(stream.mixes[mixTicks[mixI++]]);
        const mixOn = mix && !r.dry && ((mix[0] >= 0 && mix[2] > 0) || mix[8] > 0 || mix[11] > 0);   // app.js drainAudio() hands it over only then
        if (row[0] === 0) audio.play(recs);
        else if (mixOn) audio.play(recs, row[1], row[2], flt, mix);
        else if (flt) audio.play(recs, row[1], row[2], flt);
        else audio.play(recs, row[1], row[2]);
        log.inPlay = false;
        if (log.comp) log.reduction.push([row[0], Math.round(log.comp.reduction * 1000) / 1000]);
        i++;
        next();
        off.resume();
      }, (e) => { say('suspend failed at tick ' + row[0] + ': ' + e); });
    };
    next();
    const t0 = performance.now();
    const buf = await off.startRendering();
    const ms = performance.now() - t0;
    const out = buf.getChannelData(0), tap = buf.getChannelData(1);
    await post('/result?name=' + encodeURIComponent(r.name + '.wav'), wavFloat([out, tap], sr));
    const meta = { name: r.name, rate: sr, pad, fromTick: from, toTick: to, evenTicks: !!r.evenTicks, musicFirst: !!r.musicFirst,
      bypassComp: !!r.bypassComp, volume: r.volume != null ? r.volume : 0.7, seed: r.seed != null ? r.seed : 0x45424d52,
      frames: len, renderMs: Math.round(ms), starts: log.starts, steals: log.steals, plays: log.plays, reduction: log.reduction,
      userAgent: navigator.userAgent };
    await post('/result?name=' + encodeURIComponent(r.name + '.json'), JSON.stringify(meta), 'application/json');
    say(r.name + ': ' + len + ' frames in ' + Math.round(ms) + ' ms, ' + log.starts.length + ' starts, ' + log.steals.length + ' steals');
  }

  // Compressor calibration: a deterministic input (Float32 buffer computed here) through a default
  // DynamicsCompressorNode. Channel 0 = compressor output, channel 1 = the input itself (sample-aligned).
  // Segments: a 1 kHz sine staircase -60..0 dBFS in 2 dB steps (0.4 s each), then bursts for attack/release.
  function compInput(sr) {
    const segs = [];
    for (let db = -60; db <= 0; db += 2) segs.push({ len: 0.4, amp: Math.pow(10, db / 20), f: 1000 });
    segs.push({ len: 1.0, amp: 0, f: 0 });
    for (const db of [-6, -12, -20, -30]) {
      segs.push({ len: 0.5, amp: Math.pow(10, db / 20), f: 1000 });
      segs.push({ len: 1.0, amp: 0, f: 0 });
    }
    segs.push({ len: 0.5, amp: Math.pow(10, -12 / 20), f: 70 });   // a low sine: detector ripple
    segs.push({ len: 1.0, amp: 0, f: 0 });
    let n = 0;
    for (const s of segs) n += Math.round(s.len * sr);
    const x = new Float32Array(n);
    let o = 0;
    const marks = [];
    for (const s of segs) {
      const m = Math.round(s.len * sr);
      marks.push({ at: o, len: m, amp: s.amp, f: s.f });
      for (let i = 0; i < m; i++) x[o + i] = s.amp * Math.sin(2 * Math.PI * s.f * i / sr);
      o += m;
    }
    return { x, marks };
  }

  async function renderComp(r) {
    const sr = r.rate;
    const { x, marks } = compInput(sr);
    const off = new OfflineAudioContext(2, x.length, sr);
    const b = off.createBuffer(1, x.length, sr);
    b.getChannelData(0).set(x);
    const src = off.createBufferSource();
    src.buffer = b;
    const comp = off.createDynamicsCompressor();
    const merger = off.createChannelMerger(2);
    src.connect(comp); comp.connect(merger, 0, 0); src.connect(merger, 0, 1);
    merger.connect(off.destination);
    src.start(0);
    const buf = await off.startRendering();
    await post('/result?name=' + encodeURIComponent(r.name + '.wav'), wavFloat([buf.getChannelData(0), buf.getChannelData(1)], sr));
    await post('/result?name=' + encodeURIComponent(r.name + '.json'), JSON.stringify({ name: r.name, rate: sr, marks,
      defaults: { threshold: comp.threshold.value, knee: comp.knee.value, ratio: comp.ratio.value, attack: comp.attack.value,
        release: comp.release.value } }), 'application/json');
    say(r.name + ': compressor calibration, ' + x.length + ' frames');
  }

  (async function main() {
    try {
      const qs = new URLSearchParams(location.search);
      const job = await (await fetch(qs.get('job'))).json();
      for (const r of job.renders) {
        try {
          if (r.type === 'comp') await renderComp(r);
          else await renderStream(r);
        } catch (e) {
          await post('/log', 'render ' + r.name + ' failed: ' + (e && e.stack || e), 'text/plain');
        }
      }
      await post('/done', 'ok', 'text/plain');
    } catch (e) {
      try { await post('/log', 'page failed: ' + (e && e.stack || e), 'text/plain'); await post('/done', 'error', 'text/plain'); } catch (e2) { /* ignore */ }
    }
  })();
})();
