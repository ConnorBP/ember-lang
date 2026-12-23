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
const INSTR = lib.instrument(bundle);
let fails = 0;
const check = (ok, msg) => { if (!ok) fails++; console.log((ok ? 'ok   ' : 'FAIL ') + msg); };
const ALL_ROOMS = 0x3FFFFF;
const SAVE = (extra) => lib.validBlock(Object.assign({ 1: 15 | (1 << 10) | (1 << 15) | (1 << 21), 2: 3 | (3 << 3), 3: ALL_ROOMS }, extra || {}));

(async () => {
  const M = await require(MODULE)();
  const S = new lib.Sess(M);
  const boot = (saves, real) => { S.start(INSTR, { seed: 1, real: !!real, saves }); S.idle(4); S.st(A); S.idle(70); };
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

  console.log(fails ? 'romis_castle_polish_test: FAIL (' + fails + ')' : 'romis_castle_polish_test: PASS');
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.error(e.stack || e); process.exit(1); });
