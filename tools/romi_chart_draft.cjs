#!/usr/bin/env node
// romi_chart_draft.cjs [REPO] [--write]
// A dev tool for GLASSKEY HALL (never shipped in the cart). It reads the four judged tunes out of
// console/carts/glasskey_hall/audio.ember, seeds a chart for each from the lead onsets and the kick and snare hits (plan 3.6), places
// glass keys, holds and chords by the rules of each song, and writes console/carts/glasskey_hall/charts_data.ember (with --write) or
// prints the statistics. The output is deterministic. An author edits the drafts; the lint in glasskey_hall_test.cjs is the judge.
// Chart text: one block per order entry, four rows (lanes 1..4), x ink tap, h ink hold head then = for its steps, o glass, . empty.
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv.find((a, i) => i >= 2 && !a.startsWith('-')) || path.join(__dirname, '..'));
const WRITE = process.argv.includes('--write');
const audio = fs.readFileSync(path.join(REPO, 'console/carts/glasskey_hall/audio.ember'), 'utf8');

const SONGS = [
  { fn: 'candlestep', glassFrom: 112, cap: 2.0, glassMin: 6, glassPerBar: 0.5, holds: false, chords: false,
    lv: [{ thr: 3 }, { thr: 2 }, { thr: 2, dr: 1 }, { thr: 2, dr: 1 }, { thr: 3 }] },
  { fn: 'inkglass', glassFrom: 80, cap: 3.5, glassMin: 12, glassPerBar: 0.75, holds: true, chords: false,
    lv: [{ thr: 2 }, { thr: 1 }, { thr: 1, dr: 1 }, { thr: 1 }, { thr: 1, dr: 1 }] },
  { fn: 'turretreel', glassFrom: 48, cap: 5.0, glassMin: 16, glassPerBar: 1.0, holds: true, chords: true,
    lv: [{ thr: 2 }, { thr: 1, ch: 1 }, { thr: 1, dr: 2, ch: 1 }, { thr: 1, ch: 1 }, { thr: 2 }, { thr: 1, dr: 2, ch: 1 }] },
  { fn: 'hushnocturne', glassFrom: 48, cap: 7.0, glassMin: 24, glassPerBar: 1.25, holds: true, chords: true,
    lv: [{ thr: 1 }, { thr: 1, ch: 1 }, { thr: 1, dr: 2, ch: 1 }, { thr: 1, ch: 1 }, { thr: 1, dr: 2, ch: 1 }, { thr: 3 }] },
];

function parseTune(name) {
  const m = audio.match(new RegExp('fn tune_' + name + '\\(\\) \\{\\n    music\\(r"""([\\s\\S]*?)"""\\);'));
  if (!m) throw new Error('tune ' + name + ' not found');
  const lines = m[1].split('\n').map((l) => l.trimEnd()).filter((l) => l.trim());
  const tune = { main: {}, secs: {}, order: [], tps: 0 };
  let cur = tune.main;
  for (const l of lines) {
    const w = l.trim().split(/\s+/);
    if (w[0] === 'tune') tune.tps = +w[w.indexOf('tps') + 1];
    else if (w[0] === 'section') { cur = {}; tune.secs[w[1]] = cur; }
    else if (w[0] === 'order') tune.order = w.slice(1).map((e) => { const [n, b] = e.split(':'); return { sec: n, bars: +b }; });
    else if (['lead', 'bass', 'arp', 'drums', 'chords'].includes(w[0])) cur[w[0]] = l.trim().slice(w[0].length).trim();
  }
  tune.sec = (n) => { const s = n === 'main' ? tune.main : tune.secs[n]; return (lane) => (s[lane] !== undefined ? s[lane] : tune.main[lane]); };
  return tune;
}
const rows = (s) => (s ? s.split('|') : []);
const isDeg = (c) => /[0-9a-e]/.test(c);
const degVal = (c) => parseInt(c, 16);

