#!/usr/bin/env node
// warmlings_test.cjs <module.js> <REPO> [--tune [seeds] [--raw] [--houses 3,6,8] [--policies greedy,random]]
// Tests of console/carts/warmlings.ember (docs/planning/plan_CART3_WARMLINGS.md section 6). The cart is fed to the
// module from its file with _ec_src_buffer and _ec_load, the way console_abi_test.cjs feeds a cart, so the test works
// before the cart joins the embedded list. A bot plays through the real inputs and checks the cart against its own
// copy of the board rules (2.3). Every section prints `ok <name>` or FAIL; --tune prints the 6.3 win table instead.
'use strict';
const fs = require('fs');
const path = require('path');

const args = process.argv.slice(2);
if (args.length < 2) { console.error('usage: warmlings_test.cjs <module.js> <REPO> [--tune [seeds]]'); process.exit(2); }
const MODULE = path.resolve(args[0]);
const REPO = path.resolve(args[1]);
const TUNE = args.indexOf('--tune') >= 0;
const RAW = args.indexOf('--raw') >= 0;
const CAMPAIGN = args.indexOf('--campaign') >= 0;
const ONLY = args.indexOf('--houses') >= 0 ? args[args.indexOf('--houses') + 1].split(',').map((x) => +x - 1) : null;
const TUNE_SEEDS = TUNE && args[args.indexOf('--tune') + 1] ? +args[args.indexOf('--tune') + 1] : 20;
const CART_PATH = path.join(REPO, 'console', 'carts', 'warmlings.ember');
const SOURCE = fs.readFileSync(CART_PATH, 'utf8');

const N = 8;
const BTN = { LEFT: 1, RIGHT: 2, UP: 4, DOWN: 8, A: 16, B: 32, START: 64, SELECT: 128 };
const WAVE_BUDGET = { ops: 16000, literal: 16000 };
const table = (name) => SOURCE.match(new RegExp('^const ' + name + ': i64\\[10\\] = \\[([^\\]]*)\\];', 'm'))[1].split(',').map(Number);
const GLINT2 = table('LV_GLINT2'), GLINT3 = table('LV_GLINT3');
const GATE_UNITS = 500000;
const constant = (name) => +SOURCE.match(new RegExp('^const ' + name + ': i64 = (\\d+);', 'm'))[1];
const WARM_PER_HOUSE = constant('WARM_PER_HOUSE'), HP_STAR = constant('HP_STAR');

let failures = 0;
function ok(cond, what) { if (!cond) { failures++; console.log('FAIL ' + what); } return cond; }
function note(what) { console.log('ok ' + what); }

function patch(src, name, value) {
  const re = new RegExp('^const ' + name + ': i64 = -?\\d+;$', 'gm');
  const found = src.match(re);
  if (!found || found.length !== 1) throw new Error('pinned line ' + name + ' not found once');
  return src.replace(re, 'const ' + name + ': i64 = ' + value + ';');
}
function patched(src, map) { for (const k of Object.keys(map)) src = patch(src, k, map[k]); return src; }

function fnv1a(bytes) {
  let h = 2166136261 >>> 0;
  for (let i = 0; i < bytes.length; i++) { h ^= bytes[i]; h = Math.imul(h, 16777619) >>> 0; }
  return h >>> 0;
}

async function openModule() {
  const M = await require(MODULE)();
  const enc = new TextEncoder();
  return {
    M,
    load(src, flags) {
      const b = enc.encode(src);
      const p = M._ec_src_buffer(b.length);
      if (!p) return { rc: -1, diag: 'source too large' };
      M.HEAPU8.set(b, p);
      const rc = M._ec_load(b.length, flags);
      return { rc, diag: M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()) };
    },
    tick(mask) { return M._ec_tick(mask); },
    diag() { return M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()); },
    log() { const s = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len()); return s; },
    logClear() { M._ec_log_clear(); },
    fb() { const p = M._ec_framebuffer(); return M.HEAPU8.subarray(p, p + 160 * 144); },
    saves() { const p = M._ec_saves() >> 2; return Array.from(M.HEAP32.slice(p, p + M._ec_save_count())); },
    setSaves(w) { const p = M._ec_saves() >> 2; for (let i = 0; i < M._ec_save_count(); i++) M.HEAP32[p + i] = w[i] | 0; M._ec_saves_dirty(); },
    stat(i) { return M._ec_stat(i); },
  };
}

