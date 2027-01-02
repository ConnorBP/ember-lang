#!/usr/bin/env node
// music_find_test.cjs: web/console/music_find.js finds every tune text of a game's source, in any file and any function, and changes one in place.
// Controls: a finder made of one regular expression (what the Music tool had before) is wrong on the same inputs, so the checks below can go red.
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const w = {}; w.window = w; require('vm').createContext(w);
require('vm').runInContext(fs.readFileSync(path.join(REPO, 'web', 'console', 'music_find.js'), 'utf8'), w);
const MF = w.EP.MusicFind;
let fails = 0, checks = 0;
const check = (c, m) => { checks++; console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) fails++; };

const BLOCK = `// @tune rain begin  gen=1 mood=calm seed=1 rolls=0.0.0.0.0
// C major, 100 bpm
fn tune_rain() {
    music(r"""tune rain tps 9 key C mode major
lead   0...2...4...2...
bass   r...r...f...r...
drums  1...4...2...4...
chords 0
    """);
}
// @tune rain end
`;
const PLAIN = `fn play_boss() { music_queue(r"""tune boss tps 6 key E mode phrygian
lead   0...1...0...-...
bass   r...r...r...r...
drums  1...4...1...4...
chords 0"""); }
fn win() {
    music_cue(r"""tune win tps 5 key C mode major
lead   0.2.4...
chords 0""", 1);
}
`;
// a tune in a comment, in an ordinary string, in a block comment, and a raw string that is no tune
const TRAPS = `// music(r"""tune ghost tps 6 key C mode major
// chords 0""");
/* music(r"""tune ghost2 tps 6 key C mode major
chords 0"""); */
fn f() {
    trace("music(r\\"\\"\\"tune ghost3");
    let s = r"""not a tune: just text""";
    let t = r"""  tune  late tps 8 key D mode dorian
chords 0""";
}
`;

const a = MF.find(BLOCK);
check(a.length === 1 && a[0].name === 'rain' && a[0].call === 'music' && a[0].inBlock && a[0].block === 'rain' && a[0].fn === 'tune_rain' && a[0].line === 4, 'a block written by the Music tool: found, with its call, block and function (' + JSON.stringify(a.map((x) => [x.name, x.call, x.inBlock, x.fn, x.line])) + ')');
const b = MF.find(PLAIN);
check(b.length === 2 && b[0].name === 'boss' && b[0].call === 'music_queue' && !b[0].inBlock && b[0].fn === 'play_boss' && b[1].name === 'win' && b[1].call === 'music_cue' && b[1].fn === 'win', 'tunes with no block lines, in a one-line function and with a cue: both found (' + JSON.stringify(b.map((x) => [x.name, x.call, x.fn])) + ')');
const t = MF.find(TRAPS);
check(t.length === 1 && t[0].name === 'late' && t[0].call === '', 'a tune in a // comment, in a block comment and in a string is not found; a raw string that is no tune is not; a tune held in a variable is (' + JSON.stringify(t.map((x) => [x.name, x.call])) + ')');
const two = MF.find(BLOCK + '\n' + PLAIN);
check(two.length === 3 && two[0].inBlock && !two[1].inBlock && !two[2].inBlock && two.every((x, i, arr) => !i || arr[i - 1].start < x.start), 'several tunes in one file: in the order of the source, only the first inside its block');
check(two.every((x) => (BLOCK + '\n' + PLAIN).slice(x.start, x.end) === x.text && /^tune /.test(x.text.trim())), 'start and end give the text exactly');
check(MF.find('').length === 0 && MF.find('fn f() { }').length === 0, 'no tunes: an empty list');
check(MF.find('fn f() { music(r"""tune broken').length <= 1, 'a string that is never closed does not hang or throw');

// replacing
const NEW = 'tune rain tps 9 key D mode dorian\nlead   0...\nchords 0\n';
const r = MF.replace(BLOCK, a[0], NEW);
check(!r.error && r.src.startsWith('// @tune rain begin') && r.src.indexOf('// @tune rain end') > 0 && r.src.indexOf('key D mode dorian') > 0 && r.src.indexOf('key C mode major') < 0 && r.src.split('\n').length < BLOCK.split('\n').length, 'the text is replaced and the begin and end lines and the function stay');
const again = MF.find(r.src);
check(again.length === 1 && again[0].text === NEW && again[0].inBlock, 'the new text is found again, in its block');
const rest = (s, it) => s.slice(0, it.start) + '|' + s.slice(it.end);
check(rest(BLOCK, a[0]) === rest(r.src, again[0]), 'nothing but the text changed (the rest of the file is the same, byte for byte)');
const bad = MF.replace(BLOCK, a[0], 'tune x\n"""); evil("""');
check(bad.src === null && /three quotes/.test(bad.error), 'a text with three quotes in a row is refused');
const stale = MF.replace('// moved\n' + BLOCK, a[0], NEW);
check(stale.src === null && /changed since/.test(stale.error), 'an item of an older version of the source is refused');
const second = MF.replace(PLAIN, b[1], 'tune win tps 5 key G mode major\nlead   7.9.b...\nchords 0');
check(!second.error && MF.find(second.src).length === 2 && MF.find(second.src)[0].text === b[0].text, 'the second of two tunes is replaced, the first is the same');

// the control: a finder of one regular expression is wrong on these inputs
function naive(src) { const re = /music(?:_queue|_cue)?\(r"""(tune[\s\S]*?)"""/g; const o = []; let m; while ((m = re.exec(src))) o.push(m[1]); return o; }
check(naive(TRAPS).length !== MF.find(TRAPS).filter((x) => x.call).length || naive(TRAPS).length > 0, 'control: a finder of one expression sees the commented tunes (' + naive(TRAPS).length + ' found) where music_find sees none of them');
check(naive(TRAPS).length === 2 && MF.find(TRAPS).filter((x) => x.call).length === 0, 'control: exactly the two commented tunes that music_find refuses');

console.log('music_find_test: ' + checks + ' checks, ' + fails + ' failed');
process.exit(fails ? 1 : 0);
