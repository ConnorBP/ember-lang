/* EP.Audio: WebAudio synth fed by the console's audio event queue (spec 2.8, 4.B.12).
 * The AudioContext is created or resumed only inside unlock(), which app.js calls from user-activation
 * event handlers. Every WebAudio call is wrapped in try/catch. */
(function () {
  'use strict';
  const EP = (window.EP = window.EP || {});

  function create(opts) {
    const onState = (opts && opts.onState) || function () {};
    const evenTicks = !!(opts && opts.evenTicks);       // option A (plan_MUSIC_KIT 2.7): ticks of one frame start on the 60 Hz grid
    const musicFirst = !!(opts && opts.musicFirst);     // option B: music gives up voices first
    let anchorT = 0, anchorF = 0, lastF = 0, anchored = false;     // option A: the context time at which frame anchorF starts
    let ctx = null, master = null, comp = null;
    let muted = false, volume = 0.7;
    let pulseWave = null, noiseBuf = null;
    const voices = [];            // oldest first
    const padVoices = [];         // dedicated 3-slot triad pad pool (never steals from MAX_VOICES / SFX)
    let tie = null;               // the held lead voice a SLIDE record continues (plan_MUSIC_SLIDE 6)
    const MAX_VOICES = 8;
    const softVoices = [];        // the soft tones' own pool (voice(wave + 8, vol)): one more than four is not begun, and none takes a note's voice
    const MAX_SOFT_VOICES = 4;
    const SOFT_FLAG = 1 << 8;     // console kAudioSoft
    const MAX_PAD_VOICES = 6;     // two triads: the one that sounds and the one in its 180 ms release
    let padSeq = 0;               // counts pad notes: which note of its triad one is (for the detune)
    const PAD_FLAG = 1 << 11;     // console kAudioPad
    const MIX_LANE_SHIFT = 5;     // console kAudioMixLaneShift (bits 5-7: 1..4 lead/bass/arp/pad, 5 kick, 6 snare/hat)
    const MIX_LANE_MASK = 7 << MIX_LANE_SHIFT;
    // The music's lane filters (docs/planning/plan_FILTER_LAB.md 6.1, plan_WASM_BACKEND.md 4.3): the Ember filter scripts compiled to
    // WebAssembly run in an AudioWorklet, one node per lane (lead, bass, arpeggio). A record whose field 0 carries lane bits (22-23)
    // and whose lane has a filter this tick plays into that lane's node; everything else, and every tune without a filter, takes
    // the unchanged path. Where there is no AudioWorklet, or the modules do not load, the lane plays dry and one line is logged.
    const onLog = (opts && opts.onLog) || function () {};
    const loadScript = (opts && opts.loadScript) || null;
    const filterQuality = opts && opts.filterQuality !== undefined ? (opts.filterQuality ? 1 : 0) : 1;
    let lanes = [null, null, null];     // { inp: GainNode, node: AudioWorkletNode, send: GainNode|null, trig: counter }
    let musicBus = null, revSend = null, revNode = null, revReturn = null, glueNode = null;
    let mixReady = false, mixWasActive = false;
    let lastKickTrig = 0;
    let fstate = 'idle';                // idle | loading | ready | off
    let fpromise = null;                // settles when the lane nodes are ready or the filters are off
    let outNode = null;                 // where the voice being made connects (master unless it is a filtered lane's)

    function state() { return ctx ? ctx.state : 'none'; }
    function running() { return !!ctx && ctx.state === 'running'; }

    function applyGain() {
      if (!master) return;
      try { master.gain.value = muted ? 0 : volume * 0.6; } catch (e) { /* ignore */ }
    }

    function ensure() {
      if (ctx && ctx.state !== 'closed') return true;
      drop();                                                   // a closed context is never reused
      try {
        const AC = window.AudioContext || window.webkitAudioContext;
        if (!AC) return false;
        const c = ctx = new AC();
        master = ctx.createGain();
        comp = ctx.createDynamicsCompressor();
        master.connect(comp);
        comp.connect(ctx.destination);
        outNode = master;
        applyGain();
        c.addEventListener('statechange', function () { if (c === ctx) onState(c.state); });   // a dropped context is not heard
        return true;
      } catch (e) { drop(); return false; }
    }
    function dropLanes() {
      for (let i = 0; i < 3; i++) {
        const l = lanes[i];
        if (!l) continue;
        try { l.inp.disconnect(); l.node.disconnect(); if (l.send) l.send.disconnect(); } catch (e) { /* ignore */ }
      }
      try { if (musicBus) musicBus.disconnect(); if (revSend) revSend.disconnect(); if (revNode) revNode.disconnect(); if (revReturn) revReturn.disconnect(); if (glueNode) glueNode.disconnect(); } catch (e) { /* ignore */ }
      lanes = [null, null, null];
      musicBus = revSend = revNode = revReturn = glueNode = null;
      mixReady = false;
      mixWasActive = false;
      lastKickTrig = 0;
      if (fstate !== 'off') fstate = 'idle';
      fpromise = null;
    }
    // a filter module of filter_modules.js ({ bytes, words }: little-endian 32-bit words) as the bytes WebAssembly wants
    function moduleBytes(m) {
      const v = new DataView(new ArrayBuffer(m.words.length * 4));
      for (let i = 0; i < m.words.length; i++) v.setUint32(i * 4, m.words[i], true);
      return v.buffer.slice(0, m.bytes);
    }
    // Load the modules and make the three nodes; the first notes of a tune play dry until they are ready.
    function ensureFilters() {
      if (fstate !== 'idle' || !ctx) return fpromise || Promise.resolve();
      const c = ctx;
      fstate = 'loading';
      if (!c.audioWorklet || typeof AudioWorkletNode === 'undefined') {
        fstate = 'off';
        onLog('music filters: this page has no AudioWorklet (it needs https or localhost), so the filtered lanes play dry');
        return (fpromise = Promise.resolve());
      }
      // the filters are WebAssembly in the worklet; with WebAssembly switched off (the wasm2js fallback's players) its node would die
      if (typeof WebAssembly !== 'object') {
        fstate = 'off';
        onLog('music filters: this browser has no WebAssembly, so the filtered lanes play dry');
        return (fpromise = Promise.resolve());
      }
      const have = (EP.FilterModules ? Promise.resolve() : (loadScript ? loadScript('filter_modules.js') : Promise.reject(new Error('no script loader'))));
      fpromise = have.then(function () {
        const FM = EP.FilterModules;
        if (!FM || c !== ctx) throw new Error('the filter modules are not available');
        const url = URL.createObjectURL(new Blob([FM.worklet], { type: 'text/javascript' }));
        const done = function () { try { URL.revokeObjectURL(url); } catch (e) { /* ignore */ } };
        return c.audioWorklet.addModule(url).then(done, function (e) { done(); throw e; });
      }).then(function () {
        if (c !== ctx) return;
        const FM = EP.FilterModules;
        const laneWasm = FM.wasm.slice(0, 4).map(moduleBytes);
        const laneDefs = FM.defaults.slice ? FM.defaults.slice(0, 4) : FM.defaults;
        // Build shared music-bus reverb & glue nodes only when both modules exist (indices 4 & 5).
        let dest = master;
        if (FM.wasm.length >= 6) {
          try {
            musicBus = c.createGain();
            revSend = c.createGain();
            revReturn = c.createGain();
            revReturn.gain.value = 0;
            revNode = new AudioWorkletNode(c, 'ember-reverb', {
              numberOfInputs: 1, numberOfOutputs: 1, outputChannelCount: [1],
              processorOptions: { rate: c.sampleRate, quality: filterQuality, module: moduleBytes(FM.wasm[4]), defaults: FM.defaults[4] }
            });
            glueNode = new AudioWorkletNode(c, 'ember-glue', {
              numberOfInputs: 1, numberOfOutputs: 1, outputChannelCount: [1],
              processorOptions: { rate: c.sampleRate, quality: filterQuality, module: moduleBytes(FM.wasm[5]), defaults: FM.defaults[5] }
            });
            const onMixTrap = function (ev) { if (ev.data && ev.data.trap) onLog('music mix: an effect stopped (' + ev.data.trap + '); bypassing it'); };
            revNode.port.onmessage = onMixTrap;
            glueNode.port.onmessage = onMixTrap;
            revSend.connect(revNode);
            revNode.connect(revReturn);
            revReturn.connect(musicBus);
            musicBus.connect(glueNode);
            glueNode.connect(master);
            dest = musicBus;
            mixReady = true;
            // M11: a processor that dies is silent for good, and the glue sits in series on the music: take the dead one out of the path
            revNode.onprocessorerror = function () {
              if (c !== ctx || !mixReady) return;
              try { revSend.disconnect(); } catch (e2) { /* ignore */ }
              try { revNode.disconnect(); } catch (e2) { /* ignore */ }
              onLog('music mix: the reverb processor stopped, so the music plays without reverb');
            };
            glueNode.onprocessorerror = function () {
              if (c !== ctx || !mixReady) return;
              try { musicBus.disconnect(glueNode); } catch (e2) { /* ignore */ }
              try { glueNode.disconnect(); } catch (e2) { /* ignore */ }
              try { musicBus.connect(master); } catch (e2) { /* ignore */ }
              onLog('music mix: the glue processor stopped, so the music plays without glue and ducking');
            };
          } catch (e) {
            // a node made before the throw must not stay connected to the graph
            [musicBus, revSend, revReturn, revNode, glueNode].forEach(function (nd) { if (nd) { try { nd.disconnect(); } catch (e2) { /* ignore */ } } });
            musicBus = revSend = revNode = revReturn = glueNode = null;
            mixReady = false;
            dest = master;
          }
        }
        for (let i = 0; i < 3; i++) {
          const inp = c.createGain();
          const node = new AudioWorkletNode(c, 'ember-lane', {
            numberOfInputs: 1, numberOfOutputs: 1, outputChannelCount: [1],
            processorOptions: { rate: c.sampleRate, quality: filterQuality, modules: laneWasm, defaults: laneDefs }
          });
          node.port.onmessage = function (ev) { if (ev.data && ev.data.trap) onLog('music filters: a filter stopped (' + ev.data.trap + '); that lane plays dry'); };
          // a processor that dies (a throw in its constructor or process) outputs silence for good: route every lane dry instead
          node.onprocessorerror = function () {
            if (c !== ctx || fstate === 'off') return;
            dropLanes();
            fstate = 'off';
            onLog('music filters: the filter processor stopped, so the filtered lanes play dry');
          };
          inp.connect(node);
          node.connect(dest);
          let send = null;
          if (mixReady && revSend) {
            send = c.createGain();
            send.gain.value = 0;
            node.connect(send);
            send.connect(revSend);
          }
          lanes[i] = { inp: inp, node: node, send: send, trig: 0 };
        }
        fstate = 'ready';
      }).catch(function (e) {
        if (c === ctx) fstate = 'off';
        onLog('music filters: could not start (' + (e && e.message ? e.message : e) + '), so the filtered lanes play dry');
      });
      return fpromise;
    }
    // The settings of the lane's filter line, at the note's start time t (sample accurate); a legato continuation keeps the envelope running.
    function scheduleLane(lane, filters, f1, t, retrigger) {
      const l = lanes[lane];
      if (!l) return;
      const P = l.node.parameters, r = lane * 8;
      const set = function (name, v) { P.get(name).setValueAtTime(v, t); };
      set('type', filters[r]); set('cut', filters[r + 1]); set('res', filters[r + 2]); set('env', filters[r + 3]);
      set('dec', filters[r + 4]); set('drive', filters[r + 5]); set('key', filters[r + 6]); set('note', f1);
      if (retrigger) { l.trig = l.trig >= 8388608 ? 1 : l.trig + 1; set('trig', l.trig); }
    }
    function scheduleMix(mix, t, kick) {
      if (!mixReady || !mix || mix.length < 14) return;
      const revOn = mix[0] >= 0 && mix[2] > 0 && (mix[3] | mix[4] | mix[5] | mix[6] | mix[7]) > 0;
      try {
        revNode.parameters.get('size').setValueAtTime(mix[0] >= 0 ? mix[0] : 0, t);
        revNode.parameters.get('damp').setValueAtTime(mix[1], t);
        revNode.parameters.get('active').setValueAtTime(revOn ? 1 : 0, t);
        revReturn.gain.setValueAtTime(revOn ? (mix[2] / 15) : 0, t);
        for (let l = 0; l < 3; l++) {
          if (lanes[l] && lanes[l].send) lanes[l].send.gain.setValueAtTime(revOn ? (mix[3 + l] / 15) : 0, t);
        }
        glueNode.parameters.get('preset').setValueAtTime(mix[8], t);
        glueNode.parameters.get('mix').setValueAtTime(mix[9], t);
        // A step from one counter above 0 to the next is a kick (also with a muted drum lane). A step up from 0 is a kick only when
        // this window holds a kick record: after a 0 (a stopped tune, a section with no ducking, a glue that became ready in the middle
        // of a tune, an unmute) the counter that comes is the old one coming back, no kick of this moment, unless a kick sounds in this
        // very window. Such a counter the glue learns with no duck depth; the depth follows 3 ms later.
        const kt = mix[13] | 0;
        const learn = !kick && lastKickTrig === 0 && kt !== 0 && mix[11] > 0;
        glueNode.parameters.get('duckAmt').setValueAtTime(learn ? 0 : mix[11], t);
        if (learn) glueNode.parameters.get('duckAmt').setValueAtTime(mix[11], t + 0.003);
        glueNode.parameters.get('duckRel').setValueAtTime(mix[12] >= 20 ? mix[12] : 140, t);
        // the counter follows the console's, 0 included (a new tune starts it again at 0), whether ducking is on or not: a counter that
        // stayed at the old tune's last value would be taken for no hit when the next tune's counter reaches it (the worklet only
        // ducks when the depth is on)
        if (kt !== lastKickTrig) {
          lastKickTrig = kt;
          glueNode.parameters.get('kickTrig').setValueAtTime(kt, t);
        } else if (kick && kt !== 0 && mix[11] > 0) {
          // a kick record and the counter did not move: the next tune started in this very window with a kick, and its counter (back
          // at 0, then this kick) stands where the old tune's stood. The glue sees the 0 for two frames, so the kick is a step for it.
          glueNode.parameters.get('kickTrig').setValueAtTime(0, t);
          glueNode.parameters.get('kickTrig').setValueAtTime(kt, t + 2 / ctx.sampleRate);
        }
      } catch (e) { /* ignore */ }
    }
    function drop() {
      while (voices.length) killVoice(voices[0]);
      while (padVoices.length) killPadVoice(padVoices[0]);
      while (softVoices.length) killSoftVoice(softVoices[0]);
      const c = ctx;
      dropLanes();
      tie = null;
      ctx = master = comp = pulseWave = noiseBuf = null;
      outNode = null;
      anchored = false; lastF = 0;                              // a new context's clock starts near 0
      if (c && c.state !== 'closed') { try { const p = c.close(); if (p && p.catch) p.catch(function () {}); } catch (e) { /* ignore */ } }
    }

    // called only from user-activation handlers; fresh builds a new context
    function unlock(fresh) {
      if (fresh) drop();
      if (!ensure()) return false;
      try {
        const c = ctx, p = c.resume();
        if (p && p.then) p.then(function () { if (c === ctx) onState(c.state); }, function () { /* still locked */ });
      } catch (e) { /* ignore */ }
      onState(ctx.state);
      return true;
    }

    function getPulse() {
      if (pulseWave) return pulseWave;
      const N = 33;
      const real = new Float32Array(N), imag = new Float32Array(N);
      for (let n = 1; n < N; n++) imag[n] = 2 / (n * Math.PI) * Math.sin(n * Math.PI * 0.25);
      pulseWave = ctx.createPeriodicWave(real, imag);
      return pulseWave;
    }
    function getNoise() {
      if (noiseBuf) return noiseBuf;
      const len = ctx.sampleRate | 0;
      noiseBuf = ctx.createBuffer(1, len, ctx.sampleRate);
      const d = noiseBuf.getChannelData(0);
      for (let i = 0; i < len; i++) d[i] = Math.random() * 2 - 1;
      return noiseBuf;
    }

    function killVoice(v) {
      if (v === tie) tie = null;
      try { v.src.stop(); } catch (e) { /* already stopped */ }
      try { v.src.disconnect(); v.gain.disconnect(); if (v.filter) v.filter.disconnect(); if (v.send) v.send.disconnect(); } catch (e) { /* ignore */ }
      const i = voices.indexOf(v);
      if (i >= 0) voices.splice(i, 1);
    }
    function killPadVoice(v) {
      try { v.src.stop(); } catch (e) { /* already stopped */ }
      try { v.src.disconnect(); v.gain.disconnect(); if (v.send) v.send.disconnect(); } catch (e) { /* ignore */ }
      const i = padVoices.indexOf(v);
      if (i >= 0) padVoices.splice(i, 1);
    }
    function playPad(wave, f0, f1, ms, vol, t, sendAmt) {
      const dur = Math.max(0.001, ms / 1000);
      const rel = 0.180;
      const atk = Math.min(0.045, dur);
      const gain = ctx.createGain();
      const src = ctx.createOscillator();
      if (wave === 1) src.setPeriodicWave(getPulse());
      else src.type = wave === 2 ? 'triangle' : wave === 3 ? 'sawtooth' : 'square';
      // Optional gentle detune on Quality 1 only across outer triad voices (-6c / 0 / +6c).
      let df0 = f0, df1 = f1;
      if (filterQuality) {
        const slot = padSeq++ % 3;
        const cents = slot === 0 ? -6 : slot === 2 ? 6 : 0;
        if (cents) { const mul = Math.pow(2, cents / 1200); df0 = Math.min(20000, f0 * mul); df1 = Math.min(20000, f1 * mul); }
      }
      src.frequency.setValueAtTime(df0, t);
      if (df1 !== df0) src.frequency.exponentialRampToValueAtTime(df1, t + dur);
      src.connect(gain);
      const peak = Math.max(0.0002, (vol / 15) * 0.25);
      gain.gain.setValueAtTime(0, t);
      gain.gain.linearRampToValueAtTime(peak, t + atk);
      gain.gain.setValueAtTime(peak, t + dur);
      gain.gain.exponentialRampToValueAtTime(0.0001, t + dur + rel);
      gain.connect(outNode);
      let send = null;
      if (sendAmt > 0 && revSend) {
        send = ctx.createGain();
        send.gain.value = sendAmt;
        gain.connect(send);
        send.connect(revSend);
      }
      const v = { src: src, gain: gain, send: send, start: t, end: t + dur + rel + 0.02 };
      padVoices.push(v);
      src.onended = function () { killPadVoice(v); };
      src.start(t);
      src.stop(t + dur + rel + 0.02);
      while (padVoices.length > MAX_PAD_VOICES) killPadVoice(padVoices[0]);
      return false;
    }

    function killSoftVoice(v) {
      try { v.src.stop(); } catch (e) { /* already stopped */ }
      try { v.src.disconnect(); v.gain.disconnect(); if (v.filter) v.filter.disconnect(); } catch (e) { /* ignore */ }
      const i = softVoices.indexOf(v);
      if (i >= 0) softVoices.splice(i, 1);
    }
    // A soft tone: up in a straight line over the first 40% of its length, down to nothing over the rest (pocket_audio_dsp.hpp init_soft). Never through the music's bus.
    function playSoft(wave, f0, f1, ms, vol, t) {
      let n = 0;
      for (let i = 0; i < softVoices.length; i++) if (softVoices[i].end > t) n++;
      if (n >= MAX_SOFT_VOICES) return false;
      const dur = Math.max(0.001, ms / 1000);
      const gain = ctx.createGain();
      let src, filter = null;
      if (wave === 4) {
        const rate = function (f) { return Math.min(4, Math.max(0.05, f / 440)); };
        src = ctx.createBufferSource();
        src.buffer = getNoise();
        src.loop = true;
        src.playbackRate.setValueAtTime(rate(f0), t);
        if (f1 !== f0) src.playbackRate.exponentialRampToValueAtTime(rate(f1), t + dur);
        filter = ctx.createBiquadFilter();
        filter.type = 'lowpass';
        filter.frequency.value = Math.min(f0 * 6, 12000);
        src.connect(filter); filter.connect(gain);
      } else {
        src = ctx.createOscillator();
        if (wave === 1) src.setPeriodicWave(getPulse());
        else src.type = wave === 2 ? 'triangle' : wave === 3 ? 'sawtooth' : 'square';
        src.frequency.setValueAtTime(f0, t);
        if (f1 !== f0) src.frequency.exponentialRampToValueAtTime(f1, t + dur);
        src.connect(gain);
      }
      gain.gain.setValueAtTime(0, t);
      gain.gain.linearRampToValueAtTime(Math.max(0.0002, (vol / 15) * 0.25), t + 0.4 * dur);
      gain.gain.linearRampToValueAtTime(0, t + dur);
      gain.connect(master);
      const v = { src: src, gain: gain, filter: filter, end: t + dur };
      softVoices.push(v);
      src.onended = function () { killSoftVoice(v); };
      if (wave === 4) src.start(t, Math.random() * 0.99); else src.start(t);       // (two gusts never begin with the same noise)
      src.stop(t + dur + 0.02);
      return false;
    }

    // Field 0 of a record: bits 0-2 the wave, bits 5-7 optional mix lane, bit 8 soft, bit 11 pad, then the lead's slide flags (plan_MUSIC_SLIDE 5.1).
    // Plain records (0..4) take the original path below with no extra node calls.
    function playOne(w, f0, f1, ms, vol, t, isMusic, sendAmt) {
      const wave = w & 7;
      const isPad = (w & PAD_FLAG) !== 0;
      if ((w & SOFT_FLAG) !== 0) return vol > 0 ? playSoft(Math.min(wave, 4), f0, f1, ms, vol, t) : false;
      const wClean = w & ~MIX_LANE_MASK & ~PAD_FLAG;
      if (isPad && wave <= 3) return playPad(wave, f0, f1, ms, vol, t, sendAmt || 0);
      if (wClean > 7 && wave <= 3) return playLead(wClean, wave, f0, f1, ms, vol, t, isMusic, sendAmt || 0);
      const dur = Math.max(0.001, ms / 1000);
      const gain = ctx.createGain();
      let src, filter = null;
      if (wave === 4) {
        src = ctx.createBufferSource();
        src.buffer = getNoise();
        src.loop = true;
        const rate = function (f) { return Math.min(4, Math.max(0.05, f / 440)); };
        src.playbackRate.setValueAtTime(rate(f0), t);
        if (f1 !== f0) src.playbackRate.exponentialRampToValueAtTime(rate(f1), t + dur);
        filter = ctx.createBiquadFilter();
        filter.type = 'lowpass';
        filter.frequency.value = Math.min(f0 * 6, 12000);
        src.connect(filter); filter.connect(gain);
      } else {
        src = ctx.createOscillator();
        if (wave === 1) src.setPeriodicWave(getPulse());
        else src.type = wave === 2 ? 'triangle' : wave === 3 ? 'sawtooth' : 'square';
        src.frequency.setValueAtTime(f0, t);
        if (f1 !== f0) src.frequency.exponentialRampToValueAtTime(f1, t + dur);
        src.connect(gain);
      }
      const peak = Math.max(0.0002, (vol / 15) * 0.25);
      gain.gain.setValueAtTime(0, t);
      gain.gain.linearRampToValueAtTime(peak, t + 0.003);
      gain.gain.setValueAtTime(peak, t + 0.7 * dur);
      gain.gain.exponentialRampToValueAtTime(0.0001, t + dur);
      gain.connect(outNode);
      let send = null;
      if (sendAmt > 0 && revSend) {
        send = ctx.createGain();
        send.gain.value = sendAmt;
        gain.connect(send);
        send.connect(revSend);
      }
      const v = { src: src, gain: gain, filter: filter, send: send, start: t, end: t + dur + 0.02, music: !!isMusic };
      voices.push(v);
      src.onended = function () { killVoice(v); };
      src.start(t);
      src.stop(t + dur + 0.02);
      limitVoices(t);
      return false;
    }

    // the voice limit: the oldest voice goes first (or, with options A and B, as below)
    function limitVoices(t) {
      if (!evenTicks && !musicFirst) { while (voices.length > MAX_VOICES) killVoice(voices[0]); return; }
      // options A and B: the voices that count are those still sounding at the new start (A); the victim is the oldest
      // music voice when there is one (B), else the oldest
      for (;;) {
        let n = 0, first = null, firstMusic = null;
        for (let i = 0; i < voices.length; i++) {
          const w = voices[i];
          if (evenTicks && (w.end <= t || w.start > t)) continue;
          n++;
          if (!first) first = w;
          if (musicFirst && w.music && !firstMusic) firstMusic = w;
        }
        if (n <= MAX_VOICES) break;
        killVoice(firstMusic || first);
      }
    }

    // cancel-and-hold where the browser has it (it keeps the unrendered part of a running ramp); Firefox lacks it, and the
    // sequencer's glide clamp (a glide ends before the next onset) makes the plain cancel safe in nominal timing
    function holdParam(param, t) {
      if (typeof param.cancelAndHoldAtTime === 'function') param.cancelAndHoldAtTime(t);
      else param.cancelScheduledValues(t);
    }
    // the lead's slide records: HOLD (slurred onward), SLIDE (legato from the held voice, gliding f0 -> f1 over G s)
    function playLead(w, wave, f0, f1, ms, vol, t, isMusic, sendAmt) {
      const hold = (w & 8) !== 0, slide = (w & 16) !== 0, G = ((w >> 12) & 1023) / 1000;
      const dur = Math.max(0.001, ms / 1000);
      const P = Math.max(0.0002, (vol / 15) * 0.25);
      const holdEnd = t + dur + 0.060, R = 0.030;
      if (slide && tie && tie.wave === wave && tie.holdEnd !== null && t < tie.holdEnd) {
        const v = tie, fr = v.src.frequency, g = v.gain.gain;
        holdParam(fr, t);
        fr.setValueAtTime(f0, t);
        if (G > 0 && f1 !== f0) fr.exponentialRampToValueAtTime(f1, t + G); else fr.setValueAtTime(f1, t);
        holdParam(g, t);
        g.setValueAtTime(v.peak, t);
        if (P !== v.peak) g.linearRampToValueAtTime(P, t + 0.005);
        let end;
        if (hold) {
          g.setValueAtTime(P, holdEnd);
          g.exponentialRampToValueAtTime(0.0001, holdEnd + R);
          end = holdEnd + R;
        } else {
          g.setValueAtTime(P, t + 0.7 * dur);
          g.exponentialRampToValueAtTime(0.0001, t + dur);
          end = t + dur;
        }
        if (sendAmt > 0 && revSend) {                           // the continued note keeps sending to the reverb (M12)
          if (!v.send) { v.send = ctx.createGain(); v.gain.connect(v.send); v.send.connect(revSend); }
          v.send.gain.setValueAtTime(sendAmt, t);
        }
        v.src.stop(end + 0.02);                                 // the later stop wins
        v.peak = P; v.end = end + 0.02; v.holdEnd = hold ? holdEnd : null;
        const i = voices.indexOf(v);                            // a continued voice is the newest, so it is the last victim
        if (i >= 0) { voices.splice(i, 1); voices.push(v); }
        tie = hold ? v : null;
        return true;
      }
      const gain = ctx.createGain();
      const src = ctx.createOscillator();
      if (wave === 1) src.setPeriodicWave(getPulse());
      else src.type = wave === 2 ? 'triangle' : wave === 3 ? 'sawtooth' : 'square';
      src.frequency.setValueAtTime(f0, t);
      if (slide && f1 !== f0) { if (G > 0) src.frequency.exponentialRampToValueAtTime(f1, t + G); else src.frequency.setValueAtTime(f1, t); }
      src.connect(gain);
      gain.gain.setValueAtTime(0, t);
      gain.gain.linearRampToValueAtTime(P, t + 0.003);
      let end;
      if (hold) {
        gain.gain.setValueAtTime(P, holdEnd);
        gain.gain.exponentialRampToValueAtTime(0.0001, holdEnd + R);
        end = holdEnd + R;
      } else {
        gain.gain.setValueAtTime(P, t + 0.7 * dur);
        gain.gain.exponentialRampToValueAtTime(0.0001, t + dur);
        end = t + dur;
      }
      gain.connect(outNode);
      let send = null;
      if (sendAmt > 0 && revSend) {                             // M12: a slide or slur lead note reaches the reverb as every other note does
        send = ctx.createGain();
        send.gain.value = sendAmt;
        gain.connect(send);
        send.connect(revSend);
      }
      const v = { src: src, gain: gain, filter: null, send: send, start: t, end: end + 0.02, music: !!isMusic, wave: wave, peak: P, holdEnd: hold ? holdEnd : null };
      voices.push(v);
      src.onended = function () { killVoice(v); };
      src.start(t);
      src.stop(end + 0.02);
      tie = hold ? v : null;
      limitVoices(t);                                           // (killVoice clears tie when the held voice itself is the victim)
      return false;
    }

    // play(events, frame, musicFrom): frame (the console's frame counter, option A) and musicFrom (the index of the first
    // music record, option B) are optional; without them, or with the option off, every record starts at now + 12 ms
    // and the oldest voice is the victim, as before.
    function startTime(frame) {
      const now = ctx.currentTime;
      if (!evenTicks || typeof frame !== 'number' || !(frame >= 0)) return now + 0.012;
      let t = anchored ? anchorT + (frame - anchorF) / 60 : -1;
      if (!anchored || frame < lastF || t < now || t > now + 0.1) { anchorT = now + 0.012; anchorF = frame; anchored = true; t = anchorT; }
      lastF = frame;
      return t;
    }
    // filters: ec_audio_filters() as an Int32Array of 3 rows of 8 (optional); a record with lane bits takes its lane's row.
    // mix: ec_audio_mix() as an Int32Array of 16 (optional); configures shared reverb, sends, glue compressor, and kick ducking.
    function play(events, frame, musicFrom, filters, mix) {
      if (!ctx || muted || ctx.state !== 'running' || !events) return;
      const t = startTime(frame);
      const mi = musicFirst && typeof musicFrom === 'number' ? musicFrom : Infinity;
      const mixActive = !!(mix && mix.length >= 14 && ((mix[0] >= 0 && mix[2] > 0) || mix[8] > 0 || mix[11] > 0));
      if (mixActive) {
        if (fstate === 'idle') ensureFilters();
        if (mixReady) {
          let kick = false;                                                 // a kick record of this window (mix lane 5)
          for (let i = 0; i + 4 < events.length && !kick; i += 5) kick = (mi === Infinity || i / 5 >= mi) && ((events[i] >> MIX_LANE_SHIFT) & 7) === 5;
          scheduleMix(mix, t, kick);
        }
        mixWasActive = true;
      } else if (mixWasActive && mixReady) {
        scheduleMix([-1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 140, 0, 0, 0], t);
        mixWasActive = false;
      }
      const revOn = mixReady && mixActive && mix[0] >= 0 && mix[2] > 0 && (mix[3] | mix[4] | mix[5] | mix[6] | mix[7]) > 0;
      for (let i = 0; i + 4 < events.length; i += 5) {
        try {
          let w = events[i] | 0, lane = 0, dryW = -1, dryV = 0;
          const mixLane = (w >> MIX_LANE_SHIFT) & 7;
          if (w > 0x3fffff) {                                              // field 0 bits 22-23: lane + 1 of a filtered music lane
            lane = (w >> 22) & 3;
            const d = (w >> 24) & 7;                                       // bits 24-30: the fallback of a filtered bass, wave + 1 and volume
            if (d > 0 && d <= 4) { dryW = d - 1; dryV = (w >> 27) & 15; }
            w &= 0x3fffff;
          }
          const isMusicRec = i / 5 >= mi;
          const f0 = Math.max(20, Math.min(20000, events[i + 1])), f1 = Math.max(20, Math.min(20000, events[i + 2]));
          let routed = -1, sendAmt = 0;
          if (lane > 0 && filters && filters[(lane - 1) * 8] > 0) {
            if (fstate === 'idle') ensureFilters();
            if (fstate === 'ready' && lanes[lane - 1]) { routed = lane - 1; outNode = lanes[routed].inp; }
          } else if (mixReady && mixActive && (isMusicRec || mixLane > 0)) {
            outNode = musicBus;   // music voices run through bus_glue; SFX always stay on master!
            if (revOn) {
              if (mixLane >= 1 && mixLane <= 4) sendAmt = mix[3 + mixLane - 1] / 15;
              else if (mixLane === 6) sendAmt = mix[7] / 15;   // snare/hat; kick (mixLane === 5) never sends to reverb
            }
          }
          let cont, vol = Math.max(0, Math.min(15, events[i + 4]));
          // no filter for this note (the modules are not ready, no AudioWorklet, or they failed): the tune's fallback sound, from its first sample
          if (routed < 0 && dryW >= 0) { w = dryW; vol = dryV; }
          try { cont = playOne(w, f0, f1, Math.max(1, Math.min((events[i] & SOFT_FLAG) !== 0 ? 10000 : 2000, events[i + 3])), vol, t, isMusicRec, sendAmt); }
          finally { outNode = master; }
          if (routed >= 0) scheduleLane(routed, filters, f1, t, !cont);
        } catch (e) { /* never let audio break the loop */ }
      }
    }

    function setMuted(b) { if (muted && !b) lastKickTrig = 0; muted = !!b; applyGain(); }   // the counter went on while muted: what comes next is no step from the last one
    function setVolume(v) { volume = Math.max(0, Math.min(1, +v || 0)); applyGain(); }
    function suspend() { if (ctx) { try { const p = ctx.suspend(); if (p && p.catch) p.catch(function () {}); } catch (e) { /* ignore */ } } }
    function resume() { if (ctx) { try { const p = ctx.resume(); if (p && p.catch) p.catch(function () {}); } catch (e) { /* ignore */ } } }

    function clock() { return ctx ? ctx.currentTime : -1; }

    // Loads the filter modules and builds the three lane nodes now (a tune with filter lines is about to play); the promise settles when they are ready.
    function prepareFilters() { return ctx ? ensureFilters() : Promise.resolve(); }
    // Resets the shared reverb tail and glue/ducking envelopes (matching native starting a new game fresh).
    function resetMix() {
      lastKickTrig = 0;
      mixWasActive = false;
      try { if (revNode && revNode.port) revNode.port.postMessage({ type: 'reset' }); } catch (e) { /* ignore */ }
      try { if (glueNode && glueNode.port) glueNode.port.postMessage({ type: 'reset' }); } catch (e) { /* ignore */ }
    }

    return { unlock: unlock, play: play, prepareFilters: prepareFilters, resetMix: resetMix, setMuted: setMuted, setVolume: setVolume, suspend: suspend, resume: resume,
             state: state, running: running, clock: clock };
  }

  EP.Audio = { create: create };
})();
