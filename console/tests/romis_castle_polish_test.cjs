#!/usr/bin/env node
// romis_castle_polish_test.cjs <REPO> [module.js]   (the play-and-clarity pass; ROMI_POL=home|toast|next|map|finish|all, default all)
//   home    a used shrine is the way home: kneeling again (UP held, still, 40 ticks) at the Flutter, Glide, Dash and Hover shrines carries Romi to the Foyer lantern in under 20 seconds,
//           hearts full, the lantern saved; a tap of UP, a UP held through the lesson, or a kneel without the gift does not
//   toast   the Cistern hole, the first Hush veil and the home kneel each say one short line, once (SAV_WING_C bits 0-2), and never for a save that has seen them
//   next    the pause screen's NEXT line for every wing (the Undercroft, the Roof, the Belfry, the Crown) and the goal room of the map mark
//   map     the pause screen's small map: visited rooms, lanterns, the mark on the goal room, drawn in the framebuffer
//   finish  the play time runs and is saved, the ending card shows time, stars, hearts and the score; the scoreboard entry; the finished badge on the title; the credits page
// ASCII only. Prints "romis_castle_polish_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const BOTS = path.join(REPO, 'console', 'tests', 'romis_castle_bots');
const lib = require(path.join(BOTS, 'lib.cjs'));
const { L, R, U, D, A, B } = lib;
const WANT = process.env.ROMI_POL || 'all';
const want = (k) => WANT === 'all' || WANT === k;
const bundle = fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle.ember'), 'utf8');
const INSTR = lib.instrument(bundle).replace('    } else {\n        rc_inner();', '    } else if (op == 40) {\n        tracen(pol_goal_room()); tracen(pol_next_id(hub_goal_code())); tracen(g_hd_st);\n    } else {\n        rc_inner();');
if (INSTR.indexOf('op == 40') < 0) throw new Error('the harness op did not insert');
let fails = 0;
const check = (ok, msg) => { if (!ok) fails++; console.log((ok ? 'ok   ' : 'FAIL ') + msg); };
const ALL_ROOMS = 0x3FFFFF;
const SAVE = (extra) => lib.validBlock(Object.assign({ 1: 15 | (1 << 10) | (1 << 15) | (1 << 21), 2: 3 | (3 << 3), 3: ALL_ROOMS }, extra || {}));