// ---- the board rules, a second copy (2.2, 2.3) ----
function rules(kinds) {
  const kindOf = (v) => v & 7;
  const mk = (v) => { const k = v & 7; return k >= 1 && k <= kinds ? k : 0; };
  const movable = (v) => mk(v) !== 0;
  function runsAt(b, c) {
    const k = mk(b[c]); if (!k) return 0;
    const x = c % N, y = (c / N) | 0;
    let h = 1; for (let i = x - 1; i >= 0 && mk(b[y * N + i]) === k; i--) h++; for (let i = x + 1; i < N && mk(b[y * N + i]) === k; i++) h++;
    let v = 1; for (let i = y - 1; i >= 0 && mk(b[i * N + x]) === k; i--) v++; for (let i = y + 1; i < N && mk(b[i * N + x]) === k; i++) v++;
    return (h >= 3 ? h : 0) + (v >= 3 ? v : 0);
  }
  function standing(b) { for (let c = 0; c < N * N; c++) if (runsAt(b, c)) return c; return -1; }
  function swapGain(b, a, c) {
    if (!movable(b[a]) || !movable(b[c])) return 0;
    const t = b.slice(); [t[a], t[c]] = [t[c], t[a]];
    return runsAt(t, a) + runsAt(t, c);
  }
  function moves(b) {
    const out = [];
    for (let c = 0; c < N * N; c++) {
      if (c % N < N - 1) { const g = swapGain(b, c, c + 1); if (g) out.push([c, c + 1, g]); }
      if (((c / N) | 0) < N - 1) { const g = swapGain(b, c, c + N); if (g) out.push([c, c + N, g]); }
    }
    return out;
  }
  // the cells of every run of the board after a swap, and whether one reaches or touches a friend
  function feedsFriend(b, a, c) {
    const t = b.slice(); [t[a], t[c]] = [t[c], t[a]];
    const inRun = new Set();
    for (let i = 0; i < N * N; i++) {
      if (!runsAt(t, i)) continue;
      const k = mk(t[i]), x = i % N, y = (i / N) | 0;
      let h = 1; for (let j = x - 1; j >= 0 && mk(t[y * N + j]) === k; j--) h++; for (let j = x + 1; j < N && mk(t[y * N + j]) === k; j++) h++;
      if (h >= 3) { let j = x; while (j > 0 && mk(t[y * N + j - 1]) === k) j--; for (; j < N && mk(t[y * N + j]) === k; j++) inRun.add(y * N + j); }
      let vv = 1; for (let j = y - 1; j >= 0 && mk(t[j * N + x]) === k; j--) vv++; for (let j = y + 1; j < N && mk(t[j * N + x]) === k; j++) vv++;
      if (vv >= 3) { let j = y; while (j > 0 && mk(t[(j - 1) * N + x]) === k) j--; for (; j < N && mk(t[j * N + x]) === k; j++) inRun.add(j * N + x); }
    }
    for (let i = 0; i < N * N; i++) {
      if ((t[i] >> 5) === 0 || mk(t[i]) === 0) continue;
      const x = i % N, y = (i / N) | 0;
      if (inRun.has(i) || (x > 0 && inRun.has(i - 1)) || (x < N - 1 && inRun.has(i + 1)) || (y > 0 && inRun.has(i - N)) || (y < N - 1 && inRun.has(i + N))) return true;
    }
    return false;
  }
  return { kindOf, mk, movable, runsAt, standing, swapGain, moves, feedsFriend };
}

function decodeBoard(lines, offset) {
  const b = new Array(N * N).fill(0), l = new Array(N * N).fill(0);
  for (let y = 0; y < N; y++) {
    let v = BigInt(lines[offset + y]);
    for (let x = 0; x < N; x++) { b[y * N + x] = Number(v % 128n); v /= 128n; }
    let w = BigInt(lines[offset + N + y]);
    for (let x = 0; x < N; x++) { l[y * N + x] = Number(w % 256n); w /= 256n; }
  }
  return { b, l };
}

// the street's friends and which house a trace belongs to are known from START_HOUSE
const HOUSE_KINDS = 5;
const SETTLE_LINES = 23;
const END_LINES = 7;

