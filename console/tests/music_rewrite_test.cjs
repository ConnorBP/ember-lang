// node console/tests/music_rewrite_test.cjs [ROOT] [MORE.ember ...]
// A tune is changed in the text it stands in and nothing else is touched (web/console/music_kit.js: rewrite, rewriteBlock). Every tune of every shipped game and of every file named on
// the command line is found (music_find.js), read, written again unchanged (not one byte differs), and written with ONE note changed (one character differs, in the lead row of the tune).
// Also every word the engine's own reader takes is read and kept: the words are taken out of console/core/console_music.inc, so a new one there without one here fails.
'use strict';
const fs = require('fs'), path = require('path'), vm = require('vm');
const args = process.argv.slice(2), ROOT = path.resolve(args[0] || path.join(__dirname, '..', '..')), MORE = args.slice(1).filter((a) => a.endsWith('.ember'));
const win = { console }; win.window = win; vm.createContext(win);
for (const f of ['ide_lex.js', 'ide_sym.js', 'music_kit.js', 'music_find.js']) vm.runInContext(fs.readFileSync(path.join(ROOT, 'web', 'console', f), 'utf8'), win, { filename: f });
const M = win.EP.Music, F = win.EP.MusicFind;
let checks = 0, fails = 0;
function check(ok, what) { checks++; if (!ok) { fails++; console.log('FAIL ' + what); } }
const copy = (t) => JSON.parse(JSON.stringify(t));
// where two texts differ: [from, length in a, length in b]
function differ(a, b) { let i = 0, j = 0; while (i < a.length && i < b.length && a[i] === b[i]) i++; while (j < a.length - i && j < b.length - i && a[a.length - 1 - j] === b[b.length - 1 - j]) j++; return [i, a.length - i - j, b.length - i - j]; }

// ---- 1. every tune there is
const files = [];
(function walk(d) { fs.readdirSync(d).sort().forEach((n) => { const p = path.join(d, n); if (fs.statSync(p).isDirectory()) walk(p); else if (n.endsWith('.ember')) files.push(p); }); })(path.join(ROOT, 'console', 'carts'));
let tunes = 0, blocks = 0, withMore = 0;
function everyTune(file) {
  const src = fs.readFileSync(file, 'utf8'), name = path.basename(path.dirname(file)) + '/' + path.basename(file);
  F.find(src).forEach((it) => {
    const at = name + ':' + it.line + ' ' + it.name, p = M.parseText(it.text);
    tunes++;
    check(!!p.tune, at + ' is read: ' + p.error);
    if (!p.tune) return;
    if (M.alsoIn(p.tune).length) withMore++;
    check(M.rewrite(it.text, copy(p.tune)) === it.text, at + ' written again unchanged is the same text');
    const t = copy(p.tune), k = (t.lead || '').search(/[0-9a-e]/);
    if (k < 0) return;                                                         // a tune without a lead note: nothing to change here
    t.lead = t.lead.slice(0, k) + (t.lead[k] === '3' ? '4' : '3') + t.lead.slice(k + 1);
    const out = M.rewrite(it.text, t), d = differ(it.text, out), row = it.text.slice(it.text.lastIndexOf('\n', d[0]) + 1, d[0]);
    check(d[1] === 1 && d[2] === 1 && /^\s*lead\s/.test(row) && it.text.slice(0, d[0]).indexOf('section ') < 0, at + ' with one note changed differs in that note only: ' + JSON.stringify(d) + ' after "' + row.slice(0, 30) + '"');
    check(M.parseText(out).tune && M.parseText(out).tune.lead === t.lead, at + ' has the new note');
    const r = F.replace(src, it, out);
    check(!!r.src && differ(src, r.src).slice(1).join() === '1,1', at + ': so does its file');
  });
  M.findBlocks(src).forEach((b) => {
    if (!b.ok) return;
    blocks++;
    const old = src.slice(b.start, b.end), t = copy(M.parse(old).tune);
    check(M.rewriteBlock(old, t) === old, name + ' block ' + b.name + ' written again unchanged is the same text');
  });
}
files.forEach(everyTune);
check(tunes > 100 && blocks > 60, 'the shipped games have tunes: ' + tunes + ', ' + blocks + ' of them in blocks');
const shipped = tunes; MORE.forEach(everyTune);

