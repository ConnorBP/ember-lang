#!/usr/bin/env node
// romis_castle_polish_test.cjs <REPO> [module.js]   (the play-and-clarity pass; ROMI_POL=home|toast|next|map|finish|save|all, default all)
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
const SE = 128;
const WANT = process.env.ROMI_POL || 'all';
const want = (k) => WANT === 'all' || WANT === k;
const bundle = fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle.ember'), 'utf8');
const INSTR = lib.instrument(bundle).replace('    } else {\n        rc_inner();', '    } else if (op == 40) {\n        tracen(pol_goal_room()); tracen(pol_next_id(hub_goal_code())); tracen(g_hd_st);\n    } else if (op == 41) {\n        hub_ending(); rc_inner();\n    } else if (op == 43) {\n        g_hub_hp = 1; g_hub_inv = 0; hub_hurt(1);\n    } else if (op == 42) {\n        tracen(pol_score()); tracen(g_lb_score); tracen(g_sv[SAV_TIME]); tracen(g_sv[SAV_FIN_BEST]);\n    } else {\n        rc_inner();');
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
      boot(SAVE({ 1: 15 | (1 << 10) | (1 << 15) | (1 << 17) | (1 << 21), 2: 3 | (3 << 3) }));     // the last lantern is the Spire Stair's (3, room 17): the way home leaves it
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
      check(s.hp === s.maxhp && (S.slot(2) & 7) === 3, 'home: ' + nm + ': hearts are full and the saved lantern (the retry point, the Spire Stair) is left alone (hp ' + s.hp + '/' + s.maxhp + ', lantern ' + (S.slot(2) & 7) + ')');
      if (nm === 'Hover') {      // the retry itself: after the kneel Romi falls in the Belfry (harness op 43: one heart and a hit) and wakes at the Spire Stair lantern, and so does a cold boot
        const kept = S.slots().slice(0, 32).map((v, i) => [i, v]);
        s = S.tp(16, 60, 120); S.idle(5); S.setSlot(54, 43); S.rawOp = true; S.tick(0); S.rawOp = false; S.setSlot(54, 0); s = S.idle(200);
        check(s.mode === 1 && s.room === 17 && s.hp === s.maxhp, 'home: after the kneel a fall in the Belfry wakes Romi at the Spire Stair lantern, not in the Foyer (room ' + s.room + ')');
        boot(kept); s = S.st(0);
        check(s.room === 17, 'home: and a cold boot after the kneel continues at the Spire Stair lantern (room ' + s.room + ')');
      }
    }
    // UP held through a hover landing: Romi falls on the Hover shrine holding UP (hovering all the way) and stays; a long hold from a jump never counts
    boot(SAVE({ 1: 15 | (1 << 10) | (1 << 15) | (1 << 21), 2: 4 | (3 << 3) }));
    let sh = S.tp(18, 21, 24); sh = S.idle(2);
    for (let i = 0; i < 300; i++) sh = S.st(U);
    check(sh.room === 18 && sh.mode === 1 && sh.fade === 0, 'home: landing on the Hover shrine with UP held for 300 ticks does not carry Romi home (room ' + sh.room + ', y ' + (sh.y / 256).toFixed(0) + ')');
    // the lesson's own scroll says how to go home (an amber line under the lesson)
    boot(SAVE({ 1: (1 << 10) | (1 << 15) | (1 << 21), 2: 3 | (3 << 3) }));
    sh = S.tp(7, 133, 72); sh = S.idle(5); for (let i = 0; i < 45; i++) sh = S.st(U); sh = S.idle(3);
    { const f = S.fb(); let n = 0; for (let y = 82; y < 90; y++) for (let x = 30; x < 130; x++) if (f[y * 160 + x] === 12) n++; check(sh.hstate === 3 && n >= 40, 'home: the scroll of a lesson has the line KNEEL HERE AGAIN: HOME in amber (' + n + ' px)'); }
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
    let s = S.tp(13, 4, 120); s = S.idle(30);
    check(s.hmsg === 0 && (S.slot(24) & 1) === 0, 'toast: on the west ledge (past the pool) nothing is said');
    s = S.tp(13, 140, 120); s = S.idle(3);
    check(s.hmsg === 0 && S.slot(24) % 2 === 0, 'toast: the Cistern name card shows first, the hole line does not replace it (msgt ' + s.hmsg + ')');
    { let t = 0; while (s.hmsgid !== 15 && t++ < 200) s = S.st(0); check(t > 80 && t < 130 && s.hmsg > 0, 'toast: once the name card is gone the Cistern says GLIDE TO HOLE, then HOLE IS WEST (after ' + t + ' ticks)'); }
    check((S.slot(24) & 1) === 1, 'toast: and the Cistern bit is saved (SAV_WING_C ' + S.slot(24) + ')');
    s = S.tp(3, 40, 120); S.idle(200); s = S.tp(13, 140, 120); s = S.idle(3);
    check(s.hmsg === 0, 'toast: not again (msgt ' + s.hmsg + ')');
    // the first Hush veil (the Root Tunnel's, with no Dash): a walk into it
    boot(SAVE({ 1: (1 << 10) | (1 << 15) | 3, 2: 3 | (3 << 3) }));
    s = S.tp(14, 130, 120);
    let first = 0; for (let i = 0; i < 80; i++) { s = S.st(R); if (s.hmsgid === 16 && !first) first = i + 1; }
    check(first > 0, 'toast: the first Hush veil says what opens it (NEEDS DASH, id 16) after ' + first + ' ticks');
    check((S.slot(24) & 2) === 2, 'toast: and the veil bit is saved');
    S.idle(300); let again = 0; for (let i = 0; i < 80; i++) { s = S.st(R); if (s.hmsgid === 16) again++; }
    check(again === 0, 'toast: the veil line is not repeated (the plain HUSH VEIL remains)');
    // the goal line: the first time Romi is in the Moat Garden with no gift, one line says where the goal is kept (START); once; never with a gift or for a save that has seen it
    boot(lib.validBlock({ 1: 1 << 10, 24: 0 }));
    s = S.tp(0, 40, 120); s = S.idle(3);
    check(s.hmsgid === 17 && s.hmsg > 0, 'toast: in the Moat Garden, before any gift, the first line is START: GOAL (id 17, msgt ' + s.hmsg + ')');
    check((S.slot(24) & 8) === 8, 'toast: and the goal bit is saved (SAV_WING_C ' + S.slot(24) + ')');
    s = S.idle(300); check(s.hmsg === 0, 'toast: the goal line fades');
    s = S.tp(3, 40, 120); S.idle(10); s = S.tp(0, 40, 120); s = S.idle(30);
    check(s.hmsg === 0 || s.hmsgid !== 17, 'toast: the goal line is not repeated');
    boot(lib.validBlock({ 1: (1 << 10) | 1, 24: 0 }));
    s = S.tp(0, 40, 120); s = S.idle(30);
    check(s.hmsgid !== 17 && (S.slot(24) & 8) === 0, 'toast: a Romi with a gift is not told (their goal is in the pause screen they know)');
    boot(lib.validBlock({ 1: 1 << 10, 24: 8 }));
    s = S.tp(0, 40, 120); s = S.idle(30);
    check(s.hmsgid !== 17, 'toast: a save that has seen the goal line is not told again');
    // a real NEW GAME: the intro, then the first minutes in the Moat Garden show the line within 300 ticks
    S.start(INSTR, { seed: 1, real: false, saves: [] }); S.idle(4);
    let seen17 = false; for (let i = 0; i < 6; i++) { S.st(A); for (let j = 0; j < 40; j++) { s = S.st(0); if (s.hmsgid === 17 && s.hmsg > 0) seen17 = true; } }
    for (let i = 0; i < 300; i++) { s = S.st(0); if (s.hmsgid === 17 && s.hmsg > 0) seen17 = true; }
    check(seen17 && s.mode === 1, 'toast: after NEW GAME the line shows in the Moat Garden (mode ' + s.mode + ', room ' + s.room + ')');
    // a save that has seen them: nothing
    boot(SAVE({ 1: (1 << 10) | (1 << 15) | 3, 2: 3 | (3 << 3), 24: 7 }));
    s = S.tp(13, 140, 120); s = S.idle(3);
    check(s.hmsg === 0, 'toast: a save that has seen the hole sees nothing');
  }


  if (want('next')) {
    // NX ids: 1 Flutter 2 Glide 3 chalk 4 Foyer door 5 cellar west 6 stair up 7 hole 8 root west 9 lantern 10 dash shrine 11 roof west 12 hover shrine 13 veil 14 belfry 15 rope 16 clapper 17 socket 18 gate 19 lamps 20 lit 21 roof east
    const P = (g, extra) => (1 << 10) | (1 << 15) | (1 << 21) | g | (extra || 0);
    const cases = [
      ['no gift', P(0), 0, 3, 1, 7], ['Flutter: Glide next', P(1), 0, 3, 2, 10],
      ['Dash, chalk whole, in the Foyer', P(3), 0, 3, 3, 3], ['Dash, chalk broken, in the Foyer', P(3), 1 << 16, 3, 4, 15],
      ['Dash, in the Wine Cellar', P(3), 1 << 16, 11, 5, 15], ['Dash, on the Cellar Stair', P(3), 1 << 16, 12, 6, 15],
      ['Dash, in the Cistern', P(3), 1 << 16, 13, 7, 15], ['Dash, in the Root Tunnel', P(3), 1 << 16, 14, 8, 15],
      ['Dash, in the Cobweb Hall with the Cobwarden', P(3), 1 << 16, 15, 9, 15], ['Dash, in the Cobweb Hall after it', P(3, 1 << 17), 1 << 16, 15, 10, 15],
      ['Hover, outside', P(7), 1 << 16, 3, 13, 18], ['Hover, on the Belfry side', P(7), 1 << 16, 17, 11, 18], ['Hover, on the Gutter Walk', P(7), 1 << 16, 18, 12, 18],
      ['all gifts, away from the Belfry', P(15), 1 << 16, 3, 14, 16], ['all gifts, on the Spire Stair: east along the roof', P(15), 1 << 16, 17, 21, 16], ['all gifts, on the Gutter Walk: east along the roof', P(15), 1 << 16, 18, 21, 16], ['all gifts, on the Broken Bridge', P(15), 1 << 16, 19, 14, 16], ['all gifts, in the Belfry, bell asleep', P(15), 1 << 16, 16, 15, 16],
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

  if (want('cobweb')) {
    // Cobweb Hall: the first slam waits until Romi has moved, and its tell is in view for 45 ticks at least (e5y is the Cobwarden's state: 0 walking, 1 tell, 2 slam; e5t its timer)
    const prog = SAVE({ 1: 7 | (1 << 10) | (1 << 15) | (1 << 21), 4: 1 << 16, 2: 3 | (3 << 3) });
    boot(prog); let s = S.tp(15, 148, 120); s = S.idle(2);
    let slam = 0, tell = 0, minhp = s.hp;
    for (let i = 0; i < 900; i++) { s = S.st(0); if (s.e5y === 1) tell++; if (s.e5y === 2) slam++; minhp = Math.min(minhp, s.hp); }
    check(s.room === 15 && s.e5hp === 1 && slam === 0 && tell === 0 && minhp === s.maxhp, 'cobweb: a Romi who stands still at the door is never slammed in 900 ticks (slam ticks ' + slam + ', tell ticks ' + tell + ', hearts ' + minhp + '/' + s.maxhp + ')');
    s = S.st(L); let t1 = 0, first = 0;
    for (let i = 0; i < 400 && !first; i++) { s = S.st(0); if (s.e5y === 1) t1++; if (s.e5y === 2) first = i + 1; }
    check(first > 0 && t1 >= 45, 'cobweb: once Romi moves the first slam comes after a tell of ' + t1 + ' ticks (45 at least)');
    // the real way in: Romi walks through the door from the Root Tunnel with LEFT held, keeps it held a few ticks more, lets go and stands. The held direction is not a move.
    for (const hold of [0, 1, 6]) {
      boot(prog); s = S.tp(14, 10, 120); s = S.idle(5);
      let w = 0; while (s.room === 14 && w++ < 100) s = S.st(L);
      for (let i = 0; i < hold; i++) s = S.st(L);
      const x0 = s.x >> 8; slam = 0; tell = 0; minhp = s.hp;
      for (let i = 0; i < 900; i++) { s = S.st(0); if (s.e5y === 1) tell++; if (s.e5y === 2) slam++; minhp = Math.min(minhp, s.hp); }
      check(s.room === 15 && x0 > 140 && slam === 0 && tell === 0 && minhp === s.maxhp, 'cobweb: a Romi who walks in through the door, holds LEFT ' + hold + ' ticks more and then stands still is never slammed in 900 ticks (x ' + x0 + ', slam ticks ' + slam + ', tell ticks ' + tell + ', hearts ' + minhp + '/' + s.maxhp + ')');
    }
    // and a Romi who walks on (LEFT never let go: no fresh press) is in the fight after 16 px
    boot(prog); s = S.tp(14, 10, 120); s = S.idle(5);
    { let w = 0; while (s.room === 14 && w++ < 100) s = S.st(L); for (let i = 0; i < 30; i++) s = S.st(L); first = 0; t1 = 0;
      for (let i = 0; i < 400 && !first; i++) { s = S.st(0); if (s.e5y === 1) t1++; if (s.e5y === 2) first = i + 1; }
      check(first > 0 && t1 >= 45, 'cobweb: a Romi who walks on into the hall is in the fight: the first slam comes after a tell of ' + t1 + ' ticks (slam at +' + first + ')'); }
  }

  if (want('spout')) {
    // an Inkspout's drip period (the ticks between two drops of one spout, read from the spout's drop y, e*z, going from -1 to a drop): 90 in the Cistern, 150 on the Gutter Walk (Hover's room)
    const period = (room, x, feet, ent) => {
      boot(SAVE({ 1: 15 | (1 << 10) | (1 << 15) | (1 << 21) | (1 << 17), 2: 4 | (3 << 3) }));
      let s = S.tp(room, x, feet), prev = s['e' + ent + 'z'], starts = [];
      for (let i = 0; i < 700; i++) { s = S.st(0); const z = s['e' + ent + 'z']; if (prev < 0 && z >= 0) starts.push(i); prev = z; }
      return starts.length >= 3 ? starts[2] - starts[1] : 0;
    };
    const cis = period(13, 140, 120, 1), gut = period(18, 20, 48, 3);
    check(cis === 90 && gut === 150, 'spout: the Cistern spout drips every ' + cis + ' ticks (90 as before), a Gutter Walk spout every ' + gut + ' (150)');
  }

  if (want('alcove')) {
    // Bell Crown's alcove plank (behind the Hush veil, under the ceiling gap to the Belfry): a Romi who falls back onto it from the Belfry gap is never reached by a Paper Kite, however long they wait
    boot(SAVE({ 1: 15 | (1 << 10) | (1 << 15) | (1 << 21), 2: 3 | (3 << 3) }));
    let s = S.tp(7, 140, 16), minhp = s.hp, y0 = s.y;
    for (let i = 0; i < 1200; i++) { s = S.st(0); minhp = Math.min(minhp, s.hp); }
    check(s.room === 7 && (s.y >> 8) < 24 && minhp === s.maxhp, 'alcove: 1200 ticks on the alcove plank cost no heart (room ' + s.room + ', y ' + (s.y >> 8) + ', hearts ' + minhp + '/' + s.maxhp + ')');
  }

  if (want('pot')) {
    // a Rattlepot (kind 8) in the Banner Hall (room 6) is drawn in amber and glow, against the armour's grey; the same pot in the Wine Cellar (room 11) keeps its iron
    const potPx = (room, x, feet) => {
      boot(SAVE({ 1: 15 | (1 << 10) | (1 << 15) | (1 << 21), 2: 3 | (3 << 3) }));
      let s = S.tp(room, x, feet); s = S.idle(30);
      for (let n = 0; n < 5; n++) if (s['e' + n + 'k'] === 8) {
        const px = s['e' + n + 'x'], py = 16 + s['e' + n + 'y'], f = S.fb(); let c = 0;
        for (let y = py - 2; y < py + 12; y++) for (let x2 = px - 2; x2 < px + 12; x2++) if (y >= 16 && y < 144 && x2 >= 0 && x2 < 160 && (f[y * 160 + x2] === 12 || f[y * 160 + x2] === 13)) c++;
        return c;
      }
      return -1;
    };
    const banner = potPx(6, 100, 120), cellar = potPx(11, 100, 120);
    check(banner >= 20 && cellar >= 0 && cellar < 8, 'pot: the Banner Hall pot has ' + banner + ' amber/glow pixels, the Wine Cellar pot ' + cellar);
  }

  if (want('cat')) {
    // the Map Room's creature reads as a sleeping Dustling: far off it blinks its eyes open now and then (pixel 90,133 goes dark for 14 of 160 ticks); near, it sits up as the Dustling puff and its pupils turn toward Romi
    boot(SAVE({ 1: 15 | (1 << 10) | (1 << 15) | (1 << 21), 2: 3 | (3 << 3) }));
    let s = S.tp(9, 10, 120); S.idle(130);
    let open = 0, shut = 0;
    for (let i = 0; i < 330; i++) { S.st(0); const v = S.fb()[133 * 160 + 90]; if (v === 0) open++; else if (v === 4) shut++; }
    check(open >= 20 && open <= 40 && shut >= 250, 'cat: far off the eyes blink open now and then (' + open + ' of 330 ticks open, ' + shut + ' shut)');
    s = S.tp(9, 68, 120); S.idle(6); let f = S.fb();
    const leftPupil = f[131 * 160 + 89] === 0 && f[131 * 160 + 91] !== 0;
    s = S.tp(9, 112, 120); S.idle(6); f = S.fb();
    const rightPupil = f[131 * 160 + 91] === 0 && f[131 * 160 + 89] !== 0;
    check(leftPupil && rightPupil, 'cat: near, the eyes turn to Romi (left of it: ' + leftPupil + ', right of it: ' + rightPupil + ')');
  }

  if (want('text')) {
    // every line that is drawn must fit where it is drawn. The font is 4 px a letter (3 + 1), so a text of n letters is 4n - 1 px wide (the title check in romis_castle_test measures it).
    const lits = (re) => { const o = []; let m; while ((m = re.exec(bundle))) o.push(m[1]); return o; };
    const toasts = lits(/ui_text_band\("([^"]+)", 5,/g).concat(lits(/ui_text_band\(first \? "([^"]+)" : "[^"]+", 5,/g), lits(/ui_text_band\(first \? "[^"]+" : "([^"]+)", 5,/g));      // the two-line toasts too
    const bad = toasts.filter((t) => t.length > 13);
    check(toasts.length >= 30 && bad.length === 0, 'text: all ' + toasts.length + ' HUD toasts are 13 letters at most, between the seventh heart and the crests' + (bad.length ? ' (too long: ' + bad.join(' | ') + ')' : ''));
    const nexts = lits(/hub_text_at\("(NEXT:[^"]+)", 105,/g);
    const wide = nexts.filter((t) => 10 + 4 * t.length - 1 > 150);
    check(nexts.length >= 20 && wide.length === 0, 'text: all ' + nexts.length + ' NEXT lines end inside the pause panel (x 150 at most)' + (wide.length ? ' (too wide: ' + wide.join(' | ') + ')' : ''));
    const roofW = nexts.filter((t) => /WEST ALONG THE ROOF/.test(t)).length, roofE = nexts.filter((t) => /EAST ALONG ROOF TO THE BELFRY/.test(t)).length;
    check(roofW === 1 && roofE === 1, 'text: the roof has a west line and its own east line (' + roofW + ', ' + roofE + ')');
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
    for (let r = 0; r < 22; r++) { S.tp(r, 40, 120); S.idle(2); S.st(64); for (let i = 0; i < 6; i++) { S.st(0); worst = Math.max(worst, S.units[S.units.length - 1]); } S.st(64); }
    check(worst < 28000, 'map: the pause screen with the whole map costs at most ' + worst + ' units a tick over all 22 rooms (limit 28000)');
  }

  if (want('finish')) {
    const sc = () => { S.setSlot(54, 42); S.rawOp = true; const n = S.tick(0); S.rawOp = false; S.setSlot(54, 0); return { score: n[0], lb: n[1], time: n[2], best: n[3] }; };
    // 1. the play time runs: a new game, the intro, 600 ticks of play (10 s), then a pause of 300 ticks that does not count
    S.start(INSTR, { seed: 1, saves: [] }); S.idle(4);
    for (let i = 0; i < 6; i++) { S.st(A); S.idle(40); }
    S.idle(60); check(S.st(0).mode === 1, 'finish: NEW GAME and the intro lead to the castle'); const t0 = sc().time;
    S.idle(600); const t1 = sc().time;
    check(t1 - t0 >= 9 && t1 - t0 <= 11, 'finish: the play time runs, 600 ticks of play are about 10 seconds (' + (t1 - t0) + ')');
    S.st(64); S.idle(300); const t2 = sc().time;
    check(t2 === t1, 'finish: a pause does not run the clock (' + t1 + ' then ' + t2 + ')');
    // 2. the score: 60000 + 3000 starmotes + 4000 dew hearts - 8 a second, at least 1
    const want = (m, h, t) => Math.max(1, 60000 + 3000 * m + 4000 * h - 8 * t);
    for (const [m, h, t] of [[0, 0, 1800], [12, 4, 3600], [5, 1, 5400], [0, 0, 359999], [12, 4, 0]]) {
      let mask = 0; for (let i = 0; i < m; i++) mask |= 1 << i;
      boot(SAVE({ 1: 15 | (1 << 10) | (1 << 15) | (1 << 21) | (1 << 9), 4: (mask << 4) | ((1 << h) - 1), 5: t }));
      S.tp(3, 40, 120); S.idle(2);
      const r = sc();
      check(r.score === want(m, h, t) && r.time >= t, 'finish: score for ' + m + ' stars, ' + h + ' hearts, ' + t + ' s is ' + r.score + ' (want ' + want(m, h, t) + ')');
    }
    // 3. the ending: the card, SELECT opens the board with that score, B closes it, the credits, the next tale, the title; the best time is kept
    boot(SAVE({ 1: 15 | (1 << 10) | (1 << 15) | (1 << 21), 4: (0x7ff << 4) | 3, 5: 4000 }));
    S.tp(3, 40, 120); S.idle(2);
    S.setSlot(54, 41); let s = S.st(0); S.setSlot(54, 0);
    let w = 0; while (s.mode !== 6 && w++ < 80) s = S.st(0);
    check(s.mode === 6 && s.scene === 2, 'finish: the finale leads to the ending scene');
    check(((S.slot(1) >> 9) & 1) === 1 && S.slot(6) >= 4000 && S.slot(6) < 4100, 'finish: the finished bit and the best time are saved (best ' + S.slot(6) + ')');
    s = S.idle(190); s = S.st(A); s = S.idle(200);
    const c1 = sc();
    check(c1.score === want(11, 2, c1.time), 'finish: the card shows the score of the saved time (' + c1.score + ')');
    s = S.st(SE); s = S.idle(3);
    check(s.lbopen === 1 && sc().lb === c1.score, 'finish: SELECT on the card opens the shared scoreboard overlay with the score (' + sc().lb + ')');
    s = S.st(B); s = S.idle(3);
    check(s.lbopen === 0 && s.scene === 2, 'finish: B closes the overlay and the card stays');
    for (let i = 0; i < 2; i++) { s = S.st(A); s = S.idle(60); }
    check(s.mode === 6, 'finish: the credits and the next tale are pages of their own (still the scene after 2 presses of A: mode ' + s.mode + ')');
    s = S.st(A); s = S.idle(60);
    check(s.mode === 0, 'finish: and one more A goes back to the title');
    // a longer second ending does not replace the best time
    S.setSlot(6, 3000); const sl = S.slots();
    boot(sl.map((v, i) => [i, v]).slice(0, 32)); S.tp(3, 40, 120); S.idle(2);
    // 4. the badge on the title: GLOW pixels in the subtitle line for a finished save, FOG for a new one
    const subtitle = (f, col) => { let n = 0; for (let y = 62; y < 71; y++) for (let x = 40; x < 120; x++) if (f[y * 160 + x] === col) n++; return n; };
    boot(SAVE({ 1: 15 | (1 << 10) | (1 << 15) | (1 << 21) | (1 << 9), 6: 3725 })); S.start(INSTR, { seed: 1, saves: SAVE({ 1: 15 | (1 << 10) | (1 << 15) | (1 << 21) | (1 << 9), 6: 3725 }) }); S.idle(30);
    const done = subtitle(S.fb(), 13);
    S.start(INSTR, { seed: 1, saves: SAVE({ 1: 15 | (1 << 10) | (1 << 15) | (1 << 21) }) }); S.idle(30);
    const open = subtitle(S.fb(), 13), fog = subtitle(S.fb(), 5);
    // an old finished save has no best time: the title says BEST: PLAY AGAIN (63 px wide), an unfinished one names the buttons there (UP DOWN: CHOOSE   A: GO, 91 px wide), and a time is never made up
    const bestRow = (f) => { let n = 0, x0 = 999, x1 = 0; for (let y = 134; y < 144; y++) for (let x = 0; x < 160; x++) if (f[y * 160 + x] !== 0 && f[y * 160 + x] === 5) { n++; x0 = Math.min(x0, x); x1 = Math.max(x1, x); } return { n, w: n ? x1 - x0 + 1 : 0 }; };
    const FIN = 15 | (1 << 10) | (1 << 15) | (1 << 21) | (1 << 9);
    S.start(INSTR, { seed: 1, saves: SAVE({ 1: FIN }) }); S.idle(30); const noBest = bestRow(S.fb());
    S.start(INSTR, { seed: 1, saves: SAVE({ 1: FIN, 6: 3725 }) }); S.idle(30); const withBest = bestRow(S.fb());
    S.start(INSTR, { seed: 1, saves: SAVE({ 1: 15 | (1 << 10) | (1 << 15) | (1 << 21) }) }); S.idle(30); const unfinished = bestRow(S.fb());
    check(noBest.w === 63 && withBest.w > 0 && withBest.w !== 63 && unfinished.w === 91, 'finish: an old finished save without a best time says BEST: PLAY AGAIN (' + noBest.w + ' px wide, ' + noBest.n + ' px), one with a time shows the time (' + withBest.w + ' px), an unfinished one names the buttons (' + unfinished.n + ')');
    check(done >= 30 && open === 0 && fog >= 30, 'finish: the finished badge: the title of a lit castle says so in glow (' + done + ' px against ' + open + '), an unfinished one keeps its grey subtitle (' + fog + ' px)');
  }

  if (want('save')) {
    // the new fields of the save are clamped on load: WING_C to its three bits, WING_D to two bits, and three cracks without the Bellmaw bit are two
    const g = () => { S.setSlot(54, 1); S.rawOp = true; const n = S.tick(0); S.rawOp = false; S.setSlot(54, 0); return n; };
    S.start(INSTR, { seed: 1, saves: SAVE({ 24: 0x7fffff7f, 25: 0x7ffffffb }) }); S.idle(2);
    let n = g(); check(n[24] === 15 && n[25] === 3 - 1 + 0 && n[25] === 2, 'save: WING_C is masked to 15 (four toast bits) and three cracks without bit 18 read as two (' + n[24] + ', ' + n[25] + ')');
    S.start(INSTR, { seed: 1, saves: SAVE({ 1: 15 | (1 << 10) | (1 << 18) | (1 << 21), 25: 0x7fffffff }) }); S.idle(2);
    n = g(); check(n[25] === 3, 'save: with the Bellmaw bit three cracks stay (' + n[25] + ')');
    S.start(INSTR, { seed: 1, saves: [] }); S.idle(2); n = g(); check(n[24] === 0 && n[25] === 0, 'save: a new game has no toasts seen and no cracks');
  }

  console.log(fails ? 'romis_castle_polish_test: FAIL (' + fails + ')' : 'romis_castle_polish_test: PASS');
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.error(e.stack || e); process.exit(1); });
