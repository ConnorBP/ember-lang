// node console/tests/music_ear_test.cjs [ROOT] [MODULE]
// What the Music tab plays is what a game plays (web/console/music_ear.js): tunes of the shipped games run in a game of their own and in the tab's little game, each in a console
// of its own, and every sound the two consoles ask for is compared, tick by tick: the notes, the filters of the lanes and the mix (reverb, sends, glue, ducking). Also: a tune that
// uses every word of the engine, a change while it plays, a section, a lane that is silent, a cue and its end. Controls: another tempo, a tune without its pad.
'use strict';
const fs = require('fs'), path = require('path'), vm = require('vm');
const ROOT = path.resolve(process.argv[2] || path.join(__dirname, '..', '..')), MODULE = path.resolve(process.argv[3] || path.join(ROOT, 'web', 'console', 'ember_console.js'));
const win = { console, TextEncoder }; win.window = win; vm.createContext(win);
for (const f of ['ide_lex.js', 'ide_sym.js', 'music_kit.js', 'music_find.js', 'music_ear.js']) vm.runInContext(fs.readFileSync(path.join(ROOT, 'web', 'console', f), 'utf8'), win, { filename: f });
const K = win.EP.Music, F = win.EP.MusicFind, E = win.EP.MusicEar;
let checks = 0, fails = 0;
function check(ok, what) { checks++; if (!ok) { fails++; console.log('FAIL ' + what); } else console.log('ok ' + what); }