// ---- 2. every word of the engine
const inc = fs.readFileSync(path.join(ROOT, 'console', 'core', 'console_music.inc'), 'utf8'), body = inc.slice(inc.indexOf('bool parse_tune('), inc.indexOf('bool ring_has(')), head = inc.slice(inc.indexOf('bool parse_head_opts('), inc.indexOf('bool validate_sec_rows('));
const lineWords = Array.from(new Set(Array.from(body.matchAll(/tok_is\(tk\[0\], "([a-z]+)"\)/g)).map((m) => m[1]))).concat(Array.from(/kLaneNames\[6\] = \{([^}]*)\}/.exec(inc)[1].matchAll(/"([a-z]+)"/g)).map((m) => m[1]));
const headWords = Array.from(head.matchAll(/tok_is\(tk\[k\], "([a-z]+)"\)/g)).map((m) => m[1]);
const FULL = ['tune all tps 9 key D mode dorian lead pulse 9 bass saw 8 pad saw', '  reverb 8 5 4', 'send pad 12', 'send   lead 3', 'glue warm 11', 'duck 6 180', 'filter bass howl cut 300 res 5', '',
  'fallback triangle 9', 'lead 3...4...5...4...|3...2...1.......', 'bass   r...f...r...f...|r...f...r.......', 'arp    2...............|2...............', 'drums  1...2...1...2...|1...2...1...2...',
  'pad 0...............|c......-........', 'chords 04', 'vary lead every 4 seed 9', 'section storm tps 7 glide 90 pad pulse', 'glue 2', 'lead   5...4...3...2...|1...2...3.......', 'pad    3...............|4...............', 'order main:4 storm:2'].join('\n');
