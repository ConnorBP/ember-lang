#!/usr/bin/env node
// romis_castle_keys_test.cjs <REPO> [module.js]
// ROMI'S CASTLE draft 3 (playtest-3 fixes): the Banner Hall key and door, the Rattlepot, the Glasskey teaser, the end of this build and the pause goal.
//   - static checks of the tables, sprites and strings;
//   - reach: the key and the new Gallery mote by the JS model and by the cart, with a control with no ability;
//   - the key: picked up with Flutter and with Flutter + Glide, the note panel (held for 30 ticks), the save, a re-continue;
//   - the door: UP opens it only with the key; the reward heart waits for the UNLOCKED toast; the save across a reboot;
//   - the Glasskey door and the H0 chalk arch: a teaser toast, nothing saved;
//   - the end of the build: the gifts notice and the end card each show once, also for a continued save (the user's old slots); each has a control;
//   - the goal line (the dump's goal and key state, and the pause panel's pixels) and the play time.
// Every positive check has a control that fails when the feature is removed. ASCII only. Prints "romis_castle_keys_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');

const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const BOTS = path.join(REPO, 'console', 'tests', 'romis_castle_bots');
const lib = require(path.join(BOTS, 'lib.cjs'));
const HM = require(path.join(BOTS, 'hub_model.cjs'));
const { L, R, U, D, A, B, ST } = lib;

