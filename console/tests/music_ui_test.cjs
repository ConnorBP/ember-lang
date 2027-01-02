#!/usr/bin/env node
// music_ui_test.cjs <REPO>
// Node tests of the Music panel (web/console/ide_music.js, plan_MUSIC_KIT 2.6, 2.7, 4.2 to 4.4, v2) against the fake DOM
// in music_fake_dom.cjs. ide_lex.js, ide_sym.js, music_kit.js and ide_music.js are loaded into one vm context. The three hook
// sections run the very text of web/console/app.js between its two Music panel hook marker lines (2.7), in a vm whose
// globals are nothing but the language builtins, so a stray reference to an app.js variable fails here.
// Each section prints `ok <name>` or `FAIL <name>: <detail>`; the last line is `music_ui_test: PASS` or `music_ui_test: FAIL`.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const { createDom } = require('./music_fake_dom.cjs');

const REPO = path.resolve(process.argv[2] || '.');
const WEB = path.join(REPO, 'web', 'console');
// the hook block of app.js, cut by its marker lines
const APP = fs.readFileSync(path.join(WEB, 'app.js'), 'utf8');
const HOOK_BEGIN = '// ---- Music panel hook (plan_MUSIC_KIT 2.7): begin ----', HOOK_END = '// ---- Music panel hook: end ----';
function hookText() {
  const a = APP.indexOf(HOOK_BEGIN), b = APP.indexOf(HOOK_END);
  if (a < 0 || b < a || APP.indexOf(HOOK_BEGIN, a + 1) >= 0 || APP.indexOf(HOOK_END, b + 1) >= 0) throw new Error('app.js lacks exactly one pair of Music panel hook markers');
  return APP.slice(a + HOOK_BEGIN.length, b);
}
// installMusicHook, compiled in a fresh context that holds only Promise and String besides the builtins
function loadHook() {
  const g = { Promise: Promise, String: String };
  vm.createContext(g);
  return vm.runInContext(hookText() + '\n;installMusicHook;', g, { filename: 'app.js (Music panel hook)' });
}
function fnv1a(str) { let h = 2166136261 >>> 0; for (let i = 0; i < str.length; i++) { h ^= str.charCodeAt(i) & 255; h = Math.imul(h, 16777619) >>> 0; } return h >>> 0; }
const hex8 = (v) => (v >>> 0).toString(16).padStart(8, '0');
function eventsFnv(M, tune) {              // the eventsFnv of music_kit_test: 3600 ticks of the twin
  let s = '';
  for (const r of M.simulate(tune, 3600)) for (const e of r.ev) s += r.t + ',' + e[0] + ',' + e[1] + ',' + e[2] + ',' + e[3] + ',' + e[4] + '\n';
  return hex8(fnv1a(s));
}
const PRESET_EVENTS = ['2fb99783', 'f36837b9', '9dc441b0', '4dd4b3a7', 'e6f4880c', 'ddf862d6'];   // MK 2.10
let failures = 0;
function section(name, fn) {
  try { const r = fn(); console.log('ok ' + name + (typeof r === 'string' ? ' ' + r : '')); }
  catch (e) { failures++; console.log('FAIL ' + name + ': ' + String((e && e.stack) || e).split('\n').slice(0, 4).join(' | ').slice(0, 900)); }
}
async function asection(name, fn) {
  try { const r = await fn(); console.log('ok ' + name + (typeof r === 'string' ? ' ' + r : '')); }
  catch (e) { failures++; console.log('FAIL ' + name + ': ' + String((e && e.stack) || e).split('\n').slice(0, 4).join(' | ').slice(0, 900)); }
}
function assert(c, what) { if (!c) throw new Error(what); }
function eq(a, b, what) {
  const x = JSON.stringify(a), y = JSON.stringify(b);
  if (x !== y) throw new Error((what ? what + ': ' : '') + 'got ' + x.slice(0, 300) + ' want ' + y.slice(0, 300));
}

// ---- a page: fake DOM + the four files + editor ext + host ----
const SRC_PLAIN = '@on_tick\nfn tick() {\n    cls(1);\n}\n';
function page(opts) {
  opts = opts || {};
  const dom = createDom();
  const win = dom.window;
  vm.createContext(win);
  win.window = win; win.console = console;
  for (const f of ['ide_lex.js', 'ide_sym.js', 'music_kit.js', 'music_find.js']) vm.runInContext(fs.readFileSync(path.join(WEB, f), 'utf8'), win, { filename: f });
  const before = Object.keys(win).concat(Object.keys(win.EP)).sort();
  vm.runInContext(fs.readFileSync(path.join(WEB, 'ide_music.js'), 'utf8'), win, { filename: 'ide_music.js' });
  const after = Object.keys(win).concat(Object.keys(win.EP)).sort();
  const added = after.filter((k) => !before.includes(k));
  const ta = { value: opts.src === undefined ? SRC_PLAIN : opts.src, selectionStart: opts.caret || 0, readOnly: false };
  const applied = [], done = [], undone = [];
  const ext = {
    ta: ta, version: 1,
    apply(start, end, text, s, e, kind) {
      applied.push({ start: start, end: end, text: text, s: s, e: e, kind: kind });
      if (ta.value.slice(start, end) === text) { ext.version++; return; }
      done.push({ start: start, old: ta.value.slice(start, end), text: text });
      undone.length = 0;
      ta.value = ta.value.slice(0, start) + text + ta.value.slice(end);
      ext.version++;
    },
    undo() { return step(done, undone, 'old', 'text'); },
    redo() { return step(undone, done, 'text', 'old'); }
  };
  function step(from, to, put, gone) {
    const st = from.pop();
    if (!st) return false;
    ta.value = ta.value.slice(0, st.start) + st[put] + ta.value.slice(st.start + st[gone].length);
    to.push(st);
    ext.version++;
    return true;
  }
  const rec = { played: [], hold: [], logs: [] };
  const state = { muted: false, running: true, cart: 'cart_a', rgba: null, musicOff: false };
  const host = {
    audio: { play(ev) { rec.played.push(ev); }, running() { return state.running; }, muted() { return state.muted; }, musicOff() { return state.musicOff; } },
    hold(on) { rec.hold.push(on); },
    readOnly() { return ta.readOnly; },
    cartId() { return state.cart; },
    log(m) { rec.logs.push(m); },
    palette() { return { rgba: state.rgba, names: ['VOID', 'NIGHT', 'DUSK', 'SLATE', 'STEEL', 'FOG', 'MIST', 'FROST', 'CINDER', 'EMBER', 'FLAME', 'BLAZE', 'AMBER', 'GLOW', 'SPARK', 'TIDE'] }; }
  };
  const root = dom.document.createElement('div');
  const copied = [];
  win.navigator = { clipboard: { writeText(t) { copied.push(t); return Promise.resolve(); } } };
  const P = { dom: dom, win: win, M: win.EP.Music, ta: ta, ext: ext, applied: applied, rec: rec, state: state, host: host, root: root, copied: copied, added: added,
    Math: vm.runInContext('Math', win), ui: null, mount() { P.ui = win.EP.MusicUI.mount(root, ext, host); return P.ui; } };
  return P;
}
const btn = (P, t) => { const b = P.dom.button(P.root, t); if (!b) throw new Error('no button ' + t); return b; };
const click = (P, el) => P.dom.fire(el, 'click', {});
const lane = (P, i) => P.dom.byClass(P.root, 'mk-lane-in')[i];
const laneRows = (P) => [0, 1, 2, 3, 4].map((i) => lane(P, i).value);
const rowsOf = (t) => [t.lead, t.bass, t.arp, t.drums.replace(/0/g, '.'), t.chords];
const canvas = (P) => P.dom.find(P.root, (e) => e.tagName === 'CANVAS');
const resultText = (P) => P.dom.byClass(P.root, 'mk-result')[0].textContent;
const soundText = (P) => P.dom.byClass(P.root, 'mk-sound')[0].textContent;
const sel = (P, label) => { const c = P.dom.labelled(P.root, label); if (!c) throw new Error('no control ' + label); return c; };
function setSel(P, label, v) { const c = sel(P, label); c.value = String(v); P.dom.fire(c, 'change', {}); }
function setCheck(P, label, v) { const c = P.dom.checkbox(P.root, label); c.checked = v; P.dom.fire(c, 'change', {}); }
// the fills of the last full draw (a draw starts with the background rectangle at 0,0)
function lastDraw(cv) { let i = cv.fills.length - 1; while (i > 0 && !(cv.fills[i].x === 0 && cv.fills[i].y === 0)) i--; return cv.fills.slice(i); }
function flat(events) { const o = []; events.forEach((e) => o.push(e[0], e[1], e[2], e[3], e[4])); return o; }
const HEARTH = (M, seed, extra) => M.generate(Object.assign({ name: 'town', key: 5, mode: 6, mood: 'calm', tps: 10, bars: 4, seed: seed, drums: false, arp: true, lw: 1, lv: 7 }, extra || {}));

// =============================================================================================================
// every tune of a game: also the texts in functions of the author's own, in any file; heard from the list, changed in place, and nothing thrown away
section('tunes_of_the_game', () => {
  const M0 = page().M;
  const t1 = M0.generate({ name: 'dawn', key: 2, mode: 0, mood: 'calm', tps: 9, bars: 4, seed: 5, drums: true, arp: true }), t2 = M0.generate({ name: 'cave', key: 9, mode: 5, mood: 'tense', tps: 7, bars: 2, seed: 8, drums: false, arp: false });
  const ind = (t, by) => M0.printText(t).replace(/\n$/, '').split('\n').join('\n' + by);
  const src = '@entry\nfn boot() -> i64 {\n    play_day();\n    return 1;\n}\nfn play_day() {\n    // the tune of the day\n    music(r"""' + ind(t1, '      ') + '\n    """, 15);\n}\n@on_tick\nfn tick() {\n    if (deep) { music_cue(r"""' + ind(t2, '') + '"""); }\n}\n';
  const other = 'fn elsewhere() {\n    music(r"""' + ind(Object.assign({}, t2, { name: 'attic' }), '') + '""");\n}\n';
  const P = page({ src: src, caret: 0 }), files = { 'parts.ember': other }, opened = [];
  P.host.otherFiles = () => Object.keys(files).map((p) => ({ path: p, text: files[p] }));
  P.host.openFile = (path, then) => { opened.push(path); const was = P.ta.value; P.ta.value = files[path]; delete files[path]; files['main.ember'] = was; P.ext.version++; then(); };
  P.host.goTo = (path, line) => { opened.push(path + ':' + line); };
  P.mount().show();
  const items = () => P.dom.byClass(P.root, 'mk-item'), of = (i, c) => P.dom.byClass(items()[i], c)[0], home = () => / mk-at-home/.test(P.root.className);
  assert(home(), 'the tab begins with the tunes');
  eq(items().map((x) => P.dom.byClass(x, 'mk-item-t')[0].textContent.split(' - ')[0]), ['dawn', 'cave', 'attic'], 'three tunes, in the order of the code, the open file first');
  eq([0, 1, 2].map((i) => of(i, 'mk-item-in').textContent), ['in play_day()', 'in tick()', 'in elsewhere()'], 'and where each is played');
  eq(of(2, 'mk-item-file').textContent, 'parts.ember', 'with the file it stands in');
  click(P, of(0, 'mk-goto')); eq(opened.pop(), ':' + (src.slice(0, src.indexOf('tune dawn')).split('\n').length), 'In the code goes to its line');
  // heard from the list: the desk keeps what it had
  const desk = laneRows(P);
  click(P, of(1, 'mk-hear'));
  eq(P.rec.hold, [true], 'it plays (the game waits)'); assert(home(), 'the list stays');
  eq(of(1, 'mk-hear').getAttribute('aria-pressed') + of(0, 'mk-hear').getAttribute('aria-pressed'), 'truefalse', 'its button says so');
  click(P, of(1, 'mk-hear')); eq(P.rec.hold, [true, false], 'a second press stops it'); eq(laneRows(P), desk, 'and the desk holds what it held');
  // changed in place: only the text between the quotes, its lines as far in as before
  click(P, of(0, 'mk-open')); assert(!home(), 'Change opens the desk'); eq(laneRows(P), rowsOf(t1), 'with that tune'); eq(sel(P, 'Name').value, 'dawn', 'and its name');
  click(P, btn(P, 'Update in code')); eq(P.applied.length, 0, 'untouched: nothing is written');
  setSel(P, 'Tempo', 12); click(P, btn(P, 'Update in code'));
  const want = src.replace(ind(t1, '      '), ind(Object.assign({}, t1, { tps: 12 }), '      '));
  eq(P.ta.value, want, 'the tempo is changed in the text of play_day and nothing else'); assert(/Changed dawn in play_day/.test(resultText(P)), resultText(P));
  P.ext.undo(); eq(P.ta.value, src, 'one Undo takes it back'); P.ext.redo();
  setSel(P, 'Tempo', 8); click(P, btn(P, 'Update in code')); assert(/tps 8 /.test(P.ta.value) && !/tps 12 /.test(P.ta.value), 'a second change goes to the same place');
  // a tune of another file: its file is opened, then the text there is changed
  click(P, btn(P, 'All tunes')); assert(home(), 'All tunes leads back'); click(P, of(2, 'mk-open')); setSel(P, 'Tempo', 15); click(P, btn(P, 'Update in code'));
  eq(opened, ['parts.ember'], 'the file it stands in is opened'); assert(/^fn elsewhere/.test(P.ta.value) && /tune attic tps 15 /.test(P.ta.value), 'and changed there');
  // what was changed and not written is set aside when another is opened, and can be taken up again
  setSel(P, 'Tempo', 5); click(P, btn(P, 'All tunes')); assert(/attic.*not in the code yet/.test(items()[0].textContent), 'the list says what is not in the code: ' + items()[0].textContent);
  click(P, btn(P, 'New tune')); eq(sel(P, 'Name').value, 'town', 'a new tune has a free name'); assert(btn(P, 'Insert into code'), 'and is put in');
  click(P, btn(P, 'All tunes')); click(P, P.dom.byClass(P.root, 'mk-parked')[0].children.filter((e) => e.textContent === 'Go on')[0]);
  eq([sel(P, 'Name').value, sel(P, 'Tempo').value], ['attic', '5'], 'Go on brings back the one that was set aside');
  // the control: the code was changed by hand in the meantime: nothing is overwritten
  P.ta.value = P.ta.value.replace('tps 15', 'tps 14'); P.ext.version++; const by = P.ta.value;
  click(P, btn(P, 'Update in code')); eq(P.ta.value, by, 'control: a text that is no longer the one that was opened is not written over'); assert(/changed in the code in the meantime/.test(resultText(P)), resultText(P));
  P.ui.destroy();
  // a game without a tune: what one is, and one button
  const E = page(); E.mount().show(); assert(!E.dom.byClass(E.root, 'mk-empty')[0].hidden, 'no tune: the tab says what one is'); click(E, btn(E, 'Write a tune')); assert(!/ mk-at-home/.test(E.root.className), 'and its button opens the desk'); E.ui.destroy();
  // words this tool has no knob for (an agent writes them, the game plays them): the tune opens, they are named, and one changed note is one changed letter of the code
  const rich = '@on_tick\nfn tick() {}\nfn storm_song() {\n    music(r"""tune gale tps 9 key D mode dorian lead pulse 9 pad saw\n      reverb 8 5 4\n      glue warm 11\n      lead 3...4...5.......\n      pad  0...............\n      chords 0\n    """);\n}\n';
  const G = page({ src: rich }); G.mount().show(); const gi = G.dom.byClass(G.root, 'mk-item')[0];
  assert(/^gale - 1 bar/.test(G.dom.byClass(gi, 'mk-item-t')[0].textContent) && !G.dom.byClass(gi, 'mk-badge').length, 'a tune with reverb, glue and a pad is listed without a complaint: ' + gi.textContent);
  click(G, G.dom.byClass(gi, 'mk-open')[0]); const also = G.dom.byClass(G.root, 'mk-also')[0];
  assert(!also.hidden && /^Also in this tune: a pad \(saw 6\), reverb 8 5 4, glue warm 11\./.test(also.textContent), 'and opened, with what the tool has no knob for: ' + also.textContent);
  const l0 = lane(G, 0); l0.value = l0.value.replace('5', '6'); G.dom.fire(l0, 'input', {}); click(G, btn(G, 'Update in code'));
  eq(G.ta.value, rich.replace('3...4...5', '3...4...6'), 'one note changed is one letter of the code changed'); G.ui.destroy();
  // a block of this tool that was changed by hand until it is no longer one: its tune still opens
  const handed = M0.print(t2).replace('""");', '""");\n    music_volume(9);'), H = page({ src: handed }); H.mount().show(); const hi = H.dom.byClass(H.root, 'mk-item');
  eq([hi.length, H.dom.byClass(hi[0], 'mk-open')[0].disabled, H.dom.byClass(hi[0], 'mk-item-in')[0].textContent], [1, false, 'in tune_cave()'], 'a block with a line more in it is a tune in a function'); H.ui.destroy();
  // a text that is not a tune the console takes is listed with what is wrong, and cannot be opened
  const B = page({ src: 'fn a() { music(r"""tune odd tps 999\nlead x"""); }\n' }); B.mount().show(); const bi = B.dom.byClass(B.root, 'mk-item')[0];
  assert(/^odd/.test(bi.textContent.replace(/^Hear/, '')) && /cannot be read: line/.test(bi.textContent) && B.dom.byClass(bi, 'mk-open')[0].disabled, 'a broken text is shown as broken: ' + bi.textContent); B.ui.destroy();
});

