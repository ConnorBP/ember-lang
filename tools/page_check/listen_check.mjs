// node listen_check.mjs [repo_root] : what one hears in the Music tab is what the game plays (web/console/music_ear.js, ide_music.js), in the real page.
//   HS=/path/to/chromium OUT=/some/dir [PORT=9501 DBG=9511] [ONLY=regexp of section names] node tools/page_check/listen_check.mjs [repo_root]
// Sections: samples (ten tunes of the shipped games: run by a game on the page, and heard from the list of the tab; what both ask the speaker for is the same, and played through the
// page's own synth (audio.js, with its reverb, glue and filters) into a file of samples each they are the same samples), start (from the press of Play to the first note: in pictures
// of the page, the milliseconds are told), change (a note changed while the tune plays is heard at the next bar at the latest, and the tune does not begin anew), pad (a tune with
// pad, reverb, glue, send and duck: the mix is on in the tab). Controls: another tune gives other samples; the roll's own player, which the tab had before, gives other ones too.
// No verdict hangs on a time. console/tests/music_ear_test.cjs compares more tunes, for longer, without a page.
import fs from 'node:fs';
import path from 'node:path';
import { start, sleep } from './lib_author.mjs';
import { tool } from './person.mjs';

const S = start(9501, 9511), { check, root } = S;
await S.begin();
const { ev, evj, wait } = S, q = (x) => JSON.stringify(x);

// the page tells what it asks the speaker for: each call of audio.play with the tick it belongs to, and the second console as soon as it is made
const WATCH = `(function () {
  const EP = window.EP = window.EP || {}, keep = {}; window.__asked = [];
  [['Audio', function (made) { window.__audio = made; }], ['MusicEar', null]].forEach(function (x) {
    Object.defineProperty(EP, x[0], { configurable: true, enumerable: true, get: function () { return keep[x[0]]; }, set: function (v) { const c = v.create; v.create = function (o) { if (!x[1]) window.__second = o; const made = c(o); if (x[1]) x[1](made); return made; }; keep[x[0]] = v; } });
  });
})()`;
const RECORD = `(function () {
  const a = window.__audio; if (a.__watched) { window.__asked = []; return true; }
  const play = a.play; a.__watched = true;
  a.play = function (recs, frame, mf, flt, mix) { const m = window.__tab ? window.__second : EP.App.M; window.__asked.push({ t: m ? m._ec_stat(0) : -1, r: Array.from(recs), f: flt ? Array.from(flt) : null, m: mix ? Array.from(mix) : null, at: performance.now() }); return play.apply(a, arguments); };
  return true;
})()`;
// the samples: the same calls into the page's own synth, which plays into a file instead of the speaker. The dice are the same for both.
const SAMPLES = `(async function (calls, seconds) {
  const rate = 44100, off = new OfflineAudioContext(2, rate * seconds, rate); Object.defineProperty(off, 'state', { configurable: true, get: function () { return 'running'; } }); off.close = off.resume = off.suspendAll = function () { return Promise.resolve(); };
  const Real = window.AudioContext, dice = Math.random; let seed = 7; Math.random = function () { seed = (seed * 16807) % 2147483647; return seed / 2147483647; };
  window.AudioContext = function () { return off; };
  const a = EP.Audio.create({ loadScript: function () { return Promise.resolve(); } }); a.setVolume(0.7); a.unlock();
  try { if (calls.some(function (c) { return c.f || c.m; })) { a.play(new Int32Array([0, 20, 20, 1, 0]), undefined, undefined, new Int32Array(24).fill(1), new Int32Array(calls.filter(function (c) { return c.m; })[0] ? calls.filter(function (c) { return c.m; })[0].m : 16)); await new Promise(function (r) { setTimeout(r, 400); }); } } catch (e) { /* the filters are not there: both play without */ }
  const first = calls[0].t, real = OfflineAudioContext.prototype;
  calls.forEach(function (c) { const at = Math.ceil((c.t - first + 1) / 60 * rate / 128) * 128 / rate; if (at < seconds) real.suspend.call(off, at).then(function () { a.play(new Int32Array(c.r), undefined, undefined, c.f ? new Int32Array(c.f) : undefined, c.m ? new Int32Array(c.m) : undefined); real.resume.call(off); }).catch(function () { /* two calls at one place: the first one plays */ }); });
  const buf = await off.startRendering();
  window.AudioContext = Real; Math.random = dice;
  const d = [buf.getChannelData(0), buf.getChannelData(1)]; let sum = 0, peak = 0; for (let i = 0; i < d[0].length; i++) { sum += d[0][i] * d[0][i]; peak = Math.max(peak, Math.abs(d[0][i])); }
  return { d: d, loud: Math.sqrt(sum / d[0].length), peak: peak };
})`;
const plain = (text) => '@entry\nfn begin() -> i64 { music(r"""' + text + '"""); return 1; }\n@on_tick\nfn tick() { cls(0); }\n';
const TICKS = 200, key = (l) => l.map((c) => [c.r.join(','), c.f && c.f.join(','), c.m && c.m.join(',')].join('|'));