// one bot run: plays `ticks` ticks (or until `stopAfterEnds` houses ended) with a policy and checks the invariants
async function play(E, src, opt) {
  E.M._ec_set_limits(1000000, 10000000, 256);
  E.M._ec_set_seed(opt.seed);
  if (!opt.keepSaves) E.setSaves(new Array(64).fill(0));
  const r = E.load(src, 1);
  if (r.rc !== 0 || r.diag) return { fails: ['load rc=' + r.rc + ' ' + r.diag.slice(0, 200)], ends: [], settles: 0, stirs: 0, swaps: 0, bad: 0, peak: 0, sum: 0, ticks: 0, fnv: {}, scores: [], ms: 0, worstMs: 0, specials: 0, friendsFed: 0 };
  const R = rules(HOUSE_KINDS);
  let rs = (opt.botSeed >>> 0) || 1;
  const rand = (n) => { rs = (Math.imul(rs, 1664525) + 1013904223) >>> 0; return (rs >>> 8) % n; };
  const res = { fails: [], ends: [], settles: 0, stirs: 0, swaps: 0, bad: 0, peak: 0, peakSettle: false, sum: 0, ticks: 0, fnv: {}, scores: [], ms: 0, worstMs: 0, specials: 0, friendsFed: 0 };
  const fail = (m) => { if (res.fails.length < 12) res.fails.push(m); };
  let lines = [], last = null, prev = null, stirFrom = null, afterEnd = false;
  const zeros = (n) => new Array(n).fill(0);
  let queue = [].concat(zeros(29), [BTN.START], zeros(29), [BTN.A], zeros(29), [BTN.A], [0]);
  const maxTicks = opt.ticks;
  for (let t = 1; t <= maxTicks; t++) {
    if (!queue.length && afterEnd) queue = [BTN.A].concat(zeros(9));
    const mask = queue.length ? queue.shift() : 0;
    const a0 = process.hrtime.bigint();
    const rc = E.tick(mask);
    const ms = Number(process.hrtime.bigint() - a0) / 1e6;
    res.ms += ms; if (ms > res.worstMs) res.worstMs = ms;
    res.ticks = t;
    if (rc !== 0) { fail('tick ' + t + ' rc=' + rc + ' ' + E.diag().slice(0, 300)); break; }
    const u = E.stat(1);
    res.sum += u; if (u > res.peak) res.peak = u;
    const log = E.log();
    if (log) { E.logClear(); for (const l of log.split('\n')) if (l) lines.push(l); if (log.includes('[log full]')) fail('log full at ' + t); }
    let settledNow = false;
    while (lines.length && lines[0] !== 'S' && lines[0] !== 'R' && lines[0] !== 'E') lines.shift();
    while (lines.length && (lines[0] === 'S' || lines[0] === 'R' || lines[0] === 'E')) {
      const tag = lines[0];
      const need = tag === 'E' ? END_LINES : SETTLE_LINES;
      if (lines.length < need) break;
      const blk = lines.splice(0, need);
      if (tag === 'E') {
        res.ends.push({ won: +blk[1], glints: +blk[2], score: +blk[3], buttons: +blk[4], movesLeft: +blk[5], house: +blk[6] });
        last = null; prev = null; queue = []; stirFrom = null; afterEnd = true;
        if (res.ends.length >= (opt.stopAfterEnds || 1e9)) { res.ticks = t; return finish(res); }
        continue;
      }
      settledNow = true;
      afterEnd = false;
      const score = +blk[1], movesLeft = +blk[2], g1 = +blk[3], g2 = +blk[4];
      const { b, l } = decodeBoard(blk, 5);
      const cur = +blk[5 + 2 * N], hint = +blk[6 + 2 * N];
      if (tag === 'R') {
        res.stirs++;
        if (R.moves(b).length) fail('stir at ' + t + ' on a board with moves');
        stirFrom = { b, l };
        continue;
      }
      res.settles++;
      res.scores.push(score);
      const st = R.standing(b);
      if (st >= 0) fail('standing run at cell ' + st + ' after settle ' + res.settles + ' (tick ' + t + ')');
      const mv = R.moves(b);
      if (!mv.length) fail('settled board without a move at ' + t);
      const ha = Math.floor(hint / 64), hb = hint % 64;
      if (hint < 0 || !R.swapGain(b, ha, hb) || !((hb - ha === 1 && ha % N < N - 1) || hb - ha === N)) fail('bad hint ' + hint + ' at ' + t);
      if (stirFrom) {
        const keep = (x) => x.b.filter((v) => v >= 8 || (v & 7) === 7).sort((p, q) => p - q).join();
        if (keep(stirFrom) !== keep({ b, l })) fail('a stir changed friends, specials or fixed pieces at ' + t);
        if (stirFrom.l.join() !== l.join()) fail('a stir changed the cells at ' + t);
        for (let c = 0; c < N * N; c++) if ((stirFrom.b[c] & 7) === 7 && b[c] !== stirFrom.b[c]) fail('a fixed piece moved in a stir at ' + t);
        stirFrom = null;
      }
      if (prev) {
        if (score < prev.score) fail('score went down at ' + t);
        if (g1 > prev.g1 || g2 > prev.g2) fail('a goal count rose at ' + t);
        const friends = (x) => x.b.filter((v) => v >= 32 && (v & 7) !== 7).length;
        if (friends({ b }) < friends(prev) - 0) fail('a friend vanished at ' + t);
        if (last && last.bad) {
          if (score !== prev.score || b.join() !== prev.b.join() || movesLeft !== prev.moves) fail('a swap with no match changed the board at ' + t);
        } else if (last) {
          if (movesLeft !== prev.moves - 1) fail('moves left fell by ' + (prev.moves - movesLeft) + ' at ' + t);
          if (score === prev.score) fail('a matching swap scored nothing at ' + t);
        }
      }
      for (const v of b) if (v >= 8 && v < 32 && (v & 7) !== 7) { res.specials++; break; }
      prev = { b, score, g1, g2, moves: movesLeft };
      // choose the next action
      const bad = rand(100) < (opt.badPct || 0);
      let a, c;
      if (bad) {
        const cand = [];
        for (let i = 0; i < N * N; i++) {
          if (i % N < N - 1 && R.movable(b[i]) && R.movable(b[i + 1]) && !R.swapGain(b, i, i + 1)) cand.push([i, i + 1]);
          if (((i / N) | 0) < N - 1 && R.movable(b[i]) && R.movable(b[i + N]) && !R.swapGain(b, i, i + N)) cand.push([i, i + N]);
        }
        if (!cand.length) { last = null; continue; }
        [a, c] = cand[rand(cand.length)];
        res.bad++;
      } else if (opt.policy === 'random') {
        [a, c] = mv[rand(mv.length)];
      } else {
        const feeders = opt.policy === 'feeder' ? mv.filter((m) => R.feedsFriend(b, m[0], m[1])) : [];
        if (feeders.length) { [a, c] = feeders[rand(feeders.length)]; res.friendsFed++; }
        else {
          mv.sort((p, q) => q[2] - p[2]);
          const pick = rand(100) < 85 ? mv.filter((m) => m[2] === mv[0][2]) : mv;
          [a, c] = pick[rand(pick.length)];
        }
      }
      if (rand(2)) [a, c] = [c, a];
      last = { bad };
      res.swaps++;
      let cx = cur % N, cy = Math.floor(cur / N);
      const tx = a % N, ty = Math.floor(a / N);
      const steps = (from, to) => { const f = (to - from + N) % N; return f <= N - f ? [f, 1] : [N - f, -1]; };
      const [nx, dx] = steps(cx, tx), [ny, dy] = steps(cy, ty);
      const q = [BTN.B, 0];
      for (let i = 0; i < nx; i++) q.push(dx > 0 ? BTN.RIGHT : BTN.LEFT, 0);
      for (let i = 0; i < ny; i++) q.push(dy > 0 ? BTN.DOWN : BTN.UP, 0);
      q.push(BTN.A, 0);
      const d = c - a;
      q.push(d === 1 ? BTN.RIGHT : d === -1 ? BTN.LEFT : d === N ? BTN.DOWN : BTN.UP, 0);
      queue = q;
    }
    if (settledNow && u > (res.settleMax || 0)) res.settleMax = u;
    if (t % 6000 === 0) res.fnv[t] = fnv1a(E.fb()).toString(16);
  }
  return finish(res);
  function finish(x) { x.maxScore = x.scores.length ? x.scores[x.scores.length - 1] : 0; return x; }
}