section('load_and_mount', () => {
  const P = page();
  eq(P.added, ['MusicUI'], 'keys added by loading ide_music.js');
  assert(typeof P.win.EP.MusicUI.mount === 'function', 'mount is a function');
  const keysBefore = Object.keys(P.win).sort(), epBefore = Object.keys(P.win.EP).sort();
  const ui = P.mount();
  eq(Object.keys(P.win).sort(), keysBefore, 'mount adds nothing to window');
  eq(Object.keys(P.win.EP).sort(), epBefore, 'mount adds nothing to EP');
  eq(Object.keys(ui).sort(), ['destroy', 'hide', 'show', 'stop'], 'returned object');
  eq(P.dom.docListenerCount(), 0, 'no document listeners before show');
  eq(P.dom.pendingFrames(), 0, 'no frame requested before show');
  eq(P.rec.hold, [], 'no hold at mount');
  eq(canvas(P)._ctx.fills.length, 0, 'nothing drawn before show');
  ui.hide(); ui.stop();                                  // safe before show
  eq(P.rec.hold, [], 'hide/stop before show do nothing');
  ui.show();
  assert(canvas(P)._ctx.fills.length > 0, 'show draws the roll');
  eq(P.dom.docListenerCount(), 1, 'one document listener while shown');
  ui.show();
  eq(P.dom.docListenerCount(), 1, 'a second show adds no listener');
  ui.hide();
  eq(P.dom.docListenerCount(), 0, 'hide removes the document listener');
  // MK 2.11: the roll is a focusable application region and the status line is a polite live region
  const cv = canvas(P);
  eq(cv.tabIndex, 0, 'the roll canvas is in the tab order');
  eq(cv.getAttribute('role'), 'application', 'the roll canvas has role application');
  assert((cv.getAttribute('aria-label') || '').length > 0, 'the roll canvas has an aria-label');
  eq(P.dom.byClass(P.root, 'mk-live')[0].getAttribute('aria-live'), 'polite', 'the live region is polite');
  // the DOM carries the pinned names
  for (const t of ['Play', 'Generate', 'Insert into code', 'Copy', 'Fit voices', 'New seed']) btn(P, t);
  eq(P.dom.checkbox(P.root, 'Start it when the game starts').checked, true, 'the start box is on by default');
  eq(P.dom.byClass(P.root, 'mk-upgrade').length + P.dom.byClass(P.root, 'mk-playerline').length, 0, 'no Upgrade button and no player line in v2');
  for (const l of ['Preset', 'Name', 'Key', 'Mode', 'Mood', 'Tempo', 'Bars', 'Seed', 'Lead wave', 'Lead volume']) sel(P, l);
  eq(P.dom.byClass(P.root, 'mk-lane').length, 5, 'five lanes');
  eq(sel(P, 'Tempo').children.map((o) => o.value).join(','), '5,6,7,8,9,10,11,12,13,14,15,16', 'tempo 5..16');
  eq(sel(P, 'Tempo').children[2].textContent, '129 bpm (7 ticks)', 'tempo text');
  P.ui.destroy();
});

section('generate_fills_the_roll', () => {
  const P = page(), M = P.M;
  P.Math.random = () => 0.123456;                    // New seed -> 123456
  P.mount().show();
  // the first tune is preset 0, seed 1
  const t0 = HEARTH(M, 1);
  eq(laneRows(P), rowsOf(t0), 'initial rows are generate() of the first preset');
  eq(sel(P, 'Seed').value, '1', 'seed 1');
  const cv = canvas(P)._ctx, n0 = cv.fills.length;
  cv.reset();
  click(P, btn(P, 'Generate'));
  const t1 = HEARTH(M, 123456);
  eq(laneRows(P), rowsOf(t1), 'Generate = generate() with the new seed');
  eq(sel(P, 'Seed').value, '123456', 'seed field');
  assert(cv.fills.length > 0 && n0 > 0, 'roll redrawn');
  // the roll shows one lead cell per lead onset: count onset-width lead cells
  const drawn = lastDraw(cv).filter((f) => f.alpha === 1 && f.w === 13 && f.h === 10 && f.y < 22 + 15 * 12).map((f) => f.x + ',' + f.y).sort();
  const wantCells = [];
  for (let st = 0; st < 64; st++) {
    const ch = t1.lead.charAt(st + Math.floor(st / 16)), d = /[0-9]/.test(ch) ? +ch : (/[a-e]/.test(ch) ? ch.charCodeAt(0) - 87 : -1);
    if (d >= 0) wantCells.push((56 + st * 14 + 1) + ',' + (22 + (14 - d) * 12 + 1));
  }
  assert(wantCells.length > 4, 'the generated lead has notes');
  eq(drawn, wantCells.sort(), 'the lead cells of the roll sit at the generated step and degree');
  // Copy writes exactly print(tune)
  click(P, btn(P, 'Copy'));
  eq(P.copied[0], M.print(t1), 'Copy text');
  // a preset, with the seed kept
  setSel(P, 'Preset', 2);
  eq(sel(P, 'Seed').value, '1', 'a preset resets the Seed field to its own seed (2.10)');
  const tp = M.generate(M.presetParams(2, { name: 'town' }));
  eq(laneRows(P), rowsOf(tp), 'preset Trailhead then generate');
  eq([sel(P, 'Key').value, sel(P, 'Mode').value, sel(P, 'Mood').value, sel(P, 'Tempo').value, sel(P, 'Bars').value, sel(P, 'Lead wave').value, sel(P, 'Lead volume').value],
    ['7', '4', 'upbeat', '6', '4', '0', '6'], 'preset sets every control');
  eq(P.dom.checkbox(P.root, 'Drums').checked && P.dom.checkbox(P.root, 'Arpeggio').checked, true, 'drums and arp on');
  // revoice: key change keeps the rows and changes the numbers
  setSel(P, 'Key', 2);
  eq(laneRows(P), rowsOf(tp), 'rows kept on a key change');
  eq(sel(P, 'Preset').value, '', 'Custom after a manual change');
  click(P, btn(P, 'Copy'));
  eq(P.copied[1], M.print(M.revoice(tp, { key: 2 })), 'revoiced print');
  // mood, bars, drums go through generate
  setSel(P, 'Bars', 2);
  eq(laneRows(P), rowsOf(M.generate({ name: 'town', key: 2, mode: 4, mood: 'upbeat', tps: 6, bars: 2, seed: 1, drums: true, arp: true, lw: 0, lv: 6 })), 'bars 2');
  setCheck(P, 'Drums', false);
  eq(lane(P, 3).value.replace(/[.|]/g, ''), '', 'no drums');
  P.ui.destroy();
  return '(seed, preset, revoice, bars, drums)';
});

section('ctrl_z_after_insert', () => {
  const P = page({ src: SRC_PLAIN, caret: 0 }), M = P.M;
  P.mount().show();
  const insertBtn = btn(P, 'Insert into code');
  click(P, insertBtn);
  const inserted = P.ta.value;
  assert(inserted !== SRC_PLAIN, 'the insert changed the text');
  const tuneBefore = laneRows(P);
  P.dom.fire(insertBtn, 'keydown', { key: 'z', ctrlKey: true });
  eq(P.ta.value, SRC_PLAIN, 'Ctrl+Z with focus on the panel undoes the insert in the code');
  eq(laneRows(P), tuneBefore, 'the tune was not touched');
  P.dom.fire(insertBtn, 'keydown', { key: 'Z', ctrlKey: true, shiftKey: true });
  eq(P.ta.value, inserted, 'Ctrl+Shift+Z puts the insert back');
  P.dom.fire(insertBtn, 'keydown', { key: 'z', metaKey: true });
  eq(P.ta.value, SRC_PLAIN, 'Cmd+Z too');
  P.ui.destroy();

  const Q = page({ src: SRC_PLAIN, caret: 0 });
  Q.mount().show();
  const ib = btn(Q, 'Insert into code');
  click(Q, ib);
  const afterInsert = Q.ta.value;
  const rowsAtInsert = laneRows(Q);
  click(Q, Q.dom.byClass(Q.root, 'mk-reroll')[0]);
  assert(laneRows(Q).join('|') !== rowsAtInsert.join('|'), 'a tune edit after the insert');
  Q.dom.fire(ib, 'keydown', { key: 'z', ctrlKey: true });
  eq(Q.ta.value, afterInsert, 'after a tune edit, Ctrl+Z leaves the code alone');
  eq(laneRows(Q), rowsAtInsert, 'and undoes the tune edit');
  Q.dom.fire(ib, 'keydown', { key: 'z', ctrlKey: true });
  eq(Q.ta.value, afterInsert, 'the code stays: the window closed with the tune edit');
  Q.ui.destroy();

  const R = page({ src: SRC_PLAIN, caret: 0 });
  R.mount().show();
  const rb = btn(R, 'Insert into code');
  click(R, rb);
  const rowsR = laneRows(R);
  R.ta.value += '// typed\n'; R.ext.version++;
  R.dom.fire(rb, 'keydown', { key: 'z', ctrlKey: true });
  assert(R.ta.value.endsWith('// typed\n'), 'after a code edit, Ctrl+Z does not touch the code');
  eq(laneRows(R), rowsR, 'no tune undo step existed past the first tune');
  R.ui.destroy();

  const T = page({ src: SRC_PLAIN, caret: 0 });
  T.mount().show();
  const tb = btn(T, 'Insert into code');
  click(T, tb);
  const tInserted = T.ta.value;
  T.dom.fire(tb, 'keydown', { key: 'Z', ctrlKey: true, shiftKey: true });
  eq(T.ta.value, tInserted, 'Ctrl+Shift+Z with nothing to redo changes nothing');
  T.dom.fire(tb, 'keydown', { key: 'z', ctrlKey: true });
  eq(T.ta.value, SRC_PLAIN, 'the next Ctrl+Z still undoes the insert');
  T.ui.destroy();

  const U = page({ src: SRC_PLAIN, caret: 0 });
  U.mount().show();
  const ub = btn(U, 'Insert into code');
  click(U, ub);
  U.ta.value += '// typed\n'; U.ext.version++;
  click(U, btn(U, 'Update in code'));
  assert(/is already up to date\.$/.test(resultText(U)) && !/Ctrl/.test(resultText(U)), 'a no-op Update says so: ' + resultText(U));
  const uTyped = U.ta.value;
  U.dom.fire(btn(U, 'Update in code'), 'keydown', { key: 'z', ctrlKey: true });
  eq(U.ta.value, uTyped, 'Ctrl+Z after a no-op Update does not touch the code');
  U.ui.destroy();
  const V = page({ src: SRC_PLAIN, caret: 0 });
  V.mount().show();
  const vb = btn(V, 'Insert into code');
  click(V, vb);
  const vInserted = V.ta.value;
  click(V, V.dom.byClass(V.root, 'mk-open')[0]);
  eq(V.ta.value, vInserted, 'Open does not touch the code');
  V.dom.fire(vb, 'keydown', { key: 'z', ctrlKey: true });
  eq(V.ta.value, SRC_PLAIN, 'Ctrl+Z after Open still takes the insert back');
  V.dom.fire(vb, 'keydown', { key: 'Z', ctrlKey: true, shiftKey: true });
  eq(V.ta.value, vInserted, 'and Ctrl+Shift+Z puts it back');
  V.ui.destroy();
  return '(insert then Ctrl+Z in the panel, redo, tune edit, code edit, redo with nothing, no-op Update, Open keeps the window)';
});