// the flat step list of one song: for every order entry, per step: lead char, length of the note (steps), drum mask, strength
function flatten(tune) {
  const out = [];
  let base = 0;
  tune.order.forEach((e, pos) => {
    const g = tune.sec(e.sec);
    const lead = rows(g('lead')), drums = rows(g('drums'));
    const steps = [];
    for (let b = 0; b < e.bars; b++) {
      const lr = lead[b % lead.length] || '', dr = drums[b % drums.length] || '................';
      for (let i = 0; i < 16; i++) steps.push({ lead: lr[i] || '.', dr: /\d/.test(dr[i] || '.') ? +dr[i] : 0 });
    }
    // note lengths: onset to the next non-hold char
    for (let i = 0; i < steps.length; i++) {
      if (!isDeg(steps[i].lead)) continue;
      let n = 1;
      while (i + n < steps.length && (steps[i + n].lead === '.' || steps[i + n].lead === '~')) n++;
      steps[i].len = n;
    }
    out.push({ pos, sec: e.sec, bars: e.bars, base, steps });
    base += e.bars * 16;
  });
  return { entries: out, total: base };
}

const strength = (s) => (s % 16 === 0 ? 4 : s % 8 === 0 ? 3 : s % 4 === 0 ? 2 : s % 2 === 0 ? 1 : 0);

function lcg(seed) { let s = seed >>> 0; return () => { s = (Math.imul(s, 1103515245) + 12345) >>> 0; return s >>> 8; }; }

