#!/usr/bin/env node
// romis_castle_music_test.cjs <REPO> [module.js]   (the music pass)
//   rooms    every room asks for its zone's tune and has it within one bar; every change of tune falls on a bar line of the sequencer (music_pos, read by the harness only),
//            with a control: one tick of drift in the cart's own count must be seen
//   bosses   the Cobwarden, Bellmaw and the Gloam wake the boss tune, the first wound turns it to its fury, their fall gives the room's tune back; the Gloam's last breath hushes it
//   stay     a fall and the walk home do not start the castle's tune again
//   stings   a wing gift sounds at once (the scroll is open), in the key of the tune that plays; so does a lantern in each of the five lantern rooms
//   modes    the title, the hub and the ending have their own tunes; the title's goes on into the opening pages
//   text     every tune is a block of the Music tool, holds the theme where it should, and its bar length is the one the cart counts with
// ASCII only. Prints "romis_castle_music_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const lib = require(path.join(REPO, 'console', 'tests', 'romis_castle_bots', 'lib.cjs'));
const { U, A } = lib;
const bundle = fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle.ember'), 'utf8');
let fails = 0;
const check = (ok, msg) => { if (!ok) fails++; console.log((ok ? 'ok   ' : 'FAIL ') + msg); };
const once = (s, a, b) => { if (s.split(a).length !== 2) throw new Error('anchor not found once: ' + a); return s.replace(a, () => b); };

// the harness: op 45 reads the music state and op 46 sets a boss; the bar line check sits where the cart believes a bar line is (the sequencer then stands on step 15)
let INSTR = lib.instrument(bundle);
INSTR = once(INSTR, '    } else {\n        rc_inner();', `    } else if (op == 45) {
        tracen(g_mus); tracen(g_mus_k); tracen(g_tst_starts); tracen(g_tst_bars); tracen(g_tst_bad); tracen(g_seq_i);
    } else if (op == 46) {
        let b: i64 = load(55); let v: i64 = load(56);
        if (b == 0) { g_cw_hp = v; if (v == 0) { g_cw_st = 5; g_cw_t = 0; } }
        else if (b == 1) { g_hd_st = v; g_hd_cracks = load(57); }
        else { g_gl_st = v; g_gl_t = 0; g_gl_lamps = load(57); }
    } else {
        rc_inner();`) + 'global g_tst_starts: i64 = 0;\nglobal g_tst_bars: i64 = 0;\nglobal g_tst_bad: i64 = 0;\n';
INSTR = once(INSTR, '    g_mus_k = 0;\n    let w: i64 = audio_want();', '    g_mus_k = 0;\n    g_tst_bars += 1;\n    if ((music_pos() & 15) != 15) { g_tst_bad += 1; }\n    let w: i64 = audio_want();');
INSTR = once(INSTR, '    let from: i64 = g_mus;\n', '    let from: i64 = g_mus;\n    g_tst_starts += 1;\n');
const DRIFT = once(INSTR, '    if (g_mus_k < MUS_BAR[g_mus]) { return; }', '    if (g_mus_k < MUS_BAR[g_mus] - (g_mus == 2 ? 1 : 0)) { return; }');

const TUNES = ['romi_title', 'castle', 'library', 'cellar', 'heights', 'crown', 'boss', 'boss (fury)', 'romi_dawn'];
const ROOM_TUNE = [1, 1, 1, 1, 1, 1, 1, 4, 2, 2, 2, 3, 3, 3, 3, 3, 4, 4, 4, 1, 5, 5];     // by room: the Garden and the Halls, Bell Crown, the Library, the Undercroft, the Roof, the Broken Bridge, the Crown
const ROOMX = [40, 40, 40, 40, 40, 40, 40, 133, 40, 40, 85, 40, 90, 140, 40, 77, 40, 100, 21, 8, 104, 20];
const FEET = [120, 120, 120, 120, 120, 120, 120, 72, 120, 120, 40, 120, 120, 120, 120, 120, 120, 120, 48, 48, 120, 120];
const SAVE = (extra) => lib.validBlock(Object.assign({ 1: 15 | (1 << 10) | (1 << 15) | (1 << 17) | (1 << 18) | (1 << 21) | (1 << 4), 2: 3 | (3 << 3), 3: 0x3FFFFF, 25: 3 }, extra || {}));