section('insert_one_apply_call', () => {
  const P = page({ src: SRC_PLAIN, caret: 0 }), M = P.M;
  P.Math.random = () => 0.5;
  P.mount().show();
  click(P, btn(P, 'Generate'));
  const tune = HEARTH(M, 500000);
  const sym = P.win.EP.Sym.index(SRC_PLAIN);
  const plan = M.planInsert(SRC_PLAIN, 0, tune, { start: true, sym: sym });
  assert(plan.ok, 'planInsert ok');
  click(P, btn(P, 'Insert into code'));
  eq(P.applied.length, 1, 'exactly one apply call');
  const a = P.applied[0];
  eq([a.start, a.end, a.text, a.s, a.e, a.kind], [plan.at, plan.at + plan.del.length, plan.ins, plan.caret, plan.caret, 'music'], 'apply arguments');
  eq(P.ta.value, SRC_PLAIN.slice(0, plan.at) + plan.ins + SRC_PLAIN.slice(plan.at + plan.del.length), 'text after apply');
  eq(resultText(P), plan.msg + '. Ctrl+Z undoes it.', 'result message: the case message, then the undo hint (4.2)');
  assert(P.ta.value.indexOf('tune_town();') >= 0 && P.ta.value.indexOf('// @tune town begin') >= 0, 'call and block in the text');
  eq(btn(P, 'Update in code').textContent, 'Update in code', 'button now says Update');
  const items = P.dom.byClass(P.root, 'mk-item');
  eq(items.length, 1, 'the new block is listed');
  assert(/^town - 4 bars, 90 bpm/.test(items[0].textContent), 'list text: ' + items[0].textContent);
  // Update after a chord change replaces only the block, one apply call
  const before = P.ta.value;
  const chordSel = P.dom.findAll(P.root, (e) => e.tagName === 'SELECT' && e.getAttribute('aria-label') === 'Chord of bar 2')[0];
  const newChord = chordSel.value === '3' ? 4 : 3;
  chordSel.value = String(newChord); P.dom.fire(chordSel, 'change', {});
  const t2 = M.setChord(tune, 1, newChord);
  P.applied.length = 0;
  click(P, btn(P, 'Update in code'));
  eq(P.applied.length, 1, 'update is one apply call');
  const blk = M.findBlocks(before)[0];
  eq([P.applied[0].start, P.applied[0].end, P.applied[0].kind], [blk.start, blk.end, 'music'], 'update range is the block');
  eq(P.applied[0].text, M.print(t2), 'update text');
  assert(/^Updated tune_town\. .* Ctrl\+Z undoes it\.$/.test(resultText(P)), 'update message: ' + resultText(P));
  eq(P.ta.value.slice(0, blk.start), before.slice(0, blk.start), 'text before the block unchanged');
  eq(P.ta.value.slice(blk.start + P.applied[0].text.length), before.slice(blk.end), 'text after the block unchanged');
  P.ui.destroy();
  // refusals make no edit
  const Q = page({ src: 'fn tune_town() {}\n@on_tick\nfn tick() {}\n' });
  Q.mount().show();
  click(Q, btn(Q, 'Insert into code'));
  eq(Q.applied.length, 0, 'name collision: no apply');
  assert(/already used by your code/.test(resultText(Q)), 'collision message: ' + resultText(Q));
  const nm = Q.dom.labelled(Q.root, 'Name');
  nm.value = 'Bad Name'; Q.dom.fire(nm, 'input', {});
  eq(nm.getAttribute('aria-invalid'), 'true', 'invalid name flagged');
  click(Q, btn(Q, 'Insert into code'));
  eq(Q.applied.length, 0, 'invalid name: no apply');
  Q.ui.destroy();
  const R = page({ src: SRC_PLAIN });
  R.ta.readOnly = true;
  R.mount().show();
  eq(btn(R, 'Insert into code').disabled, true, 'read-only disables Insert');
  click(R, btn(R, 'Insert into code'));
  eq(R.applied.length, 0, 'read-only: no apply');
  R.ui.destroy();
  // checkbox off: case 3 (between declarations), still one call
  const S = page({ src: SRC_PLAIN });
  S.mount().show();
  S.dom.checkbox(S.root, 'Start it when the game starts').checked = false;
  click(S, btn(S, 'Insert into code'));
  eq(S.applied.length, 1, 'case 3 one apply');
  assert(S.ta.value.indexOf('fn tick() {\n    cls(1);\n}') >= 0 && !/^[ \t]+tune_town\(\);$/m.test(S.ta.value), 'no call is written when unticked (case 3)');
  assert(/^Added tune_town\. Call tune_town\(\); where it should start\. Ctrl\+Z undoes it\.$/.test(resultText(S)), 'case 3 message: ' + resultText(S));
  assert(S.ta.value.indexOf('// @tune town begin') < S.ta.value.indexOf('@on_tick'), 'the block lands before the @on_tick function');
  S.ui.destroy();
  return '(insert, update, collision, bad name, read-only, unticked)';
});

section('audition_matches_the_twin', () => {
  const P = page(), M = P.M;
  P.mount().show();
  const tune = HEARTH(M, 1);
  click(P, btn(P, 'Play'));
  eq(P.rec.hold, [true], 'hold(true) once');
  eq(btn(P, 'Stop').getAttribute('aria-pressed'), 'true', 'aria-pressed');
  eq(P.dom.pendingFrames(), 1, 'one frame requested');
  let t = 1000;
  P.dom.frame(t);                                        // frame 1: the first tick plays at once
  for (let f = 0; f < 40; f++) { t += 17; P.dom.frame(t); }
  P.dom.frame(t + 1000);                                // a long gap: at most 4 ticks, the rest dropped
  P.dom.frame(t + 1017);                                // and one more normal tick (the drop left no backlog)
  const ticks = 1 + 40 + 4 + 1;
  const want = [];
  M.simulate(tune, ticks).forEach((r) => r.ev.forEach((e) => want.push(e[0], e[1], e[2], e[3], e[4])));
  const got = [];
  P.rec.played.forEach((a) => { assert(a.constructor.name === 'Int32Array', 'records are an Int32Array'); assert(a.length % 5 === 0 && a.length > 0, 'whole records'); got.push(...a); });
  eq(got, want, 'records equal the twin for ' + ticks + ' ticks');
  assert(got.length >= 40, 'enough events to mean something (' + got.length / 5 + ')');
  assert(P.rec.played.length < ticks, 'one play call per tick with events');
  // the cursor
  assert(canvas(P)._ctx.fills.some((f) => f.alpha === 0.25 && f.h === 25 * 12), 'a play cursor column is drawn');
  click(P, btn(P, 'Stop'));
  eq(P.rec.hold, [true, false], 'hold(false) on Stop');
  eq(P.dom.pendingFrames(), 0, 'no frame after Stop');
  P.ui.destroy();

  // mute: the muted lane is dropped, the others are untouched
  const Q = page(); const QM = Q.M;
  Q.mount().show();
  const tuneQ = HEARTH(QM, 1);
  Q.dom.findAll(Q.root, (e) => e.tagName === 'LABEL' && e.children.length === 2 && e.children[1].textContent === 'Mute')[0].children[0].checked = true;
  Q.dom.fire(Q.dom.findAll(Q.root, (e) => e.tagName === 'LABEL' && e.children.length === 2 && e.children[1].textContent === 'Mute')[0].children[0], 'change', {});
  click(Q, btn(Q, 'Play'));
  let tq = 0; Q.dom.frame(tq);
  for (let f = 0; f < 40; f++) { tq += 17; Q.dom.frame(tq); }
  const wantQ = [];
  QM.simulate(tuneQ, 41).forEach((r) => r.ev.filter((e) => e[5] !== 0).forEach((e) => wantQ.push(e[0], e[1], e[2], e[3], e[4])));
  const gotQ = []; Q.rec.played.forEach((a) => gotQ.push(...a));
  eq(gotQ, wantQ, 'lead muted');
  assert(gotQ.length > 0, 'other lanes still sound');
  Q.ui.destroy();
  return '(' + ticks + ' ticks, ' + got.length / 5 + ' records; mute)';
});

section('audition_long_run_with_drums', () => {
  const P = page(), M = P.M;
  P.mount().show();
  setSel(P, 'Preset', 2);                                   // Trailhead: 6 ticks per step, 4 bars (384 ticks per loop), drums and arpeggio
  const tune = M.generate(M.presetParams(2, { name: 'town', id: 1, seed: 1 }));
  eq(laneRows(P), rowsOf(tune), 'Trailhead rows');
  click(P, btn(P, 'Play'));
  P.dom.frame(0);                                           // tick 1
  for (let f = 0; f < 200; f++) P.dom.frame(100 * (f + 1)); // 100 ms frames: the cap is 4 ticks, the rest of the time is dropped
  const ticks = 1 + 4 * 200;
  const want = [];
  M.simulate(tune, ticks).forEach((r) => r.ev.forEach((e) => want.push(e[0], e[1], e[2], e[3], e[4])));
  const got = [];
  P.rec.played.forEach((a) => got.push(...a));
  assert(want.length / 5 > 300, 'a loop and a half of dense music (' + want.length / 5 + ' records)');
  eq(got, want, 'records equal the twin over ' + ticks + ' ticks (two loops and a bit)');
  P.ui.destroy();
  return '(' + ticks + ' ticks, ' + want.length / 5 + ' records)';
});

section('copy_fallback', () => {
  let P = page(); P.win.navigator = { clipboard: null }; P.mount().show();
  const area = P.dom.byClass(P.root, 'mk-copy')[0], M = P.M;
  eq(area.hidden, true, 'the copy box starts hidden');
  click(P, btn(P, 'Copy'));
  eq(P.dom.document.execLog, ['copy'], 'execCommand copy used when there is no clipboard API');
  eq(area._selected, true, 'text selected');
  eq(area.value, M.print(HEARTH(M, 1)), 'the box holds the tune');
  eq(area.hidden, true, 'hidden again after a successful copy');
  eq(resultText(P), 'Copied the tune.', 'success message');
  P.ui.destroy();
  P = page(); P.win.navigator = { clipboard: null }; P.dom.document.execResult = false; P.mount().show();
  const a2 = P.dom.byClass(P.root, 'mk-copy')[0];
  click(P, btn(P, 'Copy'));
  eq(a2.hidden, false, 'the box is shown when copying fails');
  eq(a2._selected, true, 'with the text selected');
  eq(a2.readOnly, true, 'read-only');
  assert(a2.value.indexOf('// @tune town begin') === 0, 'it holds the tune text');
  eq(resultText(P), 'Press Ctrl+C (Cmd+C on a Mac) to copy the selected text.', 'instruction');
  P.ui.destroy();
});

section('chord_select_keeps_focus', () => {
  const P = page(), M = P.M;
  P.mount().show();
  const get = () => P.dom.findAll(P.root, (e) => e.tagName === 'SELECT' && e.getAttribute('aria-label') === 'Chord of bar 1')[0];
  const s1 = get();
  s1.value = '4'; P.dom.fire(s1, 'change', {});
  assert(get() === s1, 'the same select node stays in the tree after its own change');
  assert(s1.parentNode !== null, 'still attached');
  setSel(P, 'Key', 3);
  assert(get() === s1, 'a key change keeps the chord selects');
  setSel(P, 'Mode', 0);
  assert(get() !== s1, 'a mode change rebuilds them (the numerals change)');
  eq(get().children.map((o) => o.textContent).join(' '), 'I ii iii IV V vi viio', 'numerals of the major mode');
  setSel(P, 'Bars', 2);
  eq(P.dom.byClass(P.root, 'mk-chord').length, 2, 'two chord selects for two bars');
  P.ui.destroy();
});