function draft(song, si) {
  const tune = parseTune(song.fn), tps = tune.tps;
  const fl = flatten(tune), total = fl.total;
  const minGap = Math.ceil(16 / tps);                  // steps between same-lane keys
  const rnd = lcg(0x6b657973 + si * 7919);
  // cells: per step per lane 0 empty, 1 ink, 2 glass, 3 hold continuation
  const cell = []; for (let i = 0; i < total; i++) cell.push([0, 0, 0, 0]);
  const held = []; for (let i = 0; i < total; i++) held.push(0);   // 1 = a hold spans this step in some lane
  const keysAt = (s) => cell[s].filter((c) => c === 1 || c === 2).length;
  const laneBusy = (s, lane, gap) => {
    for (let d = -gap + 1; d <= gap - 1; d++) { const t = s + d; if (t >= 0 && t < total && cell[t][lane] !== 0) return true; }
    return false;
  };
  // degree to lane by quantiles of the candidate degrees
  const degs = [];
  fl.entries.forEach((e) => e.steps.forEach((st) => { if (isDeg(st.lead)) degs.push(degVal(st.lead)); }));
  degs.sort((a, b) => a - b);
  const q = [degs[Math.floor(degs.length * 0.25)], degs[Math.floor(degs.length * 0.5)], degs[Math.floor(degs.length * 0.75)]];
  const laneAbs = (d) => (d < q[0] ? 0 : d < q[1] ? 1 : d < q[2] ? 2 : 3);
  // a bar's own contour: its lowest degree is the left of the keys and its highest the right (span at least 4 degrees)
  const barLane = (e, i, d) => {
    const b0 = Math.floor(i / 16) * 16; let lo = 99, hi = -1;
    for (let k = b0; k < b0 + 16 && k < e.steps.length; k++) if (isDeg(e.steps[k].lead)) { lo = Math.min(lo, degVal(e.steps[k].lead)); hi = Math.max(hi, degVal(e.steps[k].lead)); }
    if (hi - lo < 2) return laneAbs(d);
    const span = Math.max(hi - lo + 1, 4);
    return Math.min(3, Math.floor(((d - lo) * 4) / span));
  };
  const inkWindow = (s) => {           // dark keys in the 2 s window ending at step s (inclusive)
    const t0 = s * tps - 119; let n = 0;
    for (let t = Math.max(0, Math.ceil(t0 / tps)); t <= s; t++) n += cell[t].filter((c) => c === 1).length;
    return n;
  };
  const capN = Math.floor(song.cap * 2);
  const skipped = [];
  const extra = [];                  // candidate steps that did not become ink (glass seeds)
  let lastLane = 1;
  const tryInk = (s, pref, len, e, lv) => {
    if (cell[s].some((c) => c !== 0)) return false;
    if (held[s] && !(song.chords)) return false;
    const order = [0, 1, 2, 3].sort((a, b) => Math.abs(a - pref) - Math.abs(b - pref) || (a === lastLane ? 1 : 0) - (b === lastLane ? 1 : 0));
    for (const lane of order) {
      if (laneBusy(s, lane, minGap)) continue;
      if (held[s] && song.chords && keysAt(s) >= 1) continue;
      // a hold needs room
      let hold = 0;
      if (song.holds && len >= 6 && strength(s - e.base) >= 3) {
        hold = len - 1;
        const end = e.base + e.bars * 16;
        while (hold > 0 && s + hold >= end) hold--;
        for (let k = 1; k <= hold; k++) {
          const t = s + k;
          if (cell[t].some((c) => c !== 0) && true) { hold = k - 1; break; }
          if (held[t]) { hold = k - 1; break; }
        }
        if (hold < 4) hold = 0;
        else if (laneBusy(s + hold, lane, minGap)) hold = 0;
      }
      // density
      cell[s][lane] = 1;
      if (inkWindow(s) > capN) { cell[s][lane] = 0; return false; }
      if (hold) { for (let k = 1; k <= hold; k++) { cell[s + k][lane] = 3; held[s + k] = 1; } }
      lastLane = lane;
      return true;
    }
    return false;
  };
  fl.entries.forEach((e) => {
    const lv = song.lv[e.pos] || song.lv[song.lv.length - 1];
    e.steps.forEach((st, i) => {
      const s = e.base + i, str = strength(i);
      const onset = isDeg(st.lead);
      const kick = (st.dr & 1) !== 0, snare = (st.dr & 2) !== 0;
      let want = false, pref = 1, len = 1;
      if (onset && str >= lv.thr) { want = true; pref = barLane(e, i, degVal(st.lead)); len = st.len; }
      else if (!onset && lv.dr && ((lv.dr === 1 && (snare || kick) && str >= 3) || (lv.dr === 2 && (snare || kick) && str >= 2))) {
        want = true; pref = snare ? 2 + (i % 2) : (i % 4 === 0 ? 0 : 1);
      }
      if (want) { if (!tryInk(s, pref, len, e, lv)) skipped.push({ s, pref, e }); }
      else if (onset && str >= 1) skipped.push({ s, pref: barLane(e, i, degVal(st.lead)), e });
      else if (!onset && str >= 1) extra.push({ s, pref: (i >> 2) % 4, e });
    });
  });
  // chords (song 3+): a second ink key on the bar's first step, two lanes away
  if (song.chords) {
    fl.entries.forEach((e) => {
      const lv = song.lv[e.pos] || song.lv[song.lv.length - 1];
      if (!lv.ch) return;
      for (let b = 0; b < e.bars; b += 2) {
        const s = e.base + b * 16 + 8 * ((b >> 1) % 2);
        if (s >= total) continue;
        const lanes = [0, 1, 2, 3].filter((l) => cell[s][l] === 1);
        if (lanes.length !== 1) continue;
        const l0 = lanes[0];
        for (const l of [(l0 + 2) % 4, (l0 + 3) % 4, (l0 + 1) % 4]) {
          if (laneBusy(s, l, minGap) || held[s]) continue;
          if (cell[s][l] !== 0) continue;
          cell[s][l] = 1;
          if (inkWindow(s) > capN) { cell[s][l] = 0; continue; }
          break;
        }
      }
    });
  }
  // hands: lanes 0-1 and lanes 2-3 each carry at least 45% of the ink keys (R9 asks for 40%)
  for (let pass = 0; pass < 6; pass++) {
    let h1 = 0, h2 = 0;
    for (let s = 0; s < total; s++) for (let l = 0; l < 4; l++) if (cell[s][l] === 1) { if (l < 2) h1++; else h2++; }
    const heavy = h1 > h2 ? 0 : 1;
    if (Math.min(h1, h2) / (h1 + h2) >= 0.46) break;
    let moved = 0;
    for (let s = 0; s < total && Math.min(h1, h2) / (h1 + h2) < 0.48; s++) {
      for (let l = heavy * 2; l < heavy * 2 + 2; l++) {
        if (cell[s][l] !== 1 || (s + 1 < total && cell[s + 1][l] === 3) || keysAt(s) !== 1) continue;
        const tgt = heavy === 0 ? [2, 3] : [1, 0];
        for (const nl of (l % 2 === 0 ? tgt : tgt.slice().reverse())) {
          if (cell[s][nl] !== 0 || laneBusy(s, nl, minGap) || held[s]) continue;
          cell[s][l] = 0; cell[s][nl] = 1; moved++;
          if (heavy === 0) { h1--; h2++; } else { h2--; h1++; }
          break;
        }
        break;
      }
    }
    if (!moved) break;
  }
  // lead-in: no key before 2 bars; the last bar is free of keys (R10)
  for (let s = 0; s < total; s++) {
    if (s < 32 || s >= total - 16) for (let l = 0; l < 4; l++) { if (cell[s][l] === 1) { cell[s][l] = 0; } if (cell[s][l] === 3 && (s < 32 || s >= total - 16)) cell[s][l] = 0; }
  }
  // a hold whose head was removed leaves orphans: clear continuation cells with no head
  for (let l = 0; l < 4; l++) for (let s = 0; s < total; s++) if (cell[s][l] === 3 && !(s > 0 && (cell[s - 1][l] === 1 || cell[s - 1][l] === 3))) cell[s][l] = 0;
  for (let s = 0; s < total; s++) held[s] = cell[s].some((c) => c === 3) ? 1 : 0;
  // glass: seeds are skipped lead onsets; after the intro each 4-bar group gets its share, the song its minimum
  const inkNear = (s, lane, ticks) => { for (let d = -Math.ceil(ticks / tps); d <= Math.ceil(ticks / tps); d++) { const t = s + d; if (t >= 0 && t < total && Math.abs(d * tps) <= ticks && cell[t][lane] === 1) return true; } return false; };
  const glassOk = (s, lane) => {
    if (s < song.glassFrom || s >= total - 16) return false;
    if (cell[s][lane] !== 0 || held[s]) return false;
    if (keysAt(s) >= 1) return false;               // glass keeps to its own step, keys at most 2 anywhere
    if (laneBusy(s, lane, minGap)) return false;
    if (lane === 0 && inkNear(s, 1, 12)) return false;
    if (lane === 1 && inkNear(s, 0, 12)) return false;
    return true;
  };
  let glass = 0;
  const place = (sd) => {
    const order = [0, 1, 2, 3].sort((a, b) => Math.abs(a - sd.pref) - Math.abs(b - sd.pref));
    for (const lane of order) if (glassOk(sd.s, lane)) { cell[sd.s][lane] = 2; glass++; return true; }
    return false;
  };
  const target = Math.max(song.glassMin + 2, Math.ceil((total / 16) * song.glassPerBar));
  const cand = skipped.concat(extra).filter((c) => c.s >= song.glassFrom && c.s < total - 16).sort((a, b) => a.s - b.s);
  // spread evenly: pick every nth candidate, then top up
  const stride = Math.max(1, Math.floor(cand.length / target));
  for (let i = Math.floor(stride / 2); i < cand.length && glass < target; i += stride) place(cand[i]);
  for (let pass = 0; pass < 3 && glass < target; pass++) for (let i = pass; i < cand.length && glass < target; i += 3) if (cell[cand[i].s].every((c) => c === 0)) place(cand[i]);
  // R5: every 4 bars after the intro hold a glass key
  for (let g = Math.ceil(song.glassFrom / 64); g * 64 + 64 <= total - 16; g++) {
    let has = false;
    for (let s = g * 64; s < g * 64 + 64 && s < total; s++) if (cell[s].includes(2)) has = true;
    if (!has) for (const sd of cand) if (sd.s >= g * 64 && sd.s < g * 64 + 64 && place(sd)) break;
  }
  return { tune, fl, cell, tps, total, song };
}