(async () => {
  const M = await require(MODULE)();
  const S = new lib.Sess(M);
  const mus = () => { S.setSlot(54, 45); S.rawOp = true; const n = S.tick(0); S.rawOp = false; S.setSlot(54, 0); return { tune: n[0], k: n[1], starts: n[2], bars: n[3], bad: n[4], seq: n[5] }; };
  const boss = (b, v, w) => { S.setSlot(54, 46); S.setSlot(55, b); S.setSlot(56, v); S.setSlot(57, w || 0); S.rawOp = true; S.tick(0); S.rawOp = false; [54, 55, 56, 57].forEach((i) => S.setSlot(i, 0)); };
  const boot = (src, saves) => { S.start(src, { seed: 1, saves }); S.idle(4); S.st(A); S.idle(70); };
  const recs = () => { const p = M._ec_audio_ptr() >> 2, n = M._ec_audio_count(), m = M._ec_audio_music(), out = []; for (let i = 0; i < n; i++) out.push({ w: M.HEAP32[p + i * 5] & 7, f: M.HEAP32[p + i * 5 + 1], ms: M.HEAP32[p + i * 5 + 3], v: M.HEAP32[p + i * 5 + 4], music: i >= m }); return out; };

  // ---- text ----
  const win = {}; const vm = require('vm'); const ctx = vm.createContext({ window: win, console }); win.window = win;
  for (const f of ['ide_lex.js', 'ide_sym.js', 'music_kit.js']) vm.runInContext(fs.readFileSync(path.join(REPO, 'web', 'console', f), 'utf8'), ctx, { filename: f });
  const blocks = win.EP.Music.findBlocks(bundle);
  const names = blocks.map((b) => b.name);
  check(blocks.length === 8 && blocks.every((b) => b.ok) && JSON.stringify(names) === JSON.stringify(TUNES.filter((n) => n !== 'boss (fury)')), 'text: eight tunes, each a clean block of the Music tool: ' + names.join(' '));
  const bar = bundle.match(/const MUS_BAR: i64\[9\] = \[([^\]]*)\]/)[1].split(',').map(Number);
  const textOf = (n) => { const b = blocks.find((x) => x.name === n); return bundle.slice(b.start, b.end); };
  for (let t = 1; t <= 7; t++) {
    const txt = textOf(t === 7 ? 'boss' : TUNES[t]), tps = [...txt.matchAll(/\btps (\d+)/g)].map((m) => +m[1]);
    check(bar[t] === 16 * (t === 7 ? tps[1] : tps[0]) && (t >= 6 || tps.length === 1), 'text: ' + TUNES[t] + ': a bar is ' + bar[t] + ' ticks, as its tps says');
  }
  const THEME = '0...2.4.....6..~|7.......6.4.----';
  check(['romi_title', 'crown', 'romi_dawn'].every((n) => textOf(n).indexOf('lead   ' + THEME) >= 0), 'text: the title, the Crown and the ending open with the theme');
  check(textOf('cellar').indexOf('0...2.4.....6..~|5') > 0 && textOf('heights').indexOf('7...9.b.....d..~|e') > 0, 'text: the Undercroft lets it sink, the Roof takes it an octave up');

  // ---- rooms and bar lines ----
  const walk = (src) => {
    boot(src, SAVE());
    let ok = true, slow = 0, bad = '';
    for (let r = 0; r < 22; r++) {
      const s = S.tpClear(r, ROOMX[r], FEET[r]);
      if (s.room !== r) { ok = false; bad += ' room ' + r + ' is ' + s.room; continue; }
      let n = 1, m = null;
      const wait = Math.max(...bar) + 2;
      for (; n < wait; n++) S.st(0);
      m = mus();
      if (m.tune !== ROOM_TUNE[r]) { ok = false; bad += ' room ' + r + ' has ' + TUNES[m.tune]; }
      slow = Math.max(slow, n);
    }
    return { ok, bad, m: mus() };
  };
  const w = walk(INSTR);
  check(w.ok, 'rooms: all 22 rooms have the tune of their zone a bar after Romi comes in' + w.bad);
  // no harness op runs inside a stretch (the cart does not count an op tick, the sequencer does); the misses are read at the end
  const pure = (src, ticks) => { boot(src, SAVE({ 2: 1 | (3 << 3) })); const s0 = S.st(0); for (let i = 0; i < ticks; i++) S.st(0); const m = mus(); return Object.assign(m, { room: s0.room }); };
  const p1 = pure(INSTR, 3300), p2 = pure(DRIFT, 3300);
  check(p1.tune === 2 && p1.bars >= 19 && p1.bad === 0, 'bars: ' + p1.bars + ' bars of the Library, every one ends where the cart says (' + p1.bad + ' misses)');
  check(p2.bad > 5, 'bars: control: a count one tick short is seen (' + p2.bad + ' misses in ' + p2.bars + ' bars)');

  // ---- crossings: the zone is changed under the running clock, every third bar ----
  {
    const X = once(INSTR, '    let w: i64 = audio_want();', '    if (g_tst_bars % 3 == 0) { g_hub_zone = (g_hub_zone + 1) % 8; }\n    let w: i64 = audio_want();');
    const m = pure(X, 9000);
    check(m.starts >= 12 && m.bad === 0, 'bars: ' + m.starts + ' changes of tune in ' + m.bars + ' bars over all eight zones, all of them on a bar line (' + m.bad + ' misses)');
  }

  // ---- bosses ----
  const until = (tune) => { for (let i = 0; i < 200; i++) { S.st(0); if (i % 10 === 9 && mus().tune === tune) return i + 1; } return -1; };
  {
    boot(INSTR, SAVE({ 1: 7 | (1 << 10) | (1 << 15) | (1 << 21), 25: 0 }));
    S.tp(15, 8, 120);
    let a = until(6); check(a > 0, 'bosses: the Cobwarden wakes the boss tune (' + a + ' ticks)');
    boss(0, 2); a = until(7); check(a > 0 && a <= 110, 'bosses: its first wound turns it to fury (' + a + ' ticks)');
    boss(0, 0); a = until(3); check(a > 0 && a <= 110, 'bosses: its fall gives the Undercroft its own tune back (' + a + ' ticks)');
    boot(INSTR, SAVE({ 1: 15 | (1 << 10) | (1 << 15) | (1 << 17) | (1 << 21), 25: 0 }));
    S.tp(16, 40, 120); a = until(4); check(a > 0, 'bosses: the Belfry is quiet (the Roof tune) while the bell sleeps');
    boss(1, 1, 0); a = until(6); check(a > 0, 'bosses: Bellmaw wakes the boss tune (' + a + ' ticks)');
    boss(1, 2, 1); a = until(7); check(a > 0, 'bosses: a crack turns it to fury (' + a + ' ticks)');
    boss(1, 3, 3); a = until(4); check(a > 0, 'bosses: Bellmaw\'s fall gives the Roof tune back (' + a + ' ticks)');
    boot(INSTR, SAVE());
    S.tp(21, 20, 120); a = until(5); check(a > 0, 'bosses: the Throne has the Crown\'s tune while the Gloam sleeps');
    boss(2, 2, 0); a = until(6); check(a > 0, 'bosses: the Gloam wakes the boss tune (' + a + ' ticks)');
    boss(2, 2, 1); a = until(7); check(a > 0, 'bosses: the first lamp turns it to fury (' + a + ' ticks)');
    boss(2, 12, 7); S.idle(20); check(mus().tune === 7, 'bosses: the Gloam\'s last breath keeps the tune (the cart hushes its lead and drums)');
  }

  {
    boot(INSTR, SAVE({ 1: 15 | (1 << 4) | (1 << 9) | (1 << 10) | (1 << 15) | (1 << 17) | (1 << 18) | (1 << 21), 2: 4 | (3 << 3) }));
    const s = S.idle(200), m = mus();
    check(s.room === 20 && m.tune === 1, 'bosses: once the castle is lit its own tune plays in the Crown too (room ' + s.room + ', ' + TUNES[m.tune] + ')');
  }

  // ---- a fall and the walk home ----
  {
    const HB = once(INSTR, 'fn hub_play_tick() {', 'fn hub_play_tick() {\n    if (load(58) == 77) { save(58, 0); g_hub_dead = true; }');
    boot(HB, SAVE({ 2: 0 | (3 << 3) })); S.idle(300); S.setSlot(58, 77); let f = 0, s = null; for (let i = 0; i < 400; i++) { s = S.st(0); if (s.fade > 0) f++; }
    const b = mus();     // read once, at the end (an op tick is one the cart does not count)
    check(f >= 20 && s.room === 3 && b.tune === 1 && b.starts === 2 && b.bad === 0, 'stay: after a fall in the Halls the castle tune is still the one that began with the game: ' + b.starts + ' tunes started (the title\'s and the castle\'s), ' + b.bad + ' of ' + b.bars + ' bars off');
  }

  // ---- stings ----
  {
    // the pitch classes of a key: the tonic triad with its seventh
    const KEY = { 1: [2, 3], 2: [9, 3], 3: [4, 3], 4: [7, 4], 5: [5, 3] };
    const pc = (f) => ((Math.round(69 + 12 * Math.log2(f / 440)) % 12) + 12) % 12;
    const inKey = (fs_, t) => fs_.every((f) => { const [k, th] = KEY[t], d = (pc(f) - k + 12) % 12; return d === 0 || d === th || d === 7 || d === (th === 3 ? 10 : 11); });
    const listen = (n, mask) => { const out = []; for (let i = 0; i < n; i++) { S.st(typeof mask === 'function' ? mask(i) : mask); for (const r of recs()) if (!r.music && r.w === 2 && r.v === 7) out.push([i, r.f]); } return out; };
    boot(INSTR, SAVE({ 1: (1 << 10) | (1 << 15) | (1 << 21) }));
    S.tp(7, 133, 72); S.idle(125);
    const g = listen(140, (i) => (i < 60 ? U : 0)), st = S.st(0);
    check(st.hstate === 3 && g.length === 5 && g[4][0] - g[0][0] < 45, 'stings: the Flutter gift sounds at once, with its scroll open: ' + g.map((x) => x[1]).join(' ') + ' Hz');
    check(g.length === 5 && inKey(g.map((x) => x[1]), 4) && g.every((x, i) => i === 0 || x[1] > g[i - 1][1]), 'stings: and it is the head of the theme in the tune\'s key');
    const LR = [3, 9, 12, 17, 20], LX = [5, 14, 14, 15, 13];
    for (let l = 0; l < 5; l++) {
      const t = ROOM_TUNE[LR[l]];
      boot(INSTR, SAVE({ 2: (l === 0 ? 1 : 0) | (3 << 3) }));
      S.tpClear(LR[l], LX[l] * 8, 120); boss(9, 0, 0);
      S.tp(LR[l], LX[l] * 8, 120); S.idle(200);
      const x = listen(60, (i) => (i === 1 ? U : 0));
      check(x.length === 3 && inKey(x.map((q) => q[1]), t), 'stings: the lantern of room ' + LR[l] + ' in the key of ' + TUNES[t] + ': ' + x.map((q) => q[1]).join(' ') + ' Hz');
    }
  }

  // ---- modes ----
  {
    S.start(INSTR, { seed: 1, saves: [] }); S.idle(40); let m = mus(); check(m.tune === 0 && m.starts === 1, 'modes: the title has the title tune');
    S.st(A); let s = S.idle(60); m = mus(); check(s.mode === 6 && m.tune === 0 && m.starts === 1, 'modes: it goes on into the opening pages (mode ' + s.mode + ', ' + m.starts + ' start)');
    const E = once(INSTR, 'fn hub_play_tick() {', 'fn hub_play_tick() {\n    if (load(58) == 78) { save(58, 0); hub_ending(); }');
    boot(E, SAVE()); S.idle(60); S.setSlot(58, 78); s = S.idle(60); m = mus();
    check(s.mode === 6 && s.scene === 2 && m.tune === 8, 'modes: the ending has its own tune (tune ' + TUNES[m.tune] + ')');
    for (let p = 0; p < 4; p++) { S.idle(170); S.st(A); } s = S.idle(60); m = mus();
    check(s.mode === 0 && m.tune === 0, 'modes: and the title has its own again (mode ' + s.mode + ')');
  }
  console.log(fails ? 'romis_castle_music_test: FAIL (' + fails + ')' : 'romis_castle_music_test: PASS');
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.error(e.stack || e); process.exit(1); });