section('audition_stops_everywhere', () => {
  function started() { const P = page(); P.mount().show(); click(P, btn(P, 'Play')); P.dom.frame(0); return P; }
  // Esc
  let P = started();
  const esc = P.dom.fire(P.dom.find(P.root, (e) => e.className === 'mk-lane-in'), 'keydown', { key: 'Escape' });
  eq(P.rec.hold, [true, false], 'Esc stops'); eq(btn(P, 'Play').getAttribute('aria-pressed'), 'false', 'button back to Play');
  eq(esc.defaultPrevented, true, 'Esc handled');
  eq(esc.propagationStopped, true, 'Esc stops propagation: the page\'s own Escape listeners do not also run (2.11)');
  P.ui.destroy();
  // Esc when not playing: still consumed (2.11), nothing held
  P = page(); P.mount().show();
  const e2 = P.dom.fire(P.root, 'keydown', { key: 'Escape' });
  eq(P.rec.hold, [], 'Esc while idle: no hold'); eq(e2.defaultPrevented, true, 'Esc idle consumed'); eq(e2.propagationStopped, true, 'Esc idle stops propagation');
  P.ui.destroy();
  // hide
  P = started(); P.ui.hide(); eq(P.rec.hold, [true, false], 'hide stops'); eq(P.dom.pendingFrames(), 0, 'no frame after hide'); P.ui.destroy();
  // stop()
  P = started(); P.ui.stop(); P.ui.stop(); eq(P.rec.hold, [true, false], 'stop() once'); P.ui.destroy();
  // cart switch seen by the loop
  P = started(); P.state.cart = 'cart_b'; P.dom.frame(17); eq(P.rec.hold, [true, false], 'cartId change stops'); eq(P.dom.pendingFrames(), 0, 'loop ended'); P.ui.destroy();
  // document hidden (frame check and the visibilitychange event)
  P = started(); P.dom.document.hidden = true; P.dom.frame(17); eq(P.rec.hold, [true, false], 'document.hidden stops'); P.ui.destroy();
  P = started(); P.dom.document.hidden = true; P.dom.fire(P.dom.document, 'visibilitychange', {}); eq(P.rec.hold, [true, false], 'visibilitychange stops'); P.ui.destroy();
  // destroy
  P = started(); P.ui.destroy(); eq(P.rec.hold, [true, false], 'destroy stops'); eq(P.dom.listenerCount(), 0, 'destroy removes every listener'); eq(P.dom.pendingFrames(), 0, 'no frame after destroy');
  // listeners are all gone after destroy even after rebuilds (chords, list)
  P = page({ src: SRC_PLAIN }); P.mount().show(); click(P, btn(P, 'Insert into code')); setSel(P, 'Bars', 2); P.ui.destroy();
  eq(P.dom.listenerCount(), 0, 'no listener left after rebuilds and destroy');
  // Play refuses an invalid tune
  P = page(); P.mount().show();
  const l0 = lane(P, 0); l0.value = 'zz'; P.dom.fire(l0, 'input', {});
  eq(l0.getAttribute('aria-invalid'), 'true', 'bad row flagged');
  click(P, btn(P, 'Play')); eq(P.rec.hold, [true], 'the bad text never became the tune, so Play still runs the valid one'); P.ui.stop();
  P.ui.destroy();
  return '(Esc, hide, stop, cart, hidden, destroy)';
});

section('music_off_note', () => {
  // option B's toolbar switch (plan_MUSIC_KIT 2.7): the audition plays anyway, and the panel says so
  const NOTE = 'Music is off; the tune still plays here.';
  let P = page(); P.state.musicOff = true; P.mount().show(); click(P, btn(P, 'Play'));
  eq(soundText(P), NOTE, 'note at the click');
  P.dom.frame(0); P.dom.frame(17);
  eq(soundText(P), NOTE, 'note stays');
  assert(P.rec.played.length > 0, 'the audition plays with the switch off');
  P.state.muted = true; P.dom.frame(34);
  eq(soundText(P), 'Sound is off. Press the speaker on the handheld to hear the tune. ' + NOTE, 'both notes');
  P.ui.destroy();
  P = page(); P.state.musicOff = true; P.state.running = false; P.mount().show(); click(P, btn(P, 'Play')); P.dom.frame(0); P.dom.frame(17);
  eq(soundText(P), 'Tap to enable sound. ' + NOTE, 'locked context and switch off: the notes are joined');
  P.ui.destroy();
  P = page(); P.mount().show(); click(P, btn(P, 'Play')); P.dom.frame(0); P.dom.frame(17);
  eq(soundText(P), '', 'no note with the switch on');
  P.ui.destroy();
  return 'note with the switch off';
});

section('sound_notes', () => {
  let P = page(); P.state.muted = true; P.mount().show(); click(P, btn(P, 'Play'));
  assert(/^Sound is off\. Press the speaker on the handheld to hear the tune\.$/.test(soundText(P)), 'muted note');
  P.dom.frame(0); P.dom.frame(17);
  assert(/Sound is off/.test(soundText(P)), 'muted note stays'); assert(P.dom.pendingFrames() === 1, 'still running (the cursor moves)');
  P.ui.destroy();
  P = page(); P.state.running = false; P.mount().show(); click(P, btn(P, 'Play'));
  eq(soundText(P), '', 'no note yet at the click');
  P.dom.frame(0); eq(soundText(P), '', 'not yet on the first frame'); P.dom.frame(17);
  eq(soundText(P), 'Tap to enable sound', 'note one frame after the click');
  P.ui.destroy();
  P = page(); P.mount().show(); click(P, btn(P, 'Play')); P.dom.frame(0); P.dom.frame(17);
  eq(soundText(P), '', 'sound ok: no note');
  P.ui.destroy();
});

