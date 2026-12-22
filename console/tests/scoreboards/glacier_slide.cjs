'use strict';
// Global Scoreboard on GLACIER SLIDE (market cart, board "main": campaign efficiency, final at each stage clear).
//   score = sum over cleared stages of max(10, 100 - 10 * (best moves - PAR)), at most 4000. Only each stage's own best
//   counts, so gems, B resets and replays add nothing (the cart's `sc` would be farmable: B reloads the stage and the
//   gems come back, sc is kept).
// See console/tests/scoreboards_test.cjs. Every check runs on the real cart and on patched carts (negative controls).
const A = 16, B = 32, START = 64, SELECT = 128;
const L = 1, R = 2, U = 4, D = 8;
const M_TITLE = 0, M_PLAY = 1, M_CLEARED = 2, M_SUMMIT = 3, M_SELECT = 4;
const W = 10, HT = 8;
const ICE = 0, WALL = 1, DRIFT = 2, BEACON = 3, GEM = 4, THIN = 5, HOLE = 6, START_T = 7, BLOCK = 12, PORTAL = 13;
const DIRS = [[-1, 0], [1, 0], [0, -1], [0, 1]];
const DNAME = 'LRUD';
const FIELDS = {
  m: 'm', lv: 'lv', tk: 'tk', mv: 'mv', sc: 'sc', gm: 'gm', op: 'op', hi: 'hi', pau: 'pau', sl: 'sl', fl: 'fl',
  total: 'bm_total()', bm0: 'bm[0]', bm1: 'bm[1]', bm7: 'bm[7]',
};
// the reboot hook: JS sets save slot 40 to 7 (and the other slots), the next tick runs the cart's own boot() again
const REBOOT = 'if (load(40) == 7) { save(40, 0); boot(); }';