async function main() {
  const E = await openModule();

  // ---- 1. compile ----
  {
    const r = E.load(SOURCE, 1);
    ok(r.rc === 0 && r.diag === '', 'compile: rc ' + r.rc + ' diag ' + JSON.stringify(r.diag.slice(0, 200)));
    const ops = E.stat(14), lit = E.stat(15);
    ok(ops <= WAVE_BUDGET.ops && lit <= WAVE_BUDGET.literal, 'budget: ' + ops + ' ops, ' + lit + ' literal bytes (limit ' + WAVE_BUDGET.ops + ' / ' + WAVE_BUDGET.literal + ')');
    const bloated = E.load(SOURCE + '\n// ' + 'x'.repeat(100000) + '\n', 1);
    ok(bloated.rc === 0 && E.stat(14) === ops && E.stat(15) === lit, 'a 100,000 byte comment changes neither figure');
    note('compile: ' + ops + ' ops, ' + lit + ' literal bytes');
  }

  // ---- 2. originality and ASCII ----
  {
    const bad = /candy|crush|bejewell?ed|bejewled|popcap|saga|sugar|tiffi|odus|striped|wrapped|hypercube|supernova|jelly|licorice|frosting|delicious|divine|tasty|excellent|awesome|spectacular|extraordinary|unbelievable|colou?r bomb|flame gem|star gem/i;
    const lines = SOURCE.split('\n');
    const hits = lines.map((l, i) => bad.test(l) ? (i + 1) + ': ' + l.trim() : null).filter(Boolean);
    ok(hits.length === 0, 'originality: ' + hits.join(' | '));
    ok(/^[\x00-\x7f]*$/.test(SOURCE) && !SOURCE.includes('\r'), 'ASCII with LF line endings');
    note('originality and ASCII');
  }

  if (TUNE) { await tune(E); return; }
  if (CAMPAIGN) { await campaign(E); return; }

  // ---- 3. the bot, house by house ----
  const SEEDS = 0xC0FFEE;
  let anyEnds = 0;
  const houseStats = [];
  for (const h of [0, 2, 3, 4, 5, 6, 7, 8, 9]) {
    const src = patched(SOURCE, { BOT_TRACE: 1, START_HOUSE: h });
    const r = await play(E, src, { seed: SEEDS + h, botSeed: 77 + h, ticks: 9000, badPct: 8, policy: 'greedy' });
    houseStats.push(r);
    anyEnds += r.ends.length;
    ok(r.fails.length === 0, 'house ' + (h + 1) + ' bot: ' + r.fails.join(' | '));
    ok(r.settles > 20 && r.swaps > 20, 'house ' + (h + 1) + ' bot played: ' + r.settles + ' settles');
    for (const e of r.ends) {
      if (e.won) ok(e.glints === (e.score >= GLINT3[e.house] ? 3 : e.score >= GLINT2[e.house] ? 2 : 1), 'house ' + (e.house + 1) + ' Glints ' + e.glints + ' for score ' + e.score);
      else ok(e.glints === 0, 'house ' + (e.house + 1) + ' a loss has no Glints');
    }
  }
  ok(anyEnds > 0, 'the bot finished at least one house: ' + anyEnds);
  note('bot: nine houses, ' + houseStats.reduce((a, r) => a + r.settles, 0) + ' settles, ' + anyEnds + ' houses ended');

  // ---- 4. stirs ----
  {
    const src = patched(SOURCE, { BOT_TRACE: 1, DEAD_EVERY: 5, START_HOUSE: 2 });
    const r = await play(E, src, { seed: SEEDS, botSeed: 5, ticks: 9000, badPct: 0, policy: 'greedy' });
    ok(r.fails.length === 0, 'stir run: ' + r.fails.join(' | '));
    ok(r.stirs >= 8, 'stir run stirred ' + r.stirs + ' times');
    note('stirs: ' + r.stirs);
  }

  // ---- 5. budgets and determinism ----
  {
    const src = patched(SOURCE, { BOT_TRACE: 1, START_HOUSE: 6 });
    const a = await play(E, src, { seed: SEEDS, botSeed: 9, ticks: 12000, badPct: 8, policy: 'greedy' });
    const b = await play(E, src, { seed: SEEDS, botSeed: 9, ticks: 12000, badPct: 8, policy: 'greedy' });
    ok(a.fails.length === 0, 'long run: ' + a.fails.join(' | '));
    ok(a.settles > 100 && b.settles === a.settles, 'long run played: ' + a.settles + ' and ' + b.settles + ' settles');
    ok(JSON.stringify(a.fnv) === JSON.stringify(b.fnv) && a.scores.join() === b.scores.join(), 'two runs with one seed give the same frames and scores');
    ok(a.peak <= GATE_UNITS, 'peak units ' + a.peak + ' (gate ' + GATE_UNITS + ')');
    note('frame hashes ' + JSON.stringify(a.fnv));
    note('units: mean ' + Math.round(a.sum / a.ticks) + ', peak ' + a.peak + ' (targets 40000 / 250000); ms/tick mean ' + (a.ms / a.ticks).toFixed(2) + ' worst ' + a.worstMs.toFixed(1));
  }

  // ---- 6. saves (2.6, 6.4) ----
  {
    const WL = 1464598528 + 1;
    const sum = (w) => { let c = 0; for (let i = 0; i < 26; i++) c = (c * 31 + w[i]) & 0x7fffffff; return c; };
    const newGame = (salt) => { const w = new Array(64).fill(0); w[0] = WL; w[1] = 1 * 64 + 15 * 65536; w[7] = 10; w[25] = salt * 33554432; w[63] = sum(w); return w; };
    const decode = (w) => {
      const gl = []; for (let h = 0; h < 40; h++) gl.push((w[2 + Math.floor(h / 15)] >> (2 * (h % 15))) & 3);
      const man = []; for (let i = 0; i < 3; i++) { const m = (w[19] >> (10 * i)) & 1023; man.push({ wrap: m & 7, warm: m >> 3 }); }
      return { serial: (w[25] >> 5) & 1048575, cleared: w[1] & 63, friends: (w[1] >> 6) & 63, gl, buttons: w[5], hp: [0, 1, 2, 3, 4, 5].map((f) => w[7 + f] & 4095), man, checksum: w[63] === sum(w) };
    };
    const E2 = E;
    E2.M._ec_set_limits(1000000, 10000000, 256);
    E2.M._ec_set_seed(0xC0FFEE);
    E2.setSaves(new Array(64).fill(0));
    const cold = E2.load(patched(SOURCE, { BOT_TRACE: 1 }), 1);
    ok(cold.rc === 0, 'saves: cold load');
    for (let t = 1; t <= 70; t++) { const rc = E2.tick(t === 30 ? BTN.START : 0); if (rc !== 0) { ok(false, 'saves: tick ' + t + ' rc ' + rc + ' ' + E2.diag().slice(0, 200)); break; } }
    const words = E2.saves();
    const want = newGame(words[25] >>> 25);
    ok(JSON.stringify(words) === JSON.stringify(want), 'saves: a new game writes the pinned words: ' + JSON.stringify(words.map((v, i) => v !== want[i] ? i + ':' + v + '/' + want[i] : null).filter(Boolean)));
    ok(words.slice(26, 63).every((v) => v === 0), 'saves: slots 26..62 are never written');

    const house = 2;
    const r = await play(E, patched(SOURCE, { BOT_TRACE: 1, START_HOUSE: house }), { seed: 4242, botSeed: 3, ticks: 9000, badPct: 0, policy: 'greedy', stopAfterEnds: 1 });
    ok(r.fails.length === 0 && r.ends.length === 1, 'saves: a house played: ' + r.fails.join(' | '));
    const w2 = E.saves();
    const d = decode(w2);
    ok(d.checksum, 'saves: slot 63 holds the checksum of slots 0..25');
    ok(d.cleared === house + (r.ends[0].won ? 1 : 0), 'saves: houses cleared ' + d.cleared);
    for (let h = 0; h < house; h++) ok(d.gl[h] === 1, 'saves: house ' + (h + 1) + ' starts with 1 Glint');
    ok(d.gl[house] === r.ends[0].glints, 'saves: Glints ' + d.gl[house] + ' agree with the trace ' + r.ends[0].glints);
    ok(d.buttons >= r.ends[0].buttons, 'saves: Buttons ' + d.buttons + ' cover the ' + r.ends[0].buttons + ' of the house');
    if (r.ends[0].won) {
      ok(d.man[0].wrap === r.ends[0].glints, 'saves: the Parcel of the house is on the mantel');
      ok(d.man[0].warm >= WARM_PER_HOUSE, 'saves: the Parcel carries the warmth of the house: ' + d.man[0].warm);
      ok(d.hp[0] >= 10 + r.ends[0].movesLeft + HP_STAR, 'saves: Pip has the hugs and the Star of the night: ' + d.hp[0] + ' for ' + r.ends[0].movesLeft + ' hugs');
    }
    ok(w2.slice(26, 63).every((v) => v === 0), 'saves: slots 26..62 are still 0');

    E.M._ec_reset();
    E.tick(0);
    const reloaded = E.log().split('\n');
    const at = reloaded.indexOf('L');
    ok(at >= 0 && +reloaded[at + 1] === d.gl.filter((g) => g > 0).length && +reloaded[at + 2] === d.buttons && +reloaded[at + 3] === (d.friends | 1) && +reloaded[at + 4] === d.man[0].wrap,
      'saves: _ec_reset keeps the words and the next @entry reads the same lane, Buttons, friends and front Parcel: ' + JSON.stringify(reloaded.slice(0, 6)));
    ok(JSON.stringify(E.saves()) === JSON.stringify(w2), 'saves: a reload writes nothing new');
    E.logClear();

    const flip = (slot, bit) => { const w = E.saves(); w[slot] ^= 1 << bit; E.setSaves(w); E.M._ec_reset(); E.tick(0); const l = E.log(); E.logClear(); return l; };
    ok(/save: not readable, starting new/.test(flip(5, 3)), 'saves: one flipped bit in slot 5 starts a new game');
    E.setSaves(w2);
    ok(!/save: not readable/.test(flip(40, 2)) , 'saves: a flipped bit in a slot above 25 changes nothing');
    note('saves: pinned new game, Glints, Buttons, mantel, checksum, restore, corruption');
  }

  // ---- 6b. held directions: a swap's own press never moves the cursor again; a press made during the cascade counts once ----
  {
    const R = rules(HOUSE_KINDS);
    const cursorCells = () => {
      const fb = E.fb(), hit = [];
      for (let c = 0; c < N * N; c++) { const v = fb[(24 + ((c / N) | 0) * 12) * 160 + 4 + (c % N) * 12]; if (v === 6 || v === 7) hit.push(c); }
      return hit;
    };
    const attempt = (seed, mode) => {
      E.M._ec_set_limits(1000000, 10000000, 256);
      E.M._ec_set_seed(seed);
      E.setSaves(new Array(64).fill(0));
      E.load(patched(SOURCE, { BOT_TRACE: 1, START_HOUSE: 0 }), 1);
      const lines = [];
      const pump = (mask) => { E.tick(mask); const l = E.log(); if (l) { E.logClear(); for (const x of l.split('\n')) if (x) lines.push(x); } };
      for (let t = 1; t <= 91; t++) pump(t === 30 ? BTN.START : (t === 60 || t === 90) ? BTN.A : 0);
      for (let t = 0; t < 400 && !(lines.length >= SETTLE_LINES && lines[0] === 'S'); t++) pump(0);
      if (lines.length < SETTLE_LINES) return null;
      const blk = lines.splice(0, SETTLE_LINES);
      const { b } = decodeBoard(blk, 5);
      const cur = +blk[5 + 2 * N];
      const mv = R.moves(b).filter((m) => m[1] - m[0] === 1 && m[0] % N >= 1 && m[0] % N <= 4);
      if (!mv.length) return null;
      const [a, c] = mv[0];
      const steps = (from, to) => { const f = (to - from + N) % N; return f <= N - f ? [f, 1] : [N - f, -1]; };
      const [nx, dx] = steps(cur % N, a % N), [ny, dy] = steps(Math.floor(cur / N), Math.floor(a / N));
      const q = [BTN.B, 0];
      for (let i = 0; i < nx; i++) q.push(dx > 0 ? BTN.RIGHT : BTN.LEFT, 0);
      for (let i = 0; i < ny; i++) q.push(dy > 0 ? BTN.DOWN : BTN.UP, 0);
      q.push(BTN.A, 0);
      for (const m of q) pump(m);
      lines.length = 0;
      pump(BTN.RIGHT);
      let settled = -1;
      for (let t = 1; t < 900 && settled < 0; t++) {
        const held = mode === 'held' ? BTN.RIGHT : (t >= 20 ? BTN.RIGHT : 0);
        pump(held);
        if (lines.length >= SETTLE_LINES && lines[0] === 'S') settled = t;
      }
      if (settled < 0 || settled < 24) return null;
      for (let t = 0; t < 8; t++) pump(BTN.RIGHT);
      return { cells: cursorCells(), swapped: c, settled };
    };
    for (const mode of ['held', 'repressed']) {
      let r = null;
      for (let seed = 11; seed < 40 && !r; seed++) r = attempt(seed, mode);
      ok(!!r, 'held: a seed with a swap and a long enough cascade (' + mode + ')');
      if (!r) continue;
      const want = mode === 'held' ? r.swapped : r.swapped + 1;
      ok(r.cells.length === 1 && r.cells[0] === want, 'held (' + mode + '): the cursor is at cell ' + want + ', found ' + JSON.stringify(r.cells) + ' after the board settled at +' + r.settled);
    }
    note('held directions');
  }

  // ---- 6c. a resting kindling is drawn as a kindling, not as the BELLOWS badge (SPARK chevrons) ----
  {
    E.M._ec_set_limits(1000000, 10000000, 256);
    E.M._ec_set_seed(21);
    E.setSaves(new Array(64).fill(0));
    E.load(patched(SOURCE, { BOT_TRACE: 1, START_HOUSE: 4 }), 1);
    const lines = [];
    const pump = (mask) => { E.tick(mask); const l = E.log(); if (l) { E.logClear(); for (const x of l.split('\n')) if (x) lines.push(x); } };
    for (let t = 1; t <= 91; t++) pump(t === 30 ? BTN.START : (t === 60 || t === 90) ? BTN.A : 0);
    for (let t = 0; t < 400 && !(lines.length >= SETTLE_LINES && lines[0] === 'S'); t++) pump(0);
    ok(lines.length >= SETTLE_LINES, 'kindlings: house 5 settled');
    const { b } = decodeBoard(lines.splice(0, SETTLE_LINES), 5);
    const kindlings = [];
    for (let c = 0; c < N * N; c++) if (b[c] === 7) kindlings.push(c);
    ok(kindlings.length >= 2, 'kindlings: house 5 has kindlings on its resting board: ' + kindlings.length);
    const fb = E.fb();
    for (const c of kindlings) {
      const x0 = 4 + (c % N) * 12, y0 = 24 + ((c / N) | 0) * 12;
      const seen = new Set();
      for (let y = y0; y < y0 + 12; y++) for (let x = x0; x < x0 + 12; x++) seen.add(fb[y * 160 + x]);
      ok(!seen.has(14) && seen.has(5), 'kindlings: cell ' + c + ' shows the bundle (FOG string, no SPARK chevrons): ' + Array.from(seen).join());
    }
    note('kindlings drawn at rest');
  }

  // ---- 7. music: the static rules of music_kit_test's shipped_carts section (plan 6.2 item 9); its lifecycle comparison needs the embedded module ----
  {
    const vm = require('vm');
    const ctx = vm.createContext({ window: {}, console });
    for (const f of ['ide_lex.js', 'music_kit.js']) vm.runInContext(fs.readFileSync(path.join(REPO, 'web', 'console', f), 'utf8'), ctx, { filename: f });
    const Music = ctx.window.EP.Music;
    ok(!/\bmusic_pos\b/.test(SOURCE.replace(/\/\/[^\n]*/g, '')), 'music: the cart never reads music_pos()');
    const pauses = SOURCE.replace(/\/\/[^\n]*/g, '').match(/\bmusic_pause\([^)]*\)/g) || [];
    ok(pauses.length > 0 && pauses.every((c) => /^music_pause\([01]\)$/.test(c)), 'music: every music_pause call has a literal 0 or 1, the form music_kit_test traces: ' + pauses.join(' '));
    const blocks = Music.findBlocks(SOURCE);
    ok(blocks.length === 3, 'music: three tune blocks, found ' + blocks.length);
    for (const b of blocks) {
      const text = SOURCE.slice(b.start, b.end);
      const parsed = Music.parse(text.replace(/\n$/, ''));
      ok(!parsed.error && Music.print(parsed.tune, null) === text.replace(/\n?$/, '\n'), 'music: block ' + b.name + ' is exactly what the Music panel writes' + (parsed.error ? ' (' + JSON.stringify(parsed.error) + ')' : ''));
      ok(new RegExp('\\btune_' + b.name + '\\(\\);').test(SOURCE.replace(/\/\/[^\n]*/g, '')), 'music: ' + b.name + ' is called');
    }
    const outside = [];
    const re = /\bmusic\(/g;
    for (let m; (m = re.exec(SOURCE));) {
      const inBlock = blocks.some((b) => m.index >= b.start && m.index < b.end);
      const lineStart = SOURCE.lastIndexOf('\n', m.index) + 1;
      if (!inBlock || SOURCE.slice(lineStart, m.index).trim() !== '') outside.push(m.index);
    }
    ok(outside.length === 0, 'music: music( only as a statement inside a tune block');
    note('music: three tunes, rules of the shipped carts');
  }

  // ---- 8. hot swap ----
  {
    const r0 = E.load(SOURCE, 1);
    ok(r0.rc === 0, 'cold load');
    for (let i = 0; i < 200; i++) E.tick(0);
    const f0 = E.stat(0);
    const same = E.load(SOURCE, 0);
    ok(same.rc === 1, 'identical hot swap returns 1, got ' + same.rc);
    ok(E.stat(0) === f0, 'the frame counter is kept by a hot swap: ' + f0 + ' then ' + E.stat(0));
    for (let i = 0; i < 20; i++) E.tick(0);
    ok(E.diag() === '' && E.stat(0) === f0 + 20, 'ticking after a hot swap');
    const tuned = E.load(patched(SOURCE, { END_HOLD: 77 }), 0);
    ok(tuned.rc === 1 && tuned.diag === '', 'a changed tuning const hot swaps in place: rc ' + tuned.rc);
    ok(E.stat(0) === f0 + 20, 'the frame counter survives the tuning swap');
    note('hot swap at frame ' + f0);
  }

  console.log(failures ? 'warmlings_test: FAIL (' + failures + ' failures)' : 'warmlings_test: PASS');
  process.exit(failures ? 1 : 0);
}