const setText = async (src) => { await ev(`EP.App.editor().replaceAll(${q(src)}, { notify: true, kind: 'cmd' })`); await wait(`EP.App.editor().getValue() === ${q(src)}`, 5000); };

// ten games' first tune, as they stand in the code
const tunes = [];
for (const g of ['ridge_run', 'cairnlight', 'updraft', 'mosskeep', 'romis_castle', 'sunward', 'warmlings', 'steamworks', 'last_ember', 'tidewatch']) {
  const dir = path.join(root, 'console', 'carts', g);
  for (const f of fs.readdirSync(dir).sort()) { const m = /r"""(tune [a-z][\s\S]*?)"""/.exec(f.endsWith('.ember') ? fs.readFileSync(path.join(dir, f), 'utf8') : ''); if (m) { tunes.push({ game: g, text: m[1], name: /^tune (\S+)/.exec(m[1])[1] }); break; } }
}
check(tunes.length === 10 && new Set(tunes.map((t) => t.text)).size === 10, 'ten different tunes of ten games: ' + tunes.map((t) => t.game + ' ' + t.name).join(', '));

await S.g.send('Page.addScriptToEvaluateOnNewDocument', { source: WATCH });
check(await S.boot(1280, 900, false, 'hello'), 'the page is there');
await S.press(900, 890); await S.key('m', 'KeyM', 77); await S.key('m', 'KeyM', 77);             // a press: the browser lets the page make sound
check(await wait('window.__audio && window.__audio.running()', 10000), 'sound is on');
await ev(RECORD);

// the list of the tunes (the desk is open when a tune was being changed)
const atList = async (what) => { await ev(tool('music')); await wait("window.__second && document.querySelector('#musicBody .mk-home')", 30000); if (!(await ev("document.getElementById('musicBody').classList.contains('mk-at-home')"))) await S.pressEl("document.querySelector('#musicBody .mk-back')", 'All tunes'); await wait(`document.querySelector(${q(what)}) && document.querySelector(${q(what)}).getClientRects().length`, 10000); };
// a tune heard from the list of the tab, `ticks` long; what it asked for
async function heard(text, ticks) {
  await setText('@on_tick\nfn tick() { cls(0); }\nfn theirs() {\n    music(r"""' + text + '""");\n}\n');
  await atList('#musicBody .mk-hear');
  // counted from the press on: until then the game plays, and it keeps its tune while its text is changed ("Keep playing while I edit")
  await ev(`(function () { const b = document.querySelector('#musicBody .mk-hear'); b.addEventListener('click', function f() { b.removeEventListener('click', f, true); window.__tab = true; window.__asked = []; }, true); window.__asked = []; })()`);
  await S.pressEl("document.querySelector('#musicBody .mk-hear')", 'Hear'); await wait('window.__tab === true', 5000);
  await wait(`window.__asked.length && window.__second._ec_stat(0) >= ${ticks}`, 60000);
  await S.pressEl("document.querySelector('#musicBody .mk-hear')", 'Stop');
  const l = (await evj('window.__asked')).filter((c) => c.t <= ticks); await ev('window.__tab = false; 1'); return l;
}
async function played(text, ticks) {
  await ev(tool('code')); await setText(plain(text)); await wait("document.getElementById('statusChip').dataset.state === 'LIVE'", 20000);
  await ev("document.getElementById('btnRun').getAttribute('aria-label') === 'Pause' && document.getElementById('btnRun').click()");
  await ev(`(function () { window.__tab = false; window.__asked = []; EP.App.compile('reset'); EP.App.step(0, ${ticks}); })()`);
  const l = (await evj('window.__asked')).filter((c) => c.t <= ticks);
  await ev("document.getElementById('btnRun').getAttribute('aria-label') !== 'Pause' && document.getElementById('btnRun').click()"); return l;
}
const evp = async (expr) => JSON.parse(await ev(`(async function () { return JSON.stringify(await ${expr}); })()`));
const diff = (a, b) => evp(`(async function () { const r = ${SAMPLES}, x = await r(${q(a)}, 3), y = await r(${q(b)}, 3); let most = 0, where = -1; for (let ch = 0; ch < 2; ch++) for (let i = 0; i < x.d[ch].length; i++) { const e = Math.abs(x.d[ch][i] - y.d[ch][i]); if (e > most) { most = e; where = i; } } return { most: most, where: where, loud: x.loud, peak: x.peak }; })()`);

