'use strict';
// primer_test.cjs: the practice pieces and the honest cuts, through the console ABI with real button masks and real saves.
// Called by steamworks_test.cjs: primerTests({ check, M, src, root }). Nothing here looks inside the cart except the state dump of abi.cjs.
const fs = require('fs');
const path = require('path');
const ABI = require('./abi.cjs');
const PB = require('./primer_bot.cjs');
const { BTN, MODE } = ABI;
const PZ_ALL = 1073741824, SAVE_MAGIC = 1398036276, OLD_MAGIC = 1398036273;
const GLOW = 13, SLATE = 3, NIGHT = 1;

async function primerTests(ctx) {
  const { check, M, src, root } = ctx;
  const pieces = require(path.join(root, 'console/tests/steamworks_ref/primer.js'));
  const rooms = require(path.join(root, 'console/tests/steamworks_ref/levels.js'));
  const s = new ABI.Sess(M);
  let seed = 4242; const rnd = (n) => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return Math.floor((seed / 0x80000000) * n); };
  const boot = (slots) => { s.clearSaves(); for (const k in slots || {}) s.setSlot(+k, slots[k]); s.boot(src, true); return s.ticks(3, 0); };
  const toTitleItem = (n) => { for (let i = 0; i < n; i++) s.press(BTN.D); return s.press(BTN.A); };         // 0 PLAY, 1 LEVEL SELECT, 2 HOW IT WORKS, 3 SANDBOX
  const fb = () => M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 23040);
  const until = (f, max) => { let n = 0; while (!f() && n < max) { s.tick(0); n++; } return n; };
  const startPiece = (k) => { boot(); toTitleItem(2); for (let i = 0; i < k; i++) s.press(BTN.D); s.press(BTN.A); return s.ticks(40, 0); };
  console.log('5. the practice pieces and the honest cuts');

  // ---- strings: plain ASCII, short
  { const bad = []; for (const P of pieces) for (const t of [P.name, P.line]) { if (!/^[A-Z0-9 .,:!?'+=()-]+$/.test(t)) bad.push(P.id + ': ' + t); }
    check(bad.length === 0, 'primer texts are plain ASCII (' + bad.join('; ') + ')');
    check(pieces.every((P) => P.line.length <= 23 && P.name.length <= 14), 'primer lines are at most 23 letters, names at most 14');
    check(pieces.every((P) => P.before >= 1 && P.before <= rooms.length) && pieces.every((P, i) => i === 0 || P.before >= pieces[i - 1].before), 'every piece sits before a chamber, in the order of the chambers'); }

  // ---- a fresh game starts with the first piece, before chamber 1
  boot(); let st = s.press(BTN.A);
  check(st.mode === MODE.play && st.pz === 0 && st.lv === 0, 'a fresh game: PLAY starts piece 1 (' + pieces[0].id + ') before chamber 1 (pz ' + st.pz + ', lv ' + st.lv + ')');

  // ---- every piece by real buttons: done in 15 seconds at the most, comes back to the list, is marked seen
  for (let k = 0; k < pieces.length; k++) {
    startPiece(k); const P = pieces[k]; const n = PB.play(s, P, {}) + until(() => s.s.pz !== k, 900); st = s.s;
    check(st.pz === -1 && st.mode === MODE.how && (s.slot(47) & (1 << k)) !== 0 && n <= 900, 'piece ' + (k + 1) + ' ' + P.id + ' (before chamber ' + P.before + '): done by hand in ' + (n / 60).toFixed(1) + ' s, back in the list, marked seen');
  }

  // ---- skippable, one at a time and all at once; comes once
  boot(); s.press(BTN.A); s.press(BTN.START); s.press(BTN.D); st = s.press(BTN.A);
  check(st.mode === MODE.play && st.pz === -1 && st.lv === 0 && (s.slot(47) & 1) === 1, 'SKIP THIS PIECE goes on to chamber 1 and marks the piece seen');
  s.press(BTN.START); for (let i = 0; i < 4; i++) s.press(BTN.D); s.press(BTN.A); st = s.press(BTN.A);   // title screen, PLAY again
  check(st.mode === MODE.play && st.pz === -1 && st.lv === 0, 'a skipped piece does not come again');
  boot(); s.press(BTN.A); s.press(BTN.START); s.press(BTN.D); s.press(BTN.D); s.press(BTN.D); st = s.press(BTN.A);
  check(st.mode === MODE.play && st.pz === -1 && (s.slot(47) & PZ_ALL) !== 0, 'SKIP ALL PIECES marks all of them');
  s.press(BTN.START); for (let i = 0; i < 4; i++) s.press(BTN.D); s.press(BTN.A); s.press(BTN.D); s.press(BTN.A); s.press(BTN.R); st = s.press(BTN.A);
  check(st.mode === MODE.play && st.lv === 1 && st.pz === -1, 'after SKIP ALL chamber 2 starts without its piece');
  // a piece comes once: played to the end, then PLAY goes straight to the chamber
  startPiece(0); PB.play(s, pieces[0], {}); until(() => s.s.pz !== 0, 900); s.press(BTN.B); s.press(BTN.U); s.press(BTN.U); st = s.press(BTN.A);
  check(st.mode === MODE.play && st.pz === -1 && st.lv === 0, 'a piece that was played comes once');
  // the title list and the pieces of one chamber in a row (chamber 3 has two)
  boot({ 0: SAVE_MAGIC, 1: 4, 2: 1, 3: 1 }); st = s.press(BTN.A);
  check(st.mode === MODE.play && st.pz === 2 && st.lv === 2, 'chamber 3 starts with its first piece (VALVE)');
  PB.play(s, pieces[2], {}); until(() => s.s.pz !== 2, 900); st = s.s;
  check(st.mode === MODE.play && st.pz === 3 && st.lv === 2, 'after VALVE comes CLAY, still before chamber 3');
  PB.play(s, pieces[3], {}); until(() => s.s.pz !== 3, 900); st = s.s;
  check(st.mode === MODE.play && st.pz === -1 && st.lv === 2, 'after the last piece the chamber itself starts');

  // ---- old saves: a piece only for a chamber that is not solved
  boot({ 0: SAVE_MAGIC, 1: 3, 3: 2 }); toTitleItem(1); s.press(BTN.R); st = s.press(BTN.A);
  check(st.mode === MODE.play && st.lv === 1 && st.pz === -1, 'chamber 2 is solved in this save: no piece before it');
  boot({ 0: SAVE_MAGIC, 1: 3, 3: 2 }); st = s.press(BTN.A);
  check(st.pz === 0 && st.lv === 0, 'chamber 1 is not solved in the same save: its piece comes');
  boot({ 0: OLD_MAGIC, 1: 12, 2: 3, 3: 3, 4: 3 }); s.press(BTN.A); st = s.press(BTN.A);       // the first A closes the one-time note
  check(st.oldStars > 0 && st.pz === 0 && st.lv === 0, 'the old 30-chamber save: its old stars are kept and the pieces come for chambers not solved in the new game');

  // ---- a piece cannot be lost: random buttons, then quiet; it is won, left, or standing fresh again; and the solution still wins
  for (let k = 0; k < pieces.length; k++) {
    startPiece(k);
    for (let i = 0; i < 1500 && s.s.pz === k; i++) { const m = [BTN.L, BTN.R, BTN.U, BTN.D, BTN.A, BTN.B].reduce((a, b) => a | (rnd(5) === 0 ? b : 0), 0); s.tick(rnd(3) === 0 ? 0 : m); }
    let left = s.s.pz !== k; for (let i = 0; i < 1500 && s.s.pz === k; i++) s.tick(0); left = s.s.pz !== k;
    const ok1 = left || s.s.moves === 0 || s.s.won === 1;
    let ok2 = left;
    if (!left) { PB.play(s, pieces[k], {}); until(() => s.s.pz !== k, 900); ok2 = s.s.pz !== k; }
    check(ok1 && ok2, 'piece ' + (k + 1) + ' ' + pieces[k].id + ' cannot be lost: after random buttons it is ' + (left ? 'won or left' : 'standing again') + ' and the solution wins');
  }
  // a random player from the title on, buttons of every kind: nothing breaks, some pieces get done
  boot(); { let modes = new Set(); for (let i = 0; i < 6000; i++) { const m = [BTN.L, BTN.R, BTN.U, BTN.D, BTN.A, BTN.B, BTN.START, BTN.SELECT].reduce((a, b) => a | (rnd(7) === 0 ? b : 0), 0); s.tick(m); modes.add(s.s.mode); }
    check(modes.size >= 2, 'a random player from the title on does not break anything (modes seen: ' + [...modes].join(',') + ', pieces marked seen ' + (s.slot(47) & 0xfff).toString(2) + ')'); }

  // ---- honest cuts (chamber 1 has two cuts)
  const seen = { 47: PZ_ALL };
  const room1 = () => { boot(seen); s.press(BTN.A); return s.ticks(50, 0); };
  st = room1();
  check(st.mode === MODE.play && st.lv === 0 && st.pz === -1 && st.digs === 2 && st.digs0 === 2, 'chamber 1: 2 cuts, the head line knows (digs ' + st.digs + ' of ' + st.digs0 + ')');
  const picks = () => { const f = fb(); return [0, 1, 2, 3].map((k) => f[7 * 160 + 132 + 7 * k] & 15); };
  let p = picks(); check(p[0] === GLOW && p[1] === GLOW && p[2] === NIGHT, 'the head line shows two lit pick marks beside A (pixels ' + p.slice(0, 3).join(',') + ')');
  s.goto(16, 15); s.ticks(60, BTN.A); st = s.s;
  check(st.digs === 1 && st.moves === 1, 'holding A is one cut, not many (cuts left ' + st.digs + ', moves ' + st.moves + ')');
  for (let i = 0; i < 40; i++) s.tick(BTN.A | BTN.L); st = s.s;
  check(st.digs === 1 && st.moves === 1 && st.cx < 16, 'holding A while the frame moves over the other plug does not cut again (cuts left ' + st.digs + ', frame at ' + st.cx + ')');
  s.tick(0); p = picks(); check(p[0] === GLOW && p[1] === SLATE, 'after one cut one pick mark is dim (pixels ' + p.slice(0, 2).join(',') + ')');
  st = s.press(BTN.SELECT); s.tick(0); st = s.s;
  check(st.digs === 2 && st.moves === 0, 'SELECT takes the cut back, the pick mark comes back (cuts left ' + st.digs + ')');
  // no silent refusal: a cut that takes nothing, and a press with none left, both answer
  st = room1(); s.goto(30, 30); st = s.press(BTN.A);
  check(st.toast === 9 && st.digs === 2, 'a press that cuts nothing says so (toast ' + st.toast + ', cuts left ' + st.digs + ')');
  st = room1(); s.goto(6, 15); s.press(BTN.A); s.ticks(20, 0); s.goto(16, 15); s.press(BTN.A); s.ticks(10, 0); s.goto(30, 30); st = s.press(BTN.A);
  check(st.digs === 0 && st.toast === 8, 'a press with no cuts left answers NO CUTS LEFT, SELECT TAKES ONE BACK (toast ' + st.toast + ')');
  p = picks(); check(p[0] === SLATE && p[1] === SLATE, 'with none left both pick marks are dim');
  // aims one cell off still win: chamber 1 and 2 by real buttons
  const winBy = (seq, ox, oy) => { const P = rooms[seq]; const plan = PB.plan(P).map((q) => (q.goto && q.press === 'A' ? { goto: [q.goto[0] + ox, q.goto[1] + oy], press: 'A' } : q)); return plan; };
  const runPlan = (plan) => { for (const q of plan) { if (q.wait !== undefined) { for (let i = 0; i < q.wait; i++) s.tick(0); continue; } s.goto(q.goto[0], q.goto[1]); s.ticks(20, 0); s.tick(BTN[q.press]); s.tick(0); s.ticks(20, 0); } until(() => s.s.mode === MODE.win, 1200); return s.s.mode === MODE.win; };
  for (const [ox, oy] of [[1, 0], [-1, 0], [0, 1], [0, -1], [1, 1]]) { room1(); check(runPlan(winBy(0, ox, oy)), 'chamber 1: the right plug aimed (' + ox + ',' + oy + ') off still wins'); }
  for (const [ox, oy] of [[1, 0], [0, 1], [-1, -1], [1, 1]]) { boot({ 0: SAVE_MAGIC, 1: 3, 47: PZ_ALL }); toTitleItem(1); s.press(BTN.R); s.press(BTN.A); s.ticks(50, 0);
    check(s.s.lv === 1 && runPlan(winBy(1, ox, oy)), 'chamber 2: both plugs aimed (' + ox + ',' + oy + ') off still win'); }
  // chamber 9 (one cut): the cut goes to the plug the frame is on, never to nothing
  // the head line of a piece stays inside the screen
  for (let k = 0; k < pieces.length; k++) { startPiece(k); const f = fb(); let ink = 0; for (let y = 1; y < 13; y++) for (let x = 154; x < 160; x++) if ((f[y * 160 + x] & 15) !== NIGHT) ink++; check(ink === 0, 'piece ' + (k + 1) + ' head line stays inside the screen (' + ink + ' pixels at the right edge)'); }
}
module.exports = { primerTests };
