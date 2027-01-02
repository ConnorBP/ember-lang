'use strict';
// general.cjs - what a machine can judge of a game's first minute, for every game. Used by first_minute_test.cjs.
//   begins(M, src)      nobody touches a button: within ten seconds a line says which button begins, and that button does begin
//   faults(M, src, o)   the words of the first half minute: none leaves the screen, none lies on another or is half covered
//   ending(M, src, e)   the run is lost: a line says why, a line names the button, and one or two presses lead back into the game
// ASCII only.
const { openWords } = require('./words.cjs');
const BTN = { l: 1, r: 2, u: 4, d: 8, a: 16, b: 32, start: 64, select: 128 };

// "a 2, wait 60, r+a 10" -> one mask a tick
function keys(s) {
  const out = [];
  for (const p of s.split(',')) {
    const [k, n] = p.trim().split(/\s+/);
    let m = 0;
    if (k !== 'wait') for (const q of k.split('+')) { if (!(q in BTN)) throw new Error('no button ' + q); m |= BTN[q]; }
    for (let i = 0; i < (n === undefined ? 2 : Number(n)); i++) out.push(m);
  }
  return out;
}

// somebody who has never played: waits a little, presses A, walks about (mostly to the right), presses A at whatever is there
const NEWCOMER = keys('wait 90, a 3, wait 57, a 3, wait 57, a 3, wait 27, r 50, a 4, r 50, a 4, r 30, wait 20, a 4, wait 30, u 30, a 4, wait 20, r 60, r+a 10, r 60, a 4, l 40, a 4, ' +
  'wait 30, d 30, a 4, r 90, r+a 10, r 60, a 4, wait 40, a 4, u 40, r 40, a 4, wait 30, a 4, r 90, a 4, l 60, a 4, u 40, a 4, wait 60, a 4, r 120, r+a 10, r 100, a 4, d 40, a 4, l 80, a 4, wait 60, a 4, ' +
  'r 100, a 4, u 60, a 4, r 100, b 4, wait 40, a 4, r 100, a 4, r 100, a 4, wait 60, a 4, r 200, a 4, u 60, a 4, r 100, a 4');

// the words that mean "this button begins"
const BEGIN = /PRESS (A|START)\b|\bA OR START\b|(^|[^A-Z])A ?\/ ?START\b|(^|[^A-Z])A ?: ?(GO|NEW|PLAY|DRIVE|BEGIN|START|ENTER)\b/;

function begins(M, src, o) {
  const g = openWords(M, Object.assign({ src }, o));
  let said = null, at = 0;
  g.run(600, 0, () => { if (g.t % 10 === 0) { said = g.reads(BEGIN); at = g.t; } return !!said; });
  if (!said) return { ok: false, why: 'ten seconds and no line names the button that begins: ' + g.lines().map((l) => l.s).join(' | ') };
  const button = /PRESS START/.test(said.s) ? BTN.start : BTN.a;
  // does it? the same game goes on with and without the press
  g.run(5, 0);
  const before = new Set(g.lines().map((l) => l.s));
  g.press(button, 100);
  const after = g.lines(), left = after.filter((l) => before.has(l.s)).length;
  const ok = left < Math.max(1, before.size * 0.5) || !g.reads(BEGIN) || after.length - left >= 2;      // (or a question over the title)
  return { ok, said: said.s, at, why: ok ? '' : 'the button of "' + said.s + '" changes nothing' };
}

// from the first letter of a word to the last, without the spaces around it
const span = (w) => [w.x + (w.s.length - w.s.trimStart().length) * 4 * w.sc, w.x2 - (w.s.length - w.s.trimEnd().length) * 4 * w.sc];

// A fault counts when it stands still for 40 ticks: a number that flies off or a word in the middle of a fade is not one.
function faults(M, src, o) {
  const found = new Map();
  const watch = (g, who) => {
    const run = new Map();
    return () => {
      if (g.t % 10) return false;
      const now = new Set();
      const ws = g.words().filter((w) => w.on > 0 && !w.shadow);
      for (const w of ws) {
        if (!w.cam && w.off && w.kept) now.add('leaves the screen: "' + w.s + '" at ' + w.x + ',' + w.y);
        else if (w.on >= 5 && w.whole >= 3 && w.lost >= 2) now.add('is half covered: "' + w.s + '" at ' + w.x + ',' + w.y);
      }
      for (let i = 0; i < ws.length; i++) {
        for (let j = i + 1; j < ws.length; j++) {
          const a = ws[i], b = ws[j];
          if (a.lost > a.on * 0.4 || b.lost > b.on * 0.4 || a.cam || b.cam) continue;
          const [al, ar] = span(a), [bl, br] = span(b);
          if (al >= br || bl >= ar || a.y >= b.y2 || b.y >= a.y2) continue;
          now.add('lies on another: "' + a.s + '" and "' + b.s + '" at ' + a.x + ',' + a.y);
        }
      }
      for (const k of [...run.keys()]) if (!now.has(k)) run.delete(k);
      for (const k of now) { const n = (run.get(k) || 0) + 1; run.set(k, n); if (n === 4 && !found.has(k)) found.set(k, who + ', tick ' + g.t); }
      return false;
    };
  };
  let g = openWords(M, Object.assign({ src }, o));
  g.run(600, 0, watch(g, 'nobody plays'));
  g = openWords(M, Object.assign({ src }, o));
  g.run(1800, (i) => NEWCOMER[i % NEWCOMER.length], watch(g, 'a newcomer'));
  return [...found].map(([k, v]) => k + ' (' + v + ')');
}

// e: { keys, max, end, why, back: [buttons], again (what is read when one is back; default: the end is gone), inject, saves }
function ending(M, src, e) {
  const g = openWords(M, { src, inject: e.inject, extra: e.extra, saves: e.saves, seed: e.seed });
  const k = e.keys ? keys(e.keys) : NEWCOMER, from = e.loop || 0;
  const key = (i) => (i < k.length ? k[i] : k[from + ((i - from) % (k.length - from))]);
  let over = false;
  g.run(e.max || 5400, key, () => { over = g.t % 5 === 0 && !!g.reads(e.end); return over; });
  if (!over) return { ok: false, why: 'the run never ended: ' + g.lines().map((l) => l.s).join(' | ') };
  let why = null, button = null;
  g.run(240, 0, () => { if (g.t % 5 === 0) { why = why || g.reads(e.why); button = button || g.reads(/(^|[^A-Z])(A|START|B) ?[:\/]|PRESS (A|START)|(A|START) ?: ?|START:|A \/ START|A OR START/); } return false; });
  if (!why) return { ok: false, why: 'no line says why: ' + g.lines().map((l) => l.s).join(' | ') };
  if (!button) return { ok: false, why: 'no line names a button: ' + g.lines().map((l) => l.s).join(' | ') };
  const back = e.back || ['a'];
  if (back.length > 2) throw new Error('more than two presses');
  let ok = false;
  for (const b of back) { g.tick(BTN[b]); g.run(70, (i) => (i < 2 ? BTN[b] : 0), () => { if (g.t % 5 === 0) ok = ok || (e.again ? !!g.reads(e.again) : !g.reads(e.end)); return false; }); }
  return { ok, said: why.s, why: ok ? '' : back.length + ' presses do not lead back: ' + g.lines().map((l) => l.s).join(' | ') };
}
module.exports = { BTN, keys, NEWCOMER, BEGIN, begins, faults, ending };