function textFor(d) {
  const out = [];
  d.fl.entries.forEach((e) => {
    const lines = ['chart ' + e.pos + ' ' + e.sec];
    for (let l = 0; l < 4; l++) {
      let s = 'k' + (l + 1) + '  ';
      for (let b = 0; b < e.bars; b++) {
        if (b) s += '|';
        for (let i = 0; i < 16; i++) {
          const st = e.base + b * 16 + i, c = d.cell[st][l];
          const prev = st > 0 ? d.cell[st - 1][l] : 0;
          if (c === 1) s += d.cell[st + 1] && d.cell[st + 1][l] === 3 ? 'h' : 'x';
          else if (c === 2) s += 'o';
          else if (c === 3) s += '=';
          else s += '.';
        }
      }
      lines.push(s);
    }
    out.push(lines.join('\n'));
  });
  return out;
}

function stats(d) {
  let ink = 0, glass = 0, hold = 0, chord = 0, h1 = 0, h2 = 0, maxw = 0;
  const lanes = [0, 0, 0, 0];
  for (let s = 0; s < d.total; s++) {
    const n = d.cell[s].filter((c) => c === 1).length;
    if (n === 2) chord++;
    d.cell[s].forEach((c, l) => { if (c === 1) { ink++; lanes[l]++; if (l < 2) h1++; else h2++; if (s + 1 < d.total && d.cell[s + 1][l] === 3) hold++; } if (c === 2) glass++; });
    let w = 0; for (let t = Math.max(0, Math.ceil((s * d.tps - 119) / d.tps)); t <= s; t++) w += d.cell[t].filter((c) => c === 1).length;
    maxw = Math.max(maxw, w);
  }
  return { ink, glass, hold, chord, lanes: lanes.join('/'), hand1: (h1 / ink * 100).toFixed(0) + '%', hand2: (h2 / ink * 100).toFixed(0) + '%', maxPer2s: maxw, cap2s: Math.floor(d.song.cap * 2) };
}