let last = null;
await S.section('samples', async () => {
  for (const t of tunes) {
    const g = await played(t.text, TICKS), l = await heard(t.text, TICKS), a = key(g), b = key(l), n = Math.min(a.length, b.length);
    let at = -1; for (let i = 0; i < n && at < 0; i++) if (a[i] !== b[i] || g[i].t !== l[i].t) at = i;
    check(at < 0 && n > 3 && Math.abs(a.length - b.length) <= 1, t.game + ' ' + t.name + ': the tab asks for what the game asks for, tick for tick (' + a.length + ' and ' + b.length + ' calls in ' + TICKS + ' ticks' + (at < 0 ? '' : ', other from call ' + at + ', ticks ' + g[at].t + ' and ' + l[at].t) + ')');
    const d = await diff(g, l);
    check(d.most < 1e-4 && d.loud > 1e-4, t.game + ' ' + t.name + ': and the samples are the same: at most ' + d.most.toExponential(1) + ' apart, loudness ' + d.loud.toFixed(4) + ', peak ' + d.peak.toFixed(3));
    if (last) { const o = await diff(last, l); check(o.most > 0.01, 'control: another tune is ' + o.most.toFixed(3) + ' apart'); last = null; } else last = l;
  }
});

await S.section('start', async () => {
  await ev(tool('code')); await setText('@on_tick\nfn tick() { cls(0); }\n' + 'fn theirs() {\n    music(r"""' + tunes[0].text + '""");\n}\n'); await atList('#musicBody .mk-open');
  await S.pressEl("document.querySelector('#musicBody .mk-open')", 'Change');
  const got = [];
  for (let i = 0; i < 5; i++) {
    await ev(`(function () { window.__tab = true; window.__asked = []; window.__frames = 0; window.__pressed = 0; const b = Array.prototype.filter.call(document.querySelectorAll('#musicBody .mk-play'), function (x) { return x.getClientRects().length; })[0];
      b.addEventListener('click', function f() { b.removeEventListener('click', f, true); window.__pressed = performance.now(); window.__asked = []; window.__frames = 0; (function n() { if (!window.__asked.length) { window.__frames++; requestAnimationFrame(n); } })(); }, true); })()`);
    await S.pressEl("Array.prototype.filter.call(document.querySelectorAll('#musicBody .mk-play'), function (x) { return x.getClientRects().length; })[0]", 'Play'); await wait('window.__asked.length > 0', 20000);
    got.push(await evj('({ frames: window.__frames, ms: Math.round((window.__asked[0].at - window.__pressed) * 10) / 10 })'));
    await S.pressEl("Array.prototype.filter.call(document.querySelectorAll('#musicBody .mk-play'), function (x) { return x.getClientRects().length; })[0]", 'Stop'); await sleep(200);
  }
  console.log('     from the press to the first note: ' + got.map((x) => x.ms + ' ms').join(', ') + ' (told, not judged)');
  check(got.every((x) => x.frames <= 9), 'start: the first note comes within nine pictures of the press (150 ms on a screen of 60 a second): ' + got.map((x) => x.frames).join(', '));
});