section('roll_edits_and_keys', () => {
  const P = page(), M = P.M;
  P.mount().show();
  const t0 = HEARTH(M, 1), cv = canvas(P);
  const pt = (step, r) => ({ clientX: 56 + step * 14 + 3, clientY: 22 + r * 12 + 3, pointerType: 'mouse' });
  // click: lead degree 4 at step 2 (row 10)
  P.dom.fire(cv, 'pointerdown', pt(2, 10)); P.dom.fire(cv, 'pointerup', pt(2, 10));
  const e1 = M.editCell(t0, { row: 'lead', step: 2, deg: 4 }, 'note');
  eq(laneRows(P), rowsOf(e1), 'click applies the Note tool');
  assert(/^bar 1 step 3, lead degree 4 \([A-G]#?\), note$/.test(P.dom.byClass(P.root, 'mk-live')[0].textContent), 'live text: ' + P.dom.byClass(P.root, 'mk-live')[0].textContent);
  // a drag does not edit
  P.dom.fire(cv, 'pointerdown', pt(5, 10)); P.dom.fire(cv, 'pointerup', Object.assign(pt(5, 10), { clientX: 56 + 5 * 14 + 30 }));
  eq(laneRows(P), rowsOf(e1), 'a drag scrolls, no edit');
  // tool: hold, erase
  const holdR = P.dom.findAll(P.root, (e) => e.tagName === 'INPUT' && e.type === 'radio' && e.value === 'hold')[0];
  holdR.checked = true; P.dom.fire(holdR, 'change', {});
  P.dom.fire(cv, 'pointerdown', pt(3, 0)); P.dom.fire(cv, 'pointerup', pt(3, 0));
  const e2 = M.editCell(e1, { row: 'lead', step: 3, deg: 14 }, 'hold');
  eq(laneRows(P), rowsOf(e2), 'Hold tool');
  // drums toggle on the kick row (row 22) with the Note tool
  const noteR = P.dom.findAll(P.root, (e) => e.tagName === 'INPUT' && e.type === 'radio' && e.value === 'note')[0];
  noteR.checked = true; P.dom.fire(noteR, 'change', {});
  P.dom.fire(cv, 'pointerdown', pt(4, 22)); P.dom.fire(cv, 'pointerup', pt(4, 22));
  eq(laneRows(P), rowsOf(M.editCell(e2, { row: 'kick', step: 4, deg: 0 }, 'note')), 'kick toggled');
  // keyboard: the cursor is on step 4, row 22 (the kick row) after the click above
  const k = (key) => P.dom.fire(cv, 'keydown', { key: key });
  const live = P.dom.byClass(P.root, 'mk-live')[0];
  eq(k('ArrowRight').defaultPrevented, true, 'arrow handled');
  k('ArrowDown');
  eq(live.textContent, 'bar 1 step 6, snare, off', 'live text after moving to the snare row');
  k('ArrowLeft'); k('ArrowUp');
  eq(live.textContent, 'bar 1 step 5, kick, on', 'back on the kick cell');
  const e3 = M.editCell(e2, { row: 'kick', step: 4, deg: 0 }, 'note');
  k('Delete');
  const e4 = M.editCell(e3, { row: 'kick', step: 4, deg: 0 }, 'erase');
  eq(laneRows(P), rowsOf(e4), 'Delete clears the kick bit');
  eq(live.textContent, 'bar 1 step 5, kick, off', 'live text after Delete');
  // Enter at the top-left cell (step 0, lead degree 14)
  for (let i = 0; i < 25; i++) { k('ArrowLeft'); k('ArrowUp'); }
  k('Enter');
  const e5 = M.editCell(e4, { row: 'lead', step: 0, deg: 14 }, 'note');
  eq(laneRows(P), rowsOf(e5), 'Enter applies the Note tool at the cursor');
  eq(lane(P, 0).value.charAt(0), 'e', 'lead degree 14 is the character e');
  eq(live.textContent, 'bar 1 step 1, lead degree 14 (' + M.KEYS[(5 + M.deg(6, 14)) % 12] + '), note', 'live text for the cursor cell');
  k('Backspace');
  eq(lane(P, 0).value.charAt(0), '-', 'Backspace = erase');
  // Ctrl+Z from the canvas undoes (one step each), Ctrl+Shift+Z redoes
  P.dom.fire(cv, 'keydown', { key: 'z', ctrlKey: true });
  eq(lane(P, 0).value.charAt(0), 'e', 'undo');
  P.dom.fire(cv, 'keydown', { key: 'z', ctrlKey: true, shiftKey: true });
  eq(lane(P, 0).value.charAt(0), '-', 'redo');
  // Ctrl+Z inside a text input is left alone
  const evz = P.dom.fire(lane(P, 0), 'keydown', { key: 'z', ctrlKey: true });
  eq(evz.defaultPrevented, false, 'text inputs keep their native undo');
  P.ui.destroy();
  return '(click, drag, tools, keys, live text, undo)';
});

section('lane_text_chords_reroll_fit', () => {
  const P = page(), M = P.M;
  P.mount().show();
  const base = HEARTH(M, 1);
  // a bad character: flagged, the tune is not changed
  const l = lane(P, 1);
  l.value = base.bass.slice(0, 3) + 'x' + base.bass.slice(4); P.dom.fire(l, 'input', {});
  eq(l.getAttribute('aria-invalid'), 'true', 'flagged');
  assert(/Bass, bar 1 step 4: 'x' is not a bass note/.test(P.dom.byClass(P.root, 'mk-lane-msg')[1].textContent), 'message: ' + P.dom.byClass(P.root, 'mk-lane-msg')[1].textContent);
  click(P, btn(P, 'Copy'));
  eq(P.copied[0], M.print(base), 'the tune kept the old row');
  // a valid edit is used, and the typed text stays as typed
  const good = base.bass.slice(0, 3) + 'f' + base.bass.slice(4);
  l.value = good; P.dom.fire(l, 'input', {});
  eq(l.getAttribute('aria-invalid'), 'false', 'valid');
  eq(l.value, good, 'input text kept');
  click(P, btn(P, 'Copy'));
  eq(P.copied[1], M.print(M.setRow(base, 1, good)), 'valid text became the tune');
  // a row of the wrong length is invalid
  l.value = good.slice(0, 20); P.dom.fire(l, 'input', {});
  eq(l.getAttribute('aria-invalid'), 'true', 'short row flagged');
  // chords lane text with the wrong bar count is refused while the tune is valid
  const c = lane(P, 4); c.value = '012'; P.dom.fire(c, 'input', {});
  eq(c.getAttribute('aria-invalid'), 'true', 'a chord-count change is refused');
  assert(/^Lead: the row has 67 characters/.test(P.dom.byClass(P.root, 'mk-lane-msg')[4].textContent), 'and says which row no longer fits: ' + P.dom.byClass(P.root, 'mk-lane-msg')[4].textContent);
  click(P, btn(P, 'Copy'));
  eq(P.copied[P.copied.length - 1], P.copied[1], 'the refused chord edit left the tune as it was');
  // re-roll
  const rr = P.dom.byClass(P.root, 'mk-reroll');
  eq(rr.length, 5, 'five Re-roll buttons');
  click(P, rr[0]);
  const re = M.reroll(M.setRow(base, 1, good), 0);
  eq(lane(P, 0).value, re.lead, 'Re-roll lead = EP.Music.reroll');
  // the meter text is the pinned format
  const meter = P.dom.byClass(P.root, 'mk-meter')[0].textContent;
  const sim = M.voices(M.simulate(re, 4 * 16 * 10)).max;
  eq(meter, 'Voices: ' + sim + ' of 5' + (sim > 5 ? ' (too many)' : ''), 'meter');
  // fit: a tune with too many voices turns the meter amber and Fit works
  P.ui.destroy();
  const Q = page(); Q.mount().show();
  setSel(Q, 'Preset', 2);                                   // upbeat, drums, arp
  const dr = lane(Q, 3), ar = lane(Q, 2), bs = lane(Q, 1), ld = lane(Q, 0);
  const all = (ch) => Array(4).fill(ch.repeat(16)).join('|');
  ld.value = all('3'); Q.dom.fire(ld, 'input', {});
  bs.value = all('r'); Q.dom.fire(bs, 'input', {});
  ar.value = all('2'); Q.dom.fire(ar, 'input', {});
  dr.value = all('7'); Q.dom.fire(dr, 'input', {});
  const m2 = Q.dom.byClass(Q.root, 'mk-meter')[0];
  assert(/too many/.test(m2.textContent) && /mk-meter-warn/.test(m2.className), 'meter warns in text and class: ' + m2.textContent);
  eq(btn(Q, 'Fit voices').disabled, false, 'Fit enabled');
  click(Q, btn(Q, 'Fit voices'));
  assert(/Fit voices removed|Could not fit/.test(resultText(Q)), 'fit message: ' + resultText(Q));
  Q.ui.destroy();
  return '(bad char, valid edit, wrong length, re-roll, meter, fit)';
});

section('open_blocks_and_round_trip', () => {
  const M0 = page().M;
  // a cart holding: a 3-bar tune at tps 3 (re-roll unavailable, odd tempo), a short-row tune, a broken block and an HTML name
  const base = M0.generate({ name: 'odd', key: 3, mode: 5, mood: 'tense', tps: 7, bars: 4, seed: 42, drums: true, arp: false });
  const three = Object.assign({}, base, { tps: 3, lead: base.lead.slice(0, 50), bass: base.bass.slice(0, 50), arp: base.arp.slice(0, 50), drums: base.drums.slice(0, 50), chords: base.chords.slice(0, 3) });
  assert(M0.validate(three).length === 0, 'three-bar tune is valid: ' + JSON.stringify(M0.validate(three)));
  const shortTune = Object.assign({}, M0.generate({ name: 'brief', seed: 9, bars: 2 }));
  const blkShort = M0.print(shortTune).replace('lead   ' + shortTune.lead + '\n', 'lead   ' + shortTune.lead.slice(1) + '\n');   // a ragged row: the core parser rejects a row of the wrong length
  assert(blkShort !== M0.print(shortTune), 'the short row was cut');
  const broken = '// @tune broken begin gen=1\nfn tune_broken() { oops }\n// @tune broken end\n';
  const html = '// @tune <img_src=x> begin\nfn nope() {}\n// @tune <img_src=x> end\n';
  const src = '@on_tick\nfn tick() {}\n\n' + M0.print(three) + '\n' + blkShort + '\n' + broken + html;
  const P = page({ src: src, caret: 0 }), M = P.M;
  P.mount().show();
  const items = P.dom.byClass(P.root, 'mk-item');
  eq(items.length, 4, 'four blocks listed');
  assert(/^odd - 3 bars, 300 bpm/.test(items[0].textContent), 'odd listed: ' + items[0].textContent);
  assert(/cannot be read: line \d+: lead: the row has/.test(items[1].textContent), 'short row listed as unreadable: ' + items[1].textContent);
  assert(/cannot be read: line/.test(items[2].textContent), 'broken block: ' + items[2].textContent);
  assert(items[3].textContent.indexOf('<img_src=x>') >= 0, 'markup is shown as text');
  eq(P.dom.findAll(P.root, (e) => e.tagName === 'IMG').length, 0, 'no element made from a name');
  const open = (i) => P.dom.byClass(items[i], 'mk-open')[0];
  eq(open(2).disabled, true, 'an unreadable block cannot be opened');
  // open the odd tune: tempo and bars options are added, re-roll is disabled, Update round trips the exact text
  click(P, open(0));
  eq(sel(P, 'Tempo').value, '3', 'tps 3 kept (option added)');
  eq(sel(P, 'Bars').value, '3', 'bars 3 kept (option added)');
  eq(sel(P, 'Name').value, 'odd', 'name');
  eq(P.dom.byClass(P.root, 'mk-reroll').every((b) => b.disabled), true, 'Re-roll disabled for 3 bars (canReroll)');
  eq(btn(P, 'Update in code').textContent, 'Update in code', 'Update label');
  const before = P.ta.value;
  click(P, btn(P, 'Update in code'));
  eq(P.applied.length, 0, 'an untouched Open then Update makes no edit');
  eq(P.ta.value, before, 'and leaves the text identical');
  // generate on a 3-bar selection is refused with a message
  setSel(P, 'Mood', 'calm');
  assert(/1, 2, 4 or 8 bars/.test(resultText(P)), 'generate refuses 3 bars: ' + resultText(P));
  // the short-row block is one the core would reject: listed as unreadable, never opened, and never overwritten by Insert (2.8 case 1)
  P.applied.length = 0;
  eq(P.dom.byClass(P.root, 'mk-open')[1].disabled, true, 'an unreadable block cannot be opened');
  const nm = P.dom.labelled(P.root, 'Name');
  nm.value = 'brief'; P.dom.fire(nm, 'input', {});
  click(P, btn(P, 'Insert into code'));
  eq(P.applied.length, 0, 'Insert over an unreadable block refuses');
  assert(/cannot be read/.test(resultText(P)), 'message: ' + resultText(P));
  P.ui.destroy();
  // caret inside a block opens it on show
  const caretAt = src.indexOf('fn tune_odd') + 3;
  const R = page({ src: src, caret: caretAt }); R.mount().show();
  eq(lane(R, 4).value, three.chords, 'the block under the caret opened on show');
  eq(sel(R, 'Name').value, 'odd', 'its name');
  R.ui.destroy();
  // a new tune in a cart that has "town" gets song2
  const T = page({ src: '@on_tick\nfn tick() {}\n\n' + M0.print(M0.generate({ name: 'town' })) }); T.mount().show();
  eq(sel(T, 'Name').value, 'song2', 'next free name');
  T.ui.destroy();
  return '(list, unreadable blocks, open, update, refusal, caret, names)';
});

section('preset_event_hashes', () => {
  // 2.10: a preset is its seed too. Press New seed, then pick each preset: the panel's tune is the preset's frozen tune.
  const P = page(), M = P.M;
  P.Math.random = () => 0.987654;
  P.mount().show();
  const hashes = [];
  for (let i = 0; i < M.PRESETS.length; i++) {
    click(P, btn(P, 'New seed'));
    assert(sel(P, 'Seed').value !== '1', 'New seed moved the seed before preset ' + i);
    setSel(P, 'Preset', i);
    eq(sel(P, 'Seed').value, '1', 'preset ' + i + ' puts its seed back');
    eq(sel(P, 'Seed').getAttribute('aria-invalid'), 'false', 'and clears the seed flag');
    // the tune the panel holds, read through Copy and EP.Music.parse (the same route the page check uses)
    click(P, btn(P, 'Copy'));
    const t = M.parse(P.copied[P.copied.length - 1]).tune;
    assert(t, 'the copied block parses');
    eq(M.printText(t), M.printText(M.generate(M.presetParams(i, { name: 'town' }))), 'preset ' + i + ' rows');
    // and the same tune rebuilt from the preset and the panel's own wave and volume controls
    const built = M.generate(Object.assign(M.presetParams(i, { name: 'town' }), { lw: +sel(P, 'Lead wave').value, lv: +sel(P, 'Lead volume').value }));
    hashes.push(eventsFnv(M, t));
    eq(eventsFnv(M, t), PRESET_EVENTS[i], 'preset ' + i + ' (' + M.PRESETS[i].slug + ') eventsFnv');
    eq(eventsFnv(M, built), PRESET_EVENTS[i], 'preset ' + i + ' generate() with the panel\'s controls');
  }
  P.ui.destroy();
  return '(' + hashes.join(' ') + ')';
});

section('palette_and_theme', () => {
  let P = page(); P.mount().show();
  const plain = canvas(P)._ctx.fills.map((f) => f.style);
  assert(plain.indexOf('#d4401c') >= 0, 'rgba null: notes use the accent token');
  assert(!plain.some((s) => /^rgb\(/.test(s)), 'rgba null: no palette colours');
  P.ui.destroy();
  P = page();
  const rgba = new Uint8Array(64); for (let i = 0; i < 16; i++) { rgba[i * 4] = i * 10; rgba[i * 4 + 1] = i * 5; rgba[i * 4 + 2] = 200 - i; rgba[i * 4 + 3] = 255; }
  P.state.rgba = rgba; P.mount().show();
  const styles = canvas(P)._ctx.fills.map((f) => f.style);
  assert(styles.indexOf('rgb(100,50,190)') >= 0, 'FLAME (index 10) from the palette bytes');
  P.ui.destroy();
  // coarse pointer: bigger cells, canvas size follows
  P = page(); P.win._coarse = true; P.mount().show();
  eq(canvas(P).style.width, (56 + 64 * 24) + 'px', 'coarse width');
  P.ui.destroy();
  P = page(); P.mount().show();
  eq(canvas(P).style.width, (56 + 64 * 14) + 'px', 'fine width');
  P.ui.destroy();
});

(async function main() {
  // ---- the 2.7 hook: closing the panel during the lazy load never calls show() ----
  await asection('lazy_load_race', async () => {
    const install = loadHook();                          // the text cut from app.js between its markers
    function env() {
      const calls = { show: 0, hide: 0, stop: 0, mount: 0, loads: [] };
      const pending = [];
      const panel = { open: false, _l: [], addEventListener(t, f) { if (t === 'toggle') this._l.push(f); }, fire() { this._l.forEach((f) => f()); } };
      const body = { textContent: '' };
      let paused = false, chips = 0;
      const EPfake = { MusicUI: { mount(b, e, h) { calls.mount++; return { show() { calls.show++; }, hide() { calls.hide++; }, stop() { calls.stop++; h.hold(false); }, destroy() {} }; } } };
      const e = {
        EP: EPfake, el: { musicPanel: panel, musicBody: body },
        loadScript(s) { calls.loads.push(s); return new Promise((res, rej) => pending.push({ s: s, res: res, rej: rej })); },
        getAudio: () => null, getPrefs: () => ({ muted: false }), getPaused: () => paused, setPaused: (v) => { paused = v; }, refreshChip: () => { chips++; },
        editor: { ext: { ta: { readOnly: false } } }, getCartId: () => 'x', addLog() {}, palette: () => ({ rgba: null, names: [] })
      };
      return { e: e, calls: calls, pending: pending, panel: panel, body: body, h: install(e), paused: () => paused, chips: () => chips };
    }
    const tick = () => new Promise((r) => setTimeout(r, 0));
    // 1. closed during the load: mount happens, show does not
    let E = env();
    E.panel.open = true; E.panel.fire();
    eq(E.calls.loads, ['music_kit.js'], 'music_kit.js first');
    E.panel.open = false; E.panel.fire();
    for (let i = 0; i < 3; i++) { E.pending.shift().res(); await tick(); }
    eq(E.calls.loads, ['music_kit.js', 'music_find.js', 'music_ear.js', 'ide_music.js'], 'then music_find.js, music_ear.js and ide_music.js');
    E.pending.shift().res(); await tick();
    eq([E.calls.mount, E.calls.show], [1, 0], 'mounted once, show() NOT called after a close during the load');
    E.panel.open = true; E.panel.fire();
    eq([E.calls.mount, E.calls.show, E.calls.loads.length], [1, 1, 4], 'reopen: show once, nothing loaded again');
    E.panel.open = false; E.panel.fire();
    eq(E.calls.hide, 1, 'close hides');
    // 2. open and stay open: show after the load; a second toggle during the load loads nothing twice
    E = env();
    E.panel.open = true; E.panel.fire(); E.panel.fire();
    for (let i = 0; i < 4; i++) { E.pending.shift().res(); await tick(); }
    eq([E.calls.loads.length, E.calls.mount, E.calls.show], [4, 1, 1], 'load once, show once');
    // 3. a load failure shows the message and allows a retry
    E = env();
    E.panel.open = true; E.panel.fire();
    E.pending.shift().rej(new Error('could not load music_kit.js')); await tick();
    eq(E.body.textContent, 'The Music tool could not load: could not load music_kit.js', 'failure text');
    E.panel.fire();
    eq(E.calls.loads.length, 2, 'retry loads again');
    // 4. the host: hold pauses and restores; the Run/Pause rule leaves the console running
    E = env();
    const hh = E.h.musicHost;
    hh.hold(true); hh.hold(true);
    eq([E.paused(), E.chips()], [true, 1], 'hold(true) once');
    hh.hold(false); hh.hold(false);
    eq([E.paused(), E.chips()], [false, 2], 'hold(false) restores');
    E.paused(); E.e.setPaused(true);
    hh.hold(true); hh.hold(false);
    eq(E.paused(), true, 'a console paused before stays paused after');
    E.e.setPaused(true); hh.hold(true);
    eq(E.h.onRunPause({}), true, 'Run/Pause during an audition is consumed');
    eq(E.paused(), false, 'and leaves the console running');
    eq(E.h.onRunPause({}), false, 'a normal click is not consumed');
    eq(hh.palette().rgba, null, 'palette getter shape');
    return '(close during load, reopen, failure + retry, hold, Run/Pause)';
  });

  await asection('run_pause_with_the_panel', async () => {
    const P = page(), install = loadHook();
    let cid = 'a';
    let paused = false; const panel = { open: true, _l: [], addEventListener(t, f) { if (t === 'keydown') this.keydown = f; else this._l.push(f); } };
    const H = install({
      EP: P.win.EP, el: { musicPanel: panel, musicBody: P.root },
      loadScript: () => Promise.resolve(), getAudio: () => ({ play(ev) { P.rec.played.push(ev); }, running: () => true }), getPrefs: () => ({ muted: false }),
      getPaused: () => paused, setPaused: (v) => { paused = v; }, refreshChip() {},
      editor: { ext: P.ext }, getCartId: () => cid, addLog() {}, palette: P.host.palette
    });
    panel._l[0]();
    for (let i = 0; i < 5; i++) await new Promise((r) => setTimeout(r, 0));
    assert(H.ui(), 'the panel mounted through the hook');
    click(P, btn(P, 'Play'));
    eq([H.held(), paused], [true, true], 'Play pauses the console through host.hold');
    P.dom.frame(0); P.dom.frame(17);
    assert(P.rec.played.length > 0, 'events reached host.audio.play');
    const esc = (key) => { const r = { pd: 0, sp: 0 }; panel.keydown({ key: key, preventDefault() { r.pd++; }, stopPropagation() { r.sp++; } }); return r; };
    eq(esc('a'), { pd: 0, sp: 0 }, 'a key on the summary line is left alone');
    eq(H.held(), true, 'and the audition plays on');
    eq(esc('Escape'), { pd: 1, sp: 1 }, 'Esc on the summary line during an audition is consumed');
    eq([H.held(), paused], [false, false], 'and it stops the audition and frees the console');
    eq(esc('Escape'), { pd: 0, sp: 0 }, 'with no audition, Esc on the summary line passes on to the page');
    click(P, btn(P, 'Play'));
    eq(H.onRunPause({}), true, 'Run/Pause consumed');
    eq(paused, false, 'console left running');
    eq(btn(P, 'Play').getAttribute('aria-pressed'), 'false', 'the panel stopped');
    eq(P.dom.pendingFrames(), 0, 'no frame left');
    // the host pass-throughs, through the real hook block
    const hh = H.musicHost;
    eq(hh.audio.running(), true, 'audio.running follows the audio');
    eq(hh.audio.muted(), false, 'audio.muted follows the prefs');
    eq(hh.cartId(), 'a', 'cartId follows getCartId');
    cid = 'b';
    eq(hh.cartId(), 'b', 'cartId follows getCartId when it changes');
    eq(hh.readOnly(), false, 'readOnly follows the editor');
    P.ta.readOnly = true;
    eq(hh.readOnly(), true, 'readOnly follows the editor when it locks');
    click(P, btn(P, 'Generate'));
    assert(btn(P, 'Insert into code').disabled, 'Insert is disabled while the editor is read-only');
    P.ta.readOnly = false;
    const logged = [];
    for (const [aud, mut, run] of [[null, true, false], [{ play() {}, running: () => false }, false, false], [{ play() {}, running: () => true }, true, true]]) {
      const H2 = install({
        EP: P.win.EP, el: { musicPanel: { open: false, addEventListener() {} }, musicBody: P.root }, loadScript: () => Promise.resolve(),
        getAudio: () => aud, getPrefs: () => ({ muted: mut }), getPaused: () => false, setPaused() {}, refreshChip() {},
        editor: { ext: P.ext }, getCartId: () => 'c', addLog: (m, c) => { logged.push([m, c]); }, palette: P.host.palette
      });
      eq([H2.musicHost.audio.running(), H2.musicHost.audio.muted()], [run, mut], 'running and muted follow the audio and prefs');
    }
    install({
      EP: P.win.EP, el: { musicPanel: { open: false, addEventListener() {} }, musicBody: P.root }, loadScript: () => Promise.resolve(),
      getAudio: () => null, getPrefs: () => ({}), getPaused: () => false, setPaused() {}, refreshChip() {},
      editor: { ext: P.ext }, getCartId: () => 'c', addLog: (m, c) => { logged.push([m, c]); }, palette: P.host.palette
    }).musicHost.log('m');
    eq(logged, [['m', 'warn']], 'log goes to addLog as a warning');
    H.ui().destroy();
    return '(Play, frames, Run/Pause, host pass-throughs)';
  });

  // ---- fixes from the review of the first draft ----
  await asection('review_fixes', async () => {
    const M0 = page().M;
    // (1) cart switch through the hook: the open panel follows the new cart
    {
      const P = page(), install = loadHook();
      let paused = false, cart = 'a'; const panel = { open: true, _l: [], addEventListener(t, f) { this._l.push(f); } };
      const H = install({
        EP: P.win.EP, el: { musicPanel: panel, musicBody: P.root }, loadScript: () => Promise.resolve(),
        getAudio: () => ({ play() {}, running: () => true }), getPrefs: () => ({ muted: false }),
        getPaused: () => paused, setPaused: (v) => { paused = v; }, refreshChip() {}, editor: { ext: P.ext },
        getCartId: () => cart, addLog() {}, palette: P.host.palette
      });
      panel._l[0]();
      for (let i = 0; i < 5; i++) await new Promise((r) => setTimeout(r, 0));
      const base = P.dom.listenerCount();
      click(P, btn(P, 'Play')); P.dom.frame(0);
      cart = 'b';
      H.onCartSwitch();
      eq(H.held(), false, 'the cart switch ended the audition');
      assert(P.dom.listenerCount() >= base, 'the visibilitychange listener is back after the switch');
      const cv = canvas(P)._ctx; cv.reset();
      click(P, btn(P, 'New seed'));
      assert(cv.fills.length > 100, 'the roll redraws after a cart switch with the panel open');
      // a host that only calls hide() (the older rule): the next interaction re-shows the panel
      H.ui().hide(); cv.reset();
      P.dom.fire(btn(P, 'Generate'), 'focusin', {}); click(P, btn(P, 'Generate'));
      assert(cv.fills.length > 100, 'hide() alone: the first interaction brings the panel back');
      click(P, btn(P, 'Play')); P.dom.frame(0); P.dom.document.hidden = true; P.dom.fire(P.dom.document, 'visibilitychange', {});
      eq(H.held(), false, 'a hidden page stops the audition after that');
      P.dom.document.hidden = false; H.ui().destroy();
    }
    // (2) the first click on Open after a code edit is not lost
    {
      const blk = M0.print(HEARTH(M0, 5, { name: 'town' }));
      const P = page({ src: SRC_PLAIN + '\n' + blk, caret: 0 }); P.mount().show();
      P.ta.value = P.ta.value + '\n// edit\n'; P.ext.version++;
      const open = P.dom.byClass(P.root, 'mk-open')[0];
      P.dom.fire(open, 'focusin', {});
      eq(P.dom.byClass(P.root, 'mk-open')[0] === open, true, 'focusin on Open leaves the button in place');
      click(P, open);
      assert(/^Opened tune_town/.test(resultText(P)), 'the first click opened the tune: ' + resultText(P));
      P.ui.destroy();
    }
    // (3) v2 text: the parser holds the numbers to their ranges, so a hand-edited block cannot reach the panel with a bad key, mode,
    //     wave, volume or tempo. A block at the edge (tps 30) opens and shows its own tempo; blocks outside it are listed as unreadable.
    {
      const blk = M0.print(HEARTH(M0, 5, { name: 'town' }));
      const edge = blk.replace('tps 10 ', 'tps 30 ');
      assert(edge !== blk && M0.parse(edge).tune, 'the tps 30 block parses');
      let src = SRC_PLAIN + '\n' + edge;
      const P = page({ src: src, caret: SRC_PLAIN.length + 5 });
      const t0 = Date.now(); P.mount().show();
      assert(Date.now() - t0 < 5000, 'show() on a tps 30 block returned');
      eq(sel(P, 'Tempo').value, '30', 'the tempo option for 30 was added');
      const info = P.dom.byClass(P.root, 'mk-info')[0].textContent;
      assert(/^30 bpm, loop \d/.test(info), 'info line: ' + info);
      P.ui.destroy();
      for (const [from, to, what] of [[/tps 10 /, 'tps 999999999 ', 'a huge tps'], [/key F /, 'key H ', 'a bad key'], [/mode [a-z_]+ /, 'mode swing ', 'a bad mode']]) {
        const bad = blk.replace(from, to);
        assert(bad !== blk, what + ': the Hearth header holds the word to corrupt');
        assert(!M0.parse(bad).tune, what + ' is rejected by the parser');
        const Q = page({ src: SRC_PLAIN + '\n' + bad, caret: SRC_PLAIN.length + 5 }); Q.mount().show();
        const item = Q.dom.byClass(Q.root, 'mk-item')[0].textContent;
        assert(/cannot be read: line \d+/.test(item), what + ' is listed as unreadable: ' + item);
        eq(Q.dom.byClass(Q.root, 'mk-open')[0].disabled, true, what + ': it cannot be opened');
        eq(laneRows(Q), rowsOf(HEARTH(Q.M, 1)), what + ': the panel keeps its own tune');
        assert(!canvas(Q)._ctx.texts.some((x) => /undefined/.test(x.t)), 'no undefined label on the roll');
        Q.ui.destroy();
      }
    }
    // (4) the number-error line stays empty for every tune the panel can hold
    {
      const Q = page(); Q.mount().show();
      eq(Q.dom.byClass(Q.root, 'mk-param-msg')[0].textContent, '', 'no number error for a generated tune');
      setSel(Q, 'Tempo', 8);
      eq(Q.dom.byClass(Q.root, 'mk-param-msg')[0].textContent, '', 'and none after a tempo change');
      Q.ui.destroy();
    }
    // (5) names, classes, buttons
    {
      const P = page(); P.mount().show();
      assert(P.dom.labelled(P.root, 'Mute Lead') || P.dom.find(P.root, (e) => e.getAttribute && e.getAttribute('aria-label') === 'Mute Lead'), 'Mute checkbox names the lane');
      const words = () => P.root.className.split(' ').filter((c) => c === 'mk').length;
      eq(words(), 1, 'class mk added once');
      P.ui.destroy(); P.mount(); eq(words(), 1, 'class mk once after a remount'); P.ui.destroy();
    }
    // (6) sound note clears when sound unlocks; right button erases and suppresses contextmenu
    {
      const P = page(); P.state.running = false; P.mount().show();
      click(P, btn(P, 'Play')); P.dom.frame(0); P.dom.frame(17);
      eq(soundText(P), 'Tap to enable sound', 'note shown');
      P.state.running = true; P.dom.frame(40);
      eq(soundText(P), '', 'note cleared once sound runs');
      P.ui.stop();
      const cv = canvas(P);
      const lead0 = lane(P, 0).value;
      assert(lead0.charAt(0) !== '-', 'step 0 has a lead note before right-click erase');
      const rpt = { clientX: 56 + 3, clientY: 22 + 10 * 12 + 3, button: 2, pointerType: 'mouse' };
      const cmEv = P.dom.fire(cv, 'contextmenu', rpt);
      eq(cmEv.defaultPrevented, true, 'contextmenu is defaultPrevented on the roll');
      P.dom.fire(cv, 'pointerdown', rpt); P.dom.fire(cv, 'pointerup', rpt);
      eq(lane(P, 0).value.charAt(0), '-', 'right click erases the occupied note');
      P.ui.destroy();
    }
    // (7) the keyboard cursor scrolls into view; undo restarts on Open
    {
      const P = page(); P.mount().show();
      setSel(P, 'Bars', 8);
      const sc = P.dom.byClass(P.root, 'mk-roll')[0]; sc.clientWidth = 400; sc.scrollLeft = 0;
      for (let i = 0; i < 60; i++) P.dom.fire(canvas(P), 'keydown', { key: 'ArrowRight' });
      assert(sc.scrollLeft > 0, 'box scrolled to the cursor: ' + sc.scrollLeft);
      P.ui.destroy();
    }
    {
      const blk = M0.print(HEARTH(M0, 5, { name: 'town' }));
      const P = page({ src: SRC_PLAIN + '\n' + blk, caret: 0 }); P.mount().show();
      click(P, btn(P, 'New seed')); click(P, btn(P, 'New seed'));
      click(P, P.dom.byClass(P.root, 'mk-open')[0]);
      const keep = laneRows(P).join('|');
      P.dom.fire(P.root, 'keydown', { key: 'z', ctrlKey: true, target: P.root });
      eq(laneRows(P).join('|'), keep, 'undo after Open does not return to the earlier tune');
      P.ui.destroy();
    }
    // (8) glyphs are black or white by the lane colour
    {
      const P = page(); const rgba = new Uint8Array(64);
      for (let i = 0; i < 16; i++) { rgba[i * 4] = 250; rgba[i * 4 + 1] = 250; rgba[i * 4 + 2] = 250; rgba[i * 4 + 3] = 255; }
      P.state.rgba = rgba; P.mount().show(); setCheck(P, 'Drums', true);
      const tx = canvas(P)._ctx.texts.filter((x) => x.t === 'K' || x.t === 'S' || x.t === 'H');
      assert(tx.length > 0 && tx.every((x) => x.style === 'black'), 'dark glyphs on light cells');
      P.ui.destroy();
    }
    return '(cart switch, Open click, tps 30, rejected blocks, names, sound note, right click, cursor scroll, undo, glyphs)';
  });

  section('dynamic_transpose_retarget_sections', () => {
    const P = page();
    P.mount().show();
    const k0 = +sel(P, 'Key').value;
    click(P, btn(P, 'Key +1'));
    eq(+sel(P, 'Key').value, (k0 + 1) % 12, 'Key +1 transposes up 1 semitone');
    click(P, btn(P, 'Key -1'));
    eq(+sel(P, 'Key').value, k0, 'Key -1 restores original key');

    // Lock Lead + Retarget with new Mood keeps custom lead melody intact
    const custom4 = ['7...9...a...c...', '5...7...9...a...', '4...5...7...9...', '2...4...5...7...'].join('|');
    const lockLead = P.dom.find(P.root, (e) => e.getAttribute && e.getAttribute('aria-label') === 'Lock Lead');
    assert(lockLead, 'Lock Lead checkbox exists');
    lockLead.checked = true;
    P.dom.fire(lockLead, 'change', {});
    lane(P, 0).value = custom4;
    P.dom.fire(lane(P, 0), 'input', {});
    setSel(P, 'Mood', 'tense');
    eq(lane(P, 0).value, custom4, 'Mood change preserves locked lead melody');
    click(P, btn(P, 'Retarget'));
    eq(lane(P, 0).value, custom4, 'Retarget preserves locked lead melody');
    lockLead.checked = false;
    P.dom.fire(lockLead, 'change', {});
    click(P, btn(P, 'Retarget'));
    eq(lane(P, 0).value, custom4, 'Retarget with no locks checked still defaults to locking lead');

    // Snap scale fits lead degrees into selected mode
    lane(P, 0).value = ['0.1.3.5.7.9.b.d.', '0...............', '0...............', '0...............'].join('|');
    P.dom.fire(lane(P, 0), 'input', {});
    setSel(P, 'Mode', 7);
    click(P, btn(P, 'Snap scale'));
    assert(!/[158c]/.test(lane(P, 0).value), 'Snap scale maps lead onto minor_pentatonic degrees');

    // Multi-section workflow: + Section, switch, Order edit, Insert into code, Del section
    click(P, btn(P, '+ Section'));
    eq(sel(P, 'Section').value, 'storm', '+ Section creates storm and selects it');
    setSel(P, 'Tempo', 6);
    const ordIn = sel(P, 'Order');
    ordIn.value = 'main:2 storm:2';
    P.dom.fire(ordIn, 'change', {});
    click(P, btn(P, 'Insert into code'));
    assert(/section storm /.test(P.ta.value) && /order\s+main:2 storm:2/.test(P.ta.value), 'inserted code carries section and order lines');
    click(P, btn(P, 'Del section'));
    eq(sel(P, 'Section').value, 'main', 'Del section removes alt section and returns to main');
    P.ui.destroy();
    return '(transpose, lock+retarget, snap scale, add/order/insert/del section)';
  });

  section('roll_drag_sustain_and_subrows', () => {
    const P = page(), M = P.M;
    P.mount().show();
    const cv = canvas(P);
    const pt = (step, r, extra) => Object.assign({ clientX: 56 + step * 14 + 3, clientY: 22 + r * 12 + 3, pointerType: 'mouse', button: 0 }, extra || {});
    // Direct 1-click placement on Bass sub-rows: o(15), f(16), t(17), r(18)
    for (const [step, r, ch] of [[1, 15, 'o'], [2, 16, 'f'], [3, 17, 't'], [4, 18, 'r']]) {
      P.dom.fire(cv, 'pointerdown', pt(step, r));
      P.dom.fire(cv, 'pointerup', pt(step, r));
      eq(lane(P, 1).value.charAt(step), ch, 'bass sub-row ' + r + ' places ' + ch);
    }
    // Direct 1-click placement on Arp sub-rows: 2(19), 3(20), 4(21) and click-toggle to '-'
    P.dom.fire(cv, 'pointerdown', pt(2, 19)); P.dom.fire(cv, 'pointerup', pt(2, 19));
    eq(lane(P, 2).value.charAt(2), '2', 'arp sub-row 19 places 2');
    P.dom.fire(cv, 'pointerdown', pt(2, 19)); P.dom.fire(cv, 'pointerup', pt(2, 19));
    eq(lane(P, 2).value.charAt(2), '-', 'clicking active arp onset toggles to -');
    P.dom.fire(cv, 'pointerdown', pt(4, 21)); P.dom.fire(cv, 'pointerup', pt(4, 21));
    eq(lane(P, 2).value.charAt(4), '4', 'arp sub-row 21 places 4');

    // Drag-to-sustain on Lead (row 7 = degree 7, steps 4..7) coalesced into 1 undo step
    const beforeDrag = lane(P, 0).value;
    P.dom.fire(cv, 'pointerdown', pt(4, 7));
    P.dom.fire(cv, 'pointermove', pt(5, 7));
    P.dom.fire(cv, 'pointermove', pt(6, 7));
    P.dom.fire(cv, 'pointermove', pt(7, 7));
    P.dom.fire(cv, 'pointerup', pt(7, 7));
    eq(lane(P, 0).value.slice(4, 8), '7...', 'drag-sustain paints onset plus holds');
    P.dom.fire(cv, 'keydown', { key: 'z', ctrlKey: true });
    eq(lane(P, 0).value, beforeDrag, 'single Ctrl+Z undoes the entire drag gesture');

    // Drum latch-painting on kick row 22 (steps 0..3 ON, then 1..2 OFF)
    const beforeDrum = lane(P, 3).value;
    P.dom.fire(cv, 'pointerdown', pt(0, 22));
    P.dom.fire(cv, 'pointermove', pt(1, 22));
    P.dom.fire(cv, 'pointermove', pt(2, 22));
    P.dom.fire(cv, 'pointermove', pt(3, 22));
    P.dom.fire(cv, 'pointerup', pt(3, 22));
    eq(lane(P, 3).value.slice(0, 4), '1111', 'drum latch-paint turns steps ON');
    P.dom.fire(cv, 'pointerdown', pt(1, 22));
    P.dom.fire(cv, 'pointermove', pt(2, 22));
    P.dom.fire(cv, 'pointerup', pt(2, 22));
    eq(lane(P, 3).value.slice(0, 4), '1..1', 'drum latch-paint over ON cells clears them');
    P.dom.fire(cv, 'keydown', { key: 'z', ctrlKey: true });
    P.dom.fire(cv, 'keydown', { key: 'z', ctrlKey: true });
    eq(lane(P, 3).value, beforeDrum, 'two undos revert both latch gestures');

    // Right-click drag-erase on Lead steps 0..2
    P.dom.fire(cv, 'pointerdown', pt(0, 7, { button: 2 }));
    P.dom.fire(cv, 'pointermove', pt(2, 7, { button: 2 }));
    P.dom.fire(cv, 'pointerup', pt(2, 7, { button: 2 }));
    eq(lane(P, 0).value.slice(0, 3), '---', 'right-click drag erases span');

    // Chord-tone tinting toggle changes canvas background tint fills
    cv._ctx.reset();
    setCheck(P, 'Chord tones', false);
    const offTints = lastDraw(cv._ctx).filter((f) => f.alpha === 0.08).length;
    cv._ctx.reset();
    setCheck(P, 'Chord tones', true);
    const onTints = lastDraw(cv._ctx).filter((f) => f.alpha === 0.08).length;
    assert(offTints === 0 && onTints > 0, 'chord-tone tinting draws per-bar triad rows (' + onTints + ')');

    // Double bars preserves existing notes instead of wiping
    const lead4 = lane(P, 0).value;
    click(P, btn(P, 'Double bars'));
    eq(sel(P, 'Bars').value, '8', 'Double bars grows 4 -> 8');
    eq(lane(P, 0).value, lead4 + '|' + lead4, 'Double bars duplicates notes intact');
    P.ui.destroy();
    eq(P.dom.listenerCount(), 0, 'listenerCount zero after destroy');
    return '(bass o/f/t/r, arp 2/3/4, drag-sustain 1-undo, drum latch, right-erase, chord tint, double bars)';
  });

  section('sections_order_and_inheritance', () => {
    const P = page(), M = P.M;
    P.mount().show();
    click(P, btn(P, '+ Section'));
    eq(sel(P, 'Section').value, 'storm', 'added storm section');
    // Rename storm -> boss via inline Rename UI
    click(P, btn(P, 'Rename'));
    const renIn = P.dom.byClass(P.root, 'mk-ren-in')[0];
    renIn.value = 'boss';
    click(P, btn(P, 'OK'));
    eq(sel(P, 'Section').value, 'boss', 'renamed section to boss');
    assert(/boss:/.test(sel(P, 'Order').value), 'renameSection updated order atomically: ' + sel(P, 'Order').value);

    // Override Tempo on boss -> pill shows * and [= main] reset button reverts it
    const mainTps = 10;
    setSel(P, 'Tempo', 6);
    const pills = P.dom.byClass(P.root, 'mk-sec-pill');
    assert(pills.some((b) => b.textContent === 'boss *'), 'overridden section pill carries *');
    const resetTps = P.dom.find(P.root, (e) => e.tagName === 'BUTTON' && e.textContent === 'Tempo [= main]');
    assert(resetTps, 'Tempo [= main] reset button is shown');
    click(P, resetTps);
    eq(+sel(P, 'Tempo').value, mainTps, 'Tempo [= main] restores main tempo');

    // Interactive order strip: set main:1 boss:1, add step, remove step
    const ordIn = sel(P, 'Order');
    ordIn.value = 'main:1 boss:1';
    P.dom.fire(ordIn, 'change', {});
    eq(P.dom.byClass(P.root, 'mk-ord-pill').length, 2, 'two order pills rendered');
    click(P, btn(P, '+ Step'));
    eq(P.dom.byClass(P.root, 'mk-ord-pill').length, 3, '+ Step adds an arrangement pill');
    const delStep3 = P.dom.find(P.root, (e) => e.tagName === 'BUTTON' && e.getAttribute('aria-label') === 'Remove step 3');
    click(P, delStep3);
    eq(P.dom.byClass(P.root, 'mk-ord-pill').length, 2, 'x removes arrangement pill');

    // Full-song audition playhead advances from main into boss and Follow tracks activeSection
    setSel(P, 'Section', 'main');
    click(P, btn(P, 'Play'));
    let t = 0; P.dom.frame(t);
    for (let f = 0; f < 220; f++) { t += 17; P.dom.frame(t); }
    assert(sel(P, 'Section').value === 'boss', 'Play Song + Follow tracked transition into boss');
    assert(P.dom.byClass(P.root, 'mk-ord-active').length === 1, 'active order pill is highlighted during Play Song');
    P.ui.stop();
    P.ui.destroy();
    eq(P.dom.listenerCount(), 0, 'listenerCount zero after section/order rebuilds and destroy');
    return '(pill tabs, renameSection, sectionDiff reset, order pills, full-song follow)';
  });

  section('vary_cards_and_live_overlay', () => {
    const P = page(), M = P.M;
    P.mount().show();
    // Switch to Vary Rules tab and configure Lead vary every 1 for 1 mode fill
    const varyTab = P.dom.find(P.root, (e) => e.getAttribute && e.getAttribute('role') === 'tab' && /^Vary Rules/.test(e.textContent));
    click(P, varyTab);
    const enLead = P.dom.find(P.root, (e) => e.getAttribute && e.getAttribute('aria-label') === 'Enable vary Lead');
    const evLead = P.dom.find(P.root, (e) => e.getAttribute && e.getAttribute('aria-label') === 'Vary Lead every bars');
    const foLead = P.dom.find(P.root, (e) => e.getAttribute && e.getAttribute('aria-label') === 'Vary Lead for bars');
    const mdLead = P.dom.find(P.root, (e) => e.getAttribute && e.getAttribute('aria-label') === 'Vary Lead mode');
    enLead.checked = true; P.dom.fire(enLead, 'change', {});
    evLead.value = '1'; P.dom.fire(evLead, 'change', {});
    foLead.value = '1'; P.dom.fire(foLead, 'change', {});
    mdLead.value = '3'; P.dom.fire(mdLead, 'change', {});
    eq(varyTab.textContent, 'Vary Rules (1)', 'Vary tab badge shows 1 active rule');
    assert(P.dom.byClass(P.root, 'mk-vbar-mut').length === 4, '8-bar cycle strip marks 4 varied bars for every 1 for 1');
    assert(P.dom.byClass(P.root, 'mk-vary-doc')[0].textContent === M.VARY_DOCS.fill[0], 'VARY_DOCS copy matches Lead + fill');

    // Audition into bar 1 (barCount === 1 -> varyGen === 1 -> live vary active!)
    click(P, btn(P, 'Play'));
    let t = 0; P.dom.frame(t);
    for (let f = 0; f < 170; f++) { t += 17; P.dom.frame(t); }
    const badges = P.dom.byClass(P.root, 'mk-vary-live');
    assert(badges.length > 0, 'mixer VARY * badge lights up during active varied bar');
    // Canvas rendered accent top bars (h === 2, alpha === 1) for varied notes
    const fills = lastDraw(canvas(P)._ctx);
    assert(fills.some((f) => f.h === 2 && f.alpha === 1), 'canvas draws live varied note highlight bars');
    P.ui.stop();
    P.ui.destroy();
    eq(P.dom.listenerCount(), 0, 'listenerCount zero after destroy');
    return '(vary rule card, 8-bar strip, VARY_DOCS, live varyState overlay & badge)';
  });

  section('live_sandbox_and_snippet', () => {
    const M0 = page().M;
    const cueBlk = M0.print(M0.generate({ name: 'fanfare', bars: 1, tps: 6, seed: 3 }));
    const P = page({ src: SRC_PLAIN + '\n' + cueBlk }), M = P.M;
    P.mount().show();
    click(P, btn(P, '+ Section'));
    setSel(P, 'Section', 'main');
    const sbTab = P.dom.find(P.root, (e) => e.getAttribute && e.getAttribute('role') === 'tab' && /^Live Sandbox/.test(e.textContent));
    click(P, sbTab);

    // Live pitch & mode override -> snippet updates without altering written tune
    const k0 = +sel(P, 'Key').value;
    const semiIn = P.dom.find(P.root, (e) => e.getAttribute && e.getAttribute('aria-label') === 'Live transpose semitones');
    semiIn.value = '2'; P.dom.fire(semiIn, 'input', {});
    const sbMode = P.dom.find(P.root, (e) => e.getAttribute && e.getAttribute('aria-label') === 'Live mode override');
    sbMode.value = '5'; P.dom.fire(sbMode, 'change', {});
    eq(+sel(P, 'Key').value, k0, 'live transpose does not mutate written key');
    const snip = P.dom.byClass(P.root, 'mk-snippet')[0];
    assert(/music_transpose\(2, 5\);/.test(snip.textContent), 'snippet shows music_transpose(2, 5): ' + snip.textContent);

    // Bake into Roll writes key + 2 and mode 5, resets live shift
    click(P, btn(P, 'Bake into Roll'));
    eq(+sel(P, 'Key').value, (k0 + 2) % 12, 'Bake into Roll transposes written key');
    eq(+sel(P, 'Mode').value, 5, 'Bake into Roll remaps written mode');
    eq(semiIn.value, '0', 'Bake resets live semitone slider');

    // Live tempo, laneVol, quantized section jump, duck, cue, and Copy Snippet
    const sbTps = P.dom.find(P.root, (e) => e.getAttribute && e.getAttribute('aria-label') === 'Live tempo ticks per step');
    sbTps.value = '6'; P.dom.fire(sbTps, 'input', {});
    const sbVol3 = P.dom.find(P.root, (e) => e.getAttribute && e.getAttribute('aria-label') === 'Sandbox Drums volume');
    sbVol3.value = '0'; P.dom.fire(sbVol3, 'input', {});
    assert(/music_tempo\(6\);/.test(snip.textContent) && /music_lane\(3, 0\);/.test(snip.textContent), 'snippet includes tempo and laneVol: ' + snip.textContent);
    click(P, btn(P, 'Copy Snippet'));
    eq(P.copied[P.copied.length - 1], snip.textContent, 'Copy Snippet copies exact live snippet');

    // Audition + quantized section jump shows QUEUED badge + Duck 400ms + Trigger Cue
    click(P, btn(P, 'Play'));
    P.dom.frame(0); P.dom.frame(17);
    const stormJump = P.dom.find(P.root, (e) => e.tagName === 'BUTTON' && e.textContent === 'storm' && e.parentNode && e.parentNode.className.indexOf('mk-sb-secs') >= 0);
    click(P, stormJump);
    eq(P.dom.byClass(P.root, 'mk-queued')[0].hidden, false, 'QUEUED badge appears on quantized section jump');
    click(P, btn(P, 'Duck 400ms'));
    assert(/Ducked/.test(resultText(P)), 'Duck 400ms confirms ducking');
    click(P, btn(P, 'Trigger Cue'));
    assert(/Triggered cue fanfare/.test(resultText(P)), 'Trigger Cue queues cart stinger');
    click(P, btn(P, 'Reset Live State'));
    assert(/Live state matches written tune/.test(snip.textContent), 'Reset Live State clears snippet');
    P.ui.stop();
    P.ui.destroy();
    eq(P.dom.listenerCount(), 0, 'listenerCount zero after destroy');
    return '(transpose+bake, tempo, laneVol, quantized section, duck, cue, Copy Snippet, reset)';
  });

  // plan_MUSIC_SLIDE 6: the Slide tool (key 4 and the radio), the Glide field, the connector readout, fixSlides after an erase
  section('slide_tool_and_glide', () => {
    const P = page(), M = P.M;
    P.mount().show();
    const cv = canvas(P);
    const pt = (step, r) => ({ clientX: 56 + step * 14 + 3, clientY: 22 + r * 12 + 3, pointerType: 'mouse' });
    const k = (key) => P.dom.fire(cv, 'keydown', { key: key });
    const live = P.dom.byClass(P.root, 'mk-live')[0];
    // a lead of two notes: degree 4 at step 0 held three steps, degree 6 at step 4
    const t0 = M.setRow(HEARTH(M, 3), 0, '4...6...--------|----------------|----------------|----------------');
    const ld = lane(P, 0); ld.value = t0.lead; P.dom.fire(ld, 'input', {});
    eq(lane(P, 0).value, t0.lead, 'the lead row loaded');
    const slideR = P.dom.findAll(P.root, (e) => e.tagName === 'INPUT' && e.type === 'radio' && e.value === 'slide')[0];
    assert(slideR, 'a Slide radio exists');
    k('4'); eq(slideR.checked, true, 'key 4 selects the Slide tool');
    // the Slide tool on the second note (step 4, degree 6 = row 8) turns the step before it into ~
    P.dom.fire(cv, 'pointerdown', pt(4, 8)); P.dom.fire(cv, 'pointerup', pt(4, 8));
    eq(lane(P, 0).value.slice(0, 8), '4..~6...', 'Slide tool sets the ~');
    eq(lane(P, 0).value, M.editCell(t0, { row: 'lead', step: 4, deg: 6 }, 'slide').lead, 'the pure edit gives the same row');
    // clicking again toggles it off
    P.dom.fire(cv, 'pointerdown', pt(4, 8)); P.dom.fire(cv, 'pointerup', pt(4, 8));
    eq(lane(P, 0).value.slice(0, 8), '4...6...', 'a second click removes the ~');
    // a one-step note has nothing to turn: unchanged
    const t1 = M.setRow(t0, 0, '46..' + t0.lead.slice(4));
    eq(M.editCell(t1, { row: 'lead', step: 1, deg: 6 }, 'slide').lead, t1.lead, 'no hold before the note: no-op');
    // erasing the note a ~ points at fixes the ~ to a hold
    const t2 = M.editCell(t0, { row: 'lead', step: 4, deg: 6 }, 'slide');
    eq(t2.lead.slice(0, 8), '4..~6...', 'edit');
    eq(M.editCell(t2, { row: 'lead', step: 4, deg: 6 }, 'erase').lead.slice(0, 8), '4...-...', 'erase fixes the dangling ~ (V2)');
    eq(M.validate(M.editCell(t2, { row: 'lead', step: 4, deg: 6 }, 'erase')).length, 0, 'and it validates');
    // the Glide field
    const g = sel(P, 'Glide ms');
    eq(g.value, '60', 'glide shows the default');
    g.value = '120'; P.dom.fire(g, 'change', {});
    eq(sel(P, 'Glide ms').value, '120', 'the field keeps 120');
    P.dom.fire(cv, 'keydown', { key: 'z', ctrlKey: true });
    eq(sel(P, 'Glide ms').value, '60', 'undo returns the Glide field to 60');
    P.dom.fire(cv, 'keydown', { key: 'z', ctrlKey: true, shiftKey: true });
    eq(sel(P, 'Glide ms').value, '120', 'redo puts it back to 120');
    assert(M.printText(M.revoice(t0, { glide: 120 })).indexOf('glide 120') >= 0, 'printText writes the glide word');
    eq(M.revoice(t0, { glide: 5000 }).glide, 1000, 'glide clamps');
    return '(Slide tool key 4 and click, toggle, no-op, fix after erase, Glide field)';
  });

  // plan_FILTER_LAB 6.1: the bass wave and the filter row of each lane, their presets, undo, sections, and the audition's filter table
  section('filter_rows', () => {
    const P = page(), M = P.M;
    P.mount().show();
    const num = (label) => { const r = P.dom.findAll(P.root, (e) => e.tagName === 'INPUT' && e.getAttribute('aria-label') === label)[0]; if (!r) throw new Error('no input ' + label); return r; };
    const setNum = (label, v) => { const c = num(label); c.value = String(v); P.dom.fire(c, 'change', {}); };
    const t0 = HEARTH(M, 3);
    eq(sel(P, 'Bass wave').value, '2', 'the bass is a triangle by default');
    eq(sel(P, 'Bass filter type').value, '0', 'no bass filter by default');
    const before = M.printText(t0);
    assert(before.indexOf('filter') < 0 && before.indexOf(' bass ') < 0, 'a tune with no filters prints no filter or bass word');
    // pick a bass preset: it sets the filter and moves the bass off the triangle
    setSel(P, 'Bass filter preset', M.FILTER_PRESETS.findIndex((x) => x.label === 'Bass pluck'));
    eq(sel(P, 'Bass filter type').value, '1', 'the preset sets the type (howl)');
    eq(num('Bass filter Cut Hz').value, '250', 'and the cutoff');
    eq(sel(P, 'Bass wave').value, '3', 'and gives a triangle bass a saw, which a low-pass has something to remove from');
    setNum('Bass filter Cut Hz', 99999);
    eq(num('Bass filter Cut Hz').value, '20000', 'a cutoff clamps to 20000');
    setNum('Lead filter Res', 7);
    eq(sel(P, 'Lead filter type').value, '0', 'a number alone does not turn a lane on');
    setSel(P, 'Lead filter type', 6);
    eq(num('Lead filter Res').value, '7', 'a lane keeps its numbers while off');
    eq(sel(P, 'Lead filter type').value, '6', 'prism on the lead');
    P.dom.fire(canvas(P), 'keydown', { key: 'z', ctrlKey: true });
    eq(sel(P, 'Lead filter type').value, '0', 'undo turns the lead filter off again');
    P.dom.fire(canvas(P), 'keydown', { key: 'z', ctrlKey: true });
    eq(num('Bass filter Cut Hz').value, '250', 'undo again restores the preset cutoff');
    // the pure side: the text parses to the same tune and the core's lane bits show up on the bass only
    const t1 = M.setFilter(M.revoice(t0, { bw: 3, bv: 10 }), 1, { type: 1, cut: 250, res: 6, env: 7, dec: 170, drive: 5, key: 3 });
    const txt = M.printText(t1), back = M.parseText(txt);
    assert(back.error === null && JSON.stringify(back.tune.flt) === JSON.stringify(t1.flt) && back.tune.bw === 3, 'print then parse keeps the filter and the bass wave');
    assert(txt.indexOf('filter bass howl cut 250 res 6 env 7 dec 170 drive 5 key 3') >= 0 && txt.indexOf('bass saw 10') >= 0, 'the text carries both');
    const ev = M.simulate(t1, 200), lanes = {};
    let dry = 0;
    ev.forEach((x) => x.ev.forEach((e) => { lanes[e[5]] = (lanes[e[5]] || 0) | ((e[0] >> 22) & 3); if (e[5] === 1) dry |= (e[0] >> 24) & 7; }));
    eq(lanes[1], 2, 'bass records carry lane 2');
    eq(dry, 3, 'and the fallback bits: the old triangle bass (wave + 1 = 3)');
    eq(lanes[0] || 0, 0, 'lead records carry no lane bits');
    eq(M.simulate(t0, 200).map((x) => x.ev.join(';')).join('|'), M.simulate(M.revoice(t0, {}), 200).map((x) => x.ev.join(';')).join('|'), 'a tune without filters plays as before');
    // a section that turns every filter off must not inherit the tune's
    let t2 = M.addSection(t1, 'b', {});
    const bv = M.setFilter(M.getSectionTune(t2, 'b'), 1, null);
    t2 = M.setSectionTune(t2, 'b', bv);
    const p2 = M.parseText(M.printText(t2));
    assert(p2.error === null && M.getSectionTune(p2.tune, 'b').flt.every((f) => !f), 'a section can turn the tune\'s filter off and it survives print and parse');
    return '(bass wave, filter rows, presets, clamps, undo, print/parse, lane bits, section off)';
  });

  // the hook block of app.js, the fenced Music panel rules of console.css, the panel file, the fake DOM and this file: ASCII, no forbidden API
  section('source_hygiene', () => {
    const js = path.join(WEB, 'ide_music.js');
    const RE = /innerHTML|insertAdjacentHTML|outerHTML *=|document\.write|eval\(|new Function|alert\(|confirm\(|prompt\(|window\.open\(/;
    const css = fs.readFileSync(path.join(WEB, 'console.css'), 'utf8');
    const CB = '/* ---- Music panel (plan_MUSIC_KIT 2.11): begin ---- */', CE = '/* ---- Music panel: end ---- */';
    const ca = css.indexOf(CB), cb = css.indexOf(CE);
    if (ca < 0 || cb < ca || css.indexOf(CB, ca + 1) >= 0 || css.indexOf(CE, cb + 1) >= 0) throw new Error('console.css lacks exactly one pair of Music panel fence comments');
    const pieces = [['ide_music.js', fs.readFileSync(js)], ['the app.js hook block', Buffer.from(hookText(), 'latin1')], ['the Music panel rules of console.css', Buffer.from(css.slice(ca, cb + CE.length), 'latin1')],
      ['music_fake_dom.cjs', fs.readFileSync(path.join(__dirname, 'music_fake_dom.cjs'))], ['music_ui_test.cjs', fs.readFileSync(__filename)]];
    for (const [label, b] of pieces) {
      for (let i = 0; i < b.length; i++) if (b[i] > 126 || b[i] === 13 || (b[i] < 32 && b[i] !== 10 && b[i] !== 9)) throw new Error(label + ': bad byte at ' + i);
      if (label !== 'music_ui_test.cjs' && label !== 'music_fake_dom.cjs') { const m = RE.exec(b.toString('latin1')); if (m) throw new Error(label + ': forbidden API ' + m[0]); }
    }
    const src = fs.readFileSync(js, 'latin1');
    assert(/^\/\*[\s\S]*?\*\/\s*\(function \(\) \{\s*'use strict';/.test(src), 'classic IIFE with use strict');
    assert(!/\bdocument\b/.test(src.replace(/ownerDocument/g, '')), 'no global document use');
    assert(!/\bnavigator\b/.test(src.replace(/win\.navigator/g, '')), 'navigator only through win');
    assert(!/#[0-9a-fA-F]{6}\b/.test(src), 'no hex colour table in ide_music.js');
    assert(!/PLAYER|mu_wait|Upgrade/.test(src), 'no trace of the v1 player');
    // the hook block reaches nothing of app.js: loadHook() compiles it in a context with no app.js variable (a stray one throws on use)
    for (const g of ['// ---- Music panel hook (plan_MUSIC_KIT 2.7): begin ----', '// ---- Music panel hook: end ----']) assert(APP.split('\n').includes('  ' + g), 'marker line present: ' + g);
  });
  console.log(failures ? 'music_ui_test: FAIL' : 'music_ui_test: PASS');
  process.exit(failures ? 1 : 0);
})();