lineWords.forEach((w) => check(new RegExp('^\\s*' + w + '\\b', 'm').test(FULL), 'the engine reads lines that begin with "' + w + '": the text of this test has one'));
headWords.forEach((w) => check(new RegExp('^(tune|section) .*\\b' + w + '\\b', 'm').test(FULL), 'the engine reads "' + w + '" in a head: the text of this test has one'));
check(lineWords.length >= 15 && headWords.length >= 7, 'the words were found in the engine: ' + lineWords.join(' ') + ' / ' + headWords.join(' '));
const full = M.parseText(FULL);
check(!!full.tune, 'all of them are read: ' + full.error);
if (full.tune) {
  check(M.alsoIn(full.tune).join(', ') === 'a pad (saw 6), reverb 8 5 4, send pad 12, send lead 3, glue warm 11, duck 6 180, storm: a pad (pulse 6), storm: glue 2', 'and named where the tool has no knob: ' + M.alsoIn(full.tune).join(', '));
  check(M.rewrite(FULL, copy(full.tune)) === FULL, 'written again unchanged: the same text, spaces, blank line and all');
  const line = (t, re) => t.split('\n').filter((l) => re.test(l)), lost = (a, b) => a.split('\n').filter((l) => b.split('\n').indexOf(l) < 0);
  const ch = (f) => { const t = copy(full.tune); f(t); const out = M.rewrite(FULL, t); return [out, lost(FULL, out), lost(out, FULL), M.parseText(out).tune]; };
  let r = ch((t) => { t.tps = 12; });
  check(r[1].length === 1 && r[2][0] === FULL.split('\n')[0].replace('tps 9', 'tps 12') && r[3].sections[0].tps === 7, 'the tempo: one word of the head, the section keeps its own ' + JSON.stringify(r.slice(1, 3)));
  r = ch((t) => { t.key = 5; t.sections[0].key = t.key; });
  check(r[1].length === 1 && r[3].key === 5 && r[3].sections[0].key === 5, 'the key: the section that says none follows');
  r = ch((t) => { t.flt[1].cut = 800; });
  check(r[1].join() === 'filter bass howl cut 300 res 5' && r[2].join() === 'filter bass howl cut 800 res 5', 'a filter: its line');
  r = ch((t) => { t.flt[1] = null; t.sections.forEach((s) => { delete s.flt; }); });
  check(r[1].join() === 'filter bass howl cut 300 res 5' && !r[2].length, 'a filter switched off: its line is gone, nothing else');
  r = ch((t) => { delete t.vary; });
  check(r[1].join() === 'vary lead every 4 seed 9' && !r[2].length, 'a rule taken away: its line is gone');
  r = ch((t) => { t.sections[0].lw = 3; });
  check(r[1].length === 1 && /^section storm tps 7 glide 90 pad pulse lead saw 9$/.test(r[2][0]), 'a voice of a section: a word more in its head ' + r[2]);
  r = ch((t) => { t.order[0].bars = 8; });
  check(r[1].join() === 'order main:4 storm:2' && r[2].length === 1 && /^order +main:8 storm:2$/.test(r[2][0]), 'the order: its line');
  r = ch((t) => { t.sections[0].name = 'rain'; t.order[1].sec = 'rain'; });
  check(/^section rain tps 7 glide 90 pad pulse$/m.test(r[0]) && /^glue 2$/m.test(r[0]), 'a section with a new name keeps its lines');
  const two = M.resizeBars(copy(full.tune), 4, 'main'), big = M.rewrite(FULL, two), bp = M.parseText(big);
  check(!!bp.tune && bp.tune.chords.length === 4 && /^pad (.{16}\|){3}.{16}$/m.test(big) && /^ {2}reverb 8 5 4$/m.test(big), 'twice as long: the pad grows with it, the rest stays ' + bp.error);
  const added = M.addSection(copy(full.tune), 'calm', { from: 'main' }), ad = M.rewrite(FULL, added);
  check(lost(FULL, ad).length === 0 && /^section calm /m.test(ad) && ad.indexOf('section calm') < ad.indexOf('order ') && M.parseText(ad).tune.sections.length === 2, 'a section more: its lines before the order, every old line kept');
  const gone = M.removeSection(copy(full.tune), 'storm'), gn = M.rewrite(FULL, gone);
  check(!/storm|glue 2/.test(gn) && /glue warm 11/.test(gn), 'a section taken away goes with its own lines, the tune keeps its own');
  check(M.printText(full.tune).split('\n')[0].split(' ').length <= 16 && JSON.stringify(M.alsoIn(M.parseText(M.printText(full.tune)).tune)) === JSON.stringify(M.alsoIn(full.tune)), 'printed anew (Copy, a new block): nothing is lost, and the head has no more words than the engine takes');
}
// the controls: what the tool did before loses lines, and a word the engine refuses is refused here with its own words
check(M.printText(copy(full.tune)) !== FULL, 'control: printing it anew is not the same text, so "the same" above means something');
[['reverb 16 0 0', /must each be 0\.\.15/], ['send drum 3', /send lane must be/], ['glue hot', /glue needs/], ['duck 3 700', /duck needs/], ['glue warm\nglue warm', /given twice/], ['pad 9...............', /is not a pad chord|need/], ['echo 3', /a line must start with/]].forEach((x) => {
  const p = M.parseText('tune a\n' + x[0] + '\nchords 0'); check(!p.tune && x[1].test(p.error), 'control: "' + x[0].replace('\n', ' / ') + '" is refused: ' + p.error); });

console.log(checks + ' checks, ' + fails + ' failed (' + shipped + ' tunes of the shipped games, ' + (tunes - shipped) + ' more, ' + withMore + ' with words the tool has no knob for)');
console.log(fails ? 'music_rewrite_test: FAILED' : 'music_rewrite_test: PASS');
process.exit(fails ? 1 : 0);
