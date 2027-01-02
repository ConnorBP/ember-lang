/* EP.Music (pure, no DOM): the Music tool's kit (plan_MUSIC_KIT 2.6, v2). It holds
 *   - the JS twin of the core sequencer (createPlayer / simulate / voices), unchanged from wave 0,
 *   - the tune text and the tune block (printText / parseText / print / parse / validate / findBlocks),
 *   - the insert planner (planInsert),
 *   - the procedural generator (generate / reroll / revoice / fitVoices), and
 *   - the pure edit helpers of the piano roll (editCell / setChord / setRow / makeUndo).
 * Integers only. Every 32-bit step uses >>> 0 on unsigned values; every division that ember does on i64 is
 * Math.trunc here. The file reads EP.Lex and EP.Sym only when its functions run, never at load. */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});

  var GEN = 1;

  // ---- name tables ------------------------------------------------------------------------------------------
  var KEYS = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
  // name: the label of the summary line; word: the text name of the tune text (the core parser's table)
  var MODES = [
    { id: 0, name: 'ionian', word: 'major', label: 'major (ionian)', minor: false, mask: 127 },
    { id: 1, name: 'dorian', word: 'dorian', label: 'dorian', minor: true, mask: 127 },
    { id: 2, name: 'phrygian', word: 'phrygian', label: 'phrygian', minor: true, mask: 127 },
    { id: 3, name: 'lydian', word: 'lydian', label: 'lydian', minor: false, mask: 127 },
    { id: 4, name: 'mixolydian', word: 'mixolydian', label: 'mixolydian', minor: false, mask: 127 },
    { id: 5, name: 'aeolian', word: 'minor', label: 'minor (aeolian)', minor: true, mask: 127 },
    { id: 6, name: 'major pentatonic', word: 'pentatonic', label: 'major pentatonic', minor: false, mask: 55 },
    { id: 7, name: 'minor pentatonic', word: 'minor_pentatonic', label: 'minor pentatonic', minor: true, mask: 93 }
  ];
  var WAVES = ['square', 'pulse', 'triangle', 'saw'];
  var VARY_MODES = ['scramble', 'motif', 'ornament', 'fill', 'drift'];
  // lead wave, lead volume and suggested ticks per step per mood (2.9)
  var MOODS = [
    { id: 0, name: 'calm', label: 'Calm', wave: 1, vol: 7, tps: 10 },
    { id: 1, name: 'tense', label: 'Tense', wave: 3, vol: 5, tps: 7 },
    { id: 2, name: 'upbeat', label: 'Upbeat', wave: 0, vol: 6, tps: 6 },
    { id: 3, name: 'wistful', label: 'Wistful', wave: 1, vol: 6, tps: 10 }
  ];
  // Seed and rolls are part of a preset (2.10): every preset generates with seed 1 and rolls 0.0.0.0.0.
  var PRESETS = [
    { slug: 'hearth', label: 'Hearth (cozy home)', key: 5, mode: 6, mood: 'calm', tps: 10, bars: 4, drums: false, arp: true, seed: 1 },
    { slug: 'night_walk', label: 'Night Walk', key: 2, mode: 1, mood: 'wistful', tps: 10, bars: 4, drums: true, arp: true, seed: 1 },
    { slug: 'trailhead', label: 'Trailhead (adventure)', key: 7, mode: 4, mood: 'upbeat', tps: 6, bars: 4, drums: true, arp: true, seed: 1 },
    { slug: 'danger', label: 'Danger', key: 4, mode: 2, mood: 'tense', tps: 7, bars: 4, drums: true, arp: false, seed: 1 },
    { slug: 'deep_cave', label: 'Deep Cave', key: 9, mode: 5, mood: 'wistful', tps: 9, bars: 8, drums: false, arp: true, seed: 1 },
    { slug: 'title_screen', label: 'Title Screen', key: 0, mode: 0, mood: 'upbeat', tps: 7, bars: 8, drums: true, arp: true, seed: 1 }
  ];

  // ---- small helpers ------------------------------------------------------------------------------------------
  function clamp(v, a, b) { return v < a ? a : (v > b ? b : v); }
  function idiv(a, b) { return Math.trunc(a / b); }
  function isInt(v) { return typeof v === 'number' && isFinite(v) && Math.floor(v) === v; }
  var SEC_NAME_RE = /^[a-z][a-z0-9_]{0,15}$/;
  function cloneVaryList(arr) {
    return arr.map(function (v) { return { lane: v.lane, every: v.every, forBars: v.forBars, mode: v.mode, seed: v.seed, hasSeed: !!v.hasSeed }; });
  }
  function cloneFlt(f) { return f.map(function (x) { if (!x) return null; var o = {}; for (var k in x) o[k] = x[k]; return o; }); }
  function cloneSection(s) {
    var sc = { name: s.name, tps: s.tps, key: s.key, mode: s.mode, lw: s.lw, lv: s.lv, lead: s.lead, bass: s.bass, arp: s.arp, drums: s.drums, chords: s.chords };
    if (s.glide !== undefined) sc.glide = s.glide;
    if (s.bw !== undefined) { sc.bw = s.bw; sc.bv = s.bv; }
    if (s.dw !== undefined) { sc.dw = s.dw; sc.dv = s.dv; }
    if (s.flt) sc.flt = cloneFlt(s.flt);
    if (s.vary && s.vary.length) sc.vary = cloneVaryList(s.vary);
    if (s.x) sc.x = s.x;
    return sc;
  }
  function clone(t) {
    var o = {};
    for (var k in t) if (Object.prototype.hasOwnProperty.call(t, k)) {
      if (k === 'rolls') o[k] = t.rolls.slice();
      else if (k === 'vary' && Array.isArray(t.vary)) o[k] = cloneVaryList(t.vary);
      else if (k === 'flt' && Array.isArray(t.flt)) o[k] = cloneFlt(t.flt);
      else if (k === 'sections' && Array.isArray(t.sections)) o[k] = t.sections.map(cloneSection);
      else if (k === 'order' && Array.isArray(t.order)) o[k] = t.order.map(function (e) { return { sec: e.sec, bars: e.bars }; });
      else o[k] = t[k];
    }
    return o;
  }
  function bpm(tps) { return Math.round(900 / tps); }
  var NAME_RE = /^[a-z][a-z0-9_]{0,23}$/;
  var LANES = ['lead', 'bass', 'arp', 'drums', 'chords'];
  var LANE_TITLES = ['Lead', 'Bass', 'Arpeggio', 'Drums', 'Chords'];
  var MODE_WORDS = MODES.map(function (m) { return m.word; });

  // ---- the twin of the core sequencer (2.3 semantics) -----------------------------------------------------------------
  var SC = [0, 2, 4, 5, 7, 9, 11, 0, 2, 3, 5, 7, 9, 10, 0, 1, 3, 5, 7, 8, 10, 0, 2, 4, 6, 7, 9, 11, 0, 2, 4, 5, 7, 9, 10,
    0, 2, 3, 5, 7, 8, 10, 0, 2, 4, 5, 7, 9, 11, 0, 2, 3, 5, 7, 8, 10];
  var HZ12 = [1047, 1109, 1175, 1245, 1319, 1397, 1480, 1568, 1661, 1760, 1865, 1976];
  function hz(m) { var mm = clamp(m, 12, 107); return ((HZ12[mm % 12] << idiv(mm, 12)) + 64) >> 7; }
  function deg(mode, d) { return SC[mode * 7 + d % 7] + 12 * idiv(d, 7); }

  // createPlayer(): the JS twin. An event is [wave, f0, f1, ms, vol, lane]; lane 0 lead, 1 bass, 2 arpeggio,
  // 3 drums, 4 effect. The first five fields are the RC 2.8 record, after the native clamps of voice and tone.
  function createPlayer() {
    var st = { id: 0, s: 0, k: 0, f: -1, q: 0, mv: 15, tps: 8, ar: 0, a0: 0, a1: 0, a2: 0 };
    var out = [];
    // the row length: the longest run of bytes without a newline (what the textw native measures)
    function len(v) {
      var b = 0, c = 0;
      for (var i = 0; i < v.length; i++) { if (v.charCodeAt(i) === 10) c = 0; else { c++; if (c > b) b = c; } }
      return b;
    }
    function at(v, n, i) { return (i >= 0 && i < n) ? v.charCodeAt(i) : 45; }
    function run(v, n, i) {
      var r = 1, j = i + 1;
      while (r < 16 && j < n) {
        var c = v.charCodeAt(j);
        if (c === 46) r++; else if (c !== 124) break;
        j++;
      }
      return r;
    }
    function ms(r) {
      var x = idiv(r * st.tps * 50, 3) - 20;
      return x < 30 ? 30 : (x > 2000 ? 2000 : x);
    }
    function emit(w, f0, f1, m, v, lane) {
      out.push([clamp(w, 0, 4), clamp(f0, 20, 20000), clamp(f1, 20, 20000), clamp(m, 1, 2000), clamp(v, 0, 15), lane]);
    }
    function tone(w, v, f0, f1, m, lane) {
      var vv = idiv(v * st.mv, 15);
      if (vv <= 0) return;
      emit(w, f0, f1, m, vv, lane);
    }
    function arpNote(j) {
      var f = st.a0;
      if (j % 3 === 1) f = st.a1;
      if (j % 3 === 2) f = st.a2;
      var m = idiv(st.ar * 50, 3) - 20;
      if (m < 10) m = 10;
      tone(1, 4, f, f, m, 2);
    }
    function wait(frame, id, tps) {
      if (frame === st.f) return true;
      var t = clamp(tps, 2, 30);
      if (id !== st.id) { st.id = id; st.s = 0; st.k = 0; st.ar = 0; }
      st.f = frame; st.tps = t;
      if (st.q > 0) st.q--;
      var k = st.k % t;
      st.k = (k + 1) % t;
      if (k === 0) return false;
      if (st.ar > 0 && st.q === 0 && k % st.ar === 0 && k + st.ar <= t) arpNote(idiv(k, st.ar));
      return true;
    }
    // The cart player measures and indexes UTF-8 bytes, so the twin does the same. Only a tune that fails
    // validate() can hold a non-ASCII character; the Music tool never auditions such a tune.
    function u8(str) {
      var ascii = true, i;
      for (i = 0; i < str.length; i++) if (str.charCodeAt(i) > 127) { ascii = false; break; }
      if (ascii) return str;
      var o = '', c, d;
      for (i = 0; i < str.length; i++) {
        c = str.charCodeAt(i);
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < str.length && (d = str.charCodeAt(i + 1)) >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); i++; }
        if (c < 128) o += String.fromCharCode(c);
        else if (c < 0x800) o += String.fromCharCode(0xC0 | (c >> 6), 0x80 | (c & 63));
        else if (c < 0x10000) o += String.fromCharCode(0xE0 | (c >> 12), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
        else o += String.fromCharCode(0xF0 | (c >> 18), 0x80 | ((c >> 12) & 63), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
      }
      return o;
    }
    function play(T0) {
      var T = { lead: u8(T0.lead), bass: u8(T0.bass), arp: u8(T0.arp), drums: u8(T0.drums), chords: u8(T0.chords),
        key: T0.key, mode: T0.mode, lw: T0.lw, lv: T0.lv };
      var nb = clamp(len(T.chords), 1, 8);
      var s = st.s;
      if (s >= nb * 16) s = 0;
      st.s = (s + 1) % (nb * 16);
      var i = s + idiv(s, 16);
      var md = clamp(T.mode, 0, 7), k = clamp(T.key, 0, 11);
      var c = clamp(at(T.chords, len(T.chords), idiv(s, 16)) - 48, 0, 6);
      var tm = k >= 6 ? 48 + k : 60 + k;
      var nm = len(T.lead), m = at(T.lead, nm, i), dg = -1;
      if (m >= 48 && m <= 57) dg = m - 48;
      if (m >= 97 && m <= 101) dg = m - 87;
      if (dg >= 0) { var f = hz(tm + deg(md, dg)); tone(T.lw, T.lv, f, f, ms(run(T.lead, nm, i)), 0); }
      var nbs = len(T.bass), b = at(T.bass, nbs, i), off = -1;
      if (b === 114) off = 0;
      if (b === 116) off = 2;
      if (b === 102) off = 4;
      if (b === 111) off = 7;
      if (off >= 0) { var fb = hz(36 + k + deg(md, c + off)); tone(2, 10, fb, fb, ms(run(T.bass, nbs, i)), 1); }
      var a = at(T.arp, len(T.arp), i);
      if (a === 45) st.ar = 0;
      if (a >= 50 && a <= 52) st.ar = a - 48;
      if (st.ar > 0) {
        st.a0 = hz(tm + deg(md, c)); st.a1 = hz(tm + deg(md, c + 2)); st.a2 = hz(tm + deg(md, c + 4));
        if (st.q === 0) arpNote(0);
      }
      if (st.q === 0) {
        var d = at(T.drums, len(T.drums), i) - 48;
        if (d > 0 && d < 8) {
          if ((d & 1) !== 0) tone(2, 12, 140, 45, 80, 3);
          if ((d & 2) !== 0) tone(4, 9, 1400, 500, 90, 3);
          if ((d & 4) !== 0) tone(4, 4, 9000, 9000, 25, 3);
        }
      }
    }
    var P = {
      state: st,
      // call(frame, tune) -> the events of this call (an array; empty when nothing sounds)
      call: function (frame, T) {
        var n0 = out.length;
        if (!wait(frame, T.id, T.tps)) play(T);
        var r = out.slice(n0);
        out.length = 0;
        return r;
      },
      sfx: function (frame, w, f0, f1, m, v) {
        emit(w, f0, f1, m, v, 4);
        var t = idiv(m * 3, 50) + 1;
        if (t > st.q) st.q = t;
        var r = out.slice();
        out.length = 0;
        return r;
      },
      quiet: function (n) { if (n > st.q) st.q = n; },
      volume: function (v) { st.mv = clamp(v, 0, 15); }
    };
    return P;
  }

  // ---- deterministic systematic variation engine (mirror of console_music.inc) ----------------------------------
  var VARY_BASS = ['r', 't', 'f', 'o'];
  function varyFnvName(name) {
    var h = 2166136261 >>> 0;
    for (var i = 0; i < name.length; i++) { h ^= name.charCodeAt(i) & 255; h = Math.imul(h, 16777619) >>> 0; }
    return (h >>> 0) % 10000;
  }
  function varyMixSeed(baseSeed, lane, gen, bar) {
    var h = 2166136261 >>> 0;
    var parts = [baseSeed >>> 0, (lane + 1) >>> 0, gen >>> 0, (bar + 1) >>> 0];
    for (var k = 0; k < 4; k++) {
      var v = parts[k];
      for (var b = 0; b < 4; b++) {
        h ^= (v >>> (b * 8)) & 255;
        h = Math.imul(h, 16777619) >>> 0;
      }
    }
    return h >>> 0;
  }
  function makeVaryRng(seed) {
    var s = (seed >>> 0) || 0x9e3779b9;
    function next() {
      s = (s + 0x9e3779b9) >>> 0;
      var z = s;
      z = Math.imul(z ^ (z >>> 16), 0x85ebca6b) >>> 0;
      z = Math.imul(z ^ (z >>> 13), 0xc2b2ae35) >>> 0;
      return (z ^ (z >>> 16)) >>> 0;
    }
    return { next: next, range: function (n) { return n > 0 ? (next() % n) : 0; } };
  }
  function varyGen(vr, barIdx) {
    if (!vr || !vr.every) return 0;
    var x = vr.every >>> 0, y = (vr.forBars || 0) >>> 0, b = barIdx >>> 0;
    if (y === 0) return Math.floor(b / x);
    var cyc = x + y;
    if ((b % cyc) < x) return 0;
    return Math.floor(b / cyc) + 1;
  }
  function varyLeadDeg(ch) {
    var c = ch.charCodeAt(0);
    if (c >= 48 && c <= 57) return c - 48;
    if (c >= 97 && c <= 101) return c - 87;
    return -1;
  }
  function varyDegChar(d) {
    d = clamp(d, 0, 14);
    return d < 10 ? String(d) : String.fromCharCode(87 + d);
  }
  function varyBassIdx(ch) { return ch === 'r' ? 0 : ch === 't' ? 1 : ch === 'f' ? 2 : ch === 'o' ? 3 : -1; }
  function varyDrumBits(ch) { var c = ch.charCodeAt(0); return (c >= 49 && c <= 55) ? (c - 48) : 0; }
  function varyDrumChar(v) { return (v & 7) ? String(v & 7) : '.'; }
  function varyInMask(mode, d) { return ((MODES[mode & 7].mask >> (d % 7)) & 1) !== 0; }
  function varyIsChord(d, c) { var r = d % 7; return r === (c % 7) || r === ((c + 2) % 7) || r === ((c + 4) % 7); }
  function varySnapScale(mode, d, prefDir) {
    d = clamp(d, 0, 14);
    if (varyInMask(mode, d)) return d;
    var dir = prefDir >= 0 ? 1 : -1;
    for (var off = 1; off <= 7; off++) {
      var a = d + dir * off;
      if (a >= 0 && a <= 14 && varyInMask(mode, a)) return a;
      var b = d - dir * off;
      if (b >= 0 && b <= 14 && varyInMask(mode, b)) return b;
    }
    return d;
  }
  function varySnapChord(mode, d, c) {
    var search = [0, -1, 1, -2, 2, -3, 3];
    d = clamp(d, 0, 14);
    for (var k = 0; k < 7; k++) {
      var dd = d + search[k];
      if (dd >= 0 && dd <= 14 && varyInMask(mode, dd) && varyIsChord(dd, c)) return dd;
    }
    return varySnapScale(mode, d, 1);
  }
  function varyScaleStep(mode, d, delta) {
    d = varySnapScale(mode, d, delta >= 0 ? 1 : -1);
    var dir = delta >= 0 ? 1 : -1, steps = delta >= 0 ? delta : -delta;
    for (var s = 0; s < steps; s++) {
      var cur = d + dir;
      while (cur >= 0 && cur <= 14 && !varyInMask(mode, cur)) cur += dir;
      if (cur >= 0 && cur <= 14) d = cur; else break;
    }
    return d;
  }
  function varyPermuteCells(orig, out, perm) {
    for (var cell = 0; cell < 4; cell++) {
      var src = perm[cell] * 4, dst = cell * 4;
      for (var k = 0; k < 4; k++) out[dst + k] = orig[src + k];
    }
  }
  function varyBarHasEvents(lane, orig) {
    for (var i = 0; i < 16; i++) {
      if (lane === 0 && varyLeadDeg(orig[i]) >= 0) return true;
      if (lane === 1 && varyBassIdx(orig[i]) >= 0) return true;
      if (lane === 2 && orig[i] >= '2' && orig[i] <= '4') return true;
      if (lane === 3 && varyDrumBits(orig[i]) > 0) return true;
    }
    return false;
  }
  // plan_MUSIC_SLIDE 3.4: a '~' of a varied lead bar whose next step in the bar is not a degree becomes a plain hold
  // (a '~' at step 15 stays; the runtime rule resolves it against the next bar's first step)
  function varyFixSlurs(bar) {
    if (bar.indexOf('~') < 0) return bar;
    var a = bar.split('');
    for (var i = 0; i < 15; i++) if (a[i] === '~' && varyLeadDeg(a[i + 1]) < 0) a[i] = '.';
    return a.join('');
  }
  var GLIDE_DEFAULT = 60, AUDIO_HOLD = 8, AUDIO_SLIDE = 16, AUDIO_GLIDE_SHIFT = 12, AUDIO_FLAG_MASK = ~7 & ((1 << 22) - 1), AUDIO_LANE_SHIFT = 22, AUDIO_DRY_SHIFT = 24, AUDIO_DRY_VOL_SHIFT = 27;
  function varyRuleFor(tune, lane) {
    if (!tune || !tune.vary) return null;
    for (var i = 0; i < tune.vary.length; i++) if (tune.vary[i].lane === lane) return tune.vary[i];
    return null;
  }
  function varyBar(tune, lane, bar, gen) {
    var row = tune[LANES[lane]] || '', base = bar * 17, orig = [], out = [], i, j, tmp;
    for (i = 0; i < 16; i++) {
      var ch = (base + i < row.length) ? row.charAt(base + i) : '-';
      orig.push(ch); out.push(ch);
    }
    var vr = varyRuleFor(tune, lane);
    if (!vr || !row.length || gen === 0 || !varyBarHasEvents(lane, orig)) return out.join('');
    var mode = tune.mode & 7;
    var c = clamp((tune.chords.charCodeAt(bar) || 48) - 48, 0, 6);
    var seed = vr.hasSeed ? (vr.seed >>> 0) : varyFnvName(tune.name || '');
    var rng = makeVaryRng(varyMixSeed(seed, lane, gen, bar));
    var pos, deg, bi, n, st, d, b, k, op, pat, r0, added, firstCand;

    if (vr.mode === 0) {
      if (lane === 0) {
        pos = []; deg = [];
        for (i = 0; i < 16; i++) { d = varyLeadDeg(orig[i]); if (d >= 0) { pos.push(i); deg.push(d); } }
        n = pos.length;
        if (n === 1) {
          var off4 = [2, -2, 4, 7];
          var nd = varySnapChord(mode, varyScaleStep(mode, deg[0], off4[rng.range(4)]), c);
          if (nd === deg[0]) nd = varySnapChord(mode, varyScaleStep(mode, deg[0], deg[0] < 7 ? 3 : -3), c);
          out[pos[0]] = varyDegChar(nd);
        } else if (rng.range(2) === 0) {
          var pdeg = deg.slice();
          for (i = n - 1; i > 0; i--) { j = rng.range(i + 1); tmp = pdeg[i]; pdeg[i] = pdeg[j]; pdeg[j] = tmp; }
          var same = true;
          for (i = 0; i < n; i++) if (pdeg[i] !== deg[i]) { same = false; break; }
          if (same) { var rot = 1 + rng.range(n - 1); for (i = 0; i < n; i++) pdeg[i] = deg[(i + rot) % n]; }
          for (i = 0; i < n; i++) {
            d = pdeg[i];
            if (pos[i] % 4 === 0) d = varySnapChord(mode, d, c);
            out[pos[i]] = varyDegChar(d);
          }
        } else {
          var perm = [0, 1, 2, 3], start = rng.range(3) === 0 ? 1 : 0;
          for (i = 3; i > start; i--) { j = start + rng.range(i - start + 1); tmp = perm[i]; perm[i] = perm[j]; perm[j] = tmp; }
          if (perm[0] === 0 && perm[1] === 1 && perm[2] === 2 && perm[3] === 3) { perm[1] = 3; perm[3] = 1; }
          varyPermuteCells(orig, out, perm);
          if (out[0] === '.') out[0] = varyDegChar(varySnapChord(mode, deg[0], c));
          for (st = 0; st < 16; st += 4) { d = varyLeadDeg(out[st]); if (d >= 0) out[st] = varyDegChar(varySnapChord(mode, d, c)); }
        }
      } else if (lane === 1) {
        pos = []; bi = [];
        for (i = 0; i < 16; i++) { b = varyBassIdx(orig[i]); if (b >= 0) { pos.push(i); bi.push(b); } }
        n = pos.length;
        if (n === 1) {
          if (pos[0] === 0) out[8] = VARY_BASS[1 + rng.range(3)];
          else out[pos[0]] = VARY_BASS[(bi[0] + 1 + rng.range(3)) % 4];
        } else {
          var pbi = bi.slice(), s1 = (pos[0] === 0 && orig[0] === 'r' && rng.range(2) === 0) ? 1 : 0;
          for (i = n - 1; i > s1; i--) { j = s1 + rng.range(i - s1 + 1); tmp = pbi[i]; pbi[i] = pbi[j]; pbi[j] = tmp; }
          for (i = 0; i < n; i++) out[pos[i]] = VARY_BASS[pbi[i]];
          if (out.join('') === orig.join('')) out[pos[n - 1]] = VARY_BASS[(bi[n - 1] + 1 + rng.range(3)) % 4];
        }
      } else if (lane === 2) {
        for (i = 0; i < 16; i++) {
          if (orig[i] >= '2' && orig[i] <= '4') {
            out[i] = String(2 + ((orig[i].charCodeAt(0) - 50 + 1 + rng.range(2)) % 3));
          }
        }
        if (rng.range(2) === 0) {
          var cut = rng.range(2) ? 8 : 12;
          out[cut] = rng.range(2) === 0 ? '-' : String(2 + rng.range(3));
        }
      } else {
        var dp = [0, 1, 2, 3], ds = rng.range(3) === 0 ? 0 : 1;
        for (i = 3; i > ds; i--) { j = ds + rng.range(i - ds + 1); tmp = dp[i]; dp[i] = dp[j]; dp[j] = tmp; }
        if (dp[0] === 0 && dp[1] === 1 && dp[2] === 2 && dp[3] === 3) { dp[1] = 2; dp[2] = 1; }
        varyPermuteCells(orig, out, dp);
        if (out.join('') === orig.join('')) {
          var bit = rng.range(2) ? 4 : 1;
          out[14] = varyDrumChar(varyDrumBits(out[14]) ^ bit);
          if (rng.range(2) === 0) out[6] = varyDrumChar(varyDrumBits(out[6]) ^ 4);
        }
      }
    } else if (vr.mode === 1) {
      op = rng.range(4);
      if (lane === 0) {
        pos = []; deg = [];
        for (i = 0; i < 16; i++) { d = varyLeadDeg(orig[i]); if (d >= 0) { pos.push(i); deg.push(d); } }
        n = pos.length;
        var trs = [-2, -1, 1, 2, 3, -3], tr = trs[rng.range(6)], tr2 = trs[rng.range(6)], piv = deg[0];
        for (i = 0; i < n; i++) {
          d = deg[i];
          if (op === 0) d = varyScaleStep(mode, deg[i], tr);
          else if (op === 1) d = varySnapScale(mode, 2 * piv - deg[i], deg[i] > piv ? -1 : 1);
          else if (op === 2) d = n > 1 ? deg[n - 1 - i] : varyScaleStep(mode, deg[0], tr);
          else d = varyScaleStep(mode, deg[i], pos[i] < 8 ? tr : tr2);
          if (pos[i] % 4 === 0) d = varySnapChord(mode, d, c);
          out[pos[i]] = varyDegChar(d);
        }
        if (out.join('') === orig.join('')) {
          for (i = 0; i < n; i++) {
            d = varyScaleStep(mode, deg[i], tr);
            if (pos[i] % 4 === 0) d = varySnapChord(mode, d, c);
            out[pos[i]] = varyDegChar(d);
          }
        }
      } else if (lane === 1) {
        pos = []; bi = [];
        for (i = 0; i < 16; i++) { b = varyBassIdx(orig[i]); if (b >= 0) { pos.push(i); bi.push(b); } }
        n = pos.length;
        var sh = 1 + rng.range(3);
        for (i = 0; i < n; i++) {
          var nb = bi[i];
          if (op === 0) nb = (bi[i] + sh) % 4;
          else if (op === 1) nb = 3 - bi[i];
          else if (op === 2) nb = n > 1 ? bi[n - 1 - i] : ((bi[0] + sh) % 4);
          else nb = pos[i] < 8 ? bi[i] : ((bi[i] + sh) % 4);
          if (pos[i] === 0) nb = (op === 0 && sh === 3) ? 3 : 0;
          out[pos[i]] = VARY_BASS[nb];
        }
        if (out.join('') === orig.join('')) {
          if (n > 1) out[pos[n - 1]] = VARY_BASS[(bi[n - 1] + sh) % 4];
          else out[8] = VARY_BASS[1 + rng.range(3)];
        }
      } else if (lane === 2) {
        r0 = 3;
        for (i = 0; i < 16; i++) if (orig[i] >= '2' && orig[i] <= '4') { r0 = +orig[i]; break; }
        if (op === 0) out[0] = String(2 + ((r0 - 2 + 1 + rng.range(2)) % 3));
        else if (op === 1) { out[0] = String(r0); out[8] = String(2 + ((r0 - 2 + 1) % 3)); }
        else if (op === 2) { out[0] = String(r0); out[8] = '-'; out[12] = String(r0); }
        else { out[0] = String(r0); out[12] = '2'; }
      } else {
        if (op === 0) varyPermuteCells(orig, out, [0, 3, 2, 1]);
        else if (op === 1) varyPermuteCells(orig, out, [2, 3, 0, 1]);
        else if (op === 2) {
          for (st = 1; st < 16; st++) {
            if (st % 4 === 0) continue;
            var dv = varyDrumBits(orig[st]);
            if (dv & 6) {
              var nv = dv & 1;
              if (dv & 2) nv |= 4;
              if (dv & 4) nv |= 2;
              out[st] = varyDrumChar(nv);
            }
          }
        } else {
          for (st = 8; st < 16; st += 2) out[st] = varyDrumChar(varyDrumBits(orig[st]) | 4);
        }
        if (out.join('') === orig.join('')) varyPermuteCells(orig, out, [2, 3, 0, 1]);
        if (out.join('') === orig.join('')) {
          out[6] = varyDrumChar(varyDrumBits(out[6]) ^ 4);
          out[14] = varyDrumChar(varyDrumBits(out[14]) ^ (rng.range(2) ? 2 : 1));
        }
      }
    } else if (vr.mode === 2) {
      if (lane === 0) {
        if (rng.range(4) === 0) {
          var bs = rng.range(2) ? 8 : 12, bd = varyLeadDeg(orig[bs]);
          if (bd >= 0) {
            if (bd + 7 <= 14 && varyInMask(mode, bd + 7)) out[bs] = varyDegChar(bd + 7);
            else if (bd >= 7 && varyInMask(mode, bd - 7)) out[bs] = varyDegChar(bd - 7);
          }
        }
        var curD = -1, firstCur = -1;
        added = 0; firstCand = -1;
        for (st = 0; st < 16; st++) {
          d = varyLeadDeg(orig[st]);
          if (d >= 0) { curD = d; continue; }
          if (st % 4 === 0 || orig[st] !== '.' || curD < 0) continue;
          if (firstCand < 0) { firstCand = st; firstCur = curD; }
          if (added >= 4 || rng.range(100) >= 48) continue;
          var nextD = -1;
          for (j = st + 1; j < 16; j++) { var jd = varyLeadDeg(orig[j]); if (jd >= 0) { nextD = jd; break; } }
          var kind = rng.range(3), od = curD;
          if (kind === 0) {
            var dir0 = (nextD >= 0 && nextD !== curD) ? (nextD > curD ? 1 : -1) : 1;
            od = varyScaleStep(mode, curD, dir0);
          } else if (kind === 1) {
            od = varyScaleStep(mode, curD, rng.range(2) ? 1 : -1);
          } else {
            if (curD + 7 <= 14 && varyInMask(mode, curD + 7)) od = curD + 7;
            else if (curD >= 7 && varyInMask(mode, curD - 7)) od = curD - 7;
            else od = varySnapChord(mode, varyScaleStep(mode, curD, 2), c);
          }
          out[st] = varyDegChar(od);
          added++;
        }
        if (added === 0 && firstCand >= 0) out[firstCand] = varyDegChar(varyScaleStep(mode, firstCur, rng.range(2) ? 1 : -1));
      } else if (lane === 1) {
        var wk = [2, 6, 10, 14, 15];
        added = 0; firstCand = -1;
        for (k = 0; k < 5; k++) {
          st = wk[k];
          if (orig[st] !== '.') continue;
          if (firstCand < 0) firstCand = st;
          if (added >= 3 || rng.range(100) >= 45) continue;
          out[st] = VARY_BASS[1 + rng.range(3)];
          added++;
        }
        if (added === 0 && firstCand >= 0) out[firstCand] = VARY_BASS[1 + rng.range(3)];
      } else if (lane === 2) {
        r0 = 3;
        for (i = 0; i < 16; i++) if (orig[i] >= '2' && orig[i] <= '4') { r0 = +orig[i]; break; }
        st = rng.range(2) ? 4 : 12;
        var nr = 2 + ((r0 - 2 + 1 + rng.range(2)) % 3);
        out[st] = String(nr);
        if (st === 4) out[8] = String(r0);
      } else {
        added = 0; firstCand = -1;
        for (st = 1; st < 16; st++) {
          if (st % 4 === 0) continue;
          if (orig[st] !== '.' && orig[st] !== '0') continue;
          if (firstCand < 0) firstCand = st;
          if (added >= 3 || rng.range(100) >= 35) continue;
          out[st] = rng.range(3) === 0 ? '2' : '4';
          added++;
        }
        if (added === 0 && firstCand >= 0) out[firstCand] = '4';
      }
    } else if (vr.mode === 3) {
      if (lane === 3) {
        if (rng.range(2) === 0 && (orig[6] === '.' || orig[6] === '0')) out[6] = rng.range(2) ? '1' : '4';
        pat = rng.range(4);
        if (pat === 0) { out[12] = '2'; out[13] = '.'; out[14] = '2'; out[15] = '6'; }
        else if (pat === 1) { out[12] = '1'; out[13] = '2'; out[14] = '1'; out[15] = '2'; }
        else if (pat === 2) { out[10] = '1'; out[12] = '2'; out[13] = '4'; out[14] = '3'; out[15] = '2'; }
        else { out[12] = '.'; out[13] = '.'; out[14] = '1'; out[15] = '3'; }
      } else if (lane === 1) {
        pat = rng.range(3);
        if (pat === 0) {
          for (st = 1; st < 16; st++) out[st] = '.';
          out[2] = 'o'; out[4] = 'r'; out[6] = 'o'; out[8] = 'r'; out[10] = 'o'; out[12] = 'f'; out[14] = 't';
        } else if (pat === 1) {
          for (st = 1; st < 16; st++) out[st] = '.';
          out[4] = 't'; out[8] = 'f'; out[12] = 'o'; out[14] = 'f';
        } else {
          out[10] = 'f'; out[11] = '.'; out[12] = 't'; out[13] = '.'; out[14] = 'o'; out[15] = 'f';
        }
      } else if (lane === 0) {
        var anc = -1;
        for (st = 0; st < 8; st++) { d = varyLeadDeg(orig[st]); if (d >= 0) anc = d; }
        if (anc < 0) for (st = 8; st < 16; st++) { d = varyLeadDeg(orig[st]); if (d >= 0) { anc = d; break; } }
        if (anc < 0) anc = varySnapChord(mode, c, c);
        var fdir = rng.range(2) ? 1 : -1, fd = anc;
        fd = varyScaleStep(mode, fd, fdir); out[10] = varyDegChar(fd); out[11] = '.';
        fd = varySnapChord(mode, varyScaleStep(mode, fd, fdir), c); out[12] = varyDegChar(fd); out[13] = '.';
        fd = varyScaleStep(mode, fd, fdir); out[14] = varyDegChar(fd);
        fd = varySnapChord(mode, varyScaleStep(mode, fd, fdir), c); out[15] = varyDegChar(fd);
      } else {
        out[12] = rng.range(2) ? '2' : '-';
        out[13] = '.'; out[14] = '.'; out[15] = '.';
      }
    } else {
      var steps = gen <= 32 ? gen : (1 + ((gen - 1) % 32));
      for (var g = 1; g <= steps; g++) {
        var drng = makeVaryRng(varyMixSeed(seed, lane, g, bar));
        if (lane === 0) {
          pos = []; deg = [];
          for (i = 0; i < 16; i++) { d = varyLeadDeg(out[i]); if (d >= 0) { pos.push(i); deg.push(d); } }
          n = pos.length;
          if (n > 0) {
            var cnt = (n > 3 && drng.range(2) === 0) ? 2 : 1;
            for (var m = 0; m < cnt; m++) {
              var idx = drng.range(n), ddir = drng.range(2) ? 1 : -1;
              var nd2 = varyScaleStep(mode, deg[idx], ddir);
              if (pos[idx] % 4 === 0) {
                nd2 = varySnapChord(mode, nd2, c);
                if (nd2 === deg[idx]) nd2 = varySnapChord(mode, varyScaleStep(mode, deg[idx], ddir * 2), c);
              }
              deg[idx] = nd2;
              out[pos[idx]] = varyDegChar(nd2);
            }
            if (drng.range(4) === 0) {
              st = 1 + drng.range(15);
              if (st % 4 !== 0) {
                if (out[st] === '.') {
                  var prev = deg[0];
                  for (i = 0; i < n; i++) if (pos[i] < st) prev = deg[i];
                  out[st] = varyDegChar(varyScaleStep(mode, prev, drng.range(2) ? 1 : -1));
                } else if (varyLeadDeg(out[st]) >= 0 && n > 2) {
                  out[st] = '.';
                }
              }
            }
          }
        } else if (lane === 1) {
          pos = []; bi = [];
          for (i = 0; i < 16; i++) { b = varyBassIdx(out[i]); if (b >= 0) { pos.push(i); bi.push(b); } }
          n = pos.length;
          if (n > 0) {
            var bix = (n > 1 && pos[0] === 0) ? (1 + drng.range(n - 1)) : drng.range(n);
            var bdir = drng.range(2) ? 1 : 3;
            out[pos[bix]] = VARY_BASS[(bi[bix] + bdir) % 4];
          }
        } else if (lane === 2) {
          var aix = 0;
          for (i = 0; i < 16; i++) if (out[i] >= '2' && out[i] <= '4') { aix = i; break; }
          var acur = (out[aix] >= '2' && out[aix] <= '4') ? (out[aix].charCodeAt(0) - 50) : 1;
          var astep = drng.range(2) ? 1 : 2;
          out[aix] = String(2 + ((acur + astep) % 3));
        } else {
          st = 1 + drng.range(15);
          var vv = varyDrumBits(out[st]);
          if (st % 2 === 0) vv ^= 4;
          else if ((vv & 1) === 0) vv ^= 2;
          else vv ^= 4;
          out[st] = varyDrumChar(vv);
        }
      }
    }
    return out.join('');
  }

  // createVaryPlayer(): full JS twin supporting `vary`, `section`, `order`, and dynamic runtime audio controls
  // identically to console_music.inc, while delegating plain single-section tunes without dynamic state to createPlayer().
  function createVaryPlayer() {
    var base = createPlayer();
    var st = base.state;
    var barCount = 0, varyBarIdx = -1, varyB = -1, varyBuf = ['', '', '', ''], varyActive = [false, false, false, false];
    var lastSig = '', out = [];
    var ls = { f: 0, tie: false, slur: false };   // plan_MUSIC_SLIDE 4.1: the last lead pitch, HOLD and '~' state
    function resetLead() { ls.f = 0; ls.tie = false; ls.slur = false; }
    var dyn = {
      laneVol: [15, 15, 15, 15], tpsOvr: 0, keyShift: 0, modeOvr: -1, varyOvr: [null, null, null, null],
      fo: [null, null, null], foSet: [false, false, false], cur: [null, null, null],
      curSec: 0, pendingSec: -1, manualSec: false, orderIdx: 0, secBarsDone: 0,
      queuedTune: null, swappedTune: null, cueActive: false, cuePending: false, cueHadMain: false, cueDone: false,
      cueTune: null, cueS: 0, cueK: 0, cueAr: 0, cueA0: 0, cueA1: 0, cueA2: 0
    };
    function resetDyn() {
      dyn.laneVol = [15, 15, 15, 15];
      dyn.fo = [null, null, null]; dyn.foSet = [false, false, false];
      dyn.tpsOvr = 0; dyn.keyShift = 0; dyn.modeOvr = -1; dyn.varyOvr = [null, null, null, null];
      dyn.curSec = 0; dyn.pendingSec = -1; dyn.manualSec = false; dyn.orderIdx = 0; dyn.secBarsDone = 0;
      dyn.queuedTune = null; dyn.swappedTune = null; dyn.cueActive = false; dyn.cuePending = false; dyn.cueHadMain = false; dyn.cueDone = false;
      dyn.cueTune = null; dyn.cueS = 0; dyn.cueK = 0; dyn.cueAr = 0; dyn.cueA0 = 0; dyn.cueA1 = 0; dyn.cueA2 = 0;
      varyBarIdx = -1; varyB = -1; varyBuf = ['', '', '', '']; varyActive = [false, false, false, false];
      resetLead();
    }
    function secIndexOf(T, name) {
      if (!T || name === 'main') return 0;
      if (T.sections) for (var i = 0; i < T.sections.length; i++) if (T.sections[i].name === name) return i + 1;
      return -1;
    }
    function secViewOf(T, idx) {
      if (idx > 0 && T.sections && idx <= T.sections.length) return T.sections[idx - 1];
      return T;
    }
    function effTps(T) {
      if (dyn.cueActive && dyn.cueTune) return clamp(dyn.cueTune.tps, 2, 30);
      if (dyn.tpsOvr > 0) return clamp(dyn.tpsOvr, 2, 30);
      return clamp(secViewOf(T, dyn.curSec).tps, 2, 30);
    }
    function effMode(baseMode) { return dyn.modeOvr >= 0 ? (dyn.modeOvr & 7) : (baseMode & 7); }
    function effVary(sv, lane) { return dyn.varyOvr[lane] ? dyn.varyOvr[lane] : varyRuleFor(sv, lane); }
    function effHasVary(sv) {
      for (var l = 0; l < 4; l++) { var vr = effVary(sv, l); if (vr && vr.every > 0) return true; }
      return false;
    }
    // the bass wave and the filter of a section view: a section that does not carry its own takes the tune's
    function bassW(sv, T) { return sv.bw !== undefined ? sv.bw : (T && T.bw !== undefined ? T.bw : 2); }
    function bassV(sv, T) { return sv.bw !== undefined ? sv.bv : (T && T.bw !== undefined ? T.bv : 10); }
    function dryW(sv, T) { return sv.dw !== undefined ? sv.dw : (T && T.dw !== undefined ? T.dw : 2); }   // the fallback sound of a filtered bass
    function dryV(sv, T) { return sv.dw !== undefined ? sv.dv : (T && T.dw !== undefined ? T.dv : 10); }
    function fltOf(sv, T, l) { var f = sv.flt ? sv.flt[l] : (T && T.flt ? T.flt[l] : null); return f || null; }
    function refreshFilters(sv, T) {
      for (var l = 0; l < 3; l++) {
        var f = fltOf(sv, T, l), o = dyn.fo[l];
        if (dyn.foSet[l]) {   // music_filter: off, or its cutoff and resonance on the section's own filter (a plain howl when it has none)
          f = !o ? null : f ? { type: f.type, cut: o.cut, res: o.res, env: f.env, dec: f.dec, drive: f.drive, key: f.key }
            : { type: 1, cut: o.cut, res: o.res, env: 0, dec: FILTER_DEFAULT.dec, drive: 0, key: 0 };
        }
        dyn.cur[l] = f;
      }
    }
    var curT = null;
    function curView() { return dyn.cueActive && dyn.cueTune ? [dyn.cueTune, dyn.cueTune] : (curT ? [secViewOf(curT, dyn.curSec), curT] : [{}, null]); }
    function emit(w, f0, f1, m, v, lane, dry) {
      out.push([clamp(w & 7, 0, 4) | (w & AUDIO_FLAG_MASK) | ((lane >= 0 && lane < 3 && dyn.cur[lane]) ? ((lane + 1) << AUDIO_LANE_SHIFT) | (dry || 0) : 0), clamp(f0, 20, 20000), clamp(f1, 20, 20000), clamp(m, 1, 2000), clamp(v, 0, 15), lane]);
    }
    // dw, dv: the fallback sound of a filtered bass (field 0 bits 24-30), only when it differs from the record's own wave and volume
    function toneLane(lane, w, v, f0, f1, m, dw, dv) {
      var lv = (lane >= 0 && lane < 4) ? dyn.laneVol[lane] : 15;
      var vLane = lv === 15 ? v : idiv(v * lv, 15);
      var vv = idiv(vLane * st.mv, 15);
      if (vv <= 0) return;
      var dry = 0;
      if (dw !== undefined && (dw !== (w & 7) || dv !== v)) {
        var dl = lv === 15 ? dv : idiv(dv * lv, 15), dd = idiv(dl * st.mv, 15);
        dry = ((dw + 1) << AUDIO_DRY_SHIFT) | ((dd < 0 ? 0 : dd > 15 ? 15 : dd) << AUDIO_DRY_VOL_SHIFT);
      }
      emit(w, f0, f1, m, vv, lane, dry);
    }
    function ms(r) { var x = idiv(r * st.tps * 50, 3) - 20; return x < 30 ? 30 : (x > 2000 ? 2000 : x); }
    function arpNote(j) {
      var f = (j % 3 === 1) ? st.a1 : (j % 3 === 2) ? st.a2 : st.a0;
      var m = idiv(st.ar * 50, 3) - 20;
      if (m < 10) m = 10;
      toneLane(2, 1, 4, f, f, m);
    }
    function cueArpNote(j) {
      var f = (j % 3 === 1) ? dyn.cueA1 : (j % 3 === 2) ? dyn.cueA2 : dyn.cueA0;
      var m = idiv(dyn.cueAr * 50, 3) - 20;
      if (m < 10) m = 10;
      toneLane(2, 1, 4, f, f, m);
    }
    function tuneSig(T) {
      return [T.lead, T.bass, T.arp, T.drums, T.chords, T.tps, T.key, T.mode, T.lw, T.lv,
        T.glide === undefined ? 60 : T.glide, T.bw === undefined ? '' : T.bw + ':' + T.bv, T.dw === undefined ? '' : T.dw + ':' + T.dv, JSON.stringify(T.flt || []), JSON.stringify(T.vary || []), JSON.stringify(T.sections || []), JSON.stringify(T.order || [])].join('\n');
    }
    function rowAt(row, i) { return (i >= 0 && i < row.length) ? row.charAt(i) : '-'; }
    var runLast = '-';   // the byte of the final step of the note rowRun / activeRun just measured
    function rowRun(row, i) {
      var r = 1, j = i + 1;
      runLast = rowAt(row, i);
      while (r < 16 && j < row.length) {
        var ch = row.charAt(j);
        if (ch === '.' || ch === '~') { r++; runLast = ch; } else if (ch !== '|') break;
        j++;
      }
      return r;
    }
    function glideOf(T, sv) { return sv.glide !== undefined ? sv.glide : (T.glide === undefined ? GLIDE_DEFAULT : T.glide); }
    // the one lead emitter of every path (plan_MUSIC_SLIDE 4.2): chr = this step's lead byte, runR / runL the note starting here
    function leadStep(T, sv, chr, md, tm, runR, runL) {
      var dg = varyLeadDeg(chr);
      if (dg >= 0) {
        var f = hz(tm + deg(md, dg)), m = ms(runR);
        var hold = runR >= 2 && runL === '~' && idiv(runR * st.tps * 50, 3) - 20 <= 2000;
        var sl = ls.slur && ls.tie && ls.f > 0;
        var g = sl ? Math.min(glideOf(T, sv), m) : 0;
        var w = sv.lw | (hold ? AUDIO_HOLD : 0) | (sl ? AUDIO_SLIDE : 0) | (g << AUDIO_GLIDE_SHIFT);
        toneLane(0, w, sv.lv, sl ? ls.f : f, f, m);
        ls.f = f; ls.tie = hold;
      } else if (chr === '-') ls.tie = false;
      ls.slur = chr === '~';
    }
    function refreshVary(T, sv, b, bIdx) {
      var arpWas = varyActive[2];
      varyBarIdx = bIdx; varyB = b;
      var tmp = clone(sv);
      tmp.name = T.name;
      tmp.mode = effMode(sv.mode);
      var ovrRules = [];
      for (var ln = 0; ln < 4; ln++) {
        var r = effVary(sv, ln);
        if (r && r.every > 0) ovrRules.push(r);
      }
      tmp.vary = ovrRules;
      for (var lane = 0; lane < 4; lane++) {
        var vr = effVary(sv, lane), gen = varyGen(vr, bIdx), row = sv[LANES[lane]] || '';
        if (gen > 0 && row.length > 0) {
          varyBuf[lane] = lane === 0 ? varyFixSlurs(varyBar(tmp, lane, b, gen)) : varyBar(tmp, lane, b, gen);
          varyActive[lane] = true;
        } else {
          varyActive[lane] = false;
        }
      }
      if (arpWas && !varyActive[2] && sv.arp && sv.arp.length > 0 && rowAt(sv.arp, b * 17) === '.') {
        var total = sv.chords.length * 16, restored = 0;
        for (var back = 1; back <= total; back++) {
          var ps = ((b * 16 - back) % total + total) % total, ch = rowAt(sv.arp, ps + idiv(ps, 16));
          if (ch === '-') { restored = 0; break; }
          if (ch >= '2' && ch <= '4') { restored = +ch; break; }
        }
        st.ar = restored;
      }
    }
    function activeAt(sv, lane, i, stepInBar, hv) {
      if (hv && varyActive[lane]) return varyBuf[lane].charAt(stepInBar);
      return rowAt(sv[LANES[lane]] || '', i);
    }
    function activeRun(sv, lane, i, stepInBar, hv) {
      if (hv && varyActive[lane]) {
        var r = 1;
        runLast = varyBuf[lane].charAt(stepInBar);
        for (var j = stepInBar + 1; j < 16; j++) { var vc = varyBuf[lane].charAt(j); if (vc === '.' || vc === '~') { r++; runLast = vc; } else break; }
        return r;
      }
      return rowRun(sv[LANES[lane]] || '', i);
    }
    function cueStep() {
      var ct = dyn.cueTune, nb = clamp(ct.chords.length, 1, 8), s = dyn.cueS;
      if (s >= nb * 16) s = 0;
      if (s + 1 >= nb * 16) dyn.cueDone = true;
      dyn.cueS = (s + 1) % (nb * 16);
      var b = idiv(s, 16), i = s + b;
      refreshFilters(ct, ct);
      var md = effMode(ct.mode), k = clamp(ct.key, 0, 11);
      var c = clamp((ct.chords.charCodeAt(b) || 48) - 48, 0, 6);
      var tm = (k >= 6 ? 48 + k : 60 + k) + dyn.keyShift;
      var bm = 36 + k + dyn.keyShift;
      var lch = rowAt(ct.lead || '', i), lrun = rowRun(ct.lead || '', i);
      leadStep(ct, ct, lch, md, tm, lrun, runLast);
      var bch = rowAt(ct.bass || '', i), boff = bch === 'r' ? 0 : bch === 't' ? 2 : bch === 'f' ? 4 : bch === 'o' ? 7 : -1;
      if (boff >= 0) { var bf = hz(bm + deg(md, c + boff)); toneLane(1, bassW(ct, ct), bassV(ct, ct), bf, bf, ms(rowRun(ct.bass || '', i)), dryW(ct, ct), dryV(ct, ct)); }
      var ach = rowAt(ct.arp || '', i);
      if (ach === '-') dyn.cueAr = 0;
      if (ach >= '2' && ach <= '4') dyn.cueAr = +ach;
      if (dyn.cueAr > 0) {
        dyn.cueA0 = hz(tm + deg(md, c)); dyn.cueA1 = hz(tm + deg(md, c + 2)); dyn.cueA2 = hz(tm + deg(md, c + 4));
        if (st.q === 0) cueArpNote(0);
      }
      if (st.q === 0) {
        var dr = varyDrumBits(rowAt(ct.drums || '', i));
        if (dr > 0) {
          if ((dr & 1) !== 0) toneLane(3, 2, 12, 140, 45, 80);
          if ((dr & 2) !== 0) toneLane(3, 4, 9, 1400, 500, 90);
          if ((dr & 4) !== 0) toneLane(3, 4, 4, 9000, 9000, 25);
        }
      }
    }
    return {
      state: st,
      dyn: dyn,
      call: function (frame, T) {
        if (!T) return [];
        curT = T;
        if (frame === st.f) return [];
        var sig = tuneSig(T);
        if (!st.id) {
          st.id = T.id;
          lastSig = sig;
          if (!dyn.manualSec && T.order && T.order.length) dyn.curSec = Math.max(0, secIndexOf(T, T.order[0].sec));
        } else if (T.id !== st.id) {
          st.id = T.id; st.s = 0; st.k = 0; st.ar = 0;
          barCount = 0;
          resetDyn();
          lastSig = sig;
          if (T.order && T.order.length) dyn.curSec = Math.max(0, secIndexOf(T, T.order[0].sec));
        } else if (sig !== lastSig) {
          varyBarIdx = -1; varyB = -1; lastSig = sig;
          var maxS = (T.sections ? T.sections.length : 0);
          if (dyn.curSec > maxS) dyn.curSec = 0;
          if (T.order && dyn.orderIdx >= T.order.length) { dyn.orderIdx = 0; dyn.secBarsDone = 0; }
        }
        st.f = frame;
        if (dyn.cueActive && dyn.cueDone && dyn.cueK === 0) {
          dyn.cueActive = false; dyn.cueDone = false;
          if (!dyn.cueHadMain) return [];
          st.k = 0; st.ar = 0; resetLead();
        }
        out.length = 0;
        if (dyn.cueActive) {
          var ctps = clamp(dyn.cueTune.tps, 2, 30);
          st.tps = ctps;
          if (st.q > 0) st.q--;
          var ckk = dyn.cueK % ctps;
          dyn.cueK = (ckk + 1) % ctps;
          if (ckk === 0) cueStep();
          else if (dyn.cueAr > 0 && st.q === 0 && ckk % dyn.cueAr === 0 && ckk + dyn.cueAr <= ctps) cueArpNote(idiv(ckk, dyn.cueAr));
          return out.slice();
        }
        var tps = effTps(T);
        st.tps = tps;
        if (st.q > 0) st.q--;
        var kk = st.k % tps;
        st.k = (kk + 1) % tps;
        if (kk !== 0) {
          if (st.ar > 0 && st.q === 0 && kk % st.ar === 0 && kk + st.ar <= tps) arpNote(idiv(kk, st.ar));
          return out.slice();
        }
        if (st.s % 16 === 0) {
          if (dyn.cuePending) {
            dyn.cuePending = false; dyn.cueActive = true; dyn.cueDone = false;
            dyn.cueS = 0; dyn.cueAr = 0; resetLead(); dyn.cueK = 1 % clamp(dyn.cueTune.tps, 2, 30);
            st.tps = clamp(dyn.cueTune.tps, 2, 30);
            cueStep();
            return out.slice();
          }
          if (dyn.queuedTune) {
            T = dyn.queuedTune;
            dyn.swappedTune = T;
            dyn.queuedTune = null;
            st.id = T.id;
            lastSig = tuneSig(T);
            dyn.curSec = (T.order && T.order.length) ? Math.max(0, secIndexOf(T, T.order[0].sec)) : 0;
            dyn.pendingSec = -1; dyn.manualSec = false; dyn.orderIdx = 0; dyn.secBarsDone = 0; resetLead();
            st.s = 0; st.ar = 0; barCount = 0; varyBarIdx = -1; varyB = -1; varyActive = [false, false, false, false];
          } else if (dyn.pendingSec >= 0) {
            dyn.curSec = dyn.pendingSec <= (T.sections ? T.sections.length : 0) ? dyn.pendingSec : 0;
            dyn.pendingSec = -1; st.s = 0; st.ar = 0; dyn.secBarsDone = 0; varyBarIdx = -1; varyB = -1;
          } else if (!dyn.manualSec && T.order && T.order.length && dyn.secBarsDone > 0) {
            var oe = T.order[dyn.orderIdx];
            var curView0 = secViewOf(T, dyn.curSec);
            var tgt = oe.bars > 0 ? oe.bars : curView0.chords.length;
            if (dyn.secBarsDone >= tgt) {
              dyn.orderIdx = (dyn.orderIdx + 1) % T.order.length;
              var nextIdx = secIndexOf(T, T.order[dyn.orderIdx].sec);
              dyn.curSec = nextIdx >= 0 ? nextIdx : 0;
              dyn.secBarsDone = 0; st.s = 0; st.ar = 0; varyBarIdx = -1; varyB = -1;
            }
          }
          st.tps = effTps(T);
        }
        var sv = secViewOf(T, dyn.curSec);
        refreshFilters(sv, T);
        var nb = clamp(sv.chords.length, 1, 8), s = st.s;
        if (s >= nb * 16) s = 0;
        st.s = (s + 1) % (nb * 16);
        var b = idiv(s, 16), stepInBar = s % 16, curBar = barCount;
        if (stepInBar === 15) { barCount++; dyn.secBarsDone++; }
        var hv = effHasVary(sv);
        if (hv && (varyBarIdx !== curBar || varyB !== b)) refreshVary(T, sv, b, curBar);
        else if (!hv) { varyBarIdx = curBar; varyB = b; varyActive = [false, false, false, false]; varyBuf = ['', '', '', '']; }
        var i = s + b, md = effMode(sv.mode), k = clamp(sv.key, 0, 11);
        var c = clamp((sv.chords.charCodeAt(b) || 48) - 48, 0, 6);
        var tm = (k >= 6 ? 48 + k : 60 + k) + dyn.keyShift;
        var bm = 36 + k + dyn.keyShift;
        var lch = activeAt(sv, 0, i, stepInBar, hv), lrun = activeRun(sv, 0, i, stepInBar, hv);
        leadStep(T, sv, lch, md, tm, lrun, runLast);
        var bch = activeAt(sv, 1, i, stepInBar, hv), boff = bch === 'r' ? 0 : bch === 't' ? 2 : bch === 'f' ? 4 : bch === 'o' ? 7 : -1;
        if (boff >= 0) { var bf = hz(bm + deg(md, c + boff)); toneLane(1, bassW(sv, T), bassV(sv, T), bf, bf, ms(activeRun(sv, 1, i, stepInBar, hv)), dryW(sv, T), dryV(sv, T)); }
        var ach = activeAt(sv, 2, i, stepInBar, hv);
        if (ach === '-') st.ar = 0;
        if (ach >= '2' && ach <= '4') st.ar = +ach;
        if (st.ar > 0) {
          st.a0 = hz(tm + deg(md, c)); st.a1 = hz(tm + deg(md, c + 2)); st.a2 = hz(tm + deg(md, c + 4));
          if (st.q === 0) arpNote(0);
        }
        if (st.q === 0) {
          var dr = varyDrumBits(activeAt(sv, 3, i, stepInBar, hv));
          if (dr > 0) {
            if ((dr & 1) !== 0) toneLane(3, 2, 12, 140, 45, 80);
            if ((dr & 2) !== 0) toneLane(3, 4, 9, 1400, 500, 90);
            if ((dr & 4) !== 0) toneLane(3, 4, 4, 9000, 9000, 25);
          }
        }
        return out.slice();
      },
      sfx: base.sfx,
      quiet: base.quiet,
      duck: function (ms) {
        var n = idiv(clamp(Math.trunc(ms || 0), 0, 10000) * 3, 50) + 1;
        if (n > st.q) st.q = n;
      },
      varyState: function () {
        return {
          barCount: varyBarIdx >= 0 ? varyBarIdx : barCount,
          bar: varyB >= 0 ? varyB : 0,
          active: varyActive.slice(),
          rows: [
            varyActive[0] ? varyBuf[0] : '',
            varyActive[1] ? varyBuf[1] : '',
            varyActive[2] ? varyBuf[2] : '',
            varyActive[3] ? varyBuf[3] : ''
          ]
        };
      },
      volume: base.volume,
      resetDyn: resetDyn,
      laneVol: function (lane, vol) {
        var vv = vol < 0 ? 15 : clamp(Math.trunc(vol), 0, 15);
        if (lane === -1) { for (var l = 0; l < 4; l++) dyn.laneVol[l] = vv; }
        else if (lane >= 0 && lane < 4) dyn.laneVol[lane] = vv;
      },
      // music_filter(lane, cut, res) (console_music.inc n_music_filter): lane -1 is all three, (lane, 0, 0) off, a negative cut
      // gives the lane back to the tune's line, else that cut and res on each section's own filter (a howl when it has none)
      filter: function (lane, cut, res) {
        for (var l = 0; l < 3; l++) {
          if (lane !== -1 && lane !== l) continue;
          if (cut < 0) { dyn.foSet[l] = false; dyn.fo[l] = null; }
          else if (cut === 0 && res === 0) { dyn.foSet[l] = true; dyn.fo[l] = null; }
          else { dyn.foSet[l] = true; dyn.fo[l] = { cut: clamp(Math.trunc(cut), 20, 20000), res: clamp(Math.trunc(res), 0, 15) }; }
        }
        var v2 = curView();
        if (curT || dyn.cueActive) refreshFilters(v2[0], v2[1]);
      },
      // ec_audio_filters(): 3 rows of 8 ints (type, cut, res, env, dec, drive, key, 0); zero for a lane with no filter
      filters: function (on) {
        var t = [];
        for (var l = 0; l < 3; l++) {
          var f = (on === false) ? null : dyn.cur[l];
          t.push(f ? f.type : 0, f ? f.cut : 0, f ? f.res : 0, f ? f.env : 0, f ? f.dec : 0, f ? f.drive : 0, f ? f.key : 0, 0);
        }
        return t;
      },
      tempo: function (tps) { dyn.tpsOvr = tps <= 0 ? 0 : clamp(Math.trunc(tps), 2, 30); },
      transpose: function (semi, mode) {
        dyn.keyShift = clamp(Math.trunc(semi), -24, 24);
        dyn.modeOvr = (mode >= 0 && mode <= 7) ? Math.trunc(mode) : -1;
        varyBarIdx = -1;
      },
      setVary: function (lane, every, forBars, modeSeed, tuneName) {
        if (lane < 0 || lane > 3) return;
        if (every < 0) dyn.varyOvr[lane] = null;
        else if (every === 0) dyn.varyOvr[lane] = { lane: lane, every: 0, forBars: 0, mode: 0, seed: 0, hasSeed: false };
        else {
          var ms0 = Math.trunc(modeSeed);
          var hasSd = ms0 >= 8;
          var md0 = hasSd ? clamp(ms0 & 7, 0, 4) : clamp(ms0, 0, 4);
          var sd0 = hasSd ? clamp((ms0 >> 3) - 1, 0, 9999) : varyFnvName(tuneName || '');
          dyn.varyOvr[lane] = {
            lane: lane, every: clamp(Math.trunc(every), 1, 64), forBars: clamp(Math.trunc(forBars), 0, 64),
            mode: md0, seed: sd0, hasSeed: hasSd
          };
        }
        varyBarIdx = -1;
      },
      section: function (T, name, quantized) {
        if (!name) { dyn.manualSec = false; dyn.pendingSec = -1; return true; }
        var target = secIndexOf(T, name);
        if (target < 0) return false;
        dyn.manualSec = true;
        if (quantized) {
          dyn.pendingSec = (target === dyn.curSec) ? -1 : target;
          return true;
        }
        dyn.pendingSec = -1;
        if (target !== dyn.curSec) {
          dyn.curSec = target;
          var nb = secViewOf(T, target).chords.length;
          st.s = nb > 0 ? (st.s % (nb * 16)) : 0;
          dyn.secBarsDone = 0; varyBarIdx = -1; varyB = -1;
        }
        return true;
      },
      queue: function (T) { dyn.queuedTune = T; },
      cue: function (T, hasMain, quantized) {
        dyn.cueTune = T; dyn.cueHadMain = !!hasMain;
        if (!hasMain || !quantized) {
          dyn.cuePending = false; dyn.cueActive = true; dyn.cueDone = false;
          dyn.cueS = 0; dyn.cueK = 0; dyn.cueAr = 0; resetLead();
        } else {
          dyn.cuePending = true;
        }
      }
    };
  }

  // simulate(tune, ticks) -> [{t, ev}] for the ticks that queue something; a fresh player calls the tune on frames 1..ticks
  function simulate(tune, ticks) {
    var needsVary = !!(tune && ((tune.vary && tune.vary.length) || (tune.sections && tune.sections.length) || (tune.order && tune.order.length) ||
      tune.glide !== undefined || tune.bw !== undefined || tune.dw !== undefined || !!tune.flt || (typeof tune.lead === 'string' && tune.lead.indexOf('~') >= 0)));
    var P = needsVary ? createVaryPlayer() : createPlayer(), out = [];
    for (var t = 1; t <= ticks; t++) {
      var ev = P.call(t, tune);
      if (ev.length) out.push({ t: t, ev: ev });
    }
    return out;
  }

  // the voice model (2.5): a record queued on tick t starts at t / 60 + 0.012 s and ends at start + ms / 1000 + 0.02 s;
  // a voice is sounding at a new start time st when its end is later than st + 0.001.
  function scanVoices(sim, limit) {
    var active = [], max = 0, maxAt = null, over = null;
    for (var a = 0; a < sim.length; a++) {
      var rec = sim[a], st = rec.t / 60 + 0.012;
      for (var b = 0; b < rec.ev.length; b++) {
        var e = rec.ev[b];
        var keep = [];
        for (var i = 0; i < active.length; i++) if (active[i].end > st + 0.001) keep.push(active[i]);
        active = keep;
        // plan_MUSIC_SLIDE 5.2: a HOLD voice sounds to ms + 60 ms, then 30 ms of release and the 20 ms tail; a SLIDE that
        // continues a live same-wave HOLD voice extends it instead of adding one
        var wv = e[0] & 7, holdF = (e[0] & 8) !== 0, cont = null;
        if ((e[0] & 16) !== 0) {
          for (var ci = 0; ci < active.length; ci++) if (active[ci].holdEnd !== undefined && active[ci].holdEnd > st && active[ci].wave === wv) { cont = active[ci]; break; }
        }
        var vend = holdF ? st + e[3] / 1000 + 0.06 + 0.03 + 0.02 : st + e[3] / 1000 + 0.02;
        if (cont) {
          cont.end = vend; cont.ev = e; cont.holdEnd = holdF ? st + e[3] / 1000 + 0.06 : undefined;
          active.splice(active.indexOf(cont), 1); active.push(cont);
          continue;
        }
        active.push({ t: rec.t, ev: e, end: vend, wave: wv, holdEnd: holdF ? st + e[3] / 1000 + 0.06 : undefined });
        if (active.length > max) { max = active.length; maxAt = { t: rec.t, n: active.length }; }
        if (limit !== undefined && !over && active.length > limit) over = { t: rec.t, n: active.length, evs: active.slice() };
      }
    }
    return { max: max, at: maxAt, over: over };
  }
  function voices(sim) { var r = scanVoices(sim); return { max: r.max, at: r.at }; }

  // ---- row rules (2.2) and validation -----------------------------------------------------------------------
  var ROW_SET = [
    /^[0-9a-e.~\-]$/, /^[rtfo.\-]$/, /^[234.\-]$/, /^[0-7.]$/, /^[0-6]$/
  ];
  var ROW_HELP = [
    'is not a degree (use 0-9, a-e, ., ~ or -)', 'is not a bass note (use r, t, f, o, . or -)',
    'is not an arpeggio code (use 2, 3, 4, . or -)', 'is not a drum code (use 1-7, . or 0)', 'is not a chord (use 0-6)'
  ];
  var T26 = "'~' must follow a note or its holds (it slurs that note into the next)";
  var T27 = "'~' must come right before a note (the note it slides into)";
  // plan_MUSIC_SLIDE 3.1: the first '~' of a lead row that breaks V1 (a note and at most 14 holds before it, over '.' and '|' only)
  // or V2 (a degree right after it, '|' skipped, the row's first step after its end): {k, msg} or null
  function slurFault(row) {
    function isDeg(c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'e'); }
    for (var k = 0; k < row.length; k++) {
      if (row.charAt(k) !== '~') continue;
      var v1 = false, dist = 1;
      for (var j = k - 1; j >= 0 && dist <= 15; j--) {
        var c = row.charAt(j);
        if (c === '|') continue;
        if (isDeg(c)) { v1 = true; break; }
        if (c !== '.') break;
        dist++;
      }
      if (!v1) return { k: k, msg: T26 };
      var n = k + 1;
      while (n < row.length && row.charAt(n) === '|') n++;
      if (n >= row.length) n = 0;
      if (!isDeg(row.charAt(n))) return { k: k, msg: T27 };
    }
    return null;
  }
  // plan_MUSIC_SLIDE 6.2: makes every '~' that breaks V1/V2 a plain hold (an edit that erased a note must not leave a dangling slur)
  function fixSlurRow(row) {
    if (typeof row !== 'string' || row.indexOf('~') < 0) return row;
    for (var guard = 0; guard < 256; guard++) {
      var f = slurFault(row);
      if (!f) break;
      row = row.slice(0, f.k) + '.' + row.slice(f.k + 1);
    }
    return row;
  }
  function fixSlides(tune) {
    var t = clone(tune);
    t.lead = fixSlurRow(t.lead);
    if (t.sections) for (var i = 0; i < t.sections.length; i++) t.sections[i].lead = fixSlurRow(t.sections[i].lead);
    return t;
  }
  function showCh(c) { return (c === '\n') ? '\\n' : c; }
  // validate(tune) -> [{lane, col, msg}]; empty when valid. A tune that validates is accepted by the core parser.
  function validate(tune) {
    var errs = [];
    function num(lane, v, lo, hi, label) {
      if (!isInt(v) || v < lo || v > hi) errs.push({ lane: lane, col: -1, msg: label + ' must be a whole number from ' + lo + ' to ' + hi });
    }
    if (typeof tune.name !== 'string' || !NAME_RE.test(tune.name)) {
      errs.push({ lane: 'name', col: -1, msg: 'Name must be a lowercase letter then up to 23 lowercase letters, digits or _' });
    }
    num('tps', tune.tps, 2, 30, 'Ticks per step');
    num('key', tune.key, 0, 11, 'Key');
    num('mode', tune.mode, 0, 7, 'Mode');
    num('lw', tune.lw, 0, 3, 'Lead wave');
    num('lv', tune.lv, 1, 15, 'Lead volume');
    if (tune.glide !== undefined) num('glide', tune.glide, 0, 1000, 'Glide');
    if (tune.bw !== undefined) { num('bw', tune.bw, 0, 3, 'Bass wave'); num('bv', tune.bv, 1, 15, 'Bass volume'); }
    if (tune.dw !== undefined) { num('dw', tune.dw, 0, 3, 'Fallback wave'); num('dv', tune.dv, 1, 15, 'Fallback volume'); }
    function validateFlt(flt, prefix) {
      if (flt === undefined) return;
      if (!Array.isArray(flt) || flt.length !== 3) { errs.push({ lane: 'filter', col: -1, msg: prefix + 'Filters must be a list of 3 (lead, bass, arp)' }); return; }
      for (var fi = 0; fi < 3; fi++) {
        var f = flt[fi];
        if (f === null || f === undefined) continue;
        var fp = prefix + 'Filter ' + FILTER_LANES[fi] + ': ';
        if (!isInt(f.type) || f.type < 1 || f.type > 8) errs.push({ lane: 'filter', col: -1, msg: fp + 'type must be 1..8' });
        if (!isInt(f.cut) || f.cut < 20 || f.cut > 20000) errs.push({ lane: 'filter', col: -1, msg: fp + 'cut must be 20..20000' });
        if (!isInt(f.res) || f.res < 0 || f.res > 15) errs.push({ lane: 'filter', col: -1, msg: fp + 'res must be 0..15' });
        if (!isInt(f.env) || f.env < 0 || f.env > 15) errs.push({ lane: 'filter', col: -1, msg: fp + 'env must be 0..15' });
        if (!isInt(f.dec) || f.dec < 1 || f.dec > 5000) errs.push({ lane: 'filter', col: -1, msg: fp + 'dec must be 1..5000' });
        if (!isInt(f.drive) || f.drive < 0 || f.drive > 15) errs.push({ lane: 'filter', col: -1, msg: fp + 'drive must be 0..15' });
        if (!isInt(f.key) || f.key < 0 || f.key > 15) errs.push({ lane: 'filter', col: -1, msg: fp + 'key must be 0..15' });
      }
    }
    validateFlt(tune.flt, '');
    // header fields (they never change playback, but print writes them)
    if (!isInt(tune.seed) || tune.seed < 0 || tune.seed > 999999) errs.push({ lane: 'seed', col: -1, msg: 'Seed must be a whole number from 0 to 999999' });
    var rl = tune.rolls, rok = Array.isArray(rl) && rl.length === 5;
    for (var r = 0; rok && r < 5; r++) if (!isInt(rl[r]) || rl[r] < 0 || rl[r] > 999) rok = false;
    if (!rok) errs.push({ lane: 'rolls', col: -1, msg: 'Re-roll counters must be five whole numbers from 0 to 999' });
    var moodOk = false;
    for (var m = 0; m < MOODS.length; m++) if (MOODS[m].name === tune.mood) moodOk = true;
    if (!moodOk) errs.push({ lane: 'mood', col: -1, msg: 'Mood must be one of calm, tense, upbeat, wistful' });
    if (!isInt(tune.gen) || tune.gen < 0 || tune.gen > 99) errs.push({ lane: 'gen', col: -1, msg: 'Generator version must be a whole number from 0 to 99' });
    // rows
    var bars = (typeof tune.chords === 'string') ? tune.chords.length : 0;
    var barsOk = bars >= 1 && bars <= 8;
    if (!barsOk) errs.push({ lane: 4, col: Math.min(bars, 8), msg: 'Chords: need 1 to 8 chords, one per bar' });
    for (var lane = 0; lane < 5; lane++) {
      var row = tune[LANES[lane]];
      if (typeof row !== 'string') { errs.push({ lane: lane, col: 0, msg: LANE_TITLES[lane] + ': the row is missing' }); continue; }
      if (lane < 4 && barsOk && row.length !== bars * 17 - 1) {
        errs.push({ lane: lane, col: Math.min(row.length, bars * 17 - 1), msg: LANE_TITLES[lane] + ': the row has ' + row.length + ' characters, need ' + (bars * 17 - 1) + ' for ' + bars + (bars === 1 ? ' bar' : ' bars') });
      }
      for (var i = 0; i < row.length; i++) {
        var c = row.charAt(i), where;
        if (lane === 4) where = LANE_TITLES[lane] + ', bar ' + (i + 1);
        else where = LANE_TITLES[lane] + ', bar ' + (idiv(i, 17) + 1) + ' step ' + (i % 17 + 1);
        if (lane < 4 && i % 17 === 16) {
          if (c !== '|') errs.push({ lane: lane, col: i, msg: where + ": expected '|' between bars, found '" + showCh(c) + "'" });
          continue;
        }
        if (!ROW_SET[lane].test(c)) errs.push({ lane: lane, col: i, msg: where + ": '" + showCh(c) + "' " + ROW_HELP[lane] });
      }
      if (lane === 0 && row.indexOf('~') >= 0 && !errs.some(function (e) { return e.lane === 0 && e.col >= 0; })) {
        var sfault = slurFault(row);
        if (sfault) errs.push({ lane: 0, col: sfault.k, msg: LANE_TITLES[0] + ', bar ' + (idiv(sfault.k, 17) + 1) + ' step ' + (sfault.k % 17 + 1) + ': ' + sfault.msg });
      }
    }
    function validateVaryList(list, prefix) {
      if (!Array.isArray(list) || list.length > 4) {
        errs.push({ lane: 'vary', col: -1, msg: prefix + 'Vary must be a list of at most 4 rules' });
        return;
      }
      var seenV = [false, false, false, false];
      for (var vi = 0; vi < list.length; vi++) {
        var vr = list[vi];
        if (!vr || !isInt(vr.lane) || vr.lane < 0 || vr.lane > 3) {
          errs.push({ lane: 'vary', col: -1, msg: prefix + 'Vary lane must be lead, bass, arp or drums' });
          continue;
        }
        if (seenV[vr.lane]) errs.push({ lane: 'vary', col: -1, msg: prefix + 'Vary ' + LANES[vr.lane] + ' is given twice' });
        seenV[vr.lane] = true;
        if (!isInt(vr.every) || vr.every < 1 || vr.every > 64) errs.push({ lane: 'vary', col: -1, msg: prefix + 'Vary every must be 1..64' });
        if (vr.forBars !== undefined && (!isInt(vr.forBars) || vr.forBars < 0 || vr.forBars > 64)) errs.push({ lane: 'vary', col: -1, msg: prefix + 'Vary for must be 0..64' });
        if (vr.mode !== undefined && (!isInt(vr.mode) || vr.mode < 0 || vr.mode > 4)) errs.push({ lane: 'vary', col: -1, msg: prefix + 'Vary mode must be 0..4' });
        if (vr.seed !== undefined && (!isInt(vr.seed) || vr.seed < 0 || vr.seed > 9999)) errs.push({ lane: 'vary', col: -1, msg: prefix + 'Vary seed must be 0..9999' });
      }
    }
    if (tune.vary !== undefined) validateVaryList(tune.vary, '');
    if (tune.sections !== undefined) {
      if (!Array.isArray(tune.sections) || tune.sections.length > 4) {
        errs.push({ lane: 'sections', col: -1, msg: 'Sections must be a list of at most 4 sections' });
      } else {
        var secSeen = { main: true };
        for (var si = 0; si < tune.sections.length; si++) {
          var sc = tune.sections[si], pfx = 'Section ' + ((sc && sc.name) || si) + ': ';
          if (!sc || typeof sc.name !== 'string' || !SEC_NAME_RE.test(sc.name) || sc.name === 'main') {
            errs.push({ lane: 'sections', col: -1, msg: pfx + 'Section name must be lowercase 1..16 chars and not main' });
            continue;
          }
          if (secSeen[sc.name]) errs.push({ lane: 'sections', col: -1, msg: 'Section ' + sc.name + ' is given twice' });
          secSeen[sc.name] = true;
          num('sections', sc.tps, 2, 30, pfx + 'Ticks per step');
          num('sections', sc.key, 0, 11, pfx + 'Key');
          num('sections', sc.mode, 0, 7, pfx + 'Mode');
          num('sections', sc.lw, 0, 3, pfx + 'Lead wave');
          num('sections', sc.lv, 1, 15, pfx + 'Lead volume');
          if (sc.glide !== undefined) num('sections', sc.glide, 0, 1000, pfx + 'Glide');
          if (sc.bw !== undefined) { num('sections', sc.bw, 0, 3, pfx + 'Bass wave'); num('sections', sc.bv, 1, 15, pfx + 'Bass volume'); }
          if (sc.dw !== undefined) { num('sections', sc.dw, 0, 3, pfx + 'Fallback wave'); num('sections', sc.dv, 1, 15, pfx + 'Fallback volume'); }
          validateFlt(sc.flt, pfx);
          var sb = (typeof sc.chords === 'string') ? sc.chords.length : 0;
          if (sb < 1 || sb > 8) errs.push({ lane: 'sections', col: -1, msg: pfx + 'Chords need 1 to 8 chords' });
          for (var sl = 0; sl < 5; sl++) {
            var srow = sc[LANES[sl]];
            if (typeof srow !== 'string') continue;
            if (sl < 4 && sb >= 1 && sb <= 8 && srow.length > 0 && srow.length !== sb * 17 - 1) {
              errs.push({ lane: 'sections', col: -1, msg: pfx + LANE_TITLES[sl] + ' has ' + srow.length + ' characters, need ' + (sb * 17 - 1) });
            }
            for (var sj = 0; sj < srow.length; sj++) {
              var ch2 = srow.charAt(sj);
              if (sl < 4 && sj % 17 === 16) {
                if (ch2 !== '|') errs.push({ lane: 'sections', col: -1, msg: pfx + LANE_TITLES[sl] + ": expected '|'" });
                continue;
              }
              if (!ROW_SET[sl].test(ch2)) errs.push({ lane: 'sections', col: -1, msg: pfx + LANE_TITLES[sl] + ": '" + showCh(ch2) + "' " + ROW_HELP[sl] });
            }
            if (sl === 0 && srow.length === sb * 17 - 1 && srow.indexOf('~') >= 0) {
              var sfault2 = slurFault(srow);
              if (sfault2) errs.push({ lane: 'sections', col: -1, msg: pfx + LANE_TITLES[0] + ', bar ' + (idiv(sfault2.k, 17) + 1) + ' step ' + (sfault2.k % 17 + 1) + ': ' + sfault2.msg });
            }
          }
          if (sc.vary !== undefined) validateVaryList(sc.vary, pfx);
        }
      }
    }
    if (tune.order !== undefined) {
      if (!Array.isArray(tune.order) || tune.order.length > 15) {
        errs.push({ lane: 'order', col: -1, msg: 'Order must have at most 15 entries' });
      } else {
        var validSec = { main: true };
        if (Array.isArray(tune.sections)) for (var k2 = 0; k2 < tune.sections.length; k2++) if (tune.sections[k2]) validSec[tune.sections[k2].name] = true;
        for (var oi = 0; oi < tune.order.length; oi++) {
          var oe = tune.order[oi];
          if (!oe || !validSec[oe.sec]) errs.push({ lane: 'order', col: -1, msg: "Order: unknown section '" + (oe && oe.sec) + "'" });
          if (oe && oe.bars !== undefined && oe.bars !== 0 && (!isInt(oe.bars) || oe.bars < 1 || oe.bars > 64)) {
            errs.push({ lane: 'order', col: -1, msg: 'Order bars must be 0 or 1..64' });
          }
        }
      }
    }
    return errs;
  }

  // ---- the core parser in JS (2.3): the same acceptance and, on rejection, the core's log line ---------------
  // The core works on bytes, so this does too: a string is encoded as UTF-8 first (a Uint8Array or an array of
  // byte values is taken as it is). It returns {tune, error, errLine}: error is the core's line without its
  // 'music: ' prefix, errLine the 1-based text line the error names (0 when the line has no number).
  function utf8(str) {
    var b = [], i, c, d;
    for (i = 0; i < str.length; i++) {
      c = str.charCodeAt(i);
      if (c >= 0xD800 && c < 0xDC00 && i + 1 < str.length && (d = str.charCodeAt(i + 1)) >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); i++; }
      if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;              // a lone surrogate: U+FFFD, as TextEncoder does
      if (c < 128) b.push(c);
      else if (c < 0x800) b.push(0xC0 | (c >> 6), 0x80 | (c & 63));
      else if (c < 0x10000) b.push(0xE0 | (c >> 12), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
      else b.push(0xF0 | (c >> 18), 0x80 | ((c >> 12) & 63), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
    }
    return b;
  }
  var HDR_WORDS = ['tps', 'key', 'mode', 'lead', 'bass', 'glide'];
  // the filter line (plan_FILTER_LAB 6.1): types in the core's order (type = index + 1), the words and their ranges
  var FILTER_TYPES = ['howl', 'howl_hp', 'howl_late', 'cascade', 'cascade12', 'prism', 'prism_bp', 'squelch'];
  var FILTER_LANES = ['lead', 'bass', 'arp'];
  // Starting points for the Music tool's filter row (plan_FILTER_LAB 6.1, plan_MUSIC_SLIDE 18.6); the bass ones want a saw or square bass
  var FILTER_PRESETS = [
    { label: 'Bass pluck', lane: 1, type: 1, cut: 250, res: 6, env: 7, dec: 170, drive: 5, key: 3, bass: 3 },
    { label: 'Bass growl', lane: 1, type: 8, cut: 230, res: 12, env: 9, dec: 140, drive: 8, key: 0, bass: 3 },
    { label: 'Bass dark', lane: 1, type: 1, cut: 200, res: 3, env: 0, dec: 200, drive: 2, key: 0, bass: 3 },
    { label: 'Lead soft', lane: 0, type: 1, cut: 2500, res: 2, env: 0, dec: 200, drive: 0, key: 0 },
    { label: 'Lead muffled', lane: 0, type: 1, cut: 700, res: 3, env: 0, dec: 200, drive: 0, key: 4 },
    { label: 'Lead moan', lane: 0, type: 1, cut: 900, res: 8, env: 12, dec: 420, drive: 0, key: 2 },
    { label: 'Lead wah', lane: 0, type: 4, cut: 800, res: 9, env: 10, dec: 260, drive: 2, key: 0 },
    { label: 'Arp shimmer', lane: 2, type: 6, cut: 1500, res: 5, env: 0, dec: 200, drive: 0, key: 6 },
    { label: 'Arp pluck', lane: 2, type: 1, cut: 1800, res: 5, env: 8, dec: 120, drive: 0, key: 8 }
  ];
  var FILTER_DEFAULT = { cut: 1000, res: 0, env: 0, dec: 200, drive: 0, key: 0 };
  var LANE_SETS = ['0123456789abcde.~-', 'rtfo.-', '234.-', '01234567.'];
  // What the engine plays and this tool has no knob for is kept as it stands, in x of the tune and of a section: { padw: 'saw 6' (the head's word), pad: the row, mix: [its lines
  // reverb, send, glue and duck] }. It is read, checked as the core does it, printed again, and never changed (only the pad row grows or shrinks with the bars).
  var GLUES = ['off', 'gentle', 'warm', 'punch'], SEND_LANES = ['lead', 'bass', 'arp', 'pad', 'drums'], PAD_SET = '0123456c.-', PAD_HELP = 'is not a pad chord (use 0-6, c, . or -)';
  var BAD_NAME = 'the name must be a lowercase letter then up to 23 letters, digits or _';
  function hex2(v) { return (v < 16 ? '0' : '') + v.toString(16); }
  // a byte as the log shows it: 'x' for a printable one, byte 0xHH for any other
  function echoByte(c) { return (c >= 32 && c < 127) ? "'" + String.fromCharCode(c) + "'" : 'byte 0x' + hex2(c); }

  function parseText(text) {
    var p = (typeof text === 'string') ? utf8(text) : Array.prototype.slice.call(text), len = p.length;
    function rej(msg, line) { return { tune: null, error: msg, errLine: line || 0 }; }
    function failAt(line, what) { return rej('line ' + line + ': ' + what, line); }
    if (len === 0) return rej('empty tune');
    if (len > 4096) return rej('tune too large (max 4096 bytes)');
    function word(t, s) {
      if (t.b - t.a !== s.length) return false;
      for (var i = 0; i < s.length; i++) if (p[t.a + i] !== s.charCodeAt(i)) return false;
      return true;
    }
    function num(t) {   // a plain decimal of 1 to 4 digits, or -1
      var n = t.b - t.a;
      if (n < 1 || n > 4) return -1;
      var v = 0;
      for (var i = 0; i < n; i++) { var c = p[t.a + i]; if (c < 48 || c > 57) return -1; v = v * 10 + (c - 48); }
      return v;
    }
    function pick(t, names, n) {   // a name of the table, or its index as digits
      for (var i = 0; i < n; i++) if (word(t, names[i])) return i;
      var v = num(t);
      return (v >= 0 && v < n) ? v : -1;
    }
    function isLowerWord(t, maxLen) {
      var n = t.b - t.a;
      if (n < 1 || n > maxLen || !(p[t.a] >= 97 && p[t.a] <= 122)) return false;
      for (var ii = t.a; ii < t.b; ii++) {
        var ch = p[ii];
        if (!((ch >= 97 && ch <= 122) || (ch >= 48 && ch <= 57) || ch === 95)) return false;
      }
      return true;
    }
    function num5(t) {   // a plain decimal of 1 to 5 digits, or -1 (the filter's cut goes to 20000)
      var n = t.b - t.a;
      if (n < 1 || n > 5) return -1;
      var v = 0;
      for (var i = 0; i < n; i++) { var c = p[t.a + i]; if (c < 48 || c > 57) return -1; v = v * 10 + (c - 48); }
      return v;
    }
    function strOf(t) { return String.fromCharCode.apply(null, p.slice(t.a, t.b)); }
    function parseHeadOpts(tk, from, kind, obj, lineNum) {
      for (var kk = from; kk < tk.length;) {
        if (kk + 1 >= tk.length) return failAt(lineNum, 'a ' + kind + ' word needs a value');
        if (word(tk[kk], 'tps')) {
          v = num(tk[kk + 1]);
          if (v < 2 || v > 30) return failAt(lineNum, 'tps must be 2..30 (ticks per step; 10 = 90 bpm)');
          obj.tps = v; kk += 2;
        } else if (word(tk[kk], 'key')) {
          v = pick(tk[kk + 1], KEYS, 12);
          if (v < 0) return failAt(lineNum, 'key must be C C# D D# E F F# G G# A A# B (or 0..11)');
          obj.key = v; kk += 2;
        } else if (word(tk[kk], 'mode')) {
          v = pick(tk[kk + 1], MODE_WORDS, 8);
          if (v < 0) return failAt(lineNum, 'mode must be major dorian phrygian lydian mixolydian minor pentatonic minor_pentatonic (or 0..7)');
          obj.mode = v; kk += 2;
        } else if (word(tk[kk], 'lead')) {
          v = pick(tk[kk + 1], WAVES, 4);
          var vol = kk + 2 < tk.length ? num(tk[kk + 2]) : -1;
          if (v < 0 || vol < 1 || vol > 15) return failAt(lineNum, 'lead needs a wave (square pulse triangle saw) and a volume 1..15');
          obj.lw = v; obj.lv = vol; kk += 3;
        } else if (word(tk[kk], 'bass')) {
          v = pick(tk[kk + 1], WAVES, 4);
          var bvol = 10, used = 2;
          if (kk + 2 < tk.length && num(tk[kk + 2]) >= 0) { bvol = num(tk[kk + 2]); used = 3; }
          if (v < 0 || bvol < 1 || bvol > 15) return failAt(lineNum, 'bass needs a wave (square pulse triangle saw) and optionally a volume 1..15');
          obj.bw = v; obj.bv = bvol; kk += used;
        } else if (word(tk[kk], 'pad')) {
          v = pick(tk[kk + 1], WAVES, 4);
          var pvol = 6, pused = 2;
          if (kk + 2 < tk.length && num(tk[kk + 2]) >= 0) { pvol = num(tk[kk + 2]); pused = 3; }
          if (v < 0 || pvol < 1 || pvol > 15) return failAt(lineNum, 'pad needs a wave (square pulse triangle saw) and optionally a volume 1..15');
          obj.x = Object.assign({}, obj.x, { padw: WAVES[v] + ' ' + pvol }); kk += pused;
        } else if (word(tk[kk], 'glide')) {
          v = num(tk[kk + 1]);
          if (v < 0 || v > 1000) return failAt(lineNum, 'glide must be 0..1000 (milliseconds a slide takes)');
          obj.glide = v; kk += 2;
        } else return failAt(lineNum, 'unknown ' + kind + ' word (use ' + HDR_WORDS.join(', ') + ')');
      }
      return null;
    }
    function validateSecRows(prefix, secBars, secRows, secSeen, secLines) {
      var need = secBars * 17 - 1;
      for (var ln = 0; ln < 6; ln++) {
        if (ln === 4 || !secSeen[ln]) continue;
        var row = secRows[ln], where = secLines[ln], lname = prefix + (ln === 5 ? 'pad' : LANES[ln]), set = ln === 5 ? PAD_SET : LANE_SETS[ln];
        if (row.length !== need) {
          return rej(lname + ': the row has ' + row.length + ' characters, need ' + need + ' for ' + secBars + (secBars === 1 ? ' bar' : ' bars'), where);
        }
        for (k = 0; k < row.length; k++) {
          var ch = row[k];
          if (k % 17 === 16) {
            if (ch !== 124) return rej(lname + ', bar ' + (idiv(k, 17) + 1) + ": expected '|' between bars", where);
            continue;
          }
          if (ch >= 32 && ch < 127 && set.indexOf(String.fromCharCode(ch)) >= 0) continue;
          return rej(lname + ', bar ' + (idiv(k, 17) + 1) + ' step ' + (k % 17 + 1) + ': ' + echoByte(ch) + ' ' + (ln === 5 ? PAD_HELP : ROW_HELP[ln]), where);
        }
        if (ln === 0) {
          var sf = slurFault(String.fromCharCode.apply(null, row));
          if (sf) return rej(lname + ', bar ' + (idiv(sf.k, 17) + 1) + ' step ' + (sf.k % 17 + 1) + ': ' + sf.msg, where);
        }
      }
      return null;
    }
    var tune = { name: '', id: '', gen: GEN, mood: 'calm', seed: 1, rolls: [0, 0, 0, 0, 0], tps: 8, key: 0, mode: 0, lw: 0, lv: 8,
      lead: '', bass: '', arp: '', drums: '', chords: '' };
    var head = false, seen = [false, false, false, false, false], seenVary = [false, false, false, false], varyList = [];
    var rows = [null, null, null, null, null], laneLine = [0, 0, 0, 0, 0], bars = 0;
    var seenFlt = [false, false, false], fltMain = null, seenDry = false;
    var mixSeen = {}, altList = [], curAlt = null, seenOrder = false, orderLine = 0, rawOrder = [];
    var line = 0, i = 0, k, v, hErr;
    while (i < len) {
      var e = i;
      while (e < len && p[e] !== 10) e++;
      line++;
      var tk = [];
      for (var j = i; j < e;) {
        while (j < e && (p[j] === 32 || p[j] === 9 || p[j] === 13)) j++;
        if (j >= e) break;
        var q = j;
        while (q < e && p[q] !== 32 && p[q] !== 9 && p[q] !== 13) q++;
        if (tk.length === 16) return failAt(line, 'too many words on the line');
        tk.push({ a: j, b: q });
        j = q;
      }
      i = e + 1;
      var nt = tk.length;
      if (nt === 0) continue;
      if (!head) {
        if (!word(tk[0], 'tune')) return failAt(line, "the first line must start with 'tune <name>'");
        if (nt < 2 || !isLowerWord(tk[1], 24)) return failAt(line, BAD_NAME);
        tune.name = strOf(tk[1]);
        tune.id = tune.name;
        if ((hErr = parseHeadOpts(tk, 2, 'header', tune, line))) return hErr;
        head = true;
        continue;
      }
      if (word(tk[0], 'section')) {
        if (nt < 2 || !isLowerWord(tk[1], 16)) return failAt(line, 'section name must be a lowercase letter then up to 15 letters, digits or _');
        if (word(tk[1], 'main')) return failAt(line, "section name 'main' is reserved");
        var sname = strOf(tk[1]);
        for (k = 0; k < altList.length; k++) if (altList[k].sec.name === sname) return failAt(line, 'section ' + sname + ' is given twice');
        if (altList.length >= 4) return failAt(line, 'too many sections (max 4)');
        var scObj = { name: sname, tps: tune.tps, key: tune.key, mode: tune.mode, lw: tune.lw, lv: tune.lv,
          lead: '', bass: '', arp: '', drums: '', chords: '' };
        if ((hErr = parseHeadOpts(tk, 2, 'section', scObj, line))) return hErr;
        curAlt = { sec: scObj, seenFlt: [false, false, false], seenDry: false, flt: null, seen: [false, false, false, false, false], seenVary: [false, false, false, false],
          vary: [], rows: [null, null, null, null, null], laneLine: [0, 0, 0, 0, 0], bars: 1, mixSeen: {} };
        altList.push(curAlt);
        continue;
      }
      if (word(tk[0], 'order')) {
        if (seenOrder) return failAt(line, 'order is given twice');
        if (nt < 2) return failAt(line, 'order needs at least one section name');
        seenOrder = true; orderLine = line;
        for (k = 1; k < nt; k++) {
          if (rawOrder.length >= 16) return failAt(line, 'order has too many entries');
          var et = tk[k], colon = -1;
          for (var qi = et.a; qi < et.b; qi++) if (p[qi] === 58) { colon = qi; break; }
          var nmTok = { a: et.a, b: colon >= 0 ? colon : et.b };
          if (!isLowerWord(nmTok, 16)) return failAt(line, 'order: invalid section name');
          var ob = 0;
          if (colon >= 0) {
            ob = num({ a: colon + 1, b: et.b });
            if (ob < 1 || ob > 64) return failAt(line, 'order bars must be 1..64');
          }
          rawOrder.push({ sec: strOf(nmTok), bars: ob });
        }
        continue;
      }
      var tSeen = curAlt ? curAlt.seen : seen;
      var tSeenVary = curAlt ? curAlt.seenVary : seenVary;
      var tVary = curAlt ? curAlt.vary : varyList;
      var tRows = curAlt ? curAlt.rows : rows;
      var tLines = curAlt ? curAlt.laneLine : laneLine;

      if (word(tk[0], 'fallback')) {   // fallback <wave> [vol]: the bass while its filter is not running (default triangle 10)
        var dwv = nt >= 2 ? pick(tk[1], WAVES, 4) : -1, dvv = nt >= 3 ? num(tk[2]) : 10;
        if (dwv < 0 || nt > 3 || dvv < 1 || dvv > 15) return failAt(line, 'fallback needs a wave (square pulse triangle saw) and optionally a volume 1..15');
        if (curAlt ? curAlt.seenDry : seenDry) return failAt(line, 'fallback is given twice');
        if (curAlt) { curAlt.seenDry = true; curAlt.sec.dw = dwv; curAlt.sec.dv = dvv; } else { seenDry = true; tune.dw = dwv; tune.dv = dvv; }
        continue;
      }
      if (word(tk[0], 'filter')) {
        var fl = -1;
        for (k = 0; k < 3; k++) if (nt >= 2 && word(tk[1], FILTER_LANES[k])) fl = k;
        if (fl < 0) return failAt(line, 'filter lane must be lead, bass or arp (drums take no filter)');
        var fSeen = curAlt ? curAlt.seenFlt : seenFlt;
        if (fSeen[fl]) return failAt(line, 'filter ' + FILTER_LANES[fl] + ' is given twice');
        if (nt < 3) return failAt(line, 'filter needs a type: ' + FILTER_TYPES.join(' ') + ' or off');
        var fs = null;
        if (!word(tk[2], 'off')) {
          var ty = -1;
          for (k = 0; k < 8; k++) if (word(tk[2], FILTER_TYPES[k])) ty = k;
          if (ty < 0) return failAt(line, 'filter type must be ' + FILTER_TYPES.join(' ') + ' or off');
          fs = { type: ty + 1, cut: 1000, res: 0, env: 0, dec: 200, drive: 0, key: 0 };
        }
        for (k = 3; k < nt;) {
          if (k + 1 >= nt) return failAt(line, 'a filter word needs a value');
          v = num5(tk[k + 1]);
          var fw = word(tk[k], 'cut') ? 'cut' : word(tk[k], 'res') ? 'res' : word(tk[k], 'env') ? 'env' : word(tk[k], 'dec') ? 'dec' : word(tk[k], 'drive') ? 'drive' : word(tk[k], 'key') ? 'key' : '';
          if (fw === 'cut') { if (v < 20 || v > 20000) return failAt(line, 'filter cut must be 20..20000 (Hz)'); }
          else if (fw === 'res') { if (v < 0 || v > 15) return failAt(line, 'filter res must be 0..15'); }
          else if (fw === 'env') { if (v < 0 || v > 15) return failAt(line, 'filter env must be 0..15 (0 to 6 octaves above cut)'); }
          else if (fw === 'dec') { if (v < 1 || v > 5000) return failAt(line, 'filter dec must be 1..5000 (ms)'); }
          else if (fw === 'drive') { if (v < 0 || v > 15) return failAt(line, 'filter drive must be 0..15'); }
          else if (fw === 'key') { if (v < 0 || v > 15) return failAt(line, 'filter key must be 0..15 (key tracking, 0 to 100%)'); }
          else return failAt(line, 'unknown filter word (use cut, res, env, dec, drive, key)');
          if (fs) fs[fw] = v;
          k += 2;
        }
        fSeen[fl] = true;
        if (curAlt) { if (!curAlt.flt) curAlt.flt = [null, null, null]; curAlt.flt[fl] = fs; }
        else { if (!fltMain) fltMain = [null, null, null]; fltMain[fl] = fs; }
        continue;
      }
      if (word(tk[0], 'vary')) {
        if (nt < 2) return failAt(line, 'vary lane must be lead, bass, arp or drums');
        var vl = -1;
        for (k = 0; k < 4; k++) if (word(tk[1], LANES[k])) vl = k;
        if (vl < 0) return failAt(line, 'vary lane must be lead, bass, arp or drums');
        if (tSeenVary[vl]) return failAt(line, 'vary ' + LANES[vl] + ' is given twice');
        var vr = { lane: vl, every: 0, forBars: 0, mode: 0, seed: 0, hasSeed: false };
        var hasEvery = false;
        for (k = 2; k < nt;) {
          if (k + 1 >= nt) return failAt(line, 'a vary word needs a value');
          if (word(tk[k], 'every')) {
            v = num(tk[k + 1]);
            if (v < 1 || v > 64) return failAt(line, 'vary every must be 1..64');
            vr.every = v; hasEvery = true; k += 2;
          } else if (word(tk[k], 'for')) {
            v = num(tk[k + 1]);
            if (v < 0 || v > 64) return failAt(line, 'vary for must be 0..64');
            vr.forBars = v; k += 2;
          } else if (word(tk[k], 'mode')) {
            v = pick(tk[k + 1], VARY_MODES, 5);
            if (v < 0) return failAt(line, 'vary mode must be scramble motif ornament fill drift (or 0..4)');
            vr.mode = v; k += 2;
          } else if (word(tk[k], 'seed')) {
            v = num(tk[k + 1]);
            if (v < 0 || v > 9999) return failAt(line, 'vary seed must be 0..9999');
            vr.seed = v; vr.hasSeed = true; k += 2;
          } else return failAt(line, 'unknown vary word (use every, for, mode, seed)');
        }
        if (!hasEvery) return failAt(line, "vary needs 'every <1..64>'");
        if (!vr.hasSeed) vr.seed = varyFnvName(tune.name);
        tSeenVary[vl] = true;
        tVary.push(vr);
        continue;
      }
      var mixKey = '';
      if (word(tk[0], 'reverb')) {
        if (nt !== 4) return failAt(line, 'reverb needs size, damp and mix (each 0..15)');
        for (k = 1; k < 4; k++) if (num(tk[k]) < 0 || num(tk[k]) > 15) return failAt(line, 'reverb size, damp and mix must each be 0..15');
        mixKey = 'reverb';
      } else if (word(tk[0], 'send')) {
        var sl = -1;
        for (k = 0; k < 5; k++) if (nt >= 2 && word(tk[1], SEND_LANES[k])) sl = k;
        if (sl < 0) return failAt(line, 'send lane must be lead, bass, arp, pad or drums');
        if (nt !== 3) return failAt(line, 'send needs a lane and a level 0..15');
        if (num(tk[2]) < 0 || num(tk[2]) > 15) return failAt(line, 'send level must be 0..15');
        mixKey = 'send ' + SEND_LANES[sl];
      } else if (word(tk[0], 'glue')) {
        var gp = nt >= 2 ? pick(tk[1], GLUES, 4) : -1, gm = nt >= 3 ? num(tk[2]) : 15;
        if (gp < 0 || nt > 3 || gm < 0 || gm > 15) return failAt(line, 'glue needs off, gentle, warm or punch and optionally a mix 0..15');
        mixKey = 'glue';
      } else if (word(tk[0], 'duck')) {
        var da = nt >= 2 ? num(tk[1]) : -1, dr = nt >= 3 ? num(tk[2]) : 140;
        if (da < 0 || da > 15 || nt > 3 || dr < 20 || dr > 500) return failAt(line, 'duck needs an amount 0..15 and optionally a release 20..500 ms');
        mixKey = 'duck';
      }
      if (mixKey) {
        var mseen = curAlt ? curAlt.mixSeen : mixSeen, mo = curAlt ? curAlt.sec : tune;
        if (mseen[mixKey]) return failAt(line, mixKey + ' is given twice');
        mseen[mixKey] = true;
        mo.x = Object.assign({}, mo.x, { mix: (mo.x && mo.x.mix || []).concat(tk.map(strOf).join(' ')) });
        continue;
      }
      var lane = -1;
      for (k = 0; k < 5; k++) if (word(tk[0], LANES[k])) lane = k;
      if (word(tk[0], 'pad')) lane = 5;
      if (lane < 0) return failAt(line, 'a line must start with lead, bass, arp, drums or chords');
      var laneName = lane === 5 ? 'pad' : LANES[lane];
      if (tSeen[lane]) return failAt(line, laneName + ' is given twice');
      if (nt !== 2) return failAt(line, laneName + ' needs one row with no spaces');
      tSeen[lane] = true; tLines[lane] = line;
      var r = tk[1], rn = r.b - r.a;
      if (lane === 4) {
        if (rn < 1 || rn > 8) return failAt(line, 'chords needs 1 to 8 digits, one per bar');
        for (k = 0; k < rn; k++) {
          if (p[r.a + k] < 48 || p[r.a + k] > 54) return failAt(line, 'chords: bar ' + (k + 1) + ': ' + echoByte(p[r.a + k]) + ' is not a chord (use 0-6)');
        }
        if (curAlt) curAlt.bars = rn; else bars = rn;
        tRows[4] = p.slice(r.a, r.b);
        continue;
      }
      if (rn > 135) return failAt(line, laneName + ': the row is longer than 8 bars');
      tRows[lane] = p.slice(r.a, r.b);
      if (lane === 5) { var po = curAlt ? curAlt.sec : tune; po.x = Object.assign({}, po.x, { pad: strOf(r) }); }
    }
    if (!head) return rej('empty tune');
    if (!seen[4]) return rej('chords is missing (one digit 0-6 per bar)');
    if ((hErr = validateSecRows('', bars, rows, seen, laneLine))) return hErr;
    for (k = 0; k < 4; k++) if (seen[k]) tune[LANES[k]] = String.fromCharCode.apply(null, rows[k]);
    tune.chords = String.fromCharCode.apply(null, rows[4]);
    if (varyList.length) tune.vary = varyList;
    if (fltMain) tune.flt = fltMain;
    if (altList.length) {
      var outSections = [];
      for (var ai = 0; ai < altList.length; ai++) {
        var ao = altList[ai], asc = ao.sec;
        if (!ao.seen[4]) { ao.bars = bars; asc.chords = tune.chords; }
        else asc.chords = String.fromCharCode.apply(null, ao.rows[4]);
        if ((hErr = validateSecRows('section ' + asc.name + ' ', ao.bars, ao.rows, ao.seen, ao.laneLine))) return hErr;
        for (k = 0; k < 4; k++) {
          if (ao.seen[k]) asc[LANES[k]] = String.fromCharCode.apply(null, ao.rows[k]);
          else if (ao.bars === bars && seen[k]) {
            asc[LANES[k]] = tune[LANES[k]];
            if (!ao.seenVary[k] && seenVary[k]) {
              var baseVr = varyRuleFor(tune, k);
              if (baseVr) ao.vary.push({ lane: k, every: baseVr.every, forBars: baseVr.forBars, mode: baseVr.mode, seed: baseVr.seed, hasSeed: baseVr.hasSeed });
            }
          }
        }
        if (ao.vary.length) asc.vary = ao.vary;
        if (ao.flt) {   // a section copies the tune's filters when it is made and its own lines replace them
          var eff = fltMain ? cloneFlt(fltMain) : [null, null, null];
          for (k = 0; k < 3; k++) if (ao.seenFlt[k]) eff[k] = ao.flt[k];
          asc.flt = eff;
        }
        outSections.push(asc);
      }
      tune.sections = outSections;
    }
    if (seenOrder) {
      var validMap = { main: true };
      if (tune.sections) for (k = 0; k < tune.sections.length; k++) validMap[tune.sections[k].name] = true;
      for (k = 0; k < rawOrder.length; k++) {
        if (!validMap[rawOrder[k].sec]) return failAt(orderLine, "order: unknown section '" + rawOrder[k].sec + "'");
      }
      tune.order = rawOrder;
    }
    return { tune: tune, error: null, errLine: 0 };
  }

  // ---- print and parse (2.2) ---------------------------------------------------------------------------------
  function checked(tune) {
    var errs = validate(tune);
    if (errs.length) throw new Error('invalid tune: ' + errs[0].msg);
  }
  function printVaryLines(list) {
    var out = '';
    if (list && list.length) {
      for (var i = 0; i < list.length; i++) {
        var vr = list[i];
        out += 'vary ' + LANES[vr.lane] + ' every ' + vr.every;
        if (vr.forBars > 0) out += ' for ' + vr.forBars;
        if (vr.mode > 0) out += ' mode ' + VARY_MODES[vr.mode];
        if (vr.hasSeed) out += ' seed ' + vr.seed;
        out += '\n';
      }
    }
    return out;
  }
  function printBass(o, base) {   // ' bass <wave> <vol>' when it differs from what the line inherits (the tune's, or triangle 10)
    if (base && o.bw === undefined) return '';                     // a section that says nothing has the tune's
    var bw = o.bw === undefined ? 2 : o.bw, bv = o.bw === undefined ? 10 : o.bv;
    var cw = base && base.bw !== undefined ? base.bw : 2, cv = base && base.bw !== undefined ? base.bv : 10;
    return (bw !== cw || bv !== cv) ? ' bass ' + WAVES[bw] + ' ' + bv : '';
  }
  function printFallback(o, base) {   // the line 'fallback <wave> <vol>' when it differs from what the section inherits (the tune's, or triangle 10)
    if (base && o.dw === undefined) return '';
    var dw = o.dw === undefined ? 2 : o.dw, dv = o.dw === undefined ? 10 : o.dv;
    var cw = base && base.dw !== undefined ? base.dw : 2, cv = base && base.dw !== undefined ? base.dv : 10;
    return (dw !== cw || dv !== cv) ? 'fallback ' + WAVES[dw] + ' ' + dv + '\n' : '';
  }
  function printFilterLine(l, f) {
    if (!f) return 'filter ' + FILTER_LANES[l] + ' off\n';
    var o = 'filter ' + FILTER_LANES[l] + ' ' + FILTER_TYPES[f.type - 1];
    ['cut', 'res', 'env', 'dec', 'drive', 'key'].forEach(function (w) { if (f[w] !== FILTER_DEFAULT[w]) o += ' ' + w + ' ' + f[w]; });
    return o + '\n';
  }
  function printFilters(flt, base) {   // the lines of the lanes that differ from base (the tune's, or none)
    var out = '';
    for (var l = 0; l < 3; l++) {
      var f = flt ? flt[l] || null : null, b = base && base[l] ? base[l] : null;
      if (JSON.stringify(f) !== JSON.stringify(b)) out += printFilterLine(l, f);
    }
    return out;
  }
  // the head of the tune or of a section. The core takes at most 16 words on a line: when all of them would be more, those that say nothing new are left out
  function printHead(first, o, base) {
    var b = base || { tps: 8, key: 0, mode: 0, lw: 0, lv: 8 }, parts = [[' tps ' + o.tps, o.tps === b.tps], [' key ' + KEYS[o.key], o.key === b.key], [' mode ' + MODES[o.mode].word, o.mode === b.mode],
      [' lead ' + WAVES[o.lw] + ' ' + o.lv, o.lw === b.lw && o.lv === b.lv], [printBass(o, base), false],
      [o.glide !== undefined && o.glide !== (!base || base.glide === undefined ? 60 : base.glide) ? ' glide ' + o.glide : '', false], [o.x && o.x.padw ? ' pad ' + o.x.padw : '', false]];
    function join(all) { return first + parts.filter(function (x) { return all || !x[1]; }).map(function (x) { return x[0]; }).join(''); }
    var out = join(true);
    if (out.split(' ').length > 16) out = join(false);
    if (out.split(' ').length > 16) out = out.replace(/( bass \w+) 10( |$)/, '$1$2').replace(/( pad \w+) 6$/, '$1');      // (the volumes a voice has when none is given)
    return out + '\n';
  }
  function printMix(o) { return o.x && o.x.mix && o.x.mix.length ? o.x.mix.join('\n') + '\n' : ''; }
  function printPad(o) { return o.x && o.x.pad ? 'pad    ' + o.x.pad + '\n' : ''; }
  // printText(tune) -> the tune text lines (plus any sections and order), each ending in LF
  function printText(tune) {
    checked(tune);
    var out = printHead('tune ' + tune.name, tune, null) +
      printFilters(tune.flt, null) + printFallback(tune, null) + printMix(tune) +
      'lead   ' + tune.lead + '\n' + 'bass   ' + tune.bass + '\n' + 'arp    ' + tune.arp + '\n' +
      'drums  ' + tune.drums.replace(/0/g, '.') + '\n' + printPad(tune) + 'chords ' + tune.chords + '\n' +
      printVaryLines(tune.vary);
    if (tune.sections && tune.sections.length) {
      for (var si = 0; si < tune.sections.length; si++) {
        var sc = tune.sections[si];
        out += printHead('section ' + sc.name, sc, tune) +
          (sc.flt ? printFilters(sc.flt, tune.flt) : '') + printFallback(sc, tune) + printMix(sc);
        if (sc.lead) out += 'lead   ' + sc.lead + '\n';
        if (sc.bass) out += 'bass   ' + sc.bass + '\n';
        if (sc.arp) out += 'arp    ' + sc.arp + '\n';
        if (sc.drums) out += 'drums  ' + sc.drums.replace(/0/g, '.') + '\n';
        out += printPad(sc) + 'chords ' + sc.chords + '\n' + printVaryLines(sc.vary);
      }
    }
    if (tune.order && tune.order.length) {
      out += 'order  ' + tune.order.map(function (e) { return e.bars > 0 ? (e.sec + ':' + e.bars) : e.sec; }).join(' ') + '\n';
    }
    return out;
  }
  // print(tune, meta) -> the 2.2 block; meta = {mood, seed, rolls} defaults to the tune's own fields
  function print(tune, meta) {
    var t = clone(tune);
    if (meta) {
      if (meta.mood !== undefined) t.mood = meta.mood;
      if (meta.seed !== undefined) t.seed = meta.seed;
      if (meta.rolls !== undefined) t.rolls = meta.rolls.slice();
    }
    var body = printText(t), bars = t.chords.length, n = t.name;
    return '// @tune ' + n + ' begin  gen=' + t.gen + ' mood=' + t.mood + ' seed=' + t.seed + ' rolls=' + t.rolls.join('.') + '\n' +
      '// ' + KEYS[t.key] + ' ' + MODES[t.mode].name + ', ' + bpm(t.tps) + ' bpm, ' + bars + (bars === 1 ? ' bar' : ' bars') +
      ', lead ' + WAVES[t.lw] + ' vol ' + t.lv + '. Call tune_' + n + '(); to play it.\n' +
      'fn tune_' + n + '() {\n' +
      '    music(r"""' + body + '    """);\n' +
      '}\n' +
      '// @tune ' + n + ' end\n';
  }

  function lineStartsOf(text) {
    var a = [0];
    for (var i = text.indexOf('\n'); i >= 0; i = text.indexOf('\n', i + 1)) a.push(i + 1);
    return a;
  }
  var BEGIN_RE = /^\/\/ @tune (\S+) begin(?:\s.*)?$/;
  var END_RE = /^\/\/ @tune (\S+) end\s*$/;

  // parse(text) -> {tune, error}; text is one block from the begin line to the end line. The body must be exactly
  // `fn tune_<name>() { music(r"""...""" ); }` plus whitespace and // comments; the literal goes to parseText.
  function parse(text) {
    var lines = String(text).replace(/\r\n/g, '\n').split('\n');
    while (lines.length > 1 && lines[lines.length - 1] === '') lines.pop();
    function err(line, msg) { return { tune: null, error: { line: line, msg: msg } }; }
    var m = BEGIN_RE.exec(lines[0]);
    if (!m) return err(1, "the block must start with '// @tune <name> begin'");
    var name = m[1];
    if (!NAME_RE.test(name)) return err(1, 'the name must be a lowercase letter then up to 23 lowercase letters, digits or _');
    var last = lines.length;
    var em = lines.length > 1 ? END_RE.exec(lines[last - 1].replace(/\s+$/, '')) : null;
    if (!em || em[1] !== name) return err(last, "missing '// @tune " + name + " end' as the last line");
    // header fields (they never change playback; a missing or unreadable field takes its default)
    var head = lines[0].slice(lines[0].indexOf(' begin') + 6), gen = GEN, mood = 'calm', seed = 1, rolls = [0, 0, 0, 0, 0], hm;
    if ((hm = /(?:^|\s)gen=(\d+)(?=\s|$)/.exec(head)) && +hm[1] <= 99) gen = +hm[1];
    if ((hm = /(?:^|\s)mood=([a-z]+)(?=\s|$)/.exec(head))) for (var k = 0; k < MOODS.length; k++) if (MOODS[k].name === hm[1]) mood = hm[1];
    if ((hm = /(?:^|\s)seed=(\d+)(?=\s|$)/.exec(head)) && hm[1].length <= 6) seed = +hm[1];
    if ((hm = /(?:^|\s)rolls=(\d+)\.(\d+)\.(\d+)\.(\d+)\.(\d+)(?=\s|$)/.exec(head))) {
      var rr = [+hm[1], +hm[2], +hm[3], +hm[4], +hm[5]], rg = true;
      for (var q = 0; q < 5; q++) if (rr[q] > 999) rg = false;
      if (rg) rolls = rr;
    }
    // the body: lines 2 .. last - 1, scanned as text (the line number of an offset is 2 + the newlines before it)
    var body = lines.slice(1, last - 1).join('\n'), n = body.length, pos = 0;
    function lineAt(off) { var c = 2; for (var x = body.indexOf('\n'); x >= 0 && x < off; x = body.indexOf('\n', x + 1)) c++; return c; }
    function skip() {
      for (;;) {
        var ch = body.charAt(pos);
        if (ch === ' ' || ch === '\t' || ch === '\r' || ch === '\n') { pos++; continue; }
        if (ch === '/' && body.charAt(pos + 1) === '/') { var e = body.indexOf('\n', pos); pos = e < 0 ? n : e; continue; }
        return;
      }
    }
    function show() {
      skip();
      if (pos >= n) return 'the end of the block';
      var ch = body.charAt(pos);
      if (ch === '"' || body.substr(pos, 4) === 'r"""') return 'a string';
      var im = /^[A-Za-z_][A-Za-z0-9_]*/.exec(body.slice(pos, pos + 40));
      return "'" + (im ? im[0] : ch) + "'";
    }
    function want(s) {
      skip();
      var ok = body.substr(pos, s.length) === s;
      if (ok && /[A-Za-z_]/.test(s.charAt(0))) ok = !/[A-Za-z0-9_]/.test(body.charAt(pos + s.length));
      if (!ok) return { line: pos >= n ? last - 1 : lineAt(pos), msg: "expected '" + s + "', found " + show() };
      pos += s.length;
      return null;
    }
    var seq = ['fn', 'tune_' + name, '(', ')', '{', 'music', '('], x, bad;
    for (x = 0; x < seq.length; x++) if ((bad = want(seq[x]))) return { tune: null, error: bad };
    skip();
    if (body.substr(pos, 4) !== 'r"""') return err(pos >= n ? last - 1 : lineAt(pos), 'expected a raw string r"""...""", found ' + show());
    var litStart = pos + 4, litEnd = body.indexOf('"""', litStart), litLine = lineAt(pos);
    if (litEnd < 0) return err(litLine, 'the raw string is not closed');
    var lit = body.slice(litStart, litEnd);
    pos = litEnd + 3;
    var tail = [')', ';', '}'];
    for (x = 0; x < tail.length; x++) if ((bad = want(tail[x]))) return { tune: null, error: bad };
    skip();
    if (pos < n) return err(lineAt(pos), 'unexpected ' + show() + ' after the end of the function');
    var pt = parseText(lit);
    if (pt.error) {
      var el = pt.errLine ? litLine + pt.errLine - 1 : litLine;
      return err(el, pt.error.replace(/^line \d+: /, ''));   // the block line replaces the text's own line number
    }
    if (pt.tune.name !== name) return err(litLine, "the text names tune '" + pt.tune.name + "' but the block is tune '" + name + "'");
    var tune = pt.tune;
    tune.gen = gen; tune.mood = mood; tune.seed = seed; tune.rolls = rolls;
    return { tune: tune, error: null };
  }

  // ---- a tune changed in the text it stands in ----------------------------------------------------------------
  // rewrite(old, tune) -> the tune text with what differs from it put in, and every other byte as its author wrote it: spaces, blank lines, the order of the lines, and the words
  // this tool has no knob for. A section that leaves something out goes on taking it from the tune. When that cannot be done the whole text is printed anew (printText).
  var LINE_RANK = { head: 0, 'filter lead': 1, 'filter bass': 2, 'filter arp': 3, fallback: 4, lead: 5, bass: 6, arp: 7, drums: 8, chords: 9, 'vary lead': 10, 'vary bass': 11, 'vary arp': 12, 'vary drums': 13 };
  var HEAD_KEYS = ['tps', 'key', 'mode', 'lead voice', 'bass voice', 'glide'];
  function valuesOf(t, sc) {                             // what the tune (or a section of it) says, one text for each thing that can change; a lane of rests is ''
    var o = sc || t, v = {}, i;
    function of(k) { return o[k] !== undefined ? o[k] : t[k]; }
    v.tps = String(o.tps); v.key = KEYS[o.key]; v.mode = MODES[o.mode].word; v['lead voice'] = WAVES[o.lw] + ' ' + o.lv;
    v['bass voice'] = of('bw') === undefined ? 'triangle 10' : WAVES[of('bw')] + ' ' + of('bv');
    v.glide = String(of('glide') === undefined ? 60 : of('glide'));
    var flt = o.flt || t.flt || [null, null, null];
    for (i = 0; i < 3; i++) v['filter ' + FILTER_LANES[i]] = printFilterLine(i, flt[i] || null).trim();
    v.fallback = 'fallback ' + (of('dw') === undefined ? 'triangle 10' : WAVES[of('dw')] + ' ' + of('dv'));
    for (i = 0; i < 4; i++) { v[LANES[i]] = String(o[LANES[i]] || '').replace(/0/g, i === 3 ? '.' : '0'); if (/^[-.|]*$/.test(v[LANES[i]])) v[LANES[i]] = ''; }
    v.chords = o.chords;
    for (i = 0; i < 4; i++) { var r = (o.vary || []).filter(function (x) { return x.lane === i; }); v['vary ' + LANES[i]] = printVaryLines(r).trim(); }
    return v;
  }
  // a text may leave a lane of the tune out (the engine is silent there); the desk has all four, so it gets a row of rests. rewrite() takes such a row for what it is: nothing
  function whole(tune) {
    var t = clone(tune), rest = [];
    for (var k = 0; k < t.chords.length; k++) rest.push('................');
    for (k = 0; k < 4; k++) if (!t[LANES[k]]) t[LANES[k]] = k === 3 ? rest.join('|').replace(/\./g, '0') : rest.join('|');
    return t;
  }
  function orderText(t) { return t.order && t.order.length ? 'order  ' + t.order.map(function (e) { return e.bars > 0 ? (e.sec + ':' + e.bars) : e.sec; }).join(' ') : ''; }
  function rewrite(old, tune) {
    var was = parseText(old).tune;
    function anew() { var lead = /^\s*/.exec(old)[0], tail = /\s*$/.exec(old)[0], ind = /\n([ \t]*)\S/.exec(old.slice(lead.length)); return lead + printText(whole(tune)).replace(/\n+$/, '').split('\n').join('\n' + (ind ? ind[1] : '')) + tail; }
    if (!was) return anew();
    // the lines, each with its words, its scope (0 the tune, 1.. its sections in order) and what it is
    var scope = 0, lines = old.split('\n').map(function (raw) {
      var toks = [], re = /[^ \t\r]+/g, m, key = '';
      while ((m = re.exec(raw))) toks.push({ a: m.index, b: m.index + m[0].length, s: m[0] });
      if (toks.length) {
        key = toks[0].s;
        if (key === 'section') { scope++; key = 'head'; } else if (key === 'tune') key = 'head';
        else if (key === 'filter' || key === 'vary') key += ' ' + toks[1].s;
      }
      return { raw: raw, toks: toks, scope: scope, key: key, gone: false };
    });
    var os = was.sections || [], ns = tune.sections || [], oldName = function (n) { return os.some(function (x) { return x.name === n; }); };
    var pair = os.map(function (x, i) { for (var k = 0; k < ns.length; k++) if (ns[k].name === x.name) return k; return ns[i] && !oldName(ns[i].name) && os.length === ns.length ? i : -1; });
    function put(l, a, b, text) { l.raw = l.raw.slice(0, a) + text + l.raw.slice(b); var re = /[^ \t\r]+/g, m; l.toks = []; while ((m = re.exec(l.raw))) l.toks.push({ a: m.index, b: m.index + m[0].length, s: m[0] }); }
    function inScope(sc) { return lines.filter(function (l) { return l.scope === sc && !l.gone; }); }
    function indentOf(l) { var i = lines.indexOf(l), from = i === 0 || l.key === 'head' ? lines.slice(i + 1).filter(function (x) { return x.toks.length; })[0] || l : l; return /^[ \t]*/.exec(from.raw)[0]; }
    function insert(sc, rank, text) {
      var after = null;
      inScope(sc).forEach(function (l) { if (l.key && l.key !== 'order' && (LINE_RANK[l.key] === undefined ? 4.5 : LINE_RANK[l.key]) <= rank) after = l; });
      lines.splice(lines.indexOf(after) + 1, 0, { raw: indentOf(after) + text, toks: [], scope: sc, key: text.split(' ')[0], gone: false });
    }
    function headWord(head, key, value) {
      var w = key.split(' ')[0], k;
      for (k = 2; k < head.toks.length; k++) if (head.toks[k].s === w) break;
      if (k >= head.toks.length) { put(head, head.toks[head.toks.length - 1].b, head.toks[head.toks.length - 1].b, ' ' + w + ' ' + value); return; }
      var two = w === 'lead' || (w === 'bass' && head.toks[k + 2] && /^\d+$/.test(head.toks[k + 2].s));
      put(head, head.toks[k + 1].a, head.toks[k + (two ? 2 : 1)].b, value);
    }
    var ov0 = valuesOf(was), nv0 = valuesOf(tune), moved = nv0.chords.length !== ov0.chords.length, want = [nv0];
    for (var sc = 0; sc <= os.length; sc++) {
      if (sc && pair[sc - 1] < 0) { inScope(sc).forEach(function (l) { if (l.key !== 'order') l.gone = true; }); continue; }
      var oldS = sc ? os[sc - 1] : null, newS = sc ? ns[pair[sc - 1]] : null, ov = sc ? valuesOf(was, oldS) : ov0, nv = sc ? valuesOf(tune, newS) : nv0, mine = inScope(sc), head = (want[sc] = Object.assign({}, nv)) && mine.filter(function (l) { return l.key === 'head'; })[0];
      if ((newS || tune).name !== (oldS || was).name) put(head, head.toks[1].a, head.toks[1].b, (newS || tune).name);
      Object.keys(nv).forEach(function (key) {
        var l = mine.filter(function (x) { return x.key === key; })[0], inHead = HEAD_KEYS.indexOf(key) >= 0, w = key.split(' ')[0];
        var said = !sc || (inHead ? head.toks.some(function (x, n) { return n > 1 && x.s === w; }) : !!l);
        // what a section leaves out it goes on taking from the tune, as far as it did and its bars are still as many
        var row = key === 'chords' || LANES.indexOf(key) >= 0 || w === 'vary';
        if (!said && ov[key] === ov0[key] && (nv[key] === ov[key] || nv[key] === nv0[key]) && !(row && moved && nv.chords.length !== nv0.chords.length && nv[key])) { want[sc][key] = nv0[key]; return; }
        if (said && nv[key] === ov[key]) return;
        if (!said && nv[key] === ov[key] && !(row && moved)) return;
        if (inHead) { headWord(head, key, nv[key]); return; }
        var lane = LANES.indexOf(key), value = lane >= 0 ? String((newS || tune)[key]).replace(/0/g, lane === 3 ? '.' : '0') : nv[key];
        var none = value === '' || (!sc && / off$/.test(value)) || (sc && / off$/.test(value) && nv0[key] === value) || (key === 'fallback' && value === 'fallback triangle 10' && (!sc || nv0[key] === value));
        if (l && none) l.gone = true;
        else if (l && lane >= 0) put(l, l.toks[1].a, l.toks[1].b, value);
        else if (l) put(l, l.toks[0].a, l.toks[l.toks.length - 1].b, value);
        else if (!none) insert(sc, LINE_RANK[key], lane >= 0 ? (key + '       ').slice(0, 7) + value : value);
      });
      var pad = mine.filter(function (x) { return x.key === 'pad'; })[0];
      if (pad && nv.chords.length !== ov.chords.length) put(pad, pad.toks[1].a, pad.toks[1].b, fitLaneBars(pad.toks[1].s, nv.chords.length, '-'));
    }
    // sections that are new, and the order
    var last = lines.filter(function (l) { return l.toks.length; }).pop(), ol = lines.filter(function (l) { return l.key === 'order'; })[0];
    ns.forEach(function (x, i) {
      if (pair.indexOf(i) >= 0) return;
      var one = clone(tune), base = printText(Object.assign(clone(tune), { sections: [], order: [] })); one.sections = [cloneSection(x)]; one.order = [];
      var ind = indentOf(last), at = ol ? lines.indexOf(ol) : lines.indexOf(last) + 1;
      printText(one).slice(base.length).replace(/\n$/, '').split('\n').forEach(function (raw) { lines.splice(at++, 0, { raw: ind + raw, toks: [], scope: -1, key: 'new', gone: false }); });
    });
    if (orderText(tune) !== orderText(was)) {
      if (ol && !orderText(tune)) ol.gone = true;
      else if (ol) put(ol, ol.toks[0].a, ol.toks[ol.toks.length - 1].b, orderText(tune));
      else { var end = lines.filter(function (l) { return l.raw.trim(); }).pop(); lines.splice(lines.indexOf(end) + 1, 0, { raw: indentOf(end) + orderText(tune), toks: [], scope: -1, key: 'order', gone: false }); }
    }
    var out = lines.filter(function (l) { return !l.gone; }).map(function (l) { return l.raw; }).join('\n'), now = parseText(out).tune;
    if (!now || now.name !== tune.name || (now.sections || []).length !== ns.length || orderText(now) !== orderText(tune) || JSON.stringify(valuesOf(now)) !== JSON.stringify(nv0)) return anew();
    for (var c = 1; c <= os.length; c++) {
      var nn = pair[c - 1] >= 0 ? ns[pair[c - 1]].name : '', is = now.sections && now.sections.filter(function (x) { return x.name === nn; })[0];
      if (nn && (!is || JSON.stringify(valuesOf(now, is)) !== JSON.stringify(want[c]))) return anew();
    }
    return out;
  }
  // the same for a block of this tool: the text in it, and of the two lines over it only what changed
  function rewriteBlock(old, tune) {
    var a = old.indexOf('r"""') + 4, b = old.indexOf('"""', a), was = parse(old).tune;
    if (!was || a < 4 || b < 0) return print(tune);
    var po = print(whole(was)).split('\n'), pn = print(whole(tune)).split('\n'), lines = (old.slice(0, a) + rewrite(old.slice(a, b), tune) + old.slice(b)).split('\n');
    for (var i = 0; i < 2; i++) if (po[i] !== pn[i] && (i === 0 || lines[i].replace(/\r$/, '') === po[i])) lines[i] = pn[i] + (/\r$/.test(lines[i]) ? '\r' : '');
    var out = lines.join('\n');
    return parse(out).tune ? out : print(tune);
  }
  // what is in the tune besides what this tool shows: ['reverb 8 5 4', 'a pad', 'storm: glue warm']
  function alsoIn(tune) {
    var out = [];
    [tune].concat(tune.sections || []).forEach(function (o, i) {
      if (!o.x) return;
      (o.x.padw || o.x.pad ? ['a pad' + (o.x.padw ? ' (' + o.x.padw + ')' : '')] : []).concat(o.x.mix || []).forEach(function (t) { out.push((i ? o.name + ': ' : '') + t); });
    });
    return out;
  }

  // ---- block discovery (the marker rule of 2.6) -------------------------------------------------------------
  function scanMarkers(src) {
    var L = window.EP.Lex, hl = null;
    var starts = lineStartsOf(src), res = { begins: [], ends: [], starts: starts };
    function code(off) {
      if (!hl) { hl = L.Highlighter(); hl.update(src); }
      return L.ctxAt(hl, src, off) === 'code';
    }
    for (var i = 0; i < starts.length; i++) {
      var s = starts[i], e = (i + 1 < starts.length) ? starts[i + 1] - 1 : src.length;
      var line = src.slice(s, e);
      if (line.charCodeAt(0) !== 47) continue;
      var m;
      if ((m = BEGIN_RE.exec(line)) && code(s)) res.begins.push({ name: m[1], line: i + 1, off: s });
      else if ((m = END_RE.exec(line)) && code(s)) res.ends.push({ name: m[1], line: i + 1, off: s, after: (i + 1 < starts.length) ? starts[i + 1] : src.length });
    }
    return res;
  }
  function findBlocksIn(src, mk) {
    var out = [];
    for (var i = 0; i < mk.begins.length; i++) {
      var b = mk.begins[i], nextBegin = (i + 1 < mk.begins.length) ? mk.begins[i + 1].off : Infinity, end = null;
      for (var j = 0; j < mk.ends.length; j++) {
        var e = mk.ends[j];
        if (e.off > b.off && e.off < nextBegin && e.name === b.name) { end = e; break; }
      }
      if (!end) {
        out.push({ name: b.name, start: b.off, end: -1, line: b.line, ok: false,
          error: { line: 1, msg: "no '// @tune " + b.name + " end' line before the next tune block" } });
        continue;
      }
      var p = parse(src.slice(b.off, end.after));
      out.push({ name: b.name, start: b.off, end: end.after, line: b.line, ok: !p.error, error: p.error });
    }
    return out;
  }
  function findBlocks(src) { return findBlocksIn(src, scanMarkers(src)); }

  // ---- insert planning (2.8) ---------------------------------------------------------------------------------
  var TUNE_CALL_RE = /^tune_[a-z][a-z0-9_]*$/;
  var MUSIC_NATIVES = {
    music: 1, music_stop: 1, music_pause: 1, music_volume: 1, music_duck: 1, music_pos: 1,
    music_lane: 1, music_tempo: 1, music_transpose: 1, music_vary: 1, music_section: 1, music_queue: 1, music_cue: 1
  };
  function topDecls(src, sym) {
    var toks = sym.toks, byOff = {}, decls = [], i;
    for (i = 0; i < toks.length; i++) if (toks[i].k === 'id') byOff[toks[i].s] = i;
    for (i = 0; i < sym.syms.length; i++) {
      var sy = sym.syms[i];
      if (sy.name.indexOf('::') >= 0) continue;
      var ti = byOff[sy.off];
      if (ti === undefined || ti < 1) continue;
      var start = toks[ti - 1].s, end = -1;
      if ((sy.kind === 'fn' || sy.kind === 'struct' || sy.kind === 'enum') && sy.body && sy.body[0] >= 0) end = sy.body[1];
      else {
        for (var j = ti + 1; j < toks.length; j++) if (toks[j].k === 'p' && toks[j].t === ';') { end = toks[j].e; break; }
        if (end < 0) end = src.length;
      }
      decls.push({ start: start, end: end });
    }
    var depth = 0;
    for (i = 0; i < toks.length; i++) {
      var t = toks[i];
      if (t.k === 'p') { if (t.t === '{') depth++; else if (t.t === '}') depth--; continue; }
      if (depth === 0 && t.k === 'id' && t.t === 'namespace' && toks[i + 1] && toks[i + 1].k === 'id' && toks[i + 2] && toks[i + 2].t === '{') {
        var d = 0, e2 = src.length;
        for (var m = i + 2; m < toks.length; m++) {
          if (toks[m].t === '{') d++; else if (toks[m].t === '}') { d--; if (d === 0) { e2 = toks[m].e; break; } }
        }
        decls.push({ start: t.s, end: e2 });
        // skip over the namespace body
        var dd = 0;
        for (var m2 = i + 2; m2 < toks.length; m2++) {
          if (toks[m2].t === '{') dd++; else if (toks[m2].t === '}') { dd--; if (dd === 0) { i = m2; break; } }
        }
      }
    }
    decls.sort(function (a, b) { return a.start - b.start; });
    return decls;
  }
  function inRange(off, a, b) { return off >= a && off < b; }
  function lineIdxOf(starts, off) {
    var lo = 0, hi = starts.length - 1;
    while (lo < hi) { var m = (lo + hi + 1) >> 1; if (starts[m] <= off) lo = m; else hi = m - 1; }
    return lo;
  }
  // the start of a top-level declaration as the tool anchors it: its line, moved up over the `@` and `//` lines
  // directly above it (a tune block's end line is never swallowed)
  function anchorBefore(src, starts, declStart) {
    var li = lineIdxOf(starts, declStart);
    var lineHead = src.slice(starts[li], declStart);
    var annM = /(?:@[A-Za-z_][A-Za-z0-9_]*(?:\([^)]*\))?\s*)+$/.exec(lineHead), annAt = annM ? annM.index : lineHead.length;
    // another declaration ends on this line: anchor at this declaration's own first token (or its annotations)
    if (/\S/.test(lineHead.slice(0, annAt))) return starts[li] + annAt;
    while (li > 0) {
      var pt = src.slice(starts[li - 1], starts[li] - 1), tt = pt.replace(/^\s+/, '');
      if ((tt.charAt(0) === '@' || tt.slice(0, 2) === '//') && !END_RE.test(pt)) li--; else break;
    }
    return starts[li];
  }
  // where the one-statement call goes in the body of fn: a one-line body ({ then code on its line) right after the
  // `{`; otherwise a new first line with the indent of the body's first non-blank line (4 spaces when empty)
  function callEditIn(src, sym, starts, fn, call) {
    var bs = fn.body[0], be = fn.body[1], toks = sym.toks, bt = [], k;
    for (k = 0; k < toks.length; k++) if (toks[k].s >= bs && toks[k].e <= be) bt.push(toks[k]);
    var openLine = lineIdxOf(starts, bs);
    if (bt.length > 1 && lineIdxOf(starts, bt[1].s) === openLine) return { at: bs + 1, ins: ' ' + call };
    var nl = src.indexOf('\n', bs), at = nl < 0 ? src.length : nl + 1, indent = '    ';
    if (bt.length > 1 && bt[1].t !== '}') {
      var fl = lineIdxOf(starts, bt[1].s);
      var m = /^[ \t]*/.exec(src.slice(starts[fl], bt[1].s));
      // the first non-blank body line may be a comment line above the first token
      for (var ll = openLine + 1; ll < fl; ll++) {
        var lt = src.slice(starts[ll], ll + 1 < starts.length ? starts[ll + 1] - 1 : src.length);
        if (/\S/.test(lt)) { m = /^[ \t]*/.exec(lt); break; }
      }
      indent = m[0];
    } else {
      for (var l2 = openLine + 1; l2 < starts.length; l2++) {
        var lt2 = src.slice(starts[l2], l2 + 1 < starts.length ? starts[l2 + 1] - 1 : src.length);
        if (/\S/.test(lt2)) { if (/^\s*\}/.test(lt2)) break; indent = /^[ \t]*/.exec(lt2)[0]; break; }
      }
    }
    if (nl < 0) return { at: src.length, ins: '\n' + indent + call };
    return { at: at, ins: indent + call + '\n' };
  }

  // planInsert(src, caret, tune, opts) -> {ok, at, del, ins, caret, msg, kase}; opts = {start: bool, sym}
  function planInsert(src, caret, tune, opts) {
    opts = opts || {};
    function fail(msg) { return { ok: false, at: 0, del: '', ins: '', caret: caret, msg: msg, kase: 0 }; }
    if (!tune || typeof tune.name !== 'string' || !NAME_RE.test(tune.name)) return fail('The tune name must be a lowercase letter followed by up to 23 lowercase letters, digits or _.');
    var errs = validate(tune);
    if (errs.length) return fail('The tune is not valid: ' + errs[0].msg + '.');
    var name = tune.name, tn = 'tune_' + name, sym = opts.sym || window.EP.Sym.index(src), mk = scanMarkers(src);
    var blocks = findBlocksIn(src, mk), i, existing = null;
    for (i = 0; i < blocks.length; i++) {
      if (blocks[i].end < 0) return fail("Line " + blocks[i].line + ": the tune block '" + blocks[i].name + "' has no end line. Fix or delete it first.");
    }
    for (i = 0; i < blocks.length; i++) {
      if (blocks[i].name !== name) continue;
      if (existing) return fail("The tune name '" + name + "' is used by two blocks (lines " + existing.line + ' and ' + blocks[i].line + '). Delete one first.');
      existing = blocks[i];
    }
    if (existing && !existing.ok) {
      return fail("The tune block '" + name + "' at line " + existing.line + ' cannot be read (line ' + existing.error.line + ': ' + existing.error.msg + '). Fix it or delete it first.');
    }
    // the name: no symbol is named exactly tune_<name> outside the block being updated (every symbol, never
    // by name; a namespaced name never collides)
    var every = sym.all || sym.syms;           // a cart of several files: the names of every file count
    for (i = 0; i < every.length; i++) {
      var sy = every[i];
      if (sy.name.indexOf('::') >= 0 || sy.name !== tn) continue;
      if (existing && (sy.path !== sym.path || inRange(sy.off, existing.start, existing.end))) continue;
      return fail("The name '" + tn + "' is already used by your code (" + (sy.path && sy.path !== sym.path ? 'in ' + sy.path + ', ' : '') + 'line ' + sy.line + '). Pick another tune name.');
    }
    var printed = existing ? rewriteBlock(src.slice(existing.start, existing.end), tune) : print(tune);
    // case 1: update in place
    if (existing) {
      return { ok: true, at: existing.start, del: src.slice(existing.start, existing.end), ins: printed, caret: existing.start, kase: 1,
        msg: 'Updated ' + tn + '. It plays at the next hot swap if @on_reload calls ' + tn + '(); otherwise press Restart.' };
    }
    var starts = lineStartsOf(src), toks = sym.toks, hooks = [], nsHook = false, k;
    for (i = 0; i < sym.syms.length; i++) {
      var f = sym.syms[i];
      if (f.kind !== 'fn' || !f.anns || !f.anns.length) continue;
      if (f.name.indexOf('::') >= 0) nsHook = true; else hooks.push(f);
    }
    // a cart is safe for case 2 when its code (comments, strings and tune blocks never count) calls no music native
    // and no tune_ function, and no hook is namespaced
    var safe = !nsHook;
    function callsMusic(ts, bl) {
      for (var q = 0; q < ts.length; q++) {
        var tk = ts[q], inBlock = false, z;
        if (tk.k !== 'id') continue;
        for (z = 0; z < bl.length; z++) if (inRange(tk.s, bl[z].start, bl[z].end)) inBlock = true;
        if (inBlock || (q > 0 && ts[q - 1].t === 'fn')) continue;
        if (MUSIC_NATIVES[tk.t] === 1 || (TUNE_CALL_RE.test(tk.t) && ts[q + 1] && ts[q + 1].t === '(')) return true;
      }
      return false;
    }
    if (safe) safe = !callsMusic(toks, blocks);
    // another file with a hook or a music call is no cart this can add an @entry to
    if (safe && sym.others) {
      sym.others.forEach(function (o) {
        if (safe && (o.idx.syms.some(function (f) { return f.kind === 'fn' && f.anns && f.anns.length; }) || callsMusic(o.idx.toks, findBlocks(o.text)))) safe = false;
      });
    }
    var byOff = {};
    for (k = 0; k < toks.length; k++) if (toks[k].k === 'id') byOff[toks[k].s] = k;
    function fnStart(fs) { var ti = byOff[fs.off]; return (ti !== undefined && ti > 0) ? toks[ti - 1].s : fs.off; }
    var entry = null, reload = null, firstHook = null;
    for (i = 0; i < hooks.length; i++) {
      var h = hooks[i];
      if (h.body[0] < 0) { safe = false; continue; }
      if (!entry && h.anns.indexOf('@entry') >= 0) entry = h;
      if (!reload && h.anns.indexOf('@on_reload') >= 0) reload = h;
      if (!firstHook || fnStart(h) < fnStart(firstHook)) firstHook = h;
    }
    function leadFor(anchor) {
      if (anchor <= 0) return '';
      if (src.charAt(anchor - 1) !== '\n') return '\n\n';
      return src.slice(Math.max(0, anchor - 2), anchor) !== '\n\n' ? '\n' : '';
    }
    function pickAnchor(a) {
      for (var b = 0; b < blocks.length; b++) if (a > blocks[b].start && a < blocks[b].end) a = blocks[b].start;
      return a;
    }
    // case 2: new tune, "start it" ticked, and the cart is safe
    if (opts.start && safe) {
      var anchor2 = firstHook ? pickAnchor(anchorBefore(src, starts, fnStart(firstHook))) : src.length;
      var taken = {};
      for (i = 0; i < every.length; i++) taken[every[i].name] = true;
      var freeName = function (base) { var nm = base, d = 2; while (taken[nm]) nm = base + (d++); return nm; };
      var call = tn + '();', created = '';
      if (!entry) created += '@entry\nfn ' + freeName('start_music') + '() -> i64 {\n    ' + call + '\n    return 1;\n}\n\n';
      if (!reload) created += '@on_reload\nfn ' + freeName('reload_music') + '() {\n    ' + call + '\n}\n\n';
      var edits = [{ at: anchor2, ins: leadFor(anchor2) + printed + '\n' + created }];
      if (entry) edits.push(callEditIn(src, sym, starts, entry, call));
      if (reload) edits.push(callEditIn(src, sym, starts, reload, call));
      edits.sort(function (a, b) { return a.at - b.at; });
      var first = edits[0].at, cur = first, insAll = '';
      for (i = 0; i < edits.length; i++) { insAll += src.slice(cur, edits[i].at) + edits[i].ins; cur = edits[i].at; }
      return { ok: true, at: first, del: src.slice(first, cur), ins: insAll, kase: 2,
        caret: first + insAll.indexOf('// @tune ' + name + ' begin'),
        msg: 'Added ' + tn + ' and started it in @entry and @on_reload' };
    }
    // case 3: the block only, between top-level declarations, at the caret's anchor
    var decls = topDecls(src, sym), anchor = src.length;
    for (i = 0; i < decls.length; i++) {
      if (decls[i].end >= caret) { anchor = anchorBefore(src, starts, decls[i].start); break; }
    }
    anchor = pickAnchor(anchor);
    var lead = leadFor(anchor);
    return { ok: true, at: anchor, del: '', ins: lead + printed + '\n', caret: anchor + lead.length, kase: 3,
      msg: (opts.start ? 'This cart already starts its own music; add ' + tn + '(); where it should start'
        : 'Added ' + tn + '. Call ' + tn + '(); where it should start') };
  }

  // ---- the generator (2.9) -------------------------------------------------------------------------------------
  var RHY_TXT = ['x.......x.......', 'x.....x.x.......', 'x.......x.x.....', 'x...x...x.....x.', 'x...x...x.x.x...', 'x..x..x.x...x...',
    'x.x...x.x..x....', 'x...x.x.x...x.x.', 'x.x.x.x.x.x.x.x.', 'xx.xx.x.xx.xx.x.', 'x.xxx.x.x.xxx.x.', 'x.x.xxx.x.x.xxx.'];
  var DB = [0, 4, 8, 2];
  var BPT = ['r.......f.......', 'r.....f.r.......', 'r.r.r.r.r.r.o.r.', 'r..r..r.r..r..o.', 'r.o.r.o.r.o.r.f.', 'r.r.o.o.r.r.f.o.',
    'r.......f...r...', 'r...f...r...o...'];
  var IVS = [-2, -1, -1, 0, 1, 1, 2];
  var PROG = [
    [[0, 5, 3, 4], [0, 3, 0, 4], [0, 5, 2, 6], [0, 3, 6, 2]],      // calm   major v0, v1, minor v0, v1
    [[0, 2, 5, 4], [5, 4, 3, 4], [0, 5, 6, 4], [0, 6, 5, 4]],      // tense
    [[0, 4, 5, 3], [0, 3, 4, 0], [0, 6, 2, 3], [0, 2, 6, 5]],      // upbeat
    [[5, 3, 0, 4], [0, 2, 3, 0], [0, 3, 5, 6], [0, 2, 5, 6]]       // wistful
  ];
  var KICKM = [0x0101, 0x0149, 0x1111, 0x0401], SNM = [0x1000, 0x1010, 0x1010, 0x1000], HATK = [4, 7, 8, 5];

  function makeRng(seed, lane, roll) {
    var x = ((seed * 2654435 + lane * 40503 + roll * 9973 + 7) & 0xFFFFFFFF) >>> 0;
    if (x === 0) x = 1;
    function next() {
      x = (x ^ ((x << 13) >>> 0)) >>> 0;
      x = (x ^ (x >>> 17)) >>> 0;
      x = (x ^ ((x << 5) >>> 0)) >>> 0;
      return x;
    }
    for (var i = 0; i < 8; i++) next();
    return function (n) { return (next() >>> 8) % n; };
  }
  function degChar(d) { return d < 10 ? String(d) : String.fromCharCode(87 + d); }
  function joinBars(chars) {
    var s = '';
    for (var i = 0; i < chars.length; i++) { if (i > 0 && i % 16 === 0) s += '|'; s += chars[i]; }
    return s;
  }
  function moodIndex(m) {
    if (typeof m === 'number') return clamp(m, 0, 3);
    for (var i = 0; i < MOODS.length; i++) if (MOODS[i].name === m) return i;
    return 0;
  }
  function buildChords(mood, mode, bars, rolls, seed) {
    var rnd = makeRng(seed, 4, rolls[4]);
    var v = rnd(2), q = MODES[mode].minor ? 2 : 0;
    var A = PROG[mood][q + v], B = PROG[mood][q + 1 - v], out;
    if (bars === 1) out = [A[0]];
    else if (bars === 2) out = [A[0], A[3]];
    else if (bars === 4) out = A.slice();
    else out = A.concat(B);
    return out;
  }
  function isTone(dd, c) { var r = dd % 7; return r === c % 7 || r === (c + 2) % 7 || r === (c + 4) % 7; }
  var SEARCH = [0, -1, 1, -2, 2, -3, 3];

  function buildLead(mood, mode, bars, chords, seed, roll) {
    var rnd = makeRng(seed, 0, roll), mask = MODES[mode].mask;
    var ta = DB[mood] + rnd(4), tb = DB[mood] + rnd(4);
    if (tb === ta) tb = DB[mood] + ((ta - DB[mood] + 1) % 4);
    var used = bars === 1 ? ['A'] : bars === 2 ? ['A', 'B'] : bars === 4 ? ['A', 'B', 'C'] : ['A', 'B', 'C', 'D'];
    var plan = bars === 1 ? ['A'] : bars === 2 ? ['A', 'B'] : bars === 4 ? ['A', 'B', 'A', 'C'] : ['A', 'B', 'A', 'C', 'A', 'B', "A'", 'D'];
    var motifs = {}, u, i;
    for (u = 0; u < used.length; u++) {
      var mo = { rh: used[u] === 'A' ? ta : tb, start: 4 + rnd(3), iv: [] };
      for (i = 0; i < 16; i++) mo.iv.push(IVS[rnd(7)]);
      motifs[used[u]] = mo;
    }
    var ap = [];
    if (bars === 8) ap = [IVS[rnd(7)], IVS[rnd(7)]];
    var written = [];      // the degree of every onset written so far in the loop
    function inMask(d) { return ((mask >> (d % 7)) & 1) !== 0; }
    function maskStep(d, dir) {
      for (var k = 0; k < 3; k++) if (!inMask(d)) d = clamp(d + dir, 0, 11);
      return d;
    }
    function onset(prev, s, iv, c, isLast) {
      var d = clamp(prev + iv, 0, 11);
      d = maskStep(d, iv >= 0 ? 1 : -1);
      var n = written.length;
      if (n >= 3 && written[n - 1] === d && written[n - 2] === d && written[n - 3] === d) {
        var dir = d < 5 ? 1 : -1;
        d = clamp(d + dir, 0, 11);
        d = maskStep(d, dir);
      }
      if (s % 4 === 0 || isLast) {
        for (var k = 0; k < 7; k++) {
          var dd = d + SEARCH[k];
          if (dd >= 0 && dd <= 11 && inMask(dd) && isTone(dd, c)) { d = dd; break; }
        }
      }
      return d;
    }
    function steps(rh) { var a = []; for (var s = 0; s < 16; s++) if (RHY_TXT[rh].charAt(s) === 'x') a.push(s); return a; }
    var bar = [];          // per bar: [{s, d}]
    for (var b = 0; b < bars; b++) {
      var key = plan[b], mot = motifs[key === "A'" ? 'A' : key], ss = steps(mot.rh), d = mot.start, list = [];
      for (i = 0; i < ss.length; i++) {
        d = onset(d, ss[i], mot.iv[ss[i]], chords[b], i === ss.length - 1);
        written.push(d); list.push({ s: ss[i], d: d });
      }
      if (key === "A'") {
        var nn = list.length;
        written.length -= 2; list.length -= 2;
        for (var r = 0; r < 2; r++) {
          var prevD = list.length ? list[list.length - 1].d : mot.start, idx = nn - 2 + r;
          var d2 = onset(prevD, ss[idx], ap[r], chords[b], idx === nn - 1);
          written.push(d2); list.push({ s: ss[idx], d: d2 });
        }
      }
      bar.push(list);
    }
    // the cadence wins over the strong-beat snap
    var lastList = bar[bars - 1], lo = lastList[lastList.length - 1];
    for (i = 0; i < 7; i++) {
      var dc = lo.d + SEARCH[i];
      if (dc >= 0 && dc <= 11 && inMask(dc) && (dc % 7 === 0 || dc % 7 === 2 || dc % 7 === 4)) { lo.d = dc; break; }
    }
    // holds
    var chars = [], g;
    for (g = 0; g < bars * 16; g++) chars.push('.');
    var ons = [];
    for (b = 0; b < bars; b++) for (i = 0; i < bar[b].length; i++) ons.push({ g: b * 16 + bar[b][i].s, d: bar[b][i].d });
    for (i = 0; i < ons.length; i++) {
      var g1 = ons[i].g, g2 = i + 1 < ons.length ? ons[i + 1].g : bars * 16;
      chars[g1] = degChar(ons[i].d);
      for (var j = 1; j < g2 - g1; j++) chars[g1 + j] = (j === 8) ? '-' : '.';
    }
    for (g = 0; g < ons[0].g; g++) chars[g] = '-';
    return joinBars(chars);
  }
  function buildBass(mood, bars, seed, roll) {
    var rnd = makeRng(seed, 1, roll), pat = BPT[mood * 2 + rnd(2)], chars = [];
    for (var b = 0; b < bars; b++) for (var s = 0; s < 16; s++) {
      var c = pat.charAt(s);
      if (b === bars - 1 && mood !== 0) { if (s === 12) c = 'f'; if (s === 14) c = 't'; }
      chars.push(c);
    }
    return joinBars(chars);
  }
  function buildArp(mood, bars, lead, on) {
    var chars = [], bl = lead.split('|');
    for (var b = 0; b < bars; b++) {
      var ch = '-';
      if (on) {
        var onsets = 0, seg = bl[b] || '';
        for (var i = 0; i < seg.length; i++) if (/[0-9a-e]/.test(seg.charAt(i))) onsets++;
        if (mood === 0) ch = onsets <= 4 ? '3' : '-';
        else if (mood === 2) ch = '2';
        else if (mood === 3) ch = (b % 2 === 0) ? '3' : '-';
      }
      for (var s = 0; s < 16; s++) chars.push(s === 0 ? ch : '.');
    }
    return joinBars(chars);
  }
  function buildDrums(mood, bars, seed, roll, on) {
    var rnd = makeRng(seed, 3, roll), xk = 3 + rnd(12), chars = [];
    for (var b = 0; b < bars; b++) for (var s = 0; s < 16; s++) {
      var v = 0;
      if (on) {
        if ((KICKM[mood] >> s) & 1) v |= 1;
        if (mood > 0 && b % 2 === 1 && s === xk) v |= 1;
        if ((SNM[mood] >> s) & 1) v |= 2;
        if (mood > 0 && b === bars - 1 && s >= 14) v |= 2;
        if ((s * HATK[mood]) % 16 < HATK[mood]) v |= 4;
      }
      chars.push(v ? String(v) : '.');
    }
    return joinBars(chars);
  }

  function fitVoices(tune, opts) {
    var maxRounds = (opts && opts.maxRounds !== undefined) ? opts.maxRounds : 2000;
    var t = clone(tune), removed = 0, bars = t.chords.length, total = bars * 16, tps = clamp(t.tps, 2, 30);
    function fail(over) {
      var step = idiv(over.t - 1, tps) % total;
      return { tune: t, ok: false, removed: removed, msg: 'Could not fit: ' + over.n + ' voices at bar ' + (idiv(step, 16) + 1) + ' step ' + (step % 16 + 1) + '; remove a note there' };
    }
    function setCh(lane, step, fn) {
      var row = t[LANES[lane]], idx = step + idiv(step, 16);
      var c = fn(row.charAt(idx));
      t[LANES[lane]] = row.slice(0, idx) + c + row.slice(idx + 1);
    }
    for (var round = 0; ; round++) {
      var sc = scanVoices(simulate(t, 2 * total * tps), 5);
      if (!sc.over) return { tune: t, ok: true, removed: removed, msg: '' };
      if (round >= maxRounds) return fail(sc.over);
      var evs = sc.over.evs, pick = null, kind = '', i;
      function stepOf(e) { return idiv(e.t - 1, tps) % total; }
      function find(pred) { for (var q = 0; q < evs.length; q++) if (pred(evs[q])) return evs[q]; return null; }
      var isHat = function (e) { return e.ev[5] === 3 && e.ev[0] === 4 && e.ev[1] === 9000; };
      var isSnare = function (e) { return e.ev[5] === 3 && e.ev[0] === 4 && e.ev[1] === 1400; };
      var isKick = function (e) { return e.ev[5] === 3 && e.ev[0] === 2; };
      pick = find(isHat); kind = 'hat';
      if (!pick) { pick = find(function (e) { var s = stepOf(e); return isSnare(e) && idiv(s, 16) === bars - 1 && s % 16 >= 14; }); kind = 'snare'; }
      if (!pick) { pick = find(function (e) { return e.ev[5] === 2; }); kind = 'arp'; }
      if (!pick) { pick = find(isKick); kind = 'kick'; }
      if (!pick) { pick = find(isSnare); kind = 'snare'; }
      if (!pick) return fail(sc.over);
      var step = stepOf(pick);
      if (kind === 'arp') {
        var row = t.arp, found = -1;
        for (i = 0; i < total && found < 0; i++) {
          var sp = ((step - i) % total + total) % total, ch = row.charAt(sp + idiv(sp, 16));
          if (ch === '-' || (ch >= '2' && ch <= '4')) found = sp;
        }
        if (found < 0 || row.charAt(found + idiv(found, 16)) === '-') return fail(sc.over);
        setCh(2, found, function () { return '-'; });
      } else {
        var bit = kind === 'hat' ? 4 : kind === 'snare' ? 2 : 1;
        setCh(3, step, function (c) { var v = (c >= '1' && c <= '7') ? +c : 0; v &= ~bit; return v ? String(v) : '.'; });
      }
      removed++;
    }
  }

  function generate(p) {
    p = p || {};
    var mood = moodIndex(p.mood === undefined ? 0 : p.mood), M = MOODS[mood];
    var mode = p.mode === undefined ? 0 : p.mode, bars = p.bars === undefined ? 4 : p.bars;
    if (bars !== 1 && bars !== 2 && bars !== 4 && bars !== 8) throw new RangeError('bars must be 1, 2, 4 or 8');
    if (!isInt(mode) || mode < 0 || mode > 7) throw new RangeError('mode must be 0..7');
    var seed = p.seed === undefined ? 1 : p.seed;
    var rolls = (p.rolls && p.rolls.length === 5) ? p.rolls.slice() : [0, 0, 0, 0, 0];
    var tune = {
      name: p.name === undefined ? 'town' : p.name, id: p.name === undefined ? 'town' : p.name, gen: GEN, mood: M.name, seed: seed, rolls: rolls,
      tps: p.tps === undefined ? M.tps : p.tps, key: p.key === undefined ? 0 : p.key, mode: mode,
      lw: p.lw === undefined ? M.wave : p.lw, lv: p.lv === undefined ? M.vol : p.lv,
      lead: '', bass: '', arp: '', drums: '', chords: ''
    };
    var chords = buildChords(mood, mode, bars, rolls, seed);
    tune.chords = chords.join('');
    tune.lead = buildLead(mood, mode, bars, chords, seed, rolls[0]);
    tune.bass = buildBass(mood, bars, seed, rolls[1]);
    tune.arp = buildArp(mood, bars, tune.lead, p.arp === undefined ? true : !!p.arp);
    tune.drums = buildDrums(mood, bars, seed, rolls[3], p.drums === undefined ? true : !!p.drums);
    return p.fit === false ? tune : fitVoices(tune).tune;     // fit:false returns the raw 2.9 rows (measurement only)
  }

  // Re-roll is defined for the bar counts the generator itself makes.
  function canReroll(tune) {
    var n = tune && typeof tune.chords === 'string' ? tune.chords.length : 0;
    return n === 1 || n === 2 || n === 4 || n === 8;
  }
  function reroll(tune, lane) {
    var t = clone(tune), mood = moodIndex(t.mood), bars = t.chords.length;
    if (!isInt(lane) || lane < 0 || lane > 4) throw new RangeError('lane must be 0..4');
    if (!canReroll(t)) throw new RangeError('re-roll needs a tune of 1, 2, 4 or 8 bars');
    t.rolls[lane] = (t.rolls[lane] + 1) % 1000;
    var chords;
    if (lane === 4) {
      chords = buildChords(mood, t.mode, bars, t.rolls, t.seed);
      t.chords = chords.join('');
      t.lead = buildLead(mood, t.mode, bars, chords, t.seed, t.rolls[0]);     // re-snap the lead to the new chords
    } else {
      chords = [];
      for (var i = 0; i < bars; i++) chords.push(clamp(t.chords.charCodeAt(i) - 48, 0, 6));
      if (lane === 0) t.lead = buildLead(mood, t.mode, bars, chords, t.seed, t.rolls[0]);
      if (lane === 1) t.bass = buildBass(mood, bars, t.seed, t.rolls[1]);
      if (lane === 3) t.drums = buildDrums(mood, bars, t.seed, t.rolls[3], true);
    }
    if (lane === 2) t.arp = buildArp(mood, bars, t.lead, true);      // a re-roll of the arpeggio turns it on (tense stays off)
    return fitVoices(t).tune;
  }

  function revoice(tune, o) {
    var t = clone(tune);
    if (o) for (var k in o) if (k === 'key' || k === 'mode' || k === 'tps' || k === 'lw' || k === 'lv') t[k] = o[k];
      else if (k === 'glide') t.glide = clamp(Math.trunc(o[k]), 0, 1000);
      else if (k === 'bw') { t.bw = clamp(Math.trunc(o[k]), 0, 3); if (t.bv === undefined) t.bv = 10; }
      else if (k === 'bv') { t.bv = clamp(Math.trunc(o[k]), 1, 15); if (t.bw === undefined) t.bw = 2; }
    return t;
  }

  // ---- transposition, mode remapping, generator re-targeting & multi-section helpers ----
  function transposeTune(tune, semitones) {
    var t = clone(tune), st = Math.trunc(semitones || 0);
    t.key = ((t.key + st) % 12 + 12) % 12;
    if (t.sections) {
      for (var i = 0; i < t.sections.length; i++) t.sections[i].key = ((t.sections[i].key + st) % 12 + 12) % 12;
    }
    return t;
  }
  function snapLeadRowToMode(row, mode, prefDir) {
    if (!row) return row;
    var out = '';
    for (var i = 0; i < row.length; i++) {
      var ch = row.charAt(i), d = varyLeadDeg(ch);
      out += d >= 0 ? varyDegChar(varySnapScale(mode, d, prefDir)) : ch;
    }
    return out;
  }
  function remapMode(tune, newMode, opts) {
    opts = opts || {};
    var md = clamp(Math.trunc(newMode), 0, 7);
    var pref = opts.preferDown ? -1 : 1, doSnap = opts.snap !== false;
    var t = clone(tune);
    if (!opts.section || opts.section === 'main' || opts.allSections) {
      t.mode = md;
      if (doSnap) t.lead = snapLeadRowToMode(t.lead, md, pref);
    }
    if (t.sections) {
      for (var i = 0; i < t.sections.length; i++) {
        var sc = t.sections[i];
        if (opts.allSections || opts.section === sc.name) {
          sc.mode = md;
          if (doSnap) sc.lead = snapLeadRowToMode(sc.lead, md, pref);
        }
      }
    }
    return t;
  }
  function retargetTune(tune, p) {
    p = p || {};
    if (!canReroll(tune)) throw new RangeError('retarget needs a tune of 1, 2, 4 or 8 bars');
    var t = clone(tune), bars = t.chords.length;
    var lock = p.lock || { lead: true };
    if (p.mood !== undefined) t.mood = MOODS[moodIndex(p.mood)].name;
    var mood = moodIndex(t.mood);
    if (p.seed !== undefined) t.seed = p.seed;
    if (p.rolls && p.rolls.length === 5) t.rolls = p.rolls.slice();
    if (p.tps !== undefined) t.tps = clamp(p.tps, 2, 30);
    if (p.key !== undefined) t.key = clamp(p.key, 0, 11);
    if (p.mode !== undefined) t.mode = clamp(p.mode, 0, 7);
    if (p.lw !== undefined) t.lw = clamp(p.lw, 0, 3);
    if (p.lv !== undefined) t.lv = clamp(p.lv, 1, 15);
    if (p.vary !== undefined) {
      if (p.vary && p.vary.length) t.vary = cloneVaryList(p.vary); else delete t.vary;
    }
    var chords;
    if (!lock.chords) {
      chords = buildChords(mood, t.mode, bars, t.rolls, t.seed);
      t.chords = chords.join('');
    } else {
      chords = [];
      for (var i = 0; i < bars; i++) chords.push(clamp(t.chords.charCodeAt(i) - 48, 0, 6));
    }
    if (!lock.lead) t.lead = buildLead(mood, t.mode, bars, chords, t.seed, t.rolls[0]);
    if (!lock.bass) t.bass = buildBass(mood, bars, t.seed, t.rolls[1]);
    if (!lock.arp) t.arp = buildArp(mood, bars, t.lead, p.arp === undefined ? /[234]/.test(t.arp) : !!p.arp);
    if (!lock.drums) t.drums = buildDrums(mood, bars, t.seed, t.rolls[3], p.drums === undefined ? /[1-7]/.test(t.drums) : !!p.drums);
    var savedArp = lock.arp ? t.arp : null, savedDrums = lock.drums ? t.drums : null;
    if (p.fit !== false) t = fitVoices(t).tune;
    if (savedArp !== null) t.arp = savedArp;
    if (savedDrums !== null) t.drums = savedDrums;
    return t;
  }

  function sectionNames(tune) {
    var out = ['main'];
    if (tune && tune.sections) for (var i = 0; i < tune.sections.length; i++) out.push(tune.sections[i].name);
    return out;
  }
  function getSectionTune(tune, name) {
    var t = clone(tune);
    if (!name || name === 'main') { delete t.sections; delete t.order; return t; }
    if (t.sections) {
      for (var i = 0; i < t.sections.length; i++) {
        if (t.sections[i].name === name) {
          var s = t.sections[i];
          var view = { name: t.name, id: t.id, gen: t.gen, mood: t.mood, seed: t.seed, rolls: t.rolls.slice(),
            tps: s.tps, key: s.key, mode: s.mode, lw: s.lw, lv: s.lv,
            lead: s.lead, bass: s.bass, arp: s.arp, drums: s.drums, chords: s.chords };
          if (s.glide !== undefined) view.glide = s.glide;
          if (s.bw !== undefined) { view.bw = s.bw; view.bv = s.bv; } else if (t.bw !== undefined) { view.bw = t.bw; view.bv = t.bv; }
          if (s.dw !== undefined) { view.dw = s.dw; view.dv = s.dv; } else if (t.dw !== undefined) { view.dw = t.dw; view.dv = t.dv; }
          if (s.flt) view.flt = cloneFlt(s.flt); else if (t.flt) view.flt = cloneFlt(t.flt);
          if (s.vary && s.vary.length) view.vary = cloneVaryList(s.vary);
          if (s.x) view.x = s.x;
          return view;
        }
      }
    }
    delete t.sections; delete t.order;
    return t;
  }
  // o.flt = a copy of flt, or none when every lane is off (so a tune without filters stays exactly as it was)
  function setFltOn(o, flt) {
    if (flt && flt.some(function (f) { return !!f; })) o.flt = cloneFlt(flt); else delete o.flt;
  }
  // setFilter(view, lane, spec|null) -> a copy of the section view with that lane's filter set (lane 0 lead, 1 bass, 2 arp)
  function setFilter(view, lane, spec) {
    var t = clone(view);
    var flt = t.flt ? cloneFlt(t.flt) : [null, null, null];
    flt[lane] = spec ? { type: clamp(Math.trunc(spec.type), 1, 8), cut: clamp(Math.trunc(spec.cut), 20, 20000), res: clamp(Math.trunc(spec.res), 0, 15),
      env: clamp(Math.trunc(spec.env), 0, 15), dec: clamp(Math.trunc(spec.dec), 1, 5000), drive: clamp(Math.trunc(spec.drive), 0, 15), key: clamp(Math.trunc(spec.key), 0, 15) } : null;
    setFltOn(t, flt);
    return t;
  }
  function setSectionTune(tune, name, secTune) {
    var t = clone(tune);
    if (!name || name === 'main') {
      t.tps = secTune.tps; t.key = secTune.key; t.mode = secTune.mode; t.lw = secTune.lw; t.lv = secTune.lv;
      t.lead = secTune.lead; t.bass = secTune.bass; t.arp = secTune.arp; t.drums = secTune.drums; t.chords = secTune.chords;
      if (secTune.glide !== undefined) t.glide = secTune.glide;
      if (secTune.bw !== undefined) { t.bw = secTune.bw; t.bv = secTune.bv; } else { delete t.bw; delete t.bv; }
      if (secTune.dw !== undefined) { t.dw = secTune.dw; t.dv = secTune.dv; } else { delete t.dw; delete t.dv; }
      setFltOn(t, secTune.flt);
      if (secTune.vary && secTune.vary.length) t.vary = cloneVaryList(secTune.vary); else delete t.vary;
      return t;
    }
    if (!t.sections) t.sections = [];
    var idx = -1;
    for (var i = 0; i < t.sections.length; i++) if (t.sections[i].name === name) { idx = i; break; }
    if (idx < 0) return t;
    var entry = { name: name, tps: secTune.tps, key: secTune.key, mode: secTune.mode, lw: secTune.lw, lv: secTune.lv,
      lead: secTune.lead, bass: secTune.bass, arp: secTune.arp, drums: secTune.drums, chords: secTune.chords };
    if (secTune.glide !== undefined) entry.glide = secTune.glide;
    if (secTune.bw !== undefined) { entry.bw = secTune.bw; entry.bv = secTune.bv; }
    if (secTune.dw !== undefined) { entry.dw = secTune.dw; entry.dv = secTune.dv; }
    setFltOn(entry, secTune.flt);
    if (!entry.flt && t.flt) entry.flt = [null, null, null];   // the section turned every filter off: it must not inherit the tune's
    if (secTune.vary && secTune.vary.length) entry.vary = cloneVaryList(secTune.vary);
    if (t.sections[idx].x) entry.x = t.sections[idx].x;
    t.sections[idx] = entry;
    return t;
  }
  function addSection(tune, name, opts) {
    opts = opts || {};
    var t = clone(tune);
    if (!t.sections) t.sections = [];
    if (t.sections.length >= 4) throw new RangeError('max 4 sections');
    if (!SEC_NAME_RE.test(name) || name === 'main') throw new RangeError('invalid section name');
    for (var i = 0; i < t.sections.length; i++) if (t.sections[i].name === name) throw new RangeError('duplicate section');
    var src = (opts.from && opts.from !== 'main') ? getSectionTune(t, opts.from) : t;
    var entry = { name: name, tps: opts.tps !== undefined ? opts.tps : src.tps, key: opts.key !== undefined ? opts.key : src.key,
      mode: opts.mode !== undefined ? opts.mode : src.mode, lw: opts.lw !== undefined ? opts.lw : src.lw, lv: opts.lv !== undefined ? opts.lv : src.lv,
      lead: src.lead, bass: src.bass, arp: src.arp, drums: src.drums, chords: src.chords };
    if (src.vary && src.vary.length) entry.vary = cloneVaryList(src.vary);
    if (opts.from && opts.from !== 'main') {
      if (src.bw !== undefined) { entry.bw = src.bw; entry.bv = src.bv; }
      if (src.dw !== undefined) { entry.dw = src.dw; entry.dv = src.dv; }
      if (src.flt) entry.flt = cloneFlt(src.flt);
      if (src.x) entry.x = src.x;
    }
    t.sections.push(entry);
    if (!t.order || !t.order.length) t.order = [{ sec: 'main', bars: t.chords.length }, { sec: name, bars: entry.chords.length }];
    return t;
  }
  function removeSection(tune, name) {
    var t = clone(tune);
    if (!t.sections || !name || name === 'main') return t;
    t.sections = t.sections.filter(function (s) { return s.name !== name; });
    if (!t.sections.length) delete t.sections;
    if (t.order) {
      t.order = t.order.filter(function (e) { return e.sec !== name; });
      if (!t.order.length) delete t.order;
    }
    return t;
  }
  function formatOrder(tune) {
    if (!tune || !tune.order || !tune.order.length) return '';
    return tune.order.map(function (e) { return e.bars > 0 ? (e.sec + ':' + e.bars) : e.sec; }).join(' ');
  }
  function parseOrderSpec(spec, tune) {
    var s = String(spec || '').trim();
    if (!s) return { order: null, error: '' };
    var parts = s.split(/\s+/), valid = { main: true }, out = [];
    if (tune && tune.sections) for (var i = 0; i < tune.sections.length; i++) valid[tune.sections[i].name] = true;
    if (parts.length > 15) return { order: null, error: 'Order must have at most 15 entries' };
    for (var k = 0; k < parts.length; k++) {
      var m = /^([a-z][a-z0-9_]{0,15})(?::(\d{1,4}))?$/.exec(parts[k]);
      if (!m) return { order: null, error: "Invalid order entry '" + parts[k] + "'" };
      if (!valid[m[1]]) return { order: null, error: "Unknown section '" + m[1] + "'" };
      var b = m[2] !== undefined ? +m[2] : 0;
      if (m[2] !== undefined && (b < 1 || b > 64)) return { order: null, error: 'Order bars must be 1..64' };
      out.push({ sec: m[1], bars: b });
    }
    return { order: out, error: '' };
  }

  // ---- vary docs, vary rules, section rename/diff/reset, bar resize & live snippet helpers -------------------
  var VARY_DOCS_LIST = [
    [
      'Shuffles note pitches or 4-step beat cells while anchoring strong beats to chord tones.',
      'Permutes bass chord degrees across active hits while often keeping beat 1 root.',
      'Cycles arpeggio speeds and occasionally chops beat 3 or beat 4.',
      'Permutes 4-step drum cells or flips off-beat hats and kicks.'
    ],
    [
      'Transposes, inverts, or reverses the melodic motif inside the scale.',
      'Shifts, mirrors, or reverses bass degrees while anchoring beat 1.',
      'Varies arpeggio speed pattern on half-bar or beat-4 boundaries.',
      'Rearranges beat cells, swaps snare/hat accents, or adds 8th-note hats.'
    ],
    [
      'Adds passing scale notes, neighbor tones, and octave hops into sustained holds.',
      'Adds walking pickup notes on weak beats during bass holds.',
      'Sparks brief arpeggio rate bursts on beat 2 or beat 4.',
      'Adds ghost snare and hi-hat hits on off-beats.'
    ],
    [
      'Writes an ascending or descending turnaround run across beats 3 and 4.',
      'Plays an octave-bounce or scalar turnaround walk into the next bar.',
      'Triggers a fast arpeggio burst or dramatic mute drop on beat 4.',
      'Energetic snare/kick turnaround fill on beat 4.'
    ],
    [
      'Gradually walks lead notes step-by-step and tweaks rhythm each cycle.',
      'Slowly nudges one non-downbeat bass note per cycle.',
      'Cycles the primary arpeggio speed one step each pass.',
      'Toggles one off-beat drum hit each cycle for an evolving groove.'
    ]
  ];
  var VARY_DOCS = {
    0: VARY_DOCS_LIST[0], 1: VARY_DOCS_LIST[1], 2: VARY_DOCS_LIST[2], 3: VARY_DOCS_LIST[3], 4: VARY_DOCS_LIST[4],
    scramble: VARY_DOCS_LIST[0], motif: VARY_DOCS_LIST[1], ornament: VARY_DOCS_LIST[2], fill: VARY_DOCS_LIST[3], drift: VARY_DOCS_LIST[4]
  };

  function setVaryRule(tune, lane, ruleOrNull, sectionName) {
    if (!isInt(lane) || lane < 0 || lane > 3) throw new RangeError('lane must be 0..3');
    var t = clone(tune), target = t;
    if (sectionName && sectionName !== 'main' && t.sections) {
      target = null;
      for (var i = 0; i < t.sections.length; i++) if (t.sections[i].name === sectionName) { target = t.sections[i]; break; }
      if (!target) return t;
    }
    var list = Array.isArray(target.vary) ? cloneVaryList(target.vary) : [];
    list = list.filter(function (v) { return v.lane !== lane; });
    if (ruleOrNull && ruleOrNull.every > 0) {
      var hasSd = !!ruleOrNull.hasSeed;
      list.push({
        lane: lane,
        every: clamp(Math.trunc(ruleOrNull.every), 1, 64),
        forBars: clamp(Math.trunc(ruleOrNull.forBars || 0), 0, 64),
        mode: clamp(Math.trunc(ruleOrNull.mode || 0), 0, 4),
        seed: hasSd ? clamp(Math.trunc(ruleOrNull.seed || 0), 0, 9999) : varyFnvName(t.name || ''),
        hasSeed: hasSd
      });
      list.sort(function (a, b) { return a.lane - b.lane; });
    }
    if (list.length) target.vary = list; else delete target.vary;
    return t;
  }

  function renameSection(tune, oldName, newName) {
    if (!oldName || oldName === 'main') throw new RangeError('cannot rename main');
    if (!SEC_NAME_RE.test(newName) || newName === 'main') throw new RangeError('invalid section name');
    var t = clone(tune);
    if (!t.sections) throw new RangeError('section not found');
    var idx = -1;
    for (var i = 0; i < t.sections.length; i++) {
      if (t.sections[i].name === oldName) idx = i;
      else if (t.sections[i].name === newName) throw new RangeError('duplicate section');
    }
    if (idx < 0) throw new RangeError('section not found');
    if (oldName === newName) return t;
    t.sections[idx].name = newName;
    if (t.order) {
      for (var j = 0; j < t.order.length; j++) if (t.order[j].sec === oldName) t.order[j].sec = newName;
    }
    return t;
  }

  function varySig(list) {
    if (!list || !list.length) return '';
    return list.slice().sort(function (a, b) { return a.lane - b.lane; }).map(function (v) {
      return [v.lane, v.every, v.forBars || 0, v.mode || 0, v.hasSeed ? v.seed : -1].join(':');
    }).join(',');
  }

  function sectionDiff(tune, secName) {
    var empty = { tps: false, key: false, mode: false, lw: false, lv: false, lead: false, bass: false, arp: false, drums: false, chords: false, vary: false, any: false };
    if (!tune || !secName || secName === 'main' || !tune.sections) return empty;
    var sc = null;
    for (var i = 0; i < tune.sections.length; i++) if (tune.sections[i].name === secName) { sc = tune.sections[i]; break; }
    if (!sc) return empty;
    var d = {
      tps: sc.tps !== tune.tps,
      key: sc.key !== tune.key,
      mode: sc.mode !== tune.mode,
      lw: sc.lw !== tune.lw,
      lv: sc.lv !== tune.lv,
      lead: sc.lead !== tune.lead,
      bass: sc.bass !== tune.bass,
      arp: sc.arp !== tune.arp,
      drums: (sc.drums || '').replace(/0/g, '.') !== (tune.drums || '').replace(/0/g, '.'),
      chords: sc.chords !== tune.chords,
      vary: varySig(sc.vary) !== varySig(tune.vary),
      any: false
    };
    d.any = d.tps || d.key || d.mode || d.lw || d.lv || d.lead || d.bass || d.arp || d.drums || d.chords || d.vary;
    return d;
  }

  function fitLaneBars(row, targetBars, padCh) {
    var parts = row ? row.split('|') : [];
    if (!parts.length) {
      var blank = '';
      for (var k = 0; k < 16; k++) blank += padCh;
      parts = [blank];
    }
    var out = [];
    for (var b = 0; b < targetBars; b++) {
      var seg = parts[b % parts.length] || '';
      while (seg.length < 16) seg += padCh;
      out.push(seg.slice(0, 16));
    }
    return out.join('|');
  }

  function resetSectionField(tune, secName, field) {
    if (!tune || !secName || secName === 'main' || !tune.sections) return clone(tune);
    var t = clone(tune), sc = null;
    for (var i = 0; i < t.sections.length; i++) if (t.sections[i].name === secName) { sc = t.sections[i]; break; }
    if (!sc) return t;
    var targetBars = clamp(sc.chords.length, 1, 8);
    if (field === 'all') {
      sc.tps = t.tps; sc.key = t.key; sc.mode = t.mode; sc.lw = t.lw; sc.lv = t.lv;
      sc.lead = t.lead; sc.bass = t.bass; sc.arp = t.arp; sc.drums = t.drums; sc.chords = t.chords;
      if (t.vary && t.vary.length) sc.vary = cloneVaryList(t.vary); else delete sc.vary;
      return t;
    }
    if (field === 'tps' || field === 'key' || field === 'mode' || field === 'lw' || field === 'lv') {
      sc[field] = t[field];
    } else if (field === 'lead' || field === 'bass' || field === 'arp' || field === 'drums') {
      sc[field] = t.chords.length === targetBars ? t[field] : fitLaneBars(t[field], targetBars, field === 'drums' ? '.' : '-');
      if (field === 'lead') sc.lead = fixSlurRow(sc.lead);
    } else if (field === 'chords') {
      sc.chords = t.chords;
      var mb = clamp(t.chords.length, 1, 8);
      if (mb !== targetBars) {
        sc.lead = fixSlurRow(fitLaneBars(sc.lead, mb, '-'));
        sc.bass = fitLaneBars(sc.bass, mb, '-');
        sc.arp = fitLaneBars(sc.arp, mb, '.');
        sc.drums = fitLaneBars(sc.drums, mb, '.');
      }
    } else if (field === 'vary') {
      if (t.vary && t.vary.length) sc.vary = cloneVaryList(t.vary); else delete sc.vary;
    }
    return t;
  }

  function resizeBars(tune, newBars, sectionName) {
    var nb = clamp(Math.trunc(newBars || 1), 1, 8);
    var t = clone(tune), target = t;
    if (sectionName && sectionName !== 'main' && t.sections) {
      target = null;
      for (var i = 0; i < t.sections.length; i++) if (t.sections[i].name === sectionName) { target = t.sections[i]; break; }
      if (!target) return t;
    }
    var oldCh = target.chords || '0', ob = Math.max(1, oldCh.length), nextCh = '';
    for (var b = 0; b < nb; b++) nextCh += oldCh.charAt(b % ob);
    target.chords = nextCh;
    target.lead = fixSlurRow(fitLaneBars(target.lead, nb, '-'));
    target.bass = fitLaneBars(target.bass, nb, '-');
    target.arp = fitLaneBars(target.arp, nb, '.');
    target.drums = fitLaneBars(target.drums, nb, '.');
    if (target.x && target.x.pad) target.x = Object.assign({}, target.x, { pad: fitLaneBars(target.x.pad, nb, '-') });
    return t;
  }

  function formatLiveSnippet(dynState, tune) {
    if (!dynState) return '// Live state matches written tune';
    var lines = [];
    if (dynState.manualSec) {
      var sname = dynState.secName || '';
      if (!sname && tune) {
        var idx = dynState.pendingSec >= 0 ? dynState.pendingSec : dynState.curSec;
        sname = (idx > 0 && tune.sections && tune.sections[idx - 1]) ? tune.sections[idx - 1].name : 'main';
      }
      if (sname) lines.push('music_section("' + sname + '", ' + (dynState.quantized === false ? 0 : 1) + ');');
    }
    var semi = Math.trunc(dynState.keyShift || 0);
    var md = (dynState.modeOvr !== undefined && dynState.modeOvr >= 0 && dynState.modeOvr <= 7) ? Math.trunc(dynState.modeOvr) : -1;
    if (semi !== 0 || md >= 0) lines.push('music_transpose(' + semi + ', ' + md + ');');
    var tps = Math.trunc(dynState.tpsOvr || 0);
    if (tps > 0) lines.push('music_tempo(' + clamp(tps, 2, 30) + ');');
    if (Array.isArray(dynState.laneVol) && dynState.laneVol.length === 4) {
      var v0 = clamp(Math.trunc(dynState.laneVol[0]), 0, 15);
      var allEq = true;
      for (var l = 1; l < 4; l++) if (clamp(Math.trunc(dynState.laneVol[l]), 0, 15) !== v0) allEq = false;
      if (allEq && v0 < 15) {
        lines.push('music_lane(-1, ' + v0 + ');');
      } else {
        for (var l2 = 0; l2 < 4; l2++) {
          var vl = clamp(Math.trunc(dynState.laneVol[l2]), 0, 15);
          if (vl < 15) lines.push('music_lane(' + l2 + ', ' + vl + ');');
        }
      }
    }
    if (Array.isArray(dynState.varyOvr)) {
      for (var vi = 0; vi < 4; vi++) {
        var vr = dynState.varyOvr[vi];
        if (!vr) continue;
        if (vr.every === 0) lines.push('music_vary(' + vi + ', 0, 0, 0);');
        else if (vr.every > 0) {
          var ms0 = vr.hasSeed ? (((clamp(vr.seed || 0, 0, 9999) + 1) << 3) | clamp(vr.mode || 0, 0, 4)) : clamp(vr.mode || 0, 0, 4);
          lines.push('music_vary(' + vi + ', ' + vr.every + ', ' + (vr.forBars || 0) + ', ' + ms0 + ');');
        }
      }
    }
    return lines.length ? lines.join('\n') : '// Live state matches written tune';
  }

  // ---- pure roll edits (4.4) ---------------------------------------------------------------------------------
  function replaceAt(row, idx, c) {
    while (row.length <= idx) row += '.';
    return row.slice(0, idx) + c + row.slice(idx + 1);
  }
  function editCell(tune, cell, tool) {
    var t = clone(tune), step = cell.step, idx = step + idiv(step, 16), name = cell.row;
    var lane = name === 'lead' ? 0 : name === 'bass' ? 1 : name === 'arp' ? 2 : 3;
    var row = t[LANES[lane]], c = idx < row.length ? row.charAt(idx) : '.';
    if (c === '|') return t;
    var out;
    if (tool === 'slide') {
      // the Slide tool toggles the slur INTO the note at this cell: the step before it (its departing note's last step) becomes '~'
      // or, when it already is one, '.'; it needs a '.' or '~' there (a one-step note has no hold to turn), so anything else is a no-op
      if (lane !== 0) return t;
      var pstep = step - 1;
      if (pstep < 0) { var nb0 = Math.max(1, Math.floor((row.length + 1) / 17)); pstep = nb0 * 16 - 1; }
      var pidx = pstep + idiv(pstep, 16), pc = pidx < row.length ? row.charAt(pidx) : '.';
      var here = idx < row.length ? row.charAt(idx) : '.';
      if (!((here >= '0' && here <= '9') || (here >= 'a' && here <= 'e'))) return t;
      if (pc !== '.' && pc !== '~') return t;
      t[LANES[0]] = fixSlurRow(replaceAt(row, pidx, pc === '~' ? '.' : '~'));
      return t;
    }
    if (lane === 0) out = tool === 'note' ? degChar(cell.deg) : (tool === 'hold' ? '.' : '-');
    else if (lane === 1 || lane === 2) {
      if (tool === 'hold') out = '.';
      else if (tool === 'erase') out = '-';
      else if (cell.val !== undefined) {
        if (lane === 1 && (cell.val === 'r' || cell.val === 't' || cell.val === 'f' || cell.val === 'o')) out = cell.val;
        else if (lane === 2 && (cell.val === '2' || cell.val === '3' || cell.val === '4')) out = (c === cell.val ? '-' : cell.val);
        else {
          var cyc0 = lane === 1 ? '-rtfo' : '.234-', p0 = cyc0.indexOf(c);
          out = p0 < 0 ? (lane === 1 ? 'r' : '2') : cyc0.charAt((p0 + 1) % cyc0.length);
        }
      } else {
        var cyc = lane === 1 ? '-rtfo' : '.234-', p = cyc.indexOf(c);
        out = p < 0 ? (lane === 1 ? 'r' : '2') : cyc.charAt((p + 1) % cyc.length);
      }
    } else {
      var bit = name === 'kick' ? 1 : name === 'snare' ? 2 : 4, v = (c >= '1' && c <= '7') ? +c : 0;
      if (tool === 'erase') v &= ~bit; else v ^= bit;
      out = v ? String(v) : '.';
    }
    t[LANES[lane]] = lane === 0 ? fixSlurRow(replaceAt(row, idx, out)) : replaceAt(row, idx, out);
    return t;
  }
  function paintSpan(tune, span, mode) {
    var t = clone(tune), maxStep = Math.max(1, (t.chords ? t.chords.length : 1) * 16) - 1;
    var s0 = clamp(Math.trunc(span.startStep || 0), 0, maxStep);
    var s1 = clamp(Math.trunc(span.endStep === undefined ? s0 : span.endStep), 0, maxStep);
    var name = span.row;
    var lane = name === 'lead' ? 0 : name === 'bass' ? 1 : name === 'arp' ? 2 : 3;
    var row = t[LANES[lane]], s, idx, ch;
    function put(step, c) {
      var ii = step + idiv(step, 16);
      if (ii < row.length && row.charAt(ii) === '|') return;
      row = replaceAt(row, ii, c);
    }
    var lo = Math.min(s0, s1), hi = Math.max(s0, s1);
    if (mode === 'erase') {
      for (s = lo; s <= hi; s++) {
        if (lane < 3) put(s, '-');
        else {
          idx = s + idiv(s, 16); ch = idx < row.length ? row.charAt(idx) : '.';
          var eb = name === 'kick' ? 1 : name === 'snare' ? 2 : 4, ev = (ch >= '1' && ch <= '7') ? +ch : 0;
          ev &= ~eb;
          put(s, ev ? String(ev) : '.');
        }
      }
    } else if (mode === 'hold') {
      if (lane < 3) for (s = lo; s <= hi; s++) put(s, '.');
    } else if (mode === 'latch' && lane === 3) {
      var lb = name === 'kick' ? 1 : name === 'snare' ? 2 : 4;
      for (s = lo; s <= hi; s++) {
        idx = s + idiv(s, 16); ch = idx < row.length ? row.charAt(idx) : '.';
        var lv0 = (ch >= '1' && ch <= '7') ? +ch : 0;
        if (span.latchVal) lv0 |= lb; else lv0 &= ~lb;
        put(s, lv0 ? String(lv0) : '.');
      }
    } else if (mode === 'repeat') {
      var rc = lane === 0 ? degChar(clamp(span.deg || 0, 0, 14)) : (lane === 1 ? (span.val || 'r') : (lane === 2 ? (span.val || '3') : '.'));
      for (s = lo; s <= hi; s++) {
        if (lane < 3) put(s, rc);
        else {
          idx = s + idiv(s, 16); ch = idx < row.length ? row.charAt(idx) : '.';
          var rb = name === 'kick' ? 1 : name === 'snare' ? 2 : 4, rv = (ch >= '1' && ch <= '7') ? +ch : 0;
          if (span.latchVal === false) rv &= ~rb; else rv |= rb;
          put(s, rv ? String(rv) : '.');
        }
      }
    } else {
      // 'sustain': onset at s0, '.' holds up to min(s1, s0 + 15)
      if (lane === 0) {
        put(s0, degChar(clamp(span.deg || 0, 0, 14)));
        var endL = Math.min(s1, s0 + 15, maxStep);
        for (s = s0 + 1; s <= endL; s++) put(s, '.');
      } else if (lane === 1) {
        var bv = (span.val === 'r' || span.val === 't' || span.val === 'f' || span.val === 'o') ? span.val : 'r';
        put(s0, bv);
        var endB = Math.min(s1, s0 + 15, maxStep);
        for (s = s0 + 1; s <= endB; s++) put(s, '.');
      } else if (lane === 2) {
        var av = (span.val === '2' || span.val === '3' || span.val === '4') ? span.val : '3';
        put(s0, av);
        for (s = s0 + 1; s <= Math.min(s1, maxStep); s++) put(s, '.');
      } else {
        var db = name === 'kick' ? 1 : name === 'snare' ? 2 : 4;
        for (s = lo; s <= hi; s++) {
          idx = s + idiv(s, 16); ch = idx < row.length ? row.charAt(idx) : '.';
          var dv = (ch >= '1' && ch <= '7') ? +ch : 0;
          if (span.latchVal === false) dv &= ~db; else dv |= db;
          put(s, dv ? String(dv) : '.');
        }
      }
    }
    t[LANES[lane]] = lane === 0 ? fixSlurRow(row) : row;
    return t;
  }
  function setChord(tune, bar, d) {
    var t = clone(tune), c = t.chords;
    t.chords = c.slice(0, bar) + String(d) + c.slice(bar + 1);
    return t;
  }
  function setRow(tune, lane, text) { var t = clone(tune); t[LANES[lane]] = text; return t; }
  function makeUndo(limit) {
    var h = [], i = -1;
    return {
      push: function (t) {
        h.length = i + 1; h.push(clone(t)); i++;
        while (h.length > limit) { h.shift(); i--; }
      },
      undo: function () { if (i > 0) { i--; return clone(h[i]); } return null; },
      redo: function () { if (i < h.length - 1) { i++; return clone(h[i]); } return null; },
      size: function () { return h.length; }
    };
  }


  // presetParams(i, extra): the generate parameters of preset i, seed included (2.10), with the fields of extra on top
  function presetParams(i, extra) {
    var p = PRESETS[i], o = { key: p.key, mode: p.mode, mood: p.mood, tps: p.tps, bars: p.bars, drums: p.drums, arp: p.arp, seed: p.seed };
    if (extra) for (var k in extra) o[k] = extra[k];
    return o;
  }

  EP.Music = {
    GEN: GEN, KEYS: KEYS, MODES: MODES, MOODS: MOODS, WAVES: WAVES, VARY_MODES: VARY_MODES, VARY_DOCS: VARY_DOCS, PRESETS: PRESETS,
    generate: generate, reroll: reroll, canReroll: canReroll, revoice: revoice, setFilter: setFilter,
    FILTER_TYPES: FILTER_TYPES, FILTER_LANES: FILTER_LANES, FILTER_PRESETS: FILTER_PRESETS, fitVoices: fitVoices, validate: validate,
    transposeTune: transposeTune, remapMode: remapMode, retargetTune: retargetTune,
    sectionNames: sectionNames, getSectionTune: getSectionTune, setSectionTune: setSectionTune,
    addSection: addSection, removeSection: removeSection, renameSection: renameSection, sectionDiff: sectionDiff, resetSectionField: resetSectionField,
    resizeBars: resizeBars, setVaryRule: setVaryRule, formatLiveSnippet: formatLiveSnippet,
    formatOrder: formatOrder, parseOrderSpec: parseOrderSpec,
    printText: printText, parseText: parseText, rewrite: rewrite, rewriteBlock: rewriteBlock, whole: whole, alsoIn: alsoIn, print: print, parse: parse, findBlocks: findBlocks, planInsert: planInsert,
    createPlayer: createPlayer, createVaryPlayer: createVaryPlayer, varyGen: varyGen, varyBar: varyBar,
    simulate: simulate, voices: voices, editCell: editCell, fixSlides: fixSlides, slurFault: slurFault, paintSpan: paintSpan, setChord: setChord, setRow: setRow,
    makeUndo: makeUndo, hz: hz, deg: deg, bpm: bpm, presetParams: presetParams
  };
})();