let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const t0 = Date.now();
const section = (name) => console.log('-- ' + name + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');

const CART_DIR = path.join(REPO, 'console', 'carts', 'romis_castle');
const read = (n) => fs.readFileSync(path.join(CART_DIR, n), 'utf8');
const bundle = fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle.ember'), 'utf8');
const INSTR = lib.instrument(bundle);
const cart = HM.loadCart(REPO);
const rooms_src = read('hub_rooms.ember');
const keys_src = read('hub_keys.ember');
const art_src = read('hub_art_foes.ember') + read('hub_tiles.ember');
const table = (name) => {
  const m = rooms_src.match(new RegExp('const ' + name + ': i64\\[\\d+\\] = \\[([\\s\\S]*?)\\];'));
  if (!m) throw new Error('no table ' + name);
  return m[1].replace(/\/\/.*$/gm, '').split(',').map((x) => x.trim()).filter((x) => x).map((x) => (isNaN(+x) ? cart.C[x] : +x));
};
const ENTS = table('HUB_ENTS');
const entRows = () => { const o = []; for (let i = 0; i < ENTS.length / 5; i++) o.push({ room: ENTS[i * 5], kind: ENTS[i * 5 + 1], tx: ENTS[i * 5 + 2], ty: ENTS[i * 5 + 3], par: ENTS[i * 5 + 4] }); return o; };
const keyConst = (n) => +keys_src.match(new RegExp('const ' + n + ': i64 = (\\d+);'))[1];
const SCR_KEY = keyConst('SCR_KEY'), SCR_GIFTS = keyConst('SCR_GIFTS'), SCR_DONE = keyConst('SCR_DONE'), NOTE_HOLD = keyConst('NOTE_HOLD');
const spriteOf = (id) => { const m = art_src.match(new RegExp('sprite\\(r"""((?:(?!""")[\\s\\S])*)""", ' + id + '\\);')); return m ? m[1].replace(/\s+/g, '') : null; };

// the user's device save (shots/now.epsav, decoded): the old round-4 slots
const USER = [1380795137, 34051, 593, 2047, 459747, 0, 0, 0, 0, 0, 0, 49152, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 12, 0, 0, 0, 0, 0, 0, 0, 2117716026];

const KEY_TX = 18, KEY_TY = 2;      // H1, the key's cell
const BIT = (v, n) => (v >> n) & 1;

async function main() {
  const factory = require(MODULE);
  const S = new lib.Sess(await factory());
  // a fresh boot: the intro is marked seen (bit 10), the notices are not marked shown (they are under test) unless asked
  const startRaw = (slots) => S.start(INSTR, { saves: slots.map((v, i) => [i, v]) });
  const start = (prog, extra) => S.start(INSTR, { saves: lib.validBlock(Object.assign({ 1: (1 << 10) | (prog || 0), notices: false }, extra || {})) });
  const toHub = () => { S.idle(4); S.st(A); S.idle(70); return S.st(0); };
  const stored = () => { const o = []; for (let i = 0; i < 32; i++) o.push(S.slot(i)); return o; };
  const reboot = () => { startRaw(stored()); return toHub(); };      // a power cycle: boot from the stored slots, CONTINUE
  const ents = (s) => { const o = []; for (let i = 0; i < 6; i++) o.push({ k: s['e' + i + 'k'], p: s['e' + i + 'p'], x: s['e' + i + 'x'], y: s['e' + i + 'y'] }); return o; };
  const has = (s, k) => ents(s).some((e) => e.k === k);
  // press A until the state is play again (a note is held 30 ticks first)
  const closeNotes = (s) => { for (let i = 0; i < 400 && s.hstate !== 0; i++) s = S.st(i % 3 === 0 ? A : 0); return s; };
  const EK = (n) => cart.C['EK_' + n];

  // =================================================================================================================================
  section('1. static: tables, sprites, strings');
  {
    const rows = entRows();
    const dk = rows.filter((r) => r.kind === EK('DOORKEY'));
    check(dk.length === 1 && dk[0].room === 4 && dk[0].tx === KEY_TX && dk[0].ty === KEY_TY, 'exactly one EK_DOORKEY, in H1 at (18,2)');
    const arch = rows.filter((r) => r.kind === EK('ARCH')).map((r) => r.room + ':' + r.par).sort().join(' ');
    check(arch === '5:2 6:1', 'the arches are the Glasskey door (H2, param 2) and the Banner Hall door (H3, param 1): ' + arch);
    check(rows.filter((r) => r.kind === EK('HIDE')).every((r) => r.par >= 100), 'every hidden arch has a parameter of 100 or more');
    const h2 = rows.filter((r) => r.kind === EK('HEART') && r.par === 2), a3 = rows.find((r) => r.kind === EK('ARCH') && r.room === 6);
    check(h2.length === 1 && h2[0].room === 6 && h2[0].tx >= a3.tx && h2[0].tx < a3.tx + 2, 'dew heart 2 is in H3 inside the arch columns');
    check(rows.some((r) => r.kind === EK('MOTE') && r.par === 6 && r.room === 5), 'starmote 6 is in H2');
    check(!('EK_KEY' in cart.C) && !/EK_KEY\b/.test(read('constants.ember')), 'EK_KEY is gone from constants.ember (a missed rename fails to compile)');
    check(cart.C.EK_POT === 8, 'the Rattlepot keeps kind 8');
    const bad = /[a-z]/;
    for (const id of [48, 49]) { const sp = spriteOf(id); check(sp && !/[cde]/.test(sp), 'sprite ' + id + ' (the Rattlepot) has no amber, glow or spark pixel'); }
    check(spriteOf(55) && !/[cd]/.test(spriteOf(55)), 'sprite 55 (the arch) carries no lock colour');
    check(spriteOf(62) && /c/.test(spriteOf(62)), 'sprite 62 (the key) is amber');
    check(spriteOf(63) && spriteOf(63).length === 64, 'sprite 63 (the padlock) exists');
    check(spriteOf(29) && spriteOf(29).length === 64, 'sprite 29 (the Glasskey note) exists');
    // the HUD band holds 13 characters; the panels are 4 px a character minus 1
    const ui = read('ui.ember');
    const bandStrings = [...ui.matchAll(/ui_text_band\("([^"]*)"/g)].map((m) => m[1]);
    check(bandStrings.length >= 12 && bandStrings.every((s) => s.length <= 13), 'every band toast is 13 characters or fewer (' + bandStrings.filter((s) => s.length > 13).join(', ') + ')');
    const within = (fn, width, from) => {
      const m = keys_src.match(new RegExp('fn ' + fn + '\\(\\) \\{[\\s\\S]*?\\n\\}'));
      const strs = [...m[0].matchAll(/(?:ui_text_c|ui_text_shadow_c|hub_text_at)\("([^"]*)"/g)].map((x) => x[1]);
      const bad = strs.filter((s) => 4 * s.length - 1 > width);
      check(strs.length > 0 && bad.length === 0, fn + ': every line fits ' + width + ' px' + (bad.length ? ' (too wide: ' + bad.join(' | ') + ')' : ''));
    };
    within('hub_draw_note_key', 116); within('hub_draw_note_gifts', 144); within('hub_draw_note_done', 148); within('hub_draw_goal', 145);
  }

  // =================================================================================================================================
  section('2. reach: the key and the Gallery mote, by the model and by the cart');
  const KX = KEY_TX * 8, KY = KEY_TY * 8 + 16 - 16;      // the key's 8x8 box in room pixels: (144, 16)
  const cartReach = (ab, hold, cells) => {
    start(ab); toHub();
    let hits = 0, tries = 0, best = 99, ex = null;
    for (const x0 of cells) for (let jt = 1; jt <= 40; jt++) for (const f of [0, 20, 22, 24, 26]) {
      tries++;
      S.tpClear(4, x0, 32); S.st(0);
      let got = false, air = false;
      for (let t = 0; t < 160; t++) {
        let m = R; const s = t - jt;
        if (t === jt) m |= A; else if (t > jt && s <= hold) { if (!(f > 0 && s === f - 1)) m |= A; }
        const st = S.st(m);
        const px = st.x >> 8, py = st.y >> 8;
        const sep = Math.max(Math.max(KX - (px + 6), px - (KX + 8)), Math.max(KY - (py + 10), py - (KY + 8))) + 1;
        if (sep < best) best = sep;
        if (sep <= 0) got = true;
        if (!st.ground) air = true; if (air && st.ground) break;
        if (st.room !== 4) break;
      }
      if (got) { hits++; if (!ex) ex = { x0, jt, f, hold }; }
    }
    return { hits, tries, best, ex };
  };
  const cells = [51, 60, 70, 80, 87];
  const r1 = cartReach(1, 999, cells), r3 = cartReach(3, 999, [51, 70, 87]), r0 = cartReach(0, 999, cells);
  console.log('   key reach on the cart: Flutter ' + r1.hits + ' of ' + r1.tries + ', Flutter + Glide ' + r3.hits + ' of ' + r3.tries + ', none ' + r0.hits + ' of ' + r0.tries + ' (closest ' + r0.best + ' px)');
  check(r1.hits >= 50, 'Flutter: at least 50 of ' + r1.tries + ' inputs from the row-4 plank touch the key (' + r1.hits + ')');
  check(r3.hits >= 50, 'Flutter + Glide: at least 50 of ' + r3.tries + ' inputs touch the key (' + r3.hits + ')');
  check(r0.hits === 0 && r0.best >= 8, 'control: with no ability no input touches the key (' + r0.hits + ', closest ' + r0.best + ' px)');
  // the model agrees (cand.cjs): the same inputs on the JS physics
  {
    const tiles = cart.rooms.H1.kinds;
    const model = (ab) => {
      let hits = 0, best = 99;
      for (const x0 of cells) for (let jt = 1; jt <= 40; jt++) for (const f of [0, 20, 22, 24, 26]) {
        const M = new HM.Model(cart, tiles, ab); M.place(x0, 32); M.step(0);
        let air = false, got = false;
        for (let t = 0; t < 160; t++) {
          let m = R; const s = t - jt;
          if (t === jt) m |= A; else if (t > jt) { if (!(f > 0 && s === f - 1)) m |= A; }
          M.step(m);
          const sep = Math.max(Math.max(KX - (M.px + 6), M.px - (KX + 8)), Math.max(KY - (M.py + 10), M.py - (KY + 8))) + 1;
          best = Math.min(best, sep); if (sep <= 0) got = true;
          if (!M.ground) air = true; if (air && M.ground) break;
          if (M.px < 0 || M.px > 150) break;
        }
        if (got) hits++;
      }
      return { hits, best };
    };
    const m1 = model(1), m0 = model(0);
    console.log('   key reach in the model: Flutter ' + m1.hits + ', none ' + m0.hits + ' (closest ' + m0.best + ' px)');
    check(m1.hits >= 50, 'the model: Flutter touches the key (' + m1.hits + ' inputs)');
    check(m0.hits === 0 && m0.best >= 8, 'the model control: no ability never touches the key (closest ' + m0.best + ' px)');
  }
  // the Gallery mote (18,9), box (144,72): jumps up the shaft west of the balcony (x 88-96 on the floor), with and without Flutter
  {
    const reachMote = (ab) => {
      start(ab); toHub(); let hits = 0, tries = 0;
      for (const [x0, feet] of [[88, 120], [92, 120], [96, 120]]) for (let jt = 1; jt <= 20; jt += 2) for (const f of [10, 14, 18, 22, 26, 30, 36]) {
        tries++; S.tpClear(5, x0, feet); S.st(0); let got = false;
        for (let t = 0; t < 200; t++) {
          let m = R; const sx = t - jt; if (t === jt) m |= A; else if (t > jt && sx !== f) m |= A;
          const st = S.st(m); const px = st.x >> 8, py = st.y >> 8;
          if (px + 6 > 144 && px < 152 && py + 10 > 72 && py < 80) got = true;
          if (st.room !== 5) break;
        }
        if (got) hits++;
      }
      return { hits, tries };
    };
    const m1 = reachMote(1), m0 = reachMote(0);
    console.log('   mote 6 from the floor: Flutter ' + m1.hits + ' of ' + m1.tries + ', none ' + m0.hits);
    check(m1.hits >= 1, 'mote 6 (Gallery balcony) is touched with Flutter (' + m1.hits + ' of ' + m1.tries + ' inputs)');
    check(m0.hits === 0, 'control: with no ability no input touches mote 6 (' + m0.hits + ')');
  }

  // =================================================================================================================================
  section('3. the key: pickup, the note panel, the save');
  const win = r1.ex;      // the first input found by the sweep
  console.log('   winning input: start x ' + win.x0 + ', A at tick ' + win.jt + ', flutter re-press at ' + win.f);
  const takeKey = (ab) => {
    start(ab); toHub();
    S.tp(4, win.x0, 32); let s = S.st(0);
    check(has(s, EK('DOORKEY')), 'H1 holds the key before it is taken');
    let got = null;
    for (let t = 0; t < 160 && !got; t++) {
      let m = R; const sx = t - win.jt;
      if (t === win.jt) m |= A; else if (t > win.jt) { if (!(win.f > 0 && sx === win.f - 1)) m |= A; }
      s = S.st(m);
      if (s.hstate === 3) got = s;
    }
    return got;
  };
  for (const ab of [1, 3]) {
    const s = takeKey(ab);
    check(!!s && s.scroll === SCR_KEY, 'ability set ' + ab + ': the key is picked up and its note panel opens (scroll ' + (s && s.scroll) + ')');
    if (!s) continue;
    check(BIT(S.slot(1), 19) === 1 && BIT(S.slot(1), 20) === 0, 'ability set ' + ab + ': bit 19 is stored, bit 20 is clear');
    check(s.keyst === 1, 'ability set ' + ab + ': the key state is 1 (held)');
    // the panel ignores A for NOTE_HOLD ticks
    let t = 0, closedEarly = false, s2 = s;
    for (; t < NOTE_HOLD - 3; t++) { s2 = S.st(t % 2 === 0 ? A : 0); if (s2.hstate !== 3) closedEarly = true; }
    check(!closedEarly, 'ability set ' + ab + ': A pressed in the first ' + (NOTE_HOLD - 3) + ' ticks does not close the note');
    for (let i = 0; i < 8; i++) s2 = S.st(0);
    s2 = S.st(A); s2 = S.st(0);
    check(s2.hstate === 0 && s2.scroll === 0, 'ability set ' + ab + ': A after the hold closes the note');
    if (ab === 1) {
      for (let i = 0; i < 90; i++) s2 = S.st(0);
      check(s2.keyst === 1, 'the key is still held after the note');
      // the control for the hold: a panel without NOTE_HOLD would have closed at once (the first press above)
      // a re-continue from the stored slots: no key in H1, and the key is still held
      const sr = reboot();
      check(sr.keyst === 1, 'a reboot keeps the key held (key state ' + sr.keyst + ')');
      const sh = S.tp(4, 60, 32);
      check(!has(sh, EK('DOORKEY')), 'after a reboot H1 no longer holds the key');
    }
  }
  {
    // control: with no ability the same sweep never sets bit 19 (a real teleport with the entities in)
    start(0); toHub(); let any = 0, runs = 0;
    for (const x0 of cells) for (let jt = 1; jt <= 40; jt += 3) for (const f of [0, 22]) {
      runs++; S.tp(4, x0, 32); S.st(0);
      for (let t = 0; t < 120; t++) { let m = R; const sx = t - jt; if (t === jt) m |= A; else if (t > jt && !(f > 0 && sx === f - 1)) m |= A; const st = S.st(m); if (st.room !== 4) break; }
      if (BIT(S.slot(1), 19)) any++;
    }
    check(any === 0, 'control: with no ability, ' + runs + ' real jumps in H1 never take the key (' + any + ')');
  }

  // =================================================================================================================================
  section('4. the door');
  const KEYBITS = (1 << 19);
  const atDoor = (prog, extra, x) => { start(prog, extra); toHub(); return S.tp(6, x || 130, 120); };
  {
    let s = atDoor(1, { 1: (1 << 10) | 1 | KEYBITS });
    check(!has(s, EK('HEART')), 'H3 with the door shut shows no heart');
    const hp0 = s.maxhp;
    s = S.st(U); s = S.st(0);
    check(BIT(S.slot(1), 20) === 1 && s.keyst === 2, 'UP at the arch with the key sets bit 20 (key state ' + s.keyst + ')');
    check(ents(s).some((e) => e.k === EK('ARCH') && e.p === 3), 'the arch is drawn open (param 3)');
    check(has(s, EK('HEART')), 'the reward heart appears when the door opens');
    check(s.hmsgid === 9 && s.hmsg > 0, 'the UNLOCKED toast shows (message ' + s.hmsgid + ')');
    let early = false; for (let i = 0; i < 40; i++) { s = S.st(0); if (BIT(S.slot(4), 2)) early = true; }
    check(!early && s.maxhp === hp0, 'the heart is not taken while the UNLOCKED toast shows');
    for (let i = 0; i < 90 && !BIT(S.slot(4), 2) && s.mode === 1 && s.room === 6; i++) s = S.st(0);
    check(BIT(S.slot(4), 2) === 1 && s.maxhp === hp0 + 1, 'after the toast the heart is taken and the maximum hearts go up (' + hp0 + ' -> ' + s.maxhp + ')');
    // UP again: the door is open, a toast says what is next
    s = S.tp(6, 130, 120); s = S.st(U); s = S.st(0);
    check(s.hmsgid === 12, 'UP at the open door shows the next-build toast (message ' + s.hmsgid + ')');
  }
  {
    // control: without the key UP does not open it
    let s = atDoor(1);
    s = S.st(U); s = S.st(0);
    check(s.hmsgid === 1 && BIT(S.slot(1), 20) === 0 && s.keyst === 0 && !has(s, EK('HEART')), 'control: UP without the key shows NEEDS A KEY, sets nothing, shows no heart (message ' + s.hmsgid + ')');
  }
  {
    // persistence: the door open and the heart not taken: it is there after a reboot
    let s = atDoor(1, { 1: (1 << 10) | 1 | KEYBITS | (1 << 20) }, 100);
    check(has(s, EK('HEART')) && ents(s).some((e) => e.k === EK('ARCH') && e.p === 3), 'a saved open door: the heart waits and the arch is open');
    // heart taken: it is gone
    s = atDoor(1, { 1: (1 << 10) | 1 | KEYBITS | (1 << 20), 4: 4, 2: 1 << 3 }, 100);
    check(!has(s, EK('HEART')), 'a saved open door with the heart taken: no heart');
    // crafted: heart taken but the door shut: the heart is never re-armed
    s = atDoor(1, { 1: (1 << 10) | 1 | KEYBITS, 4: 4, 2: 1 << 3 });
    s = S.st(U); s = S.st(0); for (let i = 0; i < 100; i++) s = S.st(0);
    check(s.maxhp === 4, 'a heart already taken is not given twice when the door opens (max hearts ' + s.maxhp + ')');
  }
  {
    // the Glasskey door and the H0 chalk arch: a toast, nothing stored
    start(1); toHub(); S.tp(5, 122, 80); const before = stored();
    let s = S.st(U); s = S.st(0);
    check(s.hmsgid === 10 && s.hmsg > 0, 'UP at the Glasskey door shows GLASSKEY HALL / ANOTHER TALE (message ' + s.hmsgid + ')');
    check(JSON.stringify(stored()) === JSON.stringify(before), 'the Glasskey teaser stores nothing');
    start(1, { 4: 1 << 16 }); toHub(); S.tp(3, 10, 120); s = S.st(U); s = S.st(0);
    check(s.hmsgid === 11 && s.hmsg > 0 && s.room === 3, 'UP at the H0 chalk arch shows WINE CELLAR / NEXT BUILD (message ' + s.hmsgid + ')');
  }

  // =================================================================================================================================
  section('5. the end of the build, and the goal');
  const allMotes = 0x7F << 4, allHearts = 7;
  const FULLPOS = 3 << 3;
  {
    // 0/2 and 1/2: no panel, goal 0
    start(0); let s = toHub(); let panel = 0; for (let i = 0; i < 600; i++) { s = S.st(0); if (s.hstate === 3) panel++; }
    check(s.goal === 0 && panel === 0, 'a new game (0/2): goal 0 and no panel in 600 ticks (' + panel + ')');
    start(1); s = toHub(); panel = 0; for (let i = 0; i < 300; i++) { s = S.st(0); if (s.hstate === 3) panel++; }
    check(s.goal === 0 && panel === 0, 'one gift (1/2): goal 0 and no panel in 300 ticks (' + panel + ')');
  }
  {
    // 2/2 not complete: the gifts notice on CONTINUE, once
    start(3); let s = toHub(); let seen = s.hstate === 3 && s.scroll === SCR_GIFTS;
    for (let i = 0; i < 120 && !seen; i++) { s = S.st(0); seen = s.hstate === 3 && s.scroll === SCR_GIFTS; }
    check(seen, 'both gifts, not complete: the gifts notice opens on CONTINUE (scroll ' + s.scroll + ')');
    check(BIT(S.slot(1), 21) === 1 && BIT(S.slot(1), 22) === 0, 'the gifts bit (21) is stored, the card bit (22) is not');
    check(s.goal === 1, 'the goal code is 1 with both gifts and things left (' + s.goal + ')');
    s = closeNotes(s);
    check(s.hstate === 0, 'A closes the gifts notice');
    s = reboot(); let again = s.hstate === 3; for (let i = 0; i < 200 && !again; i++) { s = S.st(0); again = s.hstate === 3; }
    check(!again, 'a fresh CONTINUE shows the gifts notice no more');
    // control: with the shown bit already set (notices left marked) no panel
    start(3, { notices: true }); s = toHub(); again = s.hstate === 3; for (let i = 0; i < 200 && !again; i++) { s = S.st(0); again = s.hstate === 3; }
    check(!again, 'control: a save with the shown bits set gets no notice');
  }
  {
    // the user's old slots
    startRaw(USER); let s = toHub(); let seen = s.hstate === 3 && s.scroll === SCR_GIFTS;
    for (let i = 0; i < 120 && !seen; i++) { s = S.st(0); seen = s.hstate === 3 && s.scroll === SCR_GIFTS; }
    check(seen && s.room === 9, 'the user\'s old save: CONTINUE wakes in L3 and the gifts notice opens (room ' + s.room + ', scroll ' + s.scroll + ')');
    check(s.goal === 1 && s.keyst === 0, 'the user\'s old save: goal 1, key not found (goal ' + s.goal + ', key ' + s.keyst + ')');
  }
  {
    // complete: the end card on boot
    const full = { 1: (1 << 10) | 3 | KEYBITS | (1 << 20), 4: allMotes | allHearts, 2: FULLPOS };
    start(0, full); let s = toHub(); let seen = s.hstate === 3 && s.scroll === SCR_DONE;
    for (let i = 0; i < 120 && !seen; i++) { s = S.st(0); seen = s.hstate === 3 && s.scroll === SCR_DONE; }
    check(seen, 'a complete save: the end card opens on CONTINUE (scroll ' + s.scroll + ')');
    check(BIT(S.slot(1), 21) === 1 && BIT(S.slot(1), 22) === 1, 'bits 21 and 22 are stored');
    check(s.goal === 2 && s.keyst === 2, 'the goal code is 2 and the key state 2 (' + s.goal + ', ' + s.keyst + ')');
    const fbEnd = S.fb().slice();
    s = closeNotes(s);
    check(s.hstate === 0, 'A closes the end card');
    s = reboot(); let again = s.hstate === 3; for (let i = 0; i < 200 && !again; i++) { s = S.st(0); again = s.hstate === 3; }
    check(!again, 'a re-continue shows nothing');
    // control: minus mote 6 with bit 21 set: no panel
    start(0, { 1: (1 << 10) | 3 | KEYBITS | (1 << 20) | (1 << 21), 4: (allMotes & ~(1 << 10)) | allHearts, 2: FULLPOS }); s = toHub(); again = s.hstate === 3;
    for (let i = 0; i < 200 && !again; i++) { s = S.st(0); again = s.hstate === 3; }
    check(!again && s.goal === 1, 'control: the same save minus mote 6, gifts notice already shown: no panel, goal 1 (goal ' + s.goal + ')');
    // the last pickup: walk into mote 6 on the balcony
    start(0, { 1: (1 << 10) | 3 | KEYBITS | (1 << 20) | (1 << 21), 4: (allMotes & ~(1 << 10)) | allHearts, 2: FULLPOS }); toHub();
    S.tp(5, 134, 80); let card = false, toast = 0;
    for (let i = 0; i < 260 && !card; i++) { s = S.st(i < 40 ? R : 0); if (s.hmsgid === 3 && s.hmsg > 0) toast++; card = s.hstate === 3 && s.scroll === SCR_DONE; }
    check(card && toast > 0, 'the last pickup (mote 6): the count toast, then the end card (toast ticks ' + toast + ', card ' + card + ')');
  }
  {
    // the Glide shrine: the GLIDE panel, then the gifts notice
    start(1, { 4: 0 }); toHub(); S.tp(10, 82, 40);
    let s = S.st(0); for (let i = 0; i < cart.C.SHRINE_HOLD + 2; i++) s = S.st(U);
    let sawGlide = false, sawGifts = false;
    for (let i = 0; i < 300 && !sawGifts; i++) { s = S.st(s.hstate === 3 && i % 10 === 5 ? A : 0); if (s.hstate === 3 && s.scroll === 2) sawGlide = true; if (s.hstate === 3 && s.scroll === SCR_GIFTS) sawGifts = true; }
    check(sawGlide && sawGifts, 'the Glide shrine: the GLIDE panel, then the gifts notice (glide ' + sawGlide + ', gifts ' + sawGifts + ')');
  }
  {
    // the goal lines on the pause screen. The goal panel (4,92)-(155,122) is opaque, so its inside holds only the panel's VOID and the goal text: compare that
    // region alone. Control: the same region of an unpaused frame (the room shows through) must NOT look like a panel.
    const pauseFb = (slots, pause) => { startRaw(slots); toHub(); let s = S.st(0); s = closeNotes(s); S.idle(5); if (pause) { S.st(ST); S.idle(3); } return S.fb().slice(); };
    const region = (fb) => { const o = []; for (let y = 94; y < 121; y++) for (let x = 6; x < 154; x++) o.push(fb[y * 160 + x]); return o; };
    const stat = (fb) => { const r = region(fb); const text = r.filter((v) => v !== 0).length; return { text, voidFrac: 1 - text / r.length, key: r.join() }; };
    const blk = (o) => lib.validBlock(Object.assign({ notices: true }, o)).map((p) => p[1]);
    const cases = [['goal 0', blk({ 1: (1 << 10) | 1 })], ['goal 1 (the user\'s old save)', USER], ['goal 2', blk({ 1: (1 << 10) | 3 | KEYBITS | (1 << 20), 4: allMotes | allHearts, 2: FULLPOS })], ['a held key', blk({ 1: (1 << 10) | 3 | KEYBITS })]];
    const stats = cases.map(([n, sl]) => { const st = stat(pauseFb(sl, true)); const un = stat(pauseFb(sl, false)); return { n, st, un }; });
    for (const { n, st, un } of stats) {
      check(st.voidFrac >= 0.75 && st.text >= 150 && st.text <= 1100, 'the pause goal panel for ' + n + ' is a dark panel with text (' + st.text + ' text pixels, ' + (100 * st.voidFrac).toFixed(0) + '% dark)');
      check(!(un.voidFrac >= 0.75 && un.text >= 150), 'control: the same region unpaused for ' + n + ' does not look like the goal panel (' + un.text + ' lit pixels, ' + (100 * un.voidFrac).toFixed(0) + '% dark)');
    }
    const keys = stats.map((x) => x.st.key);
    check(new Set(keys).size === keys.length, 'the goal text differs between goal 0, goal 1, goal 2 and a held key');
  }
  {
    // the HUD key icon (x 124..131, y 4..11): amber while the key is held (after the pickup and after a reboot), absent before it and after the door
    const icon = (fb) => { let n = 0; for (let y = 4; y < 12; y++) for (let x = 124; x < 132; x++) if (fb[y * 160 + x] === 12 || fb[y * 160 + x] === 13) n++; return n; };
    const play = (slots) => { startRaw(slots); toHub(); let s = S.st(0); s = closeNotes(s); S.idle(5); return icon(S.fb()); };
    const blk = (o) => lib.validBlock(Object.assign({ notices: true }, o)).map((p) => p[1]);
    check(play(blk({ 1: (1 << 10) | 3 })) === 0, 'HUD: no key icon before the key is found');
    const held = play(blk({ 1: (1 << 10) | 3 | KEYBITS }));
    check(held >= 10, 'HUD: the key icon shows while the key is held, after a reboot (' + held + ' amber pixels)');
    check(play(blk({ 1: (1 << 10) | 3 | KEYBITS | (1 << 20) })) === 0, 'HUD: the key icon is gone once the door is open');
    // the pickup itself
    start(1); toHub(); S.tp(4, win.x0, 32); S.st(0);
    for (let t = 0; t < 160; t++) { let m = R; const sx = t - win.jt; if (t === win.jt) m |= A; else if (t > win.jt) { if (!(win.f > 0 && sx === win.f - 1)) m |= A; } const st = S.st(m); if (st.hstate === 3) break; }
    let s = S.idle(40); for (let i = 0; i < 12 && s.hstate === 3; i++) { s = S.st(A); s = S.st(0); s = S.st(0); } s = S.idle(10);
    check(s.hstate === 0 && icon(S.fb()) >= 10, 'HUD: the key icon shows right after the pickup (' + icon(S.fb()) + ' amber pixels)');
  }
  {
    // the dump's key state and goal
    for (const [prog, extra, goal, keyst] of [[0, {}, 0, 0], [3, { notices: true }, 1, 0], [3, { notices: true, 1: (1 << 10) | 3 | KEYBITS }, 1, 1], [3, { notices: true, 1: (1 << 10) | 3 | KEYBITS | (1 << 20) }, 1, 2], [0, { notices: true, 1: (1 << 10) | 3 | KEYBITS | (1 << 20), 4: allMotes | allHearts, 2: FULLPOS }, 2, 2]]) {
      start(prog, extra); const s = toHub();
      check(s.goal === goal && s.keyst === keyst, 'dump: goal ' + s.goal + ' (want ' + goal + '), key state ' + s.keyst + ' (want ' + keyst + ')');
    }
  }
  {
    // the clamp: an open door implies the key was taken
    startRaw(lib.validBlock({ 1: (1 << 10) | (1 << 20) }).map((p) => p[1])); toHub();
    check(BIT(S.mirror()[1], 19) === 1, 'sv_clamp: bit 20 set without bit 19 reads back with bit 19 set');
  }
  {
    // play time: 600 play ticks add 10 seconds
    start(0); toHub(); S.st(0); const a = S.mirror()[5];
    for (let i = 0; i < 600; i++) S.st(0);
    const b = S.mirror()[5];
    check(b - a === 10, '600 play ticks add 10 seconds to the play time (' + a + ' -> ' + b + ')');
  }

  console.log(checks + ' checks, ' + failures + ' failed');
  console.log(failures ? 'romis_castle_keys_test: FAIL' : 'romis_castle_keys_test: PASS');
  process.exit(failures ? 1 : 0);
}
main().catch((e) => { console.error(e); process.exit(2); });