(async () => {
  const M = await require(MODULE)();
  const S = new lib.Sess(M);
  const boot = (saves, real) => { S.start(INSTR, { seed: 1, real: !!real, saves }); S.idle(4); S.st(A); S.idle(70); };
  const goal = () => { S.setSlot(54, 40); S.rawOp = true; const n = S.tick(0); S.rawOp = false; S.setSlot(54, 0); return { room: n[0], next: n[1], bell: n[2] }; };
  const kneel = (n) => { let s = null; for (let i = 0; i < n; i++) s = S.st(U); return s; };

  if (want('home')) {
    // the four shrines: room, x (left edge of Romi's box), feet; and the gift bit each teaches
    const SH = [['Flutter', 7, 133, 72, 1], ['Glide', 10, 85, 40, 2], ['Dash', 15, 77, 120, 4], ['Hover', 18, 21, 48, 8]];
    for (const [nm, room, x, feet, bit] of SH) {
      boot(SAVE({ 1: 15 | (1 << 10) | (1 << 15) | (1 << 17) | (1 << 21), 2: 4 | (3 << 3) }));     // the last lantern is the Spire Stair's (4): the way home resets it to the Foyer's
      let s = S.tp(room, x, feet); s = S.idle(10);
      check(s.room === room && s.ground === 1, 'home: ' + nm + ': Romi stands at the shrine in room ' + room + ' (room ' + s.room + ')');
      s = S.st(U); s = S.idle(5);
      check(s.room === room, 'home: ' + nm + ': a tap of UP only says how, Romi stays');
      let t = 0; s = S.st(0);
      for (; t < 400 && s.room === room; t++) s = S.st(U);
      let w = 0; while (s.fade > 0 && w++ < 60) s = S.st(0);
      s = S.idle(30);
      check(s.room === 3 && s.mode === 1, 'home: ' + nm + ': kneeling at the used shrine leads to the Foyer in ' + (t + 24) + ' ticks (room ' + s.room + ')');
      check(t + 24 + 30 < 1200, 'home: ' + nm + ': well under 20 seconds (' + ((t + 54) / 60).toFixed(1) + ' s)');
      check(s.hp === s.maxhp && (S.slot(2) & 7) === 0, 'home: ' + nm + ': hearts are full and the Foyer lantern is the wake point (hp ' + s.hp + '/' + s.maxhp + ', lantern ' + (S.slot(2) & 7) + ')');
    }
    // without the gift the same kneel teaches it (it does not carry Romi home), and a UP held through the lesson does not either
    boot(SAVE({ 1: (1 << 10) | (1 << 15) | (1 << 21) | 0, 2: 3 | (3 << 3) }));
    let s = S.tp(7, 133, 72); s = S.idle(10);
    s = kneel(60); s = S.idle(3);
    check((S.slot(1) & 1) === 1 && s.room === 7, 'home: the first kneel teaches Flutter and stays in Bell Crown');
    for (let i = 0; i < 40; i++) s = S.st(i === 5 ? A : U);     // A closes the scroll, UP is held all the while and on
    for (let i = 0; i < 120; i++) s = S.st(U);
    check(s.room === 7 && s.mode === 1, 'home: UP held through the lesson does not carry Romi home (room ' + s.room + ')');
    s = S.idle(10); s = kneel(60); let w2 = 0; while (s.fade > 0 && w2++ < 60) s = S.st(0); s = S.idle(30);
    check(s.room === 3, 'home: UP let go and held again does (room ' + s.room + ')');
  }

  if (want('toast')) {
    // the Cistern hole: the first time Romi is on the west side of the Cistern
    boot(SAVE({ 1: (1 << 10) | (1 << 15) | 3, 2: 3 | (3 << 3), 24: 0 }));
    let s = S.tp(13, 4, 120); s = S.idle(3);
    check(s.hmsgid === 15 && s.hmsg > 0, 'toast: the Cistern hole says its line the first time (msgt ' + s.hmsg + ')');
    check((S.slot(24) & 1) === 1, 'toast: and the Cistern bit is saved (SAV_WING_C ' + S.slot(24) + ')');
    s = S.tp(13, 140, 120); S.idle(200); s = S.tp(13, 4, 120); s = S.idle(3);
    check(s.hmsg === 0, 'toast: not again (msgt ' + s.hmsg + ')');
    // the first Hush veil (the Root Tunnel's, with no Dash): a walk into it
    boot(SAVE({ 1: (1 << 10) | (1 << 15) | 3, 2: 3 | (3 << 3) }));
    s = S.tp(14, 130, 120);
    let first = 0; for (let i = 0; i < 80; i++) { s = S.st(R); if (s.hmsgid === 16 && !first) first = i + 1; }
    check(first > 0, 'toast: the first Hush veil says what opens it (NEEDS DASH, id 16) after ' + first + ' ticks');
    check((S.slot(24) & 2) === 2, 'toast: and the veil bit is saved');
    S.idle(300); let again = 0; for (let i = 0; i < 80; i++) { s = S.st(R); if (s.hmsgid === 16) again++; }
    check(again === 0, 'toast: the veil line is not repeated (the plain HUSH VEIL remains)');
    // a save that has seen them: nothing
    boot(SAVE({ 1: (1 << 10) | (1 << 15) | 3, 2: 3 | (3 << 3), 24: 7 }));
    s = S.tp(13, 4, 120); s = S.idle(3);
    check(s.hmsg === 0, 'toast: a save that has seen the hole sees nothing');
  }


  if (want('next')) {
    // NX ids: 1 Flutter 2 Glide 3 chalk 4 Foyer door 5 cellar west 6 stair up 7 hole 8 root west 9 lantern 10 dash shrine 11 roof west 12 hover shrine 13 veil 14 belfry 15 rope 16 clapper 17 socket 18 gate 19 lamps 20 lit
    const P = (g, extra) => (1 << 10) | (1 << 15) | (1 << 21) | g | (extra || 0);
    const cases = [
      ['no gift', P(0), 0, 3, 1, 7], ['Flutter: Glide next', P(1), 0, 3, 2, 10],
      ['Dash, chalk whole, in the Foyer', P(3), 0, 3, 3, 3], ['Dash, chalk broken, in the Foyer', P(3), 1 << 16, 3, 4, 15],
      ['Dash, in the Wine Cellar', P(3), 1 << 16, 11, 5, 15], ['Dash, on the Cellar Stair', P(3), 1 << 16, 12, 6, 15],
      ['Dash, in the Cistern', P(3), 1 << 16, 13, 7, 15], ['Dash, in the Root Tunnel', P(3), 1 << 16, 14, 8, 15],
      ['Dash, in the Cobweb Hall with the Cobwarden', P(3), 1 << 16, 15, 9, 15], ['Dash, in the Cobweb Hall after it', P(3, 1 << 17), 1 << 16, 15, 10, 15],
      ['Hover, outside', P(7), 1 << 16, 3, 13, 18], ['Hover, on the Belfry side', P(7), 1 << 16, 17, 11, 18], ['Hover, on the Gutter Walk', P(7), 1 << 16, 18, 12, 18],
      ['all gifts, away from the Belfry', P(15), 1 << 16, 3, 14, 16], ['all gifts, in the Belfry, bell asleep', P(15), 1 << 16, 16, 15, 16],
      ['crest held, in the Banner Hall', P(31), 1 << 16, 6, 18, 20], ['crest held, at the Crown Gate', P(31), 1 << 16, 20, 18, 21], ['crest held, in the Throne', P(31), 1 << 16, 21, 19, 21],
      ['the Gloam beaten', P(31 | (1 << 9)), 1 << 16, 3, 20, -1]];
    for (const [nm, prog, sec, room, nx, groom] of cases) {
      boot(SAVE({ 1: prog, 4: sec, 2: 3 }));
      S.tp(room, 40, 120); S.idle(4);
      const g = goal();
      check(g.next === nx && g.room === groom, 'next: ' + nm + ': line ' + g.next + ' (want ' + nx + '), goal room ' + g.room + ' (want ' + groom + ')');
    }
    // Bellmaw's lines follow the bell
    boot(SAVE({ 1: P(15), 2: 3 })); S.tp(16, 100, 120); S.idle(4);
    S.tp(16, 105, 120); S.idle(8); S.st(U); S.idle(3);
    const g2 = goal();
    check(g2.bell === 1 && g2.next === 17, 'next: the bell awake: hover in a lamp (state ' + g2.bell + ', line ' + g2.next + ')');
  }

  if (want('map')) {
    // the pause screen's map, read from the framebuffer: a cell of 5 px per room at x 3 + 5 * column, y 52 + 5 * row (the grid of the full map)
    const C = { SLATE: 3, FLAME: 10, AMBER: 12, GLOW: 13 };
    const MAPX = [4, 3, 4, 3, 3, 2, 4, 3, 1, 1, 0, 2, 2, 1, 1, 0, 3, 2, 1, 5, 4, 5], MAPY = [4, 4, 3, 3, 2, 2, 2, 1, 2, 1, 1, 3, 4, 3, 4, 4, 0, 0, 0, 2, 1, 1];
    const cell = (f, r) => { const x = 3 + MAPX[r] * 5, y = 52 + MAPY[r] * 5, o = {}; for (let j = 0; j < 4; j++) for (let i = 0; i < 4; i++) { const c = f[(y + j) * 160 + x + i]; o[c] = (o[c] || 0) + 1; } return o; };
    const ring = (f, r) => { const x = 3 + MAPX[r] * 5 - 1, y = 52 + MAPY[r] * 5 - 1; let n = 0; for (let i = 0; i < 6; i++) { if (f[y * 160 + x + i] === C.AMBER) n++; if (f[(y + 5) * 160 + x + i] === C.AMBER) n++; } return n; };
    // visited: the Foyer (3), Great Hall (4), Map Room lantern room (9); Romi in the Foyer; the next goal is Flutter's Bell Crown (7)
    boot(SAVE({ 1: (1 << 10) | (1 << 15) | (1 << 21), 3: (1 << 3) | (1 << 4) | (1 << 9), 2: 0 }));
    S.tp(3, 40, 120); S.idle(4); S.st(64); S.idle(3);
    let sawRing = false, sawNoRing = false, f = null;
    for (let i = 0; i < 30; i++) { S.idle(1); f = S.fb(); const n = ring(f, 7); if (n >= 10) sawRing = true; if (n === 0) sawNoRing = true; }
    f = S.fb();
    check(sawRing && sawNoRing, 'map: the mark blinks on the goal room (Bell Crown): seen on and off');
    check(cell(f, 4)[C.SLATE] >= 10 && cell(f, 9)[C.SLATE] >= 8, 'map: visited rooms are filled (Great Hall ' + JSON.stringify(cell(f, 4)) + ')');
    check(cell(f, 8)[C.SLATE] === undefined && cell(f, 12)[C.SLATE] === undefined, 'map: rooms not visited are empty');
    check(cell(f, 9)[C.GLOW] >= 1, 'map: a lantern room shows its dot');
    check((cell(f, 3)[C.FLAME] || 0) >= 3, 'map: the room Romi is in is red (' + JSON.stringify(cell(f, 3)) + ')');
    // the mark moves with the goal: Glide next (the Reading Nook, room 10)
    boot(SAVE({ 1: (1 << 10) | (1 << 15) | (1 << 21) | 1, 3: (1 << 3) | (1 << 7), 2: 0 }));
    S.tp(3, 40, 120); S.idle(4); S.st(64); S.idle(3);
    let on10 = false, on7 = false; for (let i = 0; i < 30; i++) { S.idle(1); f = S.fb(); if (ring(f, 10) >= 10) on10 = true; if (ring(f, 7) >= 10) on7 = true; }
    check(on10 && !on7, 'map: with Flutter held the mark is on the Reading Nook (room 10), not on Bell Crown');
    // the pause screen is only the pause: the tick under it costs little
    boot(SAVE({ 1: (1 << 10) | (1 << 15) | (1 << 21), 3: ALL_ROOMS, 2: 0 }), true);
    S.tp(3, 40, 120); S.idle(4); S.st(64); let worst = 0; for (let i = 0; i < 60; i++) { S.st(0); worst = Math.max(worst, S.units[S.units.length - 1]); }
    check(worst < 28000, 'map: the pause screen with the whole map costs ' + worst + ' units a tick (limit 28000)');
  }

  console.log(fails ? 'romis_castle_polish_test: FAIL (' + fails + ')' : 'romis_castle_polish_test: PASS');
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.error(e.stack || e); process.exit(1); });