// ---- 6.3: whole campaigns (houses 1 to 10 in a row, one save): Parcels opened and hearts per 12 houses ----
async function campaign(E) {
  const seeds = args[args.indexOf('--campaign') + 1] && !args[args.indexOf('--campaign') + 1].startsWith('--') ? +args[args.indexOf('--campaign') + 1] : 6;
  const policies = args.indexOf('--policies') >= 0 ? args[args.indexOf('--policies') + 1].split(',') : ['greedy'];
  const fast = { SWAP_T: 1, POP_T: 1, RISE_MAX: 96, HINT_IDLE: 0, END_HOLD: 1 };
  for (const policy of policies) {
    for (let s = 0; s < seeds; s++) {
      const src = patched(SOURCE, Object.assign({ BOT_TRACE: 1, START_HOUSE: 0 }, fast));
      const r = await play(E, src, { seed: 500 + s * 13, botSeed: 9 + s, ticks: 60000, badPct: 0, policy, stopAfterEnds: 12 });
      const w = E.saves();
      const own = [13, 14].map((i) => w[i] & 63), hp = [7, 8].map((i) => w[i] & 4095);
      const popc = (v) => v.toString(2).split('1').length - 1;
      console.log(policy + ' campaign ' + s + ': ' + r.ends.length + ' ends, ' + r.ends.filter((e) => e.won).length + ' won, glints ' + r.ends.map((e) => e.glints).join('') + ', Parcels opened ' + ((w[25] >> 5) & 1048575) + ', keepsakes ' + (popc(own[0]) + popc(own[1])) + ', Pip hearts points ' + hp[0] + ', Buttons ' + w[5]);
    }
  }
}