await S.section('change', async () => {
  const T = 'tune walk tps 6 key C mode major lead pulse 9\nlead   0...............|1...............|2...............|3...............\nchords 0000';
  await ev(tool('code')); await setText('@on_tick\nfn tick() { cls(0); }\nfn theirs() {\n    music(r"""' + T + '""");\n}\n'); await atList('#musicBody .mk-open');
  await S.pressEl("document.querySelector('#musicBody .mk-open')", 'Change'); await ev('window.__tab = true; window.__asked = []; 1');
  await S.pressEl("Array.prototype.filter.call(document.querySelectorAll('#musicBody .mk-play'), function (x) { return x.getClientRects().length; })[0]", 'Play');
  const BAR = 16 * 6; await wait(`window.__second._ec_stat(0) >= ${BAR + 10}`, 30000);
  const at = await ev(`(function () { const t = window.__second._ec_stat(0), i = document.querySelector('#musicBody .mk-lane-in'); i.value = i.value.replace('|2', '|9').replace('|3', '|9'); i.dispatchEvent(new Event('input', { bubbles: true })); return t; })()`);
  await wait(`window.__second._ec_stat(0) >= ${at + 2 * BAR}`, 30000);
  const l = await evj('window.__asked'), f = (c) => c.r[1], before = l.filter((c) => c.t <= at).map(f), after = l.filter((c) => c.t > at && c.r[1] > 2 * Math.max.apply(null, before));
  check(after.length > 0 && after[0].t - at <= BAR + 1, 'change: changed at tick ' + at + ', the new note is heard at tick ' + (after[0] && after[0].t) + ' (a bar has ' + BAR + ')');
  check(l.every((c, i) => !i || c.t >= l[i - 1].t) && l.filter((c) => f(c) === before[0] && c.t > at).every((c) => c.t > 3 * BAR), 'change: and the tune did not begin anew');
  await ev("EP.App.phone.active()"); await ev(tool('code'));
});

await S.section('pad', async () => {
  const T = 'tune rich tps 6 key D mode dorian lead pulse 9 bass saw 8 pad saw\nreverb 8 5 4\nsend pad 12\nglue warm 11\nduck 6 180\nlead   3...4...5...4...|3...2...1.......\nbass   r...f...r...f...|r...f...r.......\ndrums  1...2...1...2...|1...2...1...2...\npad    0...............|c......-........\nchords 04';
  const g = await played(T, TICKS), l = await heard(T, TICKS), a = key(g), b = key(l), n = Math.min(a.length, b.length);
  check(n > 5 && a.slice(0, n).join() === b.slice(0, n).join() && l.every((c) => c.m && c.m[2] > 0 && c.m[8] > 0 && c.m[11] > 0), 'pad: a tune with pad, reverb, glue, send and duck asks for the same in the tab, with the whole mix (' + l.length + ' calls)');
  const d = await diff(g, l), bare = await diff(g, l.map((c) => Object.assign({}, c, { m: null, r: c.r.filter((x, i) => !(c.r[i - i % 5] & 2048)) })));
  check(d.most < 1e-4, 'pad: the samples are the same: at most ' + d.most.toExponential(1) + ' apart');
  check(bare.most > 0.01, 'control: without the pad and the mix, as the tab played it before, they are ' + bare.most.toFixed(3) + ' apart');
  await atList('#musicBody .mk-open'); await S.pressEl("Array.prototype.filter.call(document.querySelectorAll('#musicBody .mk-item'), function (l) { return l.querySelector('.mk-item-t').textContent.indexOf('rich - ') === 0; })[0].querySelector('.mk-open')", 'Change rich');
  const also = await ev("document.querySelector('#musicBody .mk-also').textContent");
  check(/^Also in this tune: a pad/.test(also) && !/without it/.test(also), 'pad: the tab names them and no longer says that they are not heard here: ' + also);
});

{ const e = S.errs(); check(e.length === 0, 'no errors in the page\'s console' + (e.length ? ': ' + e.slice(0, 3).join(' | ') : '')); }
S.finish('listen_check');