const all = SONGS.map((s, i) => draft(s, i));
all.forEach((d, i) => console.log('song ' + (i + 1) + ' ' + d.song.fn + ' ' + JSON.stringify(stats(d))));
if (WRITE) {
  let src = '// GLASSKEY HALL - the four charts (plan 3.6), one block per order entry of each tune. GENERATED by tools/romi_chart_draft.cjs from the\n' +
    '// lead onsets and drum hits of audio.ember, then free to edit by hand: glasskey_hall_test.cjs lints every rule (R1..R10) against the tunes.\n' +
    '// A block: "chart POS SECTION", then rows k1..k4 = lanes LEFT, DOWN, B, A (swappable) in the 16-step bar grid of its section; x ink tap,\n' +
    '// h ink hold head (the = steps continue it), o glass (never strike), . empty. chart_pos() returns the steps it parsed.\n';
  all.forEach((d, i) => {
    const blocks = textFor(d);
    src += '\nfn chart_s' + (i + 1) + '(pos: i64, lane: i64, base: i64) -> i64 {\n';
    blocks.forEach((b, p) => {
      const ls = b.split('\n');
      src += '    // ' + ls[0] + '\n';
      for (let l = 0; l < 4; l++) src += '    if (pos == ' + p + ' && lane == ' + l + ') { return chart_row(' + l + ', base, "' + ls[l + 1].slice(4) + '"); }\n';
    });
    src += '    return 0;\n}\n';
  });
  fs.writeFileSync(path.join(REPO, 'console/carts/glasskey_hall/charts_data.ember'), src);
  console.log('wrote charts_data.ember (' + src.length + ' bytes)');
}