// everything a tick asks the speaker for, as the page reads it (drainAudio in app.js)
function sounds(M) {
  const n = M._ec_audio_count(), p = M._ec_audio_ptr() >> 2, recs = Array.from(M.HEAP32.slice(p, p + n * 5));
  const fp = M._ec_audio_filters() >> 2, mp = M._ec_audio_mix() >> 2;
  return recs.join(',') + '|' + (n ? Array.from(M.HEAP32.slice(fp, fp + 24)).join(',') : '') + '|' + Array.from(M.HEAP32.slice(mp, mp + 16)).join(',');
}
function game(M, src) {
  const b = Buffer.from(src), p = M._ec_src_buffer(b.length); M.HEAPU8.set(b, p);
  const rc = M._ec_load(b.length, 1); if (rc < 0) throw new Error(M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
  const out = []; return { tick: () => { M._ec_tick_ex(0, 0, 0, 0, 0); out.push(sounds(M)); }, out };
}
const plain = (text) => '@entry\nfn begin() -> i64 { music(r"""' + text + '"""); return 1; }\n@on_tick\nfn tick() {}\n';
const same = (a, b) => { for (let i = 0; i < Math.max(a.length, b.length); i++) if (a[i] !== b[i]) return i; return -1; };
const heard = (l) => l.filter((x) => !x.startsWith('|')).length;

(async () => {
  const make = require(MODULE), A = await make(), B = await make(), TICKS = 1800;
  function tab(text, ticks, live, then) {
    const ear = E.create(B), out = [], r = ear.start(text, live || {});
    if (!r.ok) throw new Error('the tab refuses it: ' + r.error);
    for (let i = 0; i < ticks; i++) { if (then) then(i, ear); ear.tick(live || {}); out.push(sounds(B)); }
    return { out, ear };
  }
  function inGame(text, ticks) { const g = game(A, plain(text)); for (let i = 0; i < ticks; i++) g.tick(); return g.out; }

  // the first tune of each of ten games (and of every other game that has one), half a minute each: as it stands in the code, and as the tool prints it for the tab
  const carts = path.join(ROOT, 'console', 'carts'); let n = 0;
  for (const g of fs.readdirSync(carts).sort()) {
    const dir = path.join(carts, g); if (!fs.statSync(dir).isDirectory()) continue;
    let text = ''; for (const f of fs.readdirSync(dir).sort()) { if (!f.endsWith('.ember')) continue; const l = F.find(fs.readFileSync(path.join(dir, f), 'utf8')); if (l.length) { text = l[0].text; break; } }
    if (!text) continue;
    const want = inGame(text, TICKS), got = tab(K.printText(K.whole(K.parseText(text).tune)), TICKS).out, at = same(want, got);
    check(at < 0 && heard(want) > 20, g + ': ' + K.parseText(text).tune.name + ' asks for the same sounds in the tab as in a game, ' + TICKS + ' ticks, ' + heard(want) + ' with a note' + (at < 0 ? '' : ' (other from tick ' + at + ')'));
    n++;
  }
  check(n >= 10, 'ten games or more were compared: ' + n);

  // every word of the engine
  const FULL = 'tune all tps 5 key D mode dorian lead pulse 9 bass saw 8 pad saw\nreverb 8 5 4\nsend pad 12\nglue warm 11\nduck 6 180\nfilter bass howl cut 300 res 5\nlead 3...4...5...4...|3...2...1.......\nbass r...f...r...f...|r...f...r.......\n' +
    'arp 2...............|2...............\ndrums 1...2...1...2...|1...2...1...2...\npad 0...............|c......-........\nchords 04\nsection storm tps 4 glide 90\nlead 5...4...3...2...|1...2...3.......\nglue punch\norder main:2 storm:2';
  const print = (t) => K.printText(K.whole(K.parseText(t).tune)), want = inGame(FULL, 900), got = tab(print(FULL), 900).out;
  check(same(want, got) < 0, 'a tune with pad, reverb, send, glue and duck, two sections and an order: the same sounds' + (same(want, got) < 0 ? '' : ', but for tick ' + same(want, got)));
  const mix = want.filter((x) => +x.split('|')[2].split(',')[2] > 0 && +x.split('|')[2].split(',')[8] > 0 && +x.split('|')[2].split(',')[11] > 0).length;
  check(mix > 500, 'and the mix is on in it (' + mix + ' ticks with reverb, glue and ducking)');
  check(same(want, inGame(FULL.replace('tps 5', 'tps 6'), 900)) >= 0, 'control: another tempo is another sound');
  check(same(want, inGame(FULL.replace(/\npad [^\n]*/, ''), 900)) >= 0, 'control: without its pad it is another sound');

  // a change while it plays: the tune goes on where it is, and the new note is heard in the same bar or the next one
  const T = 'tune walk tps 5 key C mode major lead pulse 9\nlead 0...............|1...............|2...............|3...............\nchords 0000', T2 = T.replace('|3...', '|7...'), BAR = 16 * 5;
  let pos = 0;
  const went = tab(T, BAR * 5, {}, (i, ear) => { if (i === BAR * 2 + 7) { pos = ear.pos(); const r = ear.change(T2); check(r.ok, 'a change while it plays is taken'); } }), old = tab(T, BAR * 5).out, all = tab(T2, BAR * 5).out;
  check(pos > 30 && same(went.out.slice(0, BAR * 3), old.slice(0, BAR * 3)) < 0 && same(went.out.slice(BAR * 3, BAR * 4), all.slice(BAR * 3, BAR * 4)) < 0 && same(old.slice(BAR * 3, BAR * 4), all.slice(BAR * 3, BAR * 4)) >= 0,
    'changed in the third bar (step ' + pos + '), the new note is heard in the fourth, and nothing begins anew');
  check(went.ear.change('tune walk tps 99\nchords 0').ok === false && went.ear.pos() >= 0, 'a text the engine refuses says so, and the tune plays on');

  // what the tab can do while it plays
  const quiet = tab(print(FULL), 400, { lanes: [0, 0, 0, 0, 0], mode: -1 }).out, lead = tab(print(FULL), 400, { lanes: [15, 0, 0, 0, 0], mode: -1 }).out;
  check(heard(quiet) === 0 && heard(lead) > 5 && heard(lead) < heard(got.slice(0, 400)), 'lanes that are silent are silent, and one alone is one alone (' + [heard(quiet), heard(lead), heard(got.slice(0, 400))].join(', ') + ' ticks with a note)');
  const pinned = tab(print(FULL), 400, {}, (i, ear) => { if (i === 0) ear.section('storm', false); }).out;
  const g2 = game(A, plain(FULL).replace('fn tick() {}', 'fn tick() { if (!on) { on = true; music_section("storm", 0); } }').replace('@entry', 'global on: bool = false;\n@entry')); for (let i = 0; i < 400; i++) g2.tick();
  check(same(pinned, g2.out) < 0, 'a section that is chosen plays as music_section() plays it');
  const CUE = 'tune win tps 4 key C mode major lead square 9\nlead 0.2.4.7.........\nchords 0';
  let cued = null; const c = tab(T, BAR * 4, {}, (i, ear) => { if (i === BAR) cued = ear.cue(CUE, false); }).out;
  check(cued.ok && same(c.slice(0, BAR), old.slice(0, BAR)) < 0 && same(c.slice(BAR, BAR * 2), old.slice(BAR, BAR * 2)) >= 0 && heard(c.slice(BAR * 2)) > 0, 'a cue is heard over the tune, and the tune comes back');

  console.log(checks + ' checks, ' + fails + ' failed');
  console.log(fails ? 'music_ear_test: FAILED' : 'music_ear_test: PASS');
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.log('FAIL ' + (e && e.stack || e)); process.exit(1); });