// ---- a JS port of the cart's slide rules, as in console/tests/glacier_slide_test.cjs (kept small: paths only)
const inb = (x, y) => x >= 0 && x < W && y >= 0 && y < HT;
const okc = (g, x, y) => inb(x, y) && g[y * W + x] !== WALL && g[y * W + x] !== BLOCK;
function kick(g, bx, by, a, b) {
  let x = bx, y = by;
  for (;;) {
    const nx = x + a, ny = y + b;
    if (!inb(nx, ny)) break;
    const c = g[ny * W + nx];
    if (c === HOLE) { g[y * W + x] = ICE; g[ny * W + nx] = ICE; return true; }
    if (c !== ICE) break;
    g[y * W + x] = ICE; g[ny * W + nx] = BLOCK;
    x = nx; y = ny;
  }
  return x !== bx || y !== by;
}
function otherPortal(g, x, y) {
  for (let i = 0; i < g.length; i++) if (g[i] === PORTAL && i !== y * W + x) return [i % W, Math.floor(i / W)];
  return [x, y];
}
function move(g0, gx, gy, d) {
  const [a, b] = DIRS[d];
  const g = g0.slice();
  const nx = gx + a, ny = gy + b;
  if (inb(nx, ny) && g[ny * W + nx] === BLOCK) {
    if (kick(g, nx, ny, a, b)) return { kind: 'kick', g, x: gx, y: gy, steps: 0 };
    return { kind: 'bump', g: g0, x: gx, y: gy, steps: 0 };
  }
  if (!okc(g, nx, ny)) return { kind: 'bump', g: g0, x: gx, y: gy, steps: 0 };
  let dx = a, dy = b, steps = 0;
  for (;;) {
    steps++;
    if (steps > 2000) return { kind: 'loop', g, x: gx, y: gy, steps };
    if (g[gy * W + gx] === THIN) g[gy * W + gx] = HOLE;
    gx += dx; gy += dy;
    const t = g[gy * W + gx];
    if (t === HOLE) return { kind: 'dead', g, x: gx, y: gy, steps };
    if (t === GEM) g[gy * W + gx] = ICE;
    if (t === BEACON && !g.includes(GEM)) return { kind: 'win', g, x: gx, y: gy, steps };
    if (t === DRIFT) return { kind: 'stop', g, x: gx, y: gy, steps };
    if (t >= 8 && t <= 11) { dx = DIRS[t - 8][0]; dy = DIRS[t - 8][1]; }
    if (t === PORTAL) [gx, gy] = otherPortal(g, gx, gy);
    const ax = gx + dx, ay = gy + dy;
    if (inb(ax, ay) && g[ay * W + ax] === BLOCK) { kick(g, ax, ay, dx, dy); return { kind: 'stop', g, x: gx, y: gy, steps }; }
    if (!okc(g, ax, ay)) return { kind: 'stop', g, x: gx, y: gy, steps };
  }
}
const skey = (x, y, g) => String.fromCharCode(x, y) + String.fromCharCode.apply(null, g);

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  const src = H.readCart(root, 'glacier_slide');

  function arr(name) {
    const m = new RegExp('const\\s+' + name + '\\s*:\\s*i64\\s*\\[(\\d+)\\]\\s*=\\s*\\[([^\\]]*)\\]').exec(src);
    if (!m) throw new Error('no const ' + name);
    return m[2].split(',').map((s) => s.trim()).filter((s) => s.length).map(Number);
  }
  const PAR = arr('PAR'), LV = arr('LV');
  const NS = Number(/const\s+NS\s*:\s*i64\s*=\s*(\d+)/.exec(src)[1]);
  const stageCells = (k) => {
    const cells = [];
    for (let y = 0; y < HT; y++) for (let x = 0; x < W; x++) cells.push(Math.floor(LV[k * HT + y] / 16 ** x) % 16);
    return cells;
  };
  function startOf(k) {
    const g = stageCells(k);
    const i = g.indexOf(START_T);
    if (i >= 0) { g[i] = ICE; return { g, x: i % W, y: Math.floor(i / W) }; }
    return { g, x: 0, y: k === 3 ? 1 : 0 };
  }
  // a winning path of exactly `len` slides for stage k (BFS by layers); len = PAR gives an optimal path
  function pathOf(k, len) {
    const s0 = startOf(k);
    let layer = new Map([[skey(s0.x, s0.y, s0.g), { x: s0.x, y: s0.y, g: s0.g, path: '' }]]);
    for (let d = 0; d < len; d++) {
      const next = new Map();
      for (const st of layer.values()) {
        for (let dir = 0; dir < 4; dir++) {
          const r = move(st.g, st.x, st.y, dir);
          if (r.kind === 'bump' || r.kind === 'dead' || r.kind === 'loop') continue;
          if (r.kind === 'win') { if (d + 1 === len) return st.path + DNAME[dir]; continue; }
          const key = skey(r.x, r.y, r.g);
          if (!next.has(key)) next.set(key, { x: r.x, y: r.y, g: r.g, path: st.path + DNAME[dir] });
        }
      }
      layer = next;
    }
    throw new Error('stage ' + (k + 1) + ': no winning path of ' + len + ' slides');
  }
  // the board score of a set of best-move values (0 = not cleared)
  const stageScore = (k, b) => (b > 0 ? Math.max(10, 100 - 10 * Math.max(0, b - PAR[k])) : 0);
  const totalOf = (bm) => bm.reduce((t, b, k) => t + stageScore(k, b), 0);
  const bmFromSaves = (sv) => {
    const bm = [];
    for (let k = 0; k < NS; k++) bm.push((sv[4 + Math.floor(k / 5)] >> (6 * (k % 5))) & 63);
    return bm;
  };

  const load = (s, online, extra) => H.loadCart(M, Object.assign({ src: s, online, seed: 42, fields: FIELDS, slug: 'glacier_slide' }, extra || {}));
  const noReq = (c) => c.takeRequest().type === 0;
  // a cart booted with the given saves (a fresh instance, so no stale best moves are in memory)
  function booted(s, online, saves) {
    const c = load(s, online, { inject: REBOOT });
    saves.forEach((v, i) => c.setSave(i, v));
    c.setSave(40, 7);
    c.tick(0);
    c.setSave(40, 0);
    return c;
  }
  // from the title to the select screen, then onto stage k (the cursor starts on the continue stage)
  function toStage(c, k) {
    let s = c.run(30, 0);
    s = c.press(START, 12);
    if (s.m !== M_SELECT) s = c.run(1, 0);
    let st = c.tick(0);
    if (st.m !== M_SELECT) throw new Error('the select screen did not open (m=' + st.m + ')');
    const cur = st.op - 1;
    for (let i = 0; i < cur - k; i++) c.press(L, 1);
    c.press(START, 12);
    st = c.tick(0);
    if (st.m !== M_PLAY || st.lv !== k) throw new Error('could not reach stage ' + (k + 1) + ' (m=' + st.m + ' lv=' + st.lv + ')');
    return st;
  }
  // play slides on the current stage, wait for the model's step count after each; returns the last state
  function playPath(c, k, path, from) {
    const s0 = startOf(k);
    let g = s0.g, x = s0.x, y = s0.y, s = null;
    for (const ch of path) {
      const d = DNAME.indexOf(ch);
      const r = move(g, x, y, d);
      c.tick(1 << d);
      s = c.run(3 * r.steps + 8, 0);
      g = r.g; x = r.x; y = r.y;
    }
    return s;
  }
  // a clear leaves the message up; wait for its input guard
  const settle = (c) => c.run(40, 0);
  // from a clear message on to the next stage (START)
  const nextStage = (c) => { settle(c); c.press(START, 12); return c.tick(0); };

  // (a) offline: SELECT opens nothing and queues nothing; in play it is still the stage select; no hint is drawn
  function chkOffline(s0, say) {
    const c = load(s0, false);
    c.run(5, 0);
    let s = c.tick(SELECT);
    say(!s.lb.open && s.m === M_TITLE, 'offline, title: SELECT opens no board');
    say(noReq(c), 'offline, title: SELECT queues no request');
    toStage(c, 0);
    s = c.press(SELECT, 3);
    say(s.m === M_SELECT && !s.lb.open, 'offline, play: SELECT is still the stage select');
    c.press(B, 3);
    playPath(c, 0, pathOf(0, PAR[0]));
    s = settle(c);
    say(s.m === M_CLEARED && s.tk > 20, 'offline: stage 1 cleared at par (m=' + s.m + ')');
    s = c.tick(SELECT);
    say(!s.lb.open && s.m === M_CLEARED, 'offline, clear message: SELECT opens no board');
    say(noReq(c), 'offline, clear message: SELECT queues no request');
    // the hint is drawn online only: the same screen offline and online differs only in the hint rows
    const off = load(s0, false);
    off.run(40, 0);
    const fo = off.fb();
    const on = load(s0, true);
    on.run(40, 0);
    const fn = on.fb();
    let diffRows = new Set();
    for (let i = 0; i < fo.length; i++) if (fo[i] !== fn[i]) diffRows.add(Math.floor(i / 160));
    const rows = [...diffRows];
    say(rows.length > 0 && rows.every((y) => y >= 134 && y <= 142), 'the title hint is drawn online only, on rows 134..142 (rows ' + rows.join(',') + ')');
    say(on.takeRequest().type === 0, 'drawing the hint queues nothing');
  }

  // (b) online, the title: SELECT opens the board (browse) and queues lb_fetch("main"); B closes it; play goes on
  function chkBrowse(s0, say) {
    const c = load(s0, true);
    c.run(5, 0);
    let s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runMode, 'title: SELECT opens the board in browse mode');
    const r = c.takeRequest();
    say(r.type === 1 && r.board === 'main', 'title: SELECT queues lb_fetch("main") (' + JSON.stringify(r) + ')');
    const t0 = s.tk;
    c.setEntries([{ tag: 'ACE', score: 3900 }]);
    c.setStatus(2);
    s = c.run(20, 0);
    say(s.lb.open && s.tk === t0, 'the game is frozen while the board is open');
    s = c.tick(START);
    say(s.lb.open && s.m === M_TITLE, 'START on a browse board does not start the game');
    s = c.tick(A);
    say(s.lb.open && s.m === M_TITLE && noReq(c), 'A on a browse board queues nothing and does not start the game');
    c.tick(0);
    s = c.tick(SELECT);
    say(c.takeRequest().type === 1, 'SELECT on the open board refreshes (queues a fetch)');
    c.setStatus(2);
    s = c.tick(B);
    say(!s.lb.open, 'B closes the board');
    say(noReq(c), 'closing queues nothing');
    s = c.tick(0);
    say(s.tk > t0 && s.m === M_TITLE && !s.lb.open, 'the title plays on after the board closes');
    s = c.press(START, 12);
    s = c.tick(0);
    say(s.m === M_SELECT, 'START opens the stage select after the board');
  }

  // (c) a play segment queues no submit; one submit at the run end, on the right board, with the run's score;
  // reopening queues none; a failed post can be sent again once; a new run clears the latch
  function chkSubmit(s0, say) {
    // a 700-tick scripted segment on stage 1 (d-pad, A, B, START; no SELECT), then a clear
    {
      const c = load(s0, true);
      toStage(c, 0);
      let reqs = 0, openSeen = 0, runOpenInPlay = 0;
      for (let i = 0; i < 700; i++) {
        const mask = [L, R, U, D, A, START, B, 0, R, D][(i * 7 + (i >> 3)) % 10];
        const s = c.tick(i % 5 === 0 ? mask : 0);
        if (c.takeRequest().type !== 0) reqs++;
        if (s.lb.open) openSeen++;
        if (s.m === M_PLAY && s.lb.runOpen) runOpenInPlay++;
      }
      say(reqs === 0 && openSeen === 0, 'a 700-tick play segment with d-pad, A, B and START presses queued no request (' + reqs + ')');
      say(runOpenInPlay === 0, 'the submit latch stays closed while a stage is being played');
    }
    const c = load(s0, true);
    toStage(c, 0);
    let s = c.tick(0);
    say(!s.lb.runOpen, 'a stage in play: the latch is closed');
    playPath(c, 0, pathOf(0, PAR[0]));
    s = settle(c);
    say(s.m === M_CLEARED && s.lb.runOpen && s.lb.runBoard === 0, 'the clear opens the latch on board 0');
    say(s.lb.runScore === 100 && s.total === 100, 'a par clear of stage 1 is worth 100 (' + s.lb.runScore + ')');
    say(noReq(c), 'no request is queued by the clear itself, nor by waiting on the message');
    const score1 = s.lb.runScore;
    s = c.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'SELECT on the clear message opens initials entry');
    let r = c.takeRequest();
    say(r.type === 1 && r.board === 'main', 'opening fetches "main"');
    const tk0 = s.tk;
    c.setEntries([{ tag: 'ACE', score: 3900 }]);
    c.setStatus(2);
    s = c.run(9, 0);
    say(s.tk === tk0 && noReq(c), 'the game is frozen and nothing is queued while the initials are shown');
    s = c.tick(A);
    r = c.takeRequest();
    say(r.type === 2 && r.board === 'main' && r.score === score1 && r.tag === 'EMB', 'A posts exactly the run score to "main" (' + JSON.stringify(r) + ')');
    say(noReq(c), 'exactly one request for one press');
    say(!s.lb.runOpen && s.lb.subWait && s.lb.sent, 'the latch closes when the post is queued');
    c.setMyRank(4); c.setStatus(2);
    s = c.tick(0);
    say(!s.lb.subWait && !s.lb.runOpen, 'a settled post clears the wait and the latch stays closed');
    c.tick(A);
    say(noReq(c), 'pressing A again after the post queues nothing');
    c.tick(B);
    s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runOpen, 'reopening on the same clear message shows browse only');
    r = c.takeRequest();
    say(r.type === 1, 'reopening queues a fetch, not a post');
    c.setStatus(2);
    c.run(10, 0);
    c.tick(A); c.tick(0); c.tick(START);
    say(noReq(c), 'A or START on the reopened board queues nothing (one submit per finished run)');
    c.tick(B);
    // the next stage clears the latch; its own clear opens it again with the new total
    s = c.tick(0);
    s = nextStage(c);
    say(s.m === M_PLAY && s.lv === 1 && !s.lb.runOpen && !s.lb.sent, 'a new stage closes the latch');
    playPath(c, 1, pathOf(1, PAR[1]));
    s = settle(c);
    const score2 = s.lb.runScore;
    say(s.m === M_CLEARED && s.lb.runOpen && score2 === 200, 'the second clear opens the latch with the new total (' + score2 + ')');
    c.tick(SELECT); c.takeRequest(); c.setStatus(2); c.run(9, 0);
    c.tick(A);
    r = c.takeRequest();
    say(r.type === 2 && r.score === score2, 'the second clear posts its own total');
    c.setStatus(3);
    s = c.tick(0);
    say(s.lb.runOpen && s.lb.failed && !s.lb.subWait, 'a failed post opens the latch again');
    c.tick(A);
    r = c.takeRequest();
    say(r.type === 2 && r.score === score2 && r.board === 'main', 'A sends the failed score again (the retry)');
    say(noReq(c), 'the retry is one request');
    c.setStatus(2);
    c.tick(0); c.tick(A);
    say(noReq(c), 'after the retry is accepted, A queues nothing');
  }

  // (d) the metric
  function chkMetric(s0, say) {
    // per-stage best moves round-trip through slots 4..11, and the board score is the formula
    const c = load(s0, true);
    toStage(c, 0);
    playPath(c, 0, pathOf(0, PAR[0] + 2));       // a first clear, two moves over par: 80
    let s = settle(c);
    say(s.m === M_CLEARED && s.lb.runScore === 80 && s.bm0 === PAR[0] + 2, 'a clear 2 moves over par is worth 80 (' + s.lb.runScore + ', best ' + s.bm0 + ')');
    say(c.saves()[4] === PAR[0] + 2 && c.saves().slice(5, 12).every((v) => v === 0), 'the best moves are saved in slot 4 (' + c.saves().slice(4, 12) + ')');
    s = nextStage(c);
    say(s.lv === 1, 'on to stage 2');
    // gem farm: collect a gem, B-reset, repeat; sc piles up, the board score does not
    const p1 = pathOf(1, PAR[1]);
    {
      const s1 = startOf(1);
      let g = s1.g, x = s1.x, y = s1.y, n = 0;
      const gems0 = g.filter((v) => v === GEM).length;
      say(gems0 > 0, 'stage 2 has gems to farm (' + gems0 + ')');
      let farmed = 0;
      for (let round = 0; round < 3; round++) {
        g = s1.g; x = s1.x; y = s1.y;
        let took = 0;
        for (const ch of p1) {
          const d = DNAME.indexOf(ch);
          const r = move(g, x, y, d);
          const had = g.filter((v) => v === GEM).length;
          c.tick(1 << d);
          s = c.run(3 * r.steps + 8, 0);
          g = r.g; x = r.x; y = r.y;
          if (g.filter((v) => v === GEM).length < had) { took++; break; }
        }
        farmed += took;
        s = c.press(B, 3);
        if (s.mv !== 0) throw new Error('B did not reset the stage (mv=' + s.mv + ')');
      }
      say(farmed === 3 && s.sc >= 100 + 45, 'three gem pickups with B resets raised sc to ' + s.sc + ' (farm attempt)');
    }
    playPath(c, 1, p1);
    s = settle(c);
    const scFarm = s.sc;
    say(s.m === M_CLEARED && scFarm > 100 + 45 + 150, 'the farmed stage clears with a score of ' + scFarm + ' in sc');
    say(s.lb.runScore === 180 && s.total === 180, 'the board score ignores gems and resets: 80 + 100 = 180 (' + s.lb.runScore + ')');
    say(s.lb.runScore === totalOf(bmFromSaves(c.saves())), 'the board score equals the formula over the saved best moves');
    // a replay of stage 1 at par raises its own entry (80 -> 100), a worse replay lowers nothing
    c.press(SELECT, 3);        // (online SELECT on the clear message opens the board)
    c.press(B, 3);
    c.press(START, 12);         // stage 3 starts (load_lv(lv + 1))
    s = c.tick(0);
    say(s.lv === 2 && s.m === M_PLAY, 'the third stage starts');
    c.press(SELECT, 3);         // stage select
    s = c.tick(0);
    say(s.m === M_SELECT, 'SELECT in play opens the stage select');
    c.press(L, 1); c.press(L, 1);
    c.press(START, 12);
    s = c.tick(0);
    say(s.m === M_PLAY && s.lv === 0, 'replaying stage 1 (lv=' + s.lv + ')');
    playPath(c, 0, pathOf(0, PAR[0]));
    s = settle(c);
    say(s.bm0 === PAR[0] && s.lb.runScore === 200, 'a par replay of stage 1 raises its entry: total 200 (' + s.lb.runScore + ', best ' + s.bm0 + ')');
    c.press(START, 12);
    c.press(SELECT, 3); c.press(L, 1);
    c.press(START, 12);
    s = c.tick(0);
    say(s.m === M_PLAY && s.lv === 0, 'replaying stage 1 again');
    playPath(c, 0, pathOf(0, PAR[0] + 2));
    s = settle(c);
    say(s.bm0 === PAR[0] && s.lb.runScore === 200 && s.total === 200, 'a worse replay lowers nothing, a par replay adds nothing (' + s.lb.runScore + ')');
    // the saves round-trip: a fresh boot with them has the same total
    const sv = c.saves();
    const c2 = booted(s0, true, sv);
    const s2 = c2.tick(0);
    say(s2.total === 200 && s2.bm0 === PAR[0] && s2.bm1 === PAR[1], 'a reboot with the saved best moves restores the board score (' + s2.total + ')');
  }

  // (e) a 1.1.0 save has no best moves: its par stars count as par, other cleared stages as 10 points, once, at boot
  function chkMigration(s0, say) {
    const op = 8;
    const old = [1485, op, 1, 0];                  // best score, open stages, star bits 1-20, star bits 21-40
    const c = booted(s0, true, old);
    let s = c.tick(0);
    const want = [];
    for (let k = 0; k < NS; k++) want.push(k === 0 ? PAR[0] : (k < op - 1 ? Math.min(63, PAR[k] + 9) : 0));
    const slots = c.saves().slice(4, 12);
    const wantSlots = [];
    for (let j = 0; j < 8; j++) { let v = 0; for (let k = 0; k < 5; k++) v |= want[j * 5 + k] << (6 * k); wantSlots.push(v); }
    say(JSON.stringify(slots) === JSON.stringify(wantSlots), 'boot migration writes the documented slots (' + slots + ' want ' + wantSlots + ')');
    say(s.total === totalOf(want) && s.total === 100 + 6 * 10, 'the migrated total is 100 for the star plus 10 for each other cleared stage (' + s.total + ')');
    say(JSON.stringify(c.saves().slice(0, 4)) === JSON.stringify([1485, 8, 1, 0]), 'slots 0..3 are untouched by the migration');
    // playing on from the migrated save: stage 8 at par gives 100 + 60 + 100
    toStage(c, 7);
    playPath(c, 7, pathOf(7, PAR[7]));
    s = settle(c);
    say(s.m === M_CLEARED && s.lb.runScore === 260, 'stage 8 at par on top of the migrated stages gives 260 (' + s.lb.runScore + ')');
    // a migrated stage replayed at par rises from 10 to 100
    c.press(START, 12);
    c.press(SELECT, 3); for (let i = 0; i < 7; i++) c.press(L, 1);
    c.press(START, 12);
    s = c.tick(0);
    say(s.m === M_PLAY && s.lv === 1, 'replaying migrated stage 2');
    playPath(c, 1, pathOf(1, PAR[1]));
    s = settle(c);
    say(s.lb.runScore === 350, 'replaying a migrated stage at par raises it from 10 to 100 (' + s.lb.runScore + ')');
    // booting again with the migrated slots does not migrate twice (one cart is live at a time: it shares the save memory)
    const total0 = s.total;
    const again = booted(s0, true, [1485, 8, 1, 0].concat(wantSlots));
    say(JSON.stringify(again.saves().slice(4, 12)) === JSON.stringify(wantSlots) && again.tick(0).total === 160, 'a second boot keeps the migrated slots (total ' + again.tick(0).total + ', was ' + total0 + ' before)');
    // a fresh player is not migrated: nothing is written to slots 4..11 until a stage is cleared
    const f = load(s0, true);
    f.run(60, 0);
    say(f.saves().slice(4, 12).every((v) => v === 0) && f.tick(0).total === 0, 'a fresh save writes nothing to slots 4..11');
  }

  H.verify(check, 'offline: SELECT never opens the board, and no hint is drawn', chkOffline, src, [
    { name: 'dropping the lb_available() guard on the title SELECT', patches: ['if(btnp(7)&&lb_available()!=0){lb_ui_open_browse(0);return;}', 'if(btnp(7)){lb_ui_open_browse(0);return;}'] },
    { name: 'dropping the lb_available() guard on the clear-message SELECT', patches: ['if(btnp(7)&&lb_available()!=0){lb_ui_open_run();return;}', 'if(btnp(7)){lb_ui_open_run();return;}'] },
  ]);
  H.verify(check, 'online: SELECT on the title opens the board and fetches main; B closes it', chkBrowse, src, [
    { name: 'removing the title SELECT branch', patches: ['if(btnp(7)&&lb_available()!=0){lb_ui_open_browse(0);return;}', 'if(false){lb_ui_open_browse(0);return;}'] },
    { name: 'letting the game step under the board', patches: ['if(open_now){lb_ui_draw();}return;}', 'if(open_now){lb_ui_draw();}}'] },
  ]);
  H.verify(check, 'one submit per finished run, at the stage clear only, with the retry', chkSubmit, src, [
    { name: 'not closing the latch when the post is queued', patches: ['g_lb_run_open = false;\n                    g_lb_sub_wait = true;', 'g_lb_sub_wait = true;'] },
    { name: 'not reopening the latch after a failed post', patches: ['g_lb_run_open = true;\n        g_lb_sent = false;\n        g_lb_failed = true;', 'g_lb_sent = false;\n        g_lb_failed = true;'] },
    { name: 'calling lb_ui_run_end from the per-tick clear branch', patches: [' draw_msg();\n if((m==2&&tk>20)', ' draw_msg();lb_ui_run_end(bm_total(),0);\n if((m==2&&tk>20)'] },
    { name: 'submitting the best score instead of the campaign total', patches: ['lb_ui_run_end(bm_total(),0);return;', 'lb_ui_run_end(hi+1,0);return;'] },
    { name: 'removing the new-stage latch reset', patches: ['lb_ui_run_begin();lv=n;', 'lv=n;'] },
  ]);
  // (e) the clear message's hint names the board score (the efficiency total, not the stage points the message
  // shows): the same stage-1 clear with and without two other stages already on the board draws different hint
  // strips (y = 110..118)
  function chkEndHint(s0, say) {
    // the module is shared by every loaded cart, so a strip is read right after its screen
    const strip = (online, others, cs) => {
      const saves = [0, 0, 0, 0, others ? ((PAR[1] << 6) | (PAR[2] << 12)) : 0];
      const c = booted(cs || s0, online, saves);
      toStage(c, 0);
      playPath(c, 0, pathOf(0, PAR[0]));
      const s = settle(c);
      return { m: s.m, score: s.lb.runScore, h: H.rectHash(c.fb(), 24, 110, 112, 9) };
    };
    const a = strip(true, false), b = strip(true, true), a2 = strip(true, false);
    say(a.m === M_CLEARED && b.m === M_CLEARED, 'both reach the clear message');
    say(a.score === 100 && b.score === 300, 'the board scores are 100 and 300 (' + a.score + ', ' + b.score + ')');
    say(a.h === a2.h, 'the same clear draws the same hint strip');
    say(a.h !== b.h, 'the hint strip carries the board score (it differs between those two clears)');
    say(strip(false, false).h !== a.h, 'offline the clear message draws no hint');
    // the number is the efficiency total (100 and 300): a reference cart prints it at the same cursor
    const ra = strip(true, false, H.hintRef(src, 100)), rb = strip(true, true, H.hintRef(src, 300));
    say(a.h === ra.h && b.h === rb.h, 'the hint prints the efficiency total (100 and 300)');
  }

  H.verify(check, 'the clear message\'s hint names the board score', chkEndHint, src, [
    { name: 'the plain hint on the clear message', patches: ['{lb_end_hint(110);', '{lb_ui_draw_hint(110);'] },
    { name: 'a wrong number in the hint (g_lb_run_score + 1)', patches: ['text("SEL: BOARD "); num(g_lb_run_score);', 'text("SEL: BOARD "); num(g_lb_run_score + 1);'] },
  ]);
  H.verify(check, 'the metric: efficiency per stage, no gem or reset farming, best only', chkMetric, src, [
    { name: 'using sc as the metric', patches: ['lb_ui_run_end(bm_total(),0);return;', 'lb_ui_run_end(sc,0);return;'] },
    { name: 'letting a worse replay overwrite the best', patches: ['if(bm[lv]==0||mv<bm[lv]){', 'if(true){'] },
    { name: 'never recording the best moves', patches: ['if(bm[lv]==0||mv<bm[lv]){', 'if(false){'] },
  ]);
  H.verify(check, 'migration of a 1.1.0 save: stars count as par, other cleared stages as 10', chkMigration, src, [
    { name: 'no migration at boot', patches: [' if(any!=0){return;}\n', ' if(any>=0){return;}\n'] },
    { name: 'counting every migrated stage as par', patches: ['else if(s<op-1){bm[s]=PAR[s]+9;}', 'else if(s<op-1){bm[s]=PAR[s];}'] },
  ]);
};