// ---- 6.3: the win table (not part of the default run) ----
async function tune(E) {
  const fast = { SWAP_T: 1, POP_T: 1, RISE_MAX: 96, HINT_IDLE: 0 };
  const policies = args.indexOf('--policies') >= 0 ? args[args.indexOf('--policies') + 1].split(',') : ['greedy', 'feeder', 'random'];
  for (let h = 0; h < 10; h++) {
    if (ONLY ? !ONLY.includes(h) : (RAW && h !== 0 && h !== 1 && h !== 6)) continue;
    const row = [];
    for (const policy of policies) {
      let wins = 0, g = [0, 0, 0, 0], n = 0;
      const scores = [], left = [];
      for (let s = 0; s < TUNE_SEEDS; s++) {
        let src = patched(SOURCE, Object.assign({ BOT_TRACE: 1, START_HOUSE: h }, fast));
        if (RAW) src = src.replace(/^const LV_GOAL_A: i64\[10\] = .*$/m, 'const LV_GOAL_A: i64[10] = [199999, 199999, 199999, 199999, 199999, 199999, 199999, 199999, 199999, 199999];').replace(/^const LV_GOAL_B: i64\[10\] = .*$/m, 'const LV_GOAL_B: i64[10] = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0];');
        const r = await play(E, src, { seed: 1000 + s * 7 + h, botSeed: 31 + s, ticks: 3000, badPct: 0, policy, stopAfterEnds: 1 });
        if (r.ends.length) {
          const e = r.ends[0]; n++; scores.push(e.score);
          if (e.won) { wins++; g[e.glints]++; left.push(e.movesLeft); }
        }
      }
      scores.sort((p, q) => p - q);
      const at = (p) => scores.length ? scores[Math.min(scores.length - 1, Math.floor(scores.length * p))] : 0;
      if (RAW) { row.push(policy + ' score p10/p25/p50/p75/p90 ' + [0.1, 0.25, 0.5, 0.75, 0.9].map(at).join('/')); continue; }
      left.sort((p, q) => p - q);
      const leftAt = (p) => left.length ? left[Math.min(left.length - 1, Math.floor(left.length * p))] : '-';
      row.push(policy + ' wins ' + wins + '/' + n + ' left p20/p50/p80 ' + leftAt(0.2) + '/' + leftAt(0.5) + '/' + leftAt(0.8) + ' glints 1/2/3 ' + g[1] + '/' + g[2] + '/' + g[3] + ' score p20/p50/p80 ' + at(0.2) + '/' + at(0.5) + '/' + at(0.8));
    }
    console.log('house ' + (h + 1) + ': ' + row.join('  |  '));
  }
}

main().catch((e) => { console.log('ERR ' + (e && e.stack || e)); process.exit(1); });
