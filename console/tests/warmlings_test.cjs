#!/usr/bin/env node
// warmlings_test.cjs <module.js> <REPO> [--hashes | --tips | --screen | --resume | --basket | --helpers | --campaign [seeds] | --tune [seeds] [--raw] [--first-play [--tip-seed 8=1802]] [--houses 3,6,8] [--policies greedy,goal,stall,random]]
// Tests of console/carts/warmlings.ember (docs/planning/plan_CART3_WARMLINGS.md section 6). The cart is fed to the
// module from its file with _ec_src_buffer and _ec_load, the way console_abi_test.cjs feeds a cart, so the test works
// before the cart joins the embedded list. A bot plays through the real inputs and checks the cart against its own
// copy of the board rules (2.3). Every section prints `ok <name>` or FAIL; --tune prints the 6.3 win table instead.
// --hashes runs the compile, the originality gate and the first frame-hash run only (what check_console_web.sh runs on both modules).
'use strict';
const fs = require('fs');
const path = require('path');

const args = process.argv.slice(2);
if (args.length < 2) { console.error('usage: warmlings_test.cjs <module.js> <REPO> [--tune [seeds]]'); process.exit(2); }
const MODULE = path.resolve(args[0]);
const REPO = path.resolve(args[1]);
const TUNE = args.indexOf('--tune') >= 0;
const RAW = args.indexOf('--raw') >= 0;
const FIRST_PLAY = args.indexOf('--first-play') >= 0;
const TIP_SEED_OVERRIDE = {};
if (args.indexOf('--tip-seed') >= 0) { for (const pair of args[args.indexOf('--tip-seed') + 1].split(',')) { const [t, v] = pair.split('='); TIP_SEED_OVERRIDE[+t] = +v; } }
const HASHES = args.indexOf('--hashes') >= 0;
const CAMPAIGN = args.indexOf('--campaign') >= 0;
const ONLY = args.indexOf('--houses') >= 0 ? args[args.indexOf('--houses') + 1].split(',').map((x) => +x - 1) : null;
const TUNE_SEEDS = TUNE && args[args.indexOf('--tune') + 1] ? +args[args.indexOf('--tune') + 1] : 20;
const MIN_GLINT_SEEDS = 80;
const CART_PATH = path.join(REPO, 'console', 'carts', 'warmlings.ember');
const SOURCE = require('./cart_text.cjs').readCartFile(CART_PATH);

const N = 8;
const BTN = { LEFT: 1, RIGHT: 2, UP: 4, DOWN: 8, A: 16, B: 32, START: 64, SELECT: 128 };
const WAVE_BUDGET = { ops: 29000, literal: 15000 };
const table = (name) => SOURCE.match(new RegExp('^const ' + name + ': i64\\[\\d+\\] = \\[([^\\]]*)\\];', 'm'))[1].split(',').map(Number);
const LEFT2 = table('LV_LEFT2'), LEFT3 = table('LV_LEFT3');
const GOAL_A = table('LV_GOAL_A'), GOAL_B = table('LV_GOAL_B'), MOVES = table('LV_MOVES');
const GATE_UNITS = 500000;
const constant = (name) => +SOURCE.match(new RegExp('^const ' + name + ': i64 = (\\d+);', 'm'))[1];
const WARM_PER_HOUSE = constant('WARM_PER_HOUSE');

let failures = 0;
function ok(cond, what) { if (!cond) { failures++; console.log('FAIL ' + what); } return cond; }
function note(what) { console.log('ok ' + what); }

function patch(src, name, value) {
  const re = new RegExp('^const ' + name + ': i64 = -?\\d+;$', 'gm');
  const found = src.match(re);
  if (!found || found.length !== 1) throw new Error('pinned line ' + name + ' not found once');
  return src.replace(re, 'const ' + name + ': i64 = ' + value + ';');
}
// every run but the tutorial section plays with TIPS 0: the bot's move queue starts with B, which ends a tip, and a scripted board would replace the seeded one
// the cart ships six empty functions (five traces and the dead-board hook, 2.4); a run with BOT_TRACE 1 gets these bodies in their place
const TRACE_BODIES = {
  'fn dead_board_hook()': `fn dead_board_hook() {
    if (DEAD_EVERY > 0 && g_moves % DEAD_EVERY == 0 && g_moves != g_dead_at) {
        g_dead_at = g_moves;
        for (let mut c: i64 = 0; c < NC; c += 1) {
            if (movable(c)) { bd[c] = ((bd[c] as i64) - kind_of(c) + (c % N + 2 * (c / N)) % g_kinds + 1) as u8; }
        }
    }
}`,
  'fn trace_tip(code: i64)': `fn trace_tip(code: i64) {
    if (BOT_TRACE == 0) { return; }
    trace("T");
    tracen(code);
}`,
  'fn trace_board(tag: u8[])': `fn trace_board(tag: u8[]) {
    if (BOT_TRACE == 0) { return; }
    trace(tag);
    tracen(g_score);
    tracen(g_moves);
    tracen(goal_left(0));
    tracen(goal_left(1));
    for (let mut y: i64 = 0; y < N; y += 1) {
        let mut row: i64 = 0;
        let mut mul: i64 = 1;
        for (let mut x: i64 = 0; x < N; x += 1) { row += (bd[y * N + x] as i64) * mul; mul *= 128; }
        tracen(row);
    }
    for (let mut y: i64 = 0; y < N; y += 1) {
        let mut row: i64 = 0;
        let mut mul: i64 = 1;
        for (let mut x: i64 = 0; x < N; x += 1) { row += (soot_layers[y * N + x] as i64) * mul; mul *= 256; }
        tracen(row);
    }
    tracen(g_cx + g_cy * N);
    tracen(g_hint);
    tracen(g_ptr);
    tracen(g_tip);
    tracen(g_tip_step);
    tracen(g_cap);
}`,
  'fn trace_loaded()': `fn trace_loaded() {
    if (BOT_TRACE == 0 || !g_has_save) { return; }
    trace("L");
    tracen(cleared_count());
    tracen(g_buttons);
    tracen(g_friends);
    tracen(mantel_wrap[0]);
}`,
  'fn trace_wish(code: i64)': `fn trace_wish(code: i64) {
    if (BOT_TRACE == 0) { return; }
    trace("W");
    tracen(code);
}`,
  'fn trace_screen_tip(code: i64)': `fn trace_screen_tip(code: i64) {
    if (BOT_TRACE == 0) { return; }
    trace("N");
    tracen(code);
}`,
  'fn trace_end()': `fn trace_end() {
    if (BOT_TRACE == 0) { return; }
    trace("E");
    tracen(g_r_won ? 1 : 0);
    tracen(g_r_glints);
    tracen(g_score);
    tracen(g_r_btn);
    tracen(g_moves);
    tracen(g_house);
}`,
};
function withTrace(src) {
  for (const sig of Object.keys(TRACE_BODIES)) {
    const stub = sig + ' { }';
    if (src.split('\n').filter((l) => l === stub).length !== 1) throw new Error('pinned ' + sig);
    src = src.replace(stub, TRACE_BODIES[sig]);
  }
  return src;
}
function patched(src, map) { map = Object.assign({ TIPS: 0 }, map); for (const k of Object.keys(map)) src = patch(src, k, map[k]); return map.BOT_TRACE === 1 ? withTrace(src) : src; }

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

// ---- the board rules, a second copy (2.2, 2.3); `l` is the cell array (soot bits 0-1, frost 2-3, gap 4, warmth 5) ----
function rules(kinds) {
  const kindOf = (v) => v & 7;
  const mk = (v) => { const k = v & 7; return k >= 1 && k <= HOUSE_KINDS ? k : 0; };
  const frozen = (l, c) => !!l && (l[c] & 12) !== 0;
  const movableAt = (b, l, c) => mk(b[c]) !== 0 && !frozen(l, c);
  const special = (v) => mk(v) !== 0 && ((v >> 3) & 3) !== 0;
  function runsAt(b, c) {
    const k = mk(b[c]); if (!k) return 0;
    const x = c % N, y = (c / N) | 0;
    let h = 1; for (let i = x - 1; i >= 0 && mk(b[y * N + i]) === k; i--) h++; for (let i = x + 1; i < N && mk(b[y * N + i]) === k; i++) h++;
    let v = 1; for (let i = y - 1; i >= 0 && mk(b[i * N + x]) === k; i--) v++; for (let i = y + 1; i < N && mk(b[i * N + x]) === k; i++) v++;
    return (h >= 3 ? h : 0) + (v >= 3 ? v : 0);
  }
  function standing(b) { for (let c = 0; c < N * N; c++) if (runsAt(b, c)) return c; return -1; }
  function swapGain(b, l, a, c) {
    if (!movableAt(b, l, a) || !movableAt(b, l, c)) return 0;
    if (special(b[a]) && special(b[c])) return 1000;
    const t = b.slice(); [t[a], t[c]] = [t[c], t[a]];
    return runsAt(t, a) + runsAt(t, c);
  }
  function moves(b, l) {
    const out = [];
    for (let c = 0; c < N * N; c++) {
      if (c % N < N - 1) { const g = swapGain(b, l, c, c + 1); if (g) out.push([c, c + 1, g]); }
      if (((c / N) | 0) < N - 1) { const g = swapGain(b, l, c, c + N); if (g) out.push([c, c + N, g]); }
    }
    return out;
  }
  // the cells of every run of the board after a swap, and whether one reaches or touches a friend
  function feedsFriend(b, l, a, c) {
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
  return { kindOf, mk, movableAt, special, runsAt, standing, swapGain, moves, feedsFriend };
}

// a piece value of a clump: kind 7 (a fixed piece) with sub 2
const isClump = (v) => (v & 7) === 7 && ((v >> 3) & 3) === 2;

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

const HOUSE_COUNT = +SOURCE.match(/^const HOUSES: i64 = (\d+);/m)[1];
// a Sleepover is the ninth house of streets 1 to 4; street 5 has none
const sleepover = (h) => h % 10 === 9 && h < 40;
const CLUMP_HOUSES = new Set(SOURCE.match(/^const LV_CLUMPS: i64\[\d+\] = \[([^\]]*)\];/m)[1].split(',').map((x, h) => (+x > 0 ? h : -1)).filter((h) => h >= 0));
const kindsOf = (house) => (house >= 20 ? 6 : 5);
let HOUSE_KINDS = 5;
const HASH_RUN = { seed: 0xC0FFEE, botSeed: 9, ticks: 12000, badPct: 8, policy: 'greedy' };

// ---- the player who reads the goal chips: one-move lookahead that weighs what the house asks for (policies 'goal' and 'stall') ----
const GOAL_SOOT = 2, GOAL_WAKE = 3, GOAL_GROW = 4, GOAL_FRIEND = 5, GOAL_MELT = 6, GOAL_GATHER = 7;
const neighbours = (c) => { const x = c % N, y = (c / N) | 0, o = []; if (x > 0) o.push(c - 1); if (x < N - 1) o.push(c + 1); if (y > 0) o.push(c - N); if (y < N - 1) o.push(c + N); return o; };
function runsOf(t) {
  const mk = (v) => { const k = v & 7; return k >= 1 && k <= HOUSE_KINDS ? k : 0; };
  const runs = [];
  for (let y = 0; y < N; y++) for (let x = 0; x < N;) {
    const k = mk(t[y * N + x]); let e = x + 1;
    if (k) while (e < N && mk(t[y * N + e]) === k) e++;
    if (k && e - x >= 3) { const cells = []; for (let i = x; i < e; i++) cells.push(y * N + i); runs.push(cells); }
    x = e;
  }
  for (let x = 0; x < N; x++) for (let y = 0; y < N;) {
    const k = mk(t[y * N + x]); let e = y + 1;
    if (k) while (e < N && mk(t[e * N + x]) === k) e++;
    if (k && e - y >= 3) { const cells = []; for (let i = y; i < e; i++) cells.push(i * N + x); runs.push(cells); }
    y = e;
  }
  return runs;
}
function legalMoves(b, l) {
  const out = [];
  const R = rules(HOUSE_KINDS);
  for (let c = 0; c < N * N; c++) for (const d of [1, N]) {
    if ((d === 1 && c % N === N - 1) || (d === N && c + N >= N * N)) continue;
    if (!R.movableAt(b, l, c) || !R.movableAt(b, l, c + d)) continue;
    const t = b.slice(); [t[c], t[c + d]] = [t[c + d], t[c]];
    if (R.special(b[c]) && R.special(b[c + d])) { out.push({ a: c, c: c + d, runs: runsOf(t), t, combo: true }); continue; }
    const runs = runsOf(t);
    if (runs.length) out.push({ a: c, c: c + d, runs, t });
  }
  return out;
}
// what the move does for the goals still open: scrub soot, warm kindlings, feed friends, thaw frost, gather a kind; a stalling player holds back whatever would finish a goal
function goalValue(m, l, st, stalling) {
  const cells = new Set(); let longest = 0; const seen = new Map();
  for (const r of m.runs) { longest = Math.max(longest, r.length); for (const c of r) { cells.add(c); seen.set(c, (seen.get(c) || 0) + 1); } }
  const crossed = [...seen.values()].some((v) => v > 1);
  const kinds = [(GOAL_A[st.house] / 100000) | 0, (GOAL_B[st.house] / 100000) | 0];
  const open = (k) => kinds.some((g, i) => g === k && st.left[i] > 0);
  const closing = (k) => kinds.some((g, i) => g === k && st.left[i] > 0 && st.left[i] <= 2);
  const asked = (k) => !stalling && open(k), nearly = (k) => stalling && closing(k);
  let v = cells.size;
  if (longest >= 5) v += 14; else if (crossed) v += 9; else if (longest === 4) v += 7;
  for (const c of cells) if ((m.t[c] >> 3) & 3) v += 5;
  if (m.combo) v += 18;
  let soot = 0, thaw = 0; for (const c of cells) { soot += l[c] & 3; thaw += (l[c] >> 2) & 3; }
  v += soot * (asked(GOAL_SOOT) ? 7 : nearly(GOAL_SOOT) ? -30 : 1);
  v += thaw * (asked(GOAL_MELT) ? 7 : nearly(GOAL_MELT) ? -30 : 1);
  const gather = [GOAL_A[st.house], GOAL_B[st.house]].map((g) => ((g / 100000) | 0) === GOAL_GATHER ? Math.floor((g % 100000) / 1000) : 0).find((x) => x) || 0;
  if (gather) { let n = 0; for (const c of cells) if ((m.t[c] & 7) === gather && !((l[c] >> 2) & 3)) n++; v += n * (asked(GOAL_GATHER) ? 5 : 0.5); }
  const fixedNear = new Set(), clumpsNear = new Set(), friends = new Map();
  for (const c of cells) for (const d of [c, ...neighbours(c)]) {
    if (isClump(m.t[d])) clumpsNear.add(d);
    else if ((m.t[d] & 7) === 7) fixedNear.add(d);
    if (((m.t[d] >> 5) & 3) && (m.t[d] & 7) !== 7) friends.set(d, (m.t[d] >> 5) & 3);
  }
  v += clumpsNear.size * (asked(GOAL_SOOT) ? 7 : nearly(GOAL_SOOT) ? -30 : 1);
  let warm = 0; for (const d of fixedNear) if (l[d] & 32) warm++;
  v += fixedNear.size * (asked(GOAL_WAKE) || asked(GOAL_FRIEND) ? 9 : 2) - (nearly(GOAL_WAKE) || nearly(GOAL_FRIEND) ? 30 * warm : 0);
  for (const size of friends.values()) v += (asked(GOAL_GROW) || asked(GOAL_FRIEND) ? 8 : 3) + (size === 3 ? (asked(GOAL_GROW) || asked(GOAL_FRIEND) ? 25 : nearly(GOAL_GROW) || nearly(GOAL_FRIEND) ? -30 : 8) : 0);
  let top = N; for (const c of cells) top = Math.min(top, (c / N) | 0);
  return v + (N - 1 - top) * 0.4;
}
function chooseGoal(b, l, st, stalling, rand) {
  const mv = legalMoves(b, l);
  if (!mv.length) return null;
  const careful = stalling && st.moves > 3;
  for (const m of mv) m.value = goalValue(m, l, st, careful) + rand(100) / 1000;
  mv.sort((p, q) => q.value - p.value);
  return rand(100) < 8 && mv.length > 1 ? mv[1] : mv[0];
}

// the inputs that put the cursor on cell a, lift it and swap it toward cell c
function moveQueue(cur, a, c) {
  const steps = (from, to) => { const f = (to - from + N) % N; return f <= N - f ? [f, 1] : [N - f, -1]; };
  const [nx, dx] = steps(cur % N, a % N), [ny, dy] = steps(Math.floor(cur / N), Math.floor(a / N));
  const q = [BTN.B, 0];
  for (let i = 0; i < nx; i++) q.push(dx > 0 ? BTN.RIGHT : BTN.LEFT, 0);
  for (let i = 0; i < ny; i++) q.push(dy > 0 ? BTN.DOWN : BTN.UP, 0);
  q.push(BTN.A, 0);
  const d = c - a;
  q.push(d === 1 ? BTN.RIGHT : d === -1 ? BTN.LEFT : d === N ? BTN.DOWN : BTN.UP, 0);
  return q;
}
const SETTLE_LINES = 27;
const RESULTS_A_GUARD = 15, LANE_A_GUARD = 20, CARD_A_GUARD = 30;
const END_LINES = 7;
const SB_MAGIC = constant('SB_MAGIC');
// checksums of the main block (slots 0..25, kept in 63) and of the suspended board (26..52, kept in 53)
const mainSum = (w) => { let c = 0; for (let i = 0; i < 26; i++) c = (c * 31 + w[i]) & 0x7fffffff; return c; };
const boardSum = (w) => { let c = 0; for (let i = 26; i < 53; i++) c = (c * 31 + w[i]) & 0x7fffffff; return c; };

// one bot run: plays `ticks` ticks (or until `stopAfterEnds` houses ended) with a policy and checks the invariants
async function play(E, src, opt) {
  E.M._ec_set_limits(2000000, 10000000, 256);
  E.M._ec_set_seed(opt.seed);
  if (!opt.keepSaves) E.setSaves(new Array(64).fill(0));
  const r = E.load(src, 1);
  if (r.rc !== 0 || r.diag) return { fails: ['load rc=' + r.rc + ' ' + r.diag.slice(0, 200)], ends: [], settles: 0, stirs: 0, swaps: 0, bad: 0, peak: 0, sum: 0, ticks: 0, fnv: {}, scores: [], ms: 0, worstMs: 0, specials: 0, friendsFed: 0 };
  HOUSE_KINDS = kindsOf(opt.house !== undefined ? opt.house : (opt.startHouse || 0));
  const R = rules(HOUSE_KINDS);
  let rs = (opt.botSeed >>> 0) || 1;
  const rand = (n) => { rs = (Math.imul(rs, 1664525) + 1013904223) >>> 0; return (rs >>> 8) % n; };
  const res = { fails: [], ends: [], settles: 0, stirs: 0, swaps: 0, bad: 0, peak: 0, peakSettle: false, sum: 0, ticks: 0, fnv: {}, scores: [], ms: 0, worstMs: 0, specials: 0, friendsFed: 0 };
  const fail = (m) => { if (res.fails.length < 12) res.fails.push(m); };
  let lines = [], last = null, prev = null, stirFrom = null, afterEnd = false;
  const zeros = (n) => new Array(n).fill(0);
  let queue = [].concat(zeros(29), [BTN.START], zeros(29), [BTN.A], zeros(34), [BTN.A], [0]);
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
      const cur = +blk[5 + 2 * N], hint = +blk[6 + 2 * N], pointer = +blk[7 + 2 * N], tipOn = +blk[8 + 2 * N] >= 0;
      let pointed = false;
      if (tag === 'R') {
        res.stirs++;
        if (R.moves(b, l).length) fail('stir at ' + t + ' on a board with moves');
        stirFrom = { b, l };
        continue;
      }
      res.settles++;
      res.scores.push(score);
      const endNow = res.ends[res.ends.length - 1];
      HOUSE_KINDS = kindsOf(endNow ? Math.min(endNow.house + (endNow.won ? 1 : 0), HOUSE_COUNT - 1) : (opt.house !== undefined ? opt.house : 0));
      const st = R.standing(b);
      if (st >= 0) fail('standing run at cell ' + st + ' after settle ' + res.settles + ' (tick ' + t + ')');
      const mv = R.moves(b, l);
      if (!mv.length) fail('settled board without a move at ' + t);
      const ha = Math.floor(hint / 64), hb = hint % 64;
      if (hint < 0 || !R.swapGain(b, l, ha, hb) || !((hb - ha === 1 && ha % N < N - 1) || hb - ha === N)) fail('bad hint ' + hint + ' at ' + t);
      if (stirFrom) {
        const keep = (x) => x.b.filter((v) => v >= 8 || (v & 7) === 7).sort((p, q) => p - q).join();
        if (keep(stirFrom) !== keep({ b, l })) fail('a stir changed friends, specials or fixed pieces at ' + t);
        if (stirFrom.l.join() !== l.join()) fail('a stir changed the cells at ' + t);
        for (let c = 0; c < N * N; c++) if (((stirFrom.b[c] & 7) === 7 || (stirFrom.l[c] & 12)) && (b[c] & 7) !== (stirFrom.b[c] & 7)) fail('a fixed or frozen piece moved in a stir at ' + t);
        stirFrom = null;
      }
      for (let c = 0; c < N * N; c++) {
        if (l[c] & 16 && b[c] !== 0) fail('a piece sits in a gap at cell ' + c + ' at ' + t);
        if (prev && ((l[c] ^ prev.l[c]) & 16)) fail('a gap changed at cell ' + c + ' at ' + t);
        if (prev && ((l[c] >> 2) & 3) > ((prev.l[c] >> 2) & 3) ) fail('frost grew at cell ' + c + ' at ' + t);
        if (prev && (prev.l[c] & 12) && (l[c] & 12) && (b[c] & 7) !== (prev.b[c] & 7)) fail('a frozen piece moved at cell ' + c + ' at ' + t);
      }
      const frostNow = l.reduce((a, v) => a + ((v >> 2) & 3), 0);
      const clumps = [];
      for (let c = 0; c < N * N; c++) if (isClump(b[c])) clumps.push(c);
      if (prev) {
        // a clump is never made, and a move leaves it where it was, one row lower, or scrubbed away
        const before = [];
        for (let c = 0; c < N * N; c++) if (isClump(prev.b[c])) before.push(c);
        if (clumps.length > before.length) fail('a clump appeared at ' + t);
        for (const c of clumps) if (!before.includes(c) && !before.includes(c - N)) fail('a clump moved other than one row down to cell ' + c + ' at ' + t);
        res.sank = (res.sank || 0) + clumps.filter((c) => !before.includes(c)).length;
        res.scrubbed = (res.scrubbed || 0) + Math.max(0, before.length - clumps.length);
        if (last && last.bad && clumps.join() !== before.join()) fail('a swap with no match moved a clump at ' + t);
      }
      if (prev) {
        if (frostNow > prev.frost) fail('frost grew at ' + t);
        if (score < prev.score) fail('score went down at ' + t);
        if (g1 > prev.g1 || g2 > prev.g2) fail('a goal count rose at ' + t);
        const friends = (x) => x.b.filter((v) => v >= 32 && (v & 7) !== 7).length;
        if (friends({ b }) < friends(prev)) fail('a friend vanished at ' + t);
        if (last && last.bad) {
          if (cur !== last.from) fail('after a swap with no match the cursor is on cell ' + cur + ', not on the lifted cell ' + last.from + ' at ' + t);
          if (score !== prev.score || b.join() !== prev.b.join() || movesLeft !== prev.moves) fail('a swap with no match changed the board at ' + t);
        } else if (last) {
          if (movesLeft !== prev.moves - 1) fail('moves left fell by ' + (prev.moves - movesLeft) + ' at ' + t);
          if (score === prev.score) fail('a matching swap scored nothing at ' + t);
        }
      }
      for (const v of b) if (v >= 8 && v < 32 && (v & 7) !== 7) { res.specials++; break; }
      prev = { b, l, score, g1, g2, moves: movesLeft, frost: frostNow };
      if (clumps.length) res.clumps = (res.clumps || 0) + 1;
      // choose the next action
      const bad = rand(100) < (opt.badPct || 0);
      let a, c;
      if (bad) {
        const cand = [];
        for (let i = 0; i < N * N; i++) {
          if (i % N < N - 1 && R.movableAt(b, l, i) && R.movableAt(b, l, i + 1) && !R.swapGain(b, l, i, i + 1)) cand.push([i, i + 1]);
          if (((i / N) | 0) < N - 1 && R.movableAt(b, l, i) && R.movableAt(b, l, i + N) && !R.swapGain(b, l, i, i + N)) cand.push([i, i + N]);
        }
        if (!cand.length) { last = null; continue; }
        [a, c] = cand[rand(cand.length)];
        res.bad++;
      } else if (opt.followTip && tipOn && pointer >= 0) {
        [a, c] = [Math.floor(pointer / 64), pointer % 64];
        pointed = true;
      } else if (opt.policy === 'random') {
        [a, c] = mv[rand(mv.length)];
      } else if (opt.policy === 'goal' || opt.policy === 'stall') {
        const lastEnd = res.ends[res.ends.length - 1];
        const house = lastEnd ? Math.min(lastEnd.house + (lastEnd.won ? 1 : 0), HOUSE_COUNT - 1) : opt.house;
        const m = chooseGoal(b, l, { house, moves: movesLeft, left: [g1, g2] }, opt.policy === 'stall', rand);
        if (!m) { last = null; continue; }
        [a, c] = [m.a, m.c];
      } else {
        const feeders = opt.policy === 'feeder' ? mv.filter((m) => R.feedsFriend(b, l, m[0], m[1])) : [];
        if (feeders.length) { [a, c] = feeders[rand(feeders.length)]; res.friendsFed++; }
        else {
          mv.sort((p, q) => q[2] - p[2]);
          const pick = rand(100) < 85 ? mv.filter((m) => m[2] === mv[0][2]) : mv;
          [a, c] = pick[rand(pick.length)];
        }
      }
      if (!pointed && rand(2)) [a, c] = [c, a];
      last = { bad, from: a };
      res.swaps++;
      queue = moveQueue(cur, a, c);
      if (opt.followTip && tipOn) queue = queue.slice(2);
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

  // ---- 1b. every goal fits its board: a target the layers cannot supply makes the house unwinnable ----
  {
    const popcount = (v) => { let n = 0; for (let b = BigInt(v); b > 0n; b >>= 1n) { n += Number(b & 1n); } return n; };
    const SOOT1 = table('LV_SOOT1'), SOOT2 = table('LV_SOOT2'), FROST1 = table('LV_FROST1'), FROST2 = table('LV_FROST2'), SLEEP = table('LV_SLEEP'), HOLES = table('LV_HOLES');
    const CLUMPS = SOURCE.match(/^const LV_CLUMPS: i64\[(\d+)\] = \[([^\]]*)\];/m);
    ok(!!CLUMPS && +CLUMPS[1] === GOAL_A.length, 'clumps: LV_CLUMPS has an entry for every house');
    const clumpCells = (h) => { const cells = []; for (let v = BigInt(CLUMPS[2].split(',')[h]); v > 0n; v >>= 8n) { cells.push(Number(v & 255n) - 1); } return cells; };
    const mirrored = (mask) => { const cells = new Set(); for (let b = 0; b < 32; b++) if ((BigInt(mask) >> BigInt(b)) & 1n) { cells.add((b >> 2) * N + (b & 3)); cells.add((b >> 2) * N + N - 1 - (b & 3)); } return cells; };
    const kindlings = (h) => { let n = 0; for (let v = BigInt(SLEEP[h]); v > 0n; v >>= 8n) { n += 1; } return sleepover(h) ? n - 1 : n; };
    const problems = [];
    for (let h = 0; h < GOAL_A.length; h++) {
      const clumps = clumpCells(h);
      const blocked = new Set([...mirrored(HOLES[h]), ...mirrored(FROST1[h]), ...mirrored(FROST2[h])]);
      for (let v = BigInt(SLEEP[h]); v > 0n; v >>= 8n) blocked.add(Number(v & 255n) - 1);
      if (clumps.length > 7) { problems.push('house ' + (h + 1) + ' has ' + clumps.length + ' clumps'); }
      if (h < 30 && clumps.length) { problems.push('house ' + (h + 1) + ' has clumps before street 4'); }
      if (clumps.some((c) => blocked.has(c))) { problems.push('house ' + (h + 1) + ' has a clump on a hole, a frost cell, a kindling or the sleeper'); }
      if (new Set(clumps).size !== clumps.length) { problems.push('house ' + (h + 1) + ' lists a clump cell twice'); }
      for (const goal of [GOAL_A[h], GOAL_B[h]]) {
        const kind = Math.floor(goal / 100000), target = goal % 100000;
        if (kind === 2 && target > 2 * (popcount(SOOT1[h]) + popcount(SOOT2[h])) + clumps.length) { problems.push('house ' + (h + 1) + ' sweeps ' + target); }
        if (kind === 6 && target > 2 * (popcount(FROST1[h]) + popcount(FROST2[h]))) { problems.push('house ' + (h + 1) + ' thaws ' + target); }
        if (kind === 3 && target > kindlings(h)) { problems.push('house ' + (h + 1) + ' wakes ' + target); }
        if (kind === 7 && Math.floor(target / 1000) > (h < 20 ? 5 : 6)) { problems.push('house ' + (h + 1) + ' gathers a missing kind'); }
        if (kind === 5 && !sleepover(h)) { problems.push('house ' + (h + 1) + ' asks for a friend'); }
        // the suspended board keeps each goal in a small field (plan 3.6.3)
        const room = { 1: 655350, 3: 15, 4: 31, 6: 63, 7: 31 }[kind];
        if (room !== undefined && (kind === 7 ? target % 1000 : target) > room) { problems.push('house ' + (h + 1) + ' has a goal of ' + target + ' that the suspended board cannot keep'); }
      }
      if (MOVES[h] > 63) { problems.push('house ' + (h + 1) + ' has ' + MOVES[h] + ' moves, more than the suspended board keeps'); }
    }
    ok(problems.length === 0, 'goals fit their boards: ' + problems.join(', '));
    if (problems.length === 0) { note('goals fit their boards'); }
  }

  // ---- 2. originality and ASCII (plan 1.3): the cart, the guide section and this file ----
  const failuresBefore = failures;
  {
    // the banned words are joined from halves, so a grep for them never finds this file; the first pattern is the
    // whole-word grep -w of the plan gate, the second its phrase grep
    const words = new RegExp('\\b(?:' + ['can' + '(?:dy|dies)', 'cru' + 'sh(?:es|ed|ing)?', 'bejew' + 'ell?ed', 'bejew' + 'led', 'pop' + 'caps?', 'sa' + 'gas?', 'sug' + 'ar(?:s|y)?', 'tif' + 'fi', 'od' + 'us', 'stri' + 'ped', 'wrap' + 'ped',
      'hyper' + 'cubes?', 'super' + 'novas?', 'jel' + '(?:ly|lies)', 'lico' + 'rice', 'frost' + 'ings?', 'deli' + 'cious', 'di' + 'vine', 'ta' + 'sty', 'excel' + 'lent', 'awe' + 'some', 'spectac' + 'ular',
      'extra' + 'ordinary', 'unbeliev' + 'able'].join('|') + ')\\b', 'i');
    const phrases = new RegExp(['colou?r ' + 'bomb', 'flame ' + 'gem', 'star ' + 'gem', 'lolli' + 'pop', 'free ' + 'switch', 'so' + 'da sa' + 'ga', 'butter' + 'fl(?:y|ies)', 'lantern ' + 'alley',
      'ghi' + 'bli', 'soot ' + 'sprites?', 'calci' + 'fer', 'bubble ' + 'bears?', 'butler.s ' + 'gift', 'chef.s ' + 'gift', 'liquo' + 'rice', 'marma' + 'lade', 'toas' + 'ty',
      'kettle' + 'bell', 'fros' + 'moth', 'jira' + 'chi', 'lifetime ' + 'wish', 'lifetime ' + 'happiness', 'snow ' + 'folks', 'starlight ' + 'parcel', 'moon' + 'geist', 'moon' + 'blast', 'lun' + 'ala', 'volca' + 'rona', 'moo' + 'moo', 'moon ' + 'struck'].join('|'), 'i');
    const bad = (line) => words.test(line) || phrases.test(line);
    const fixtures = ['can' + 'dies', 'cru' + 'shed', 'cru' + 'shes', 'jel' + 'lies', 'sug' + 'ary', 'sug' + 'ars', 'sa' + 'gas', 'frost' + 'ings', 'pop' + 'caps', 'colou' + 'r bomb', 'cru' + 'shing', 'hyper' + 'cubes', 'super' + 'novas',
      'lolli' + 'pop hammer', 'free ' + 'switch', 'so' + 'da sa' + 'ga', 'butter' + 'flies', 'lantern ' + 'alley', 'ghi' + 'bli', 'soot ' + 'sprites', 'calci' + 'fer', 'bubble ' + 'bears', 'butler' + "'s gift", 'chef' + "'s gift", 'liquo' + 'rice lock', 'marma' + 'lade', 'toas' + 'ty',
      'kettle' + 'bell', 'fros' + 'moth', 'jira' + 'chi', 'lifetime ' + 'wish', 'lifetime ' + 'happiness', 'snow ' + 'folks', 'starlight ' + 'parcel', 'moon' + 'geist', 'moon' + 'blast', 'lun' + 'ala', 'volca' + 'rona', 'moo' + 'moo', 'moon ' + 'struck'];
    ok(fixtures.every(bad), 'originality: the gate catches the plural and other forms it lists: ' + fixtures.filter((x) => !bad(x)).join(' '));
    const files = { 'the cart': CART_PATH, 'the guide': path.join(REPO, 'docs', 'guide', '40-console', '00-ember-pocket.md'), 'this test': __filename };
    for (const name of Object.keys(files)) {
      const hits = fs.readFileSync(files[name], 'utf8').split('\n').map((l, i) => bad(l) ? (i + 1) + ': ' + l.trim() : null).filter(Boolean);
      ok(hits.length === 0, 'originality, ' + name + ': ' + hits.join(' | '));
    }
    ok(/^[\x00-\x7f]*$/.test(SOURCE) && !SOURCE.includes('\r'), 'ASCII with LF line endings');
    if (failures === failuresBefore) { note('originality and ASCII'); }
  }

  // ---- 2b. the plan's const tables are the cart's: a plan line may start with `...` and then holds the tail of the table ----
  {
    const plan = fs.readFileSync(path.join(REPO, 'docs', 'planning', 'plan_CART3_WARMLINGS.md'), 'utf8');
    const stale = [];
    let seen = 0;
    for (const m of plan.matchAll(/^const (\w+): i64\[(\d+)\] = \[([^\]]*)\];/gm)) {
      const mine = SOURCE.match(new RegExp('^const ' + m[1] + ': i64\\[(\\d+)\\] = \\[([^\\]]*)\\];', 'm'));
      seen++;
      if (!mine || mine[1] !== m[2]) { stale.push(m[1] + ' size'); continue; }
      const theirs = m[3].split(',').map((x) => x.trim()), ours = mine[2].split(',').map((x) => x.trim());
      const tail = theirs[0] === '...' ? theirs.slice(1) : theirs;
      const off = ours.length - tail.length;
      const differing = tail.map((x, i) => (off + i < 0 || x !== ours[off + i] ? m[1] + '[' + (off + i) + '] ' + x + ' != ' + ours[off + i] : '')).filter(Boolean);
      stale.push(...differing);
    }
    if (ok(seen > 0 && stale.length === 0, 'plan: every const table of the plan equals the cart\'s (' + seen + ' tables): ' + stale.join(', '))) { note('plan tables equal the cart\'s (' + seen + ' tables)'); }
  }

  if (args.indexOf('--helpers') >= 0) { await helpers(E); console.log(failures ? 'warmlings_test --helpers: FAIL (' + failures + ')' : 'warmlings_test --helpers: PASS'); process.exit(failures ? 1 : 0); }
  if (args.indexOf('--basket') >= 0) { await basket(E); console.log(failures ? 'warmlings_test --basket: FAIL (' + failures + ')' : 'warmlings_test --basket: PASS'); process.exit(failures ? 1 : 0); }
  if (args.indexOf('--wishes') >= 0) { await wishes(E); await routingNights(E); console.log(failures ? 'warmlings_test --wishes: FAIL (' + failures + ')' : 'warmlings_test --wishes: PASS'); process.exit(failures ? 1 : 0); }
  if (args.indexOf('--screen') >= 0) { await screenTips(E); console.log(failures ? 'warmlings_test --screen: FAIL (' + failures + ')' : 'warmlings_test --screen: PASS'); process.exit(failures ? 1 : 0); }
  if (args.indexOf('--resume') >= 0) { await suspendedBoard(E); console.log(failures ? 'warmlings_test --resume: FAIL (' + failures + ')' : 'warmlings_test --resume: PASS'); process.exit(failures ? 1 : 0); }
  if (args.indexOf('--tips') >= 0) { await tutorials(E); await screenTips(E); await saveDiscipline(E); await suspendedBoard(E); await routing(E); await probes(E); console.log(failures ? 'warmlings_test --tips: FAIL (' + failures + ')' : 'warmlings_test --tips: PASS'); process.exit(failures ? 1 : 0); }
  if (TUNE) { await tune(E); process.exit(failures ? 1 : 0); }
  if (CAMPAIGN) { await campaign(E); process.exit(failures ? 1 : 0); }
  if (HASHES) { await hashesOnly(E); return; }

  // ---- 3. the bot, house by house ----
  const SEEDS = 0xC0FFEE;
  let anyEnds = 0;
  const houseStats = [];
  const botHouses = [0, 2, 3, 4, 5, 6, 7, 8, 9].concat(Array.from({ length: HOUSE_COUNT - 10 }, (x, i) => i + 10));
  const clumpStats = { sank: 0, scrubbed: 0 };
  for (const h of botHouses) {
    const src = patched(SOURCE, { BOT_TRACE: 1, START_HOUSE: h });
    const r = await play(E, src, { seed: SEEDS + h, botSeed: 77 + h, ticks: 9000, badPct: 8, policy: 'greedy', house: h });
    houseStats.push(r);
    anyEnds += r.ends.length;
    ok(r.fails.length === 0, 'house ' + (h + 1) + ' bot: ' + r.fails.join(' | '));
    ok(r.settles > 20 && r.swaps > 20, 'house ' + (h + 1) + ' bot played: ' + r.settles + ' settles');
    if (CLUMP_HOUSES.has(h)) {
      ok((r.clumps || 0) > 0, 'house ' + (h + 1) + ' bot saw its clumps on settled boards: ' + (r.clumps || 0));
      clumpStats.sank += r.sank || 0; clumpStats.scrubbed += r.scrubbed || 0;
    }
    for (const e of r.ends) {
      if (e.won) ok(e.glints === (e.movesLeft >= LEFT3[e.house] ? 3 : e.movesLeft >= LEFT2[e.house] ? 2 : 1), 'house ' + (e.house + 1) + ' Glints ' + e.glints + ' for ' + e.movesLeft + ' moves left');
      else ok(e.glints === 0, 'house ' + (e.house + 1) + ' a loss has no Glints');
    }
  }
  ok(anyEnds > 0, 'the bot finished at least one house: ' + anyEnds);
  if (CLUMP_HOUSES.size) ok(clumpStats.sank > 0 && clumpStats.scrubbed > 0, 'clumps: the bot saw them sink ' + clumpStats.sank + ' times and scrubbed ' + clumpStats.scrubbed);
  note('bot: ' + botHouses.length + ' houses, ' + houseStats.reduce((a, r) => a + r.settles, 0) + ' settles, ' + anyEnds + ' houses ended' + (CLUMP_HOUSES.size ? ', clumps sank ' + clumpStats.sank + ' and scrubbed ' + clumpStats.scrubbed : ''));

  // ---- 4. stirs ----
  {
    const src = patched(SOURCE, { BOT_TRACE: 1, DEAD_EVERY: 5, START_HOUSE: 2 });
    const r = await play(E, src, { seed: SEEDS, botSeed: 5, ticks: 9000, badPct: 0, policy: 'greedy', house: 2 });
    ok(r.fails.length === 0, 'stir run: ' + r.fails.join(' | '));
    ok(r.stirs >= 8, 'stir run stirred ' + r.stirs + ' times');
    note('stirs: ' + r.stirs);
  }

  // ---- 5. budgets and determinism ----
  {
    const src = patched(SOURCE, { BOT_TRACE: 1, START_HOUSE: 6 });
    const a = await play(E, src, HASH_RUN);
    const b = await play(E, src, HASH_RUN);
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
    const newGame = (salt) => { const w = new Array(64).fill(0); w[0] = WL; w[1] = 1 * 64 + 15 * 65536; w[7] = 10; w[23] = 2097152; w[25] = salt * 33554432; w[63] = sum(w); return w; };
    const decode = (w) => {
      const gl = []; for (let h = 0; h < 45; h++) gl.push((w[2 + Math.floor(h / 15)] >> (2 * (h % 15))) & 3);
      for (let h = 45; h < HOUSE_COUNT; h++) gl.push(gl[44] > 0 ? (w[24] >> (21 + 2 * (h - 45))) & 3 : 0);
      const man = []; for (let i = 0; i < 3; i++) { const m = (w[19] >> (10 * i)) & 1023; man.push({ wrap: m & 7, warm: m >> 3 }); }
      return { serial: (w[25] >> 5) & 1048575, cleared: w[1] & 63, friends: (w[1] >> 6) & 63, gl, buttons: w[5], hp: [0, 1, 2, 3, 4, 5].map((f) => w[7 + f] & 4095), man, checksum: w[63] === sum(w) };
    };
    E.M._ec_set_limits(2000000, 10000000, 256);
    E.M._ec_set_seed(0xC0FFEE);
    E.setSaves(new Array(64).fill(0));
    const cold = E.load(patched(SOURCE, { BOT_TRACE: 1 }), 1);
    ok(cold.rc === 0, 'saves: cold load');
    for (let t = 1; t <= 70; t++) { const rc = E.tick(t === 30 ? BTN.START : 0); if (rc !== 0) { ok(false, 'saves: tick ' + t + ' rc ' + rc + ' ' + E.diag().slice(0, 200)); break; } }
    const words = E.saves();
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
      ok(d.hp[0] >= 10 + r.ends[0].movesLeft, 'saves: Pip has the hugs of a one-host house and no Star: ' + d.hp[0] + ' for ' + r.ends[0].movesLeft + ' hugs');
    }
    ok(w2[26] === 0 && w2.slice(54, 63).every((v) => v === 0), 'saves: after a house ends slot 26 is 0 and slots 54..62 are 0');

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
    // street 5's Glints ride in slot 24 above the lifetime matches, and are read only once house 45 is lit
    if (HOUSE_COUNT === 50) {
      const lit = (n) => { const w = new Array(64).fill(0); w[0] = WL; w[1] = 64 + 15 * 65536; w[7] = 10; w[23] = 2097152; for (let h = 0; h < n; h++) w[2 + Math.floor(h / 15)] |= 1 << (2 * (h % 15)); return w; };
      const loadedWith = (w, label) => {
        w[63] = sum(w);
        E.M._ec_set_limits(2000000, 10000000, 256);
        E.M._ec_set_seed(5);
        E.setSaves(w);
        E.logClear();
        const r2 = E.load(patched(SOURCE, { BOT_TRACE: 1 }), 1);
        E.tick(0);
        const log = E.log().split('\n'); E.logClear();
        const at2 = log.indexOf('L');
        ok(r2.rc === 0 && at2 >= 0, 'saves: ' + label + ' loads');
        ok(JSON.stringify(E.saves()) === JSON.stringify(w), 'saves: ' + label + ' is written back unchanged by a load');
        return at2 >= 0 ? +log[at2 + 1] : -1;
      };
      const tail = lit(45); tail[24] = 1234 + 219 * 2097152;
      ok(loadedWith(tail, 'a save with houses 1..45 and the Glints 3, 2, 1, 3, 0 on houses 46..50') === 49, 'saves: houses 46..50 read their Glints from slot 24 once house 45 is lit');
      const old = lit(44); old[24] = 3000000;
      ok(loadedWith(old, 'a wave 2 save with 3,000,000 lifetime matches and house 45 unlit') === 44, 'saves: lifetime matches above 21 bits light no house when house 45 is unlit');
    }
    note('saves: pinned new game, Glints, Buttons, mantel, checksum, restore, corruption' + (HOUSE_COUNT === 50 ? ', street 5 in slot 24' : ''));
  }

  // ---- 6b. held directions: a swap's own press never moves the cursor again; a press made during the cascade counts once ----
  {
    const R = rules(HOUSE_KINDS);
    const cursorCells = () => {
      const fb = E.fb(), hit = [];
      for (let c = 0; c < N * N; c++) { const row = (c / N) | 0, col = c % N, corner = (dx, dy) => fb[(23 + row * 12 + dy) * 160 + 3 + col * 12 + dx]; if ([corner(0, 0), corner(13, 13)].every((v) => v === 6 || v === 7)) hit.push(c); }
      return hit;
    };
    const attempt = (seed, mode) => {
      E.M._ec_set_limits(2000000, 10000000, 256);
      E.M._ec_set_seed(seed);
      E.setSaves(new Array(64).fill(0));
      E.load(patched(SOURCE, { BOT_TRACE: 1, START_HOUSE: 0 }), 1);
      const lines = [];
      const pump = (mask) => { E.tick(mask); const l = E.log(); if (l) { E.logClear(); for (const x of l.split('\n')) if (x) lines.push(x); } };
      for (let t = 1; t <= 96; t++) pump(t === 30 ? BTN.START : (t === 60 || t === 95) ? BTN.A : 0);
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
    E.M._ec_set_limits(2000000, 10000000, 256);
    E.M._ec_set_seed(21);
    E.setSaves(new Array(64).fill(0));
    E.load(patched(SOURCE, { BOT_TRACE: 1, START_HOUSE: 4 }), 1);
    const lines = [];
    const pump = (mask) => { E.tick(mask); const l = E.log(); if (l) { E.logClear(); for (const x of l.split('\n')) if (x) lines.push(x); } };
    for (let t = 1; t <= 96; t++) pump(t === 30 ? BTN.START : (t === 60 || t === 95) ? BTN.A : 0);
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
    ok(blocks.length === 5, 'music: five tune blocks, found ' + blocks.length);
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
    note('music: five tunes, rules of the shipped carts');
  }

  // ---- 8. hot swap: a swap in the middle of a house keeps the board, the score and the screen, and a changed const applies at once ----
  {
    const SWAP_SEED = 777;
    const base = patched(SOURCE, { BOT_TRACE: 1, START_HOUSE: 2 });
    const bootToBoard = (src) => {
      E.M._ec_set_limits(2000000, 10000000, 256);
      E.M._ec_set_seed(SWAP_SEED);
      E.setSaves(new Array(64).fill(0));
      const r = E.load(src, 1);
      ok(r.rc === 0, 'hot swap: cold load');
      const lines = [];
      const pump = (mask) => { E.tick(mask); const l = E.log(); if (l) { E.logClear(); for (const x of l.split('\n')) if (x) lines.push(x); } };
      for (let t = 1; t <= 96; t++) pump(t === 30 ? BTN.START : (t === 60 || t === 95) ? BTN.A : 0);
      for (let t = 0; t < 400 && !(lines.length >= SETTLE_LINES && lines[0] === 'S'); t++) pump(0);
      ok(lines.length >= SETTLE_LINES, 'hot swap: the house settled');
      const blk = lines.splice(0, SETTLE_LINES);
      return { pump, lines, blk, board: decodeBoard(blk, 5), cur: +blk[5 + 2 * N] };
    };
    const frames = (run, n) => { const out = []; for (let t = 0; t < n; t++) { run.pump(0); out.push(fnv1a(E.fb())); } return out; };

    // a move played the same way on any run: the score, the moves left and the board it settles on
    const playMove = (run) => {
      const move = rules(HOUSE_KINDS).moves(run.board.b)[0];
      const q = moveQueue(run.cur, move[0], move[1]);
      run.lines.length = 0;
      for (const m of q) run.pump(m);
      for (let t = 0; t < 600 && !(run.lines.length >= SETTLE_LINES && run.lines[0] === 'S'); t++) run.pump(0);
      if (!ok(run.lines.length >= SETTLE_LINES, 'hot swap: the move settled')) return { score: -1, moves: -1, board: '' };
      const blk = run.lines.splice(0, SETTLE_LINES);
      run.board = decodeBoard(blk, 5);
      run.cur = +blk[5 + 2 * N];
      return { score: +blk[1], moves: +blk[2], board: run.board.b.join() };
    };
    const bootAndMove = () => { const run = bootToBoard(base); return { run, first: playMove(run) }; };

    const ref = bootAndMove();
    ok(ref.first.score > 0 && ref.first.moves < MOVES[2], 'hot swap: the swap point is after a move (score ' + ref.first.score + ', moves left ' + ref.first.moves + ')');
    const frame0 = E.stat(0);
    const refFrames = frames(ref.run, 40);
    const refNext = playMove(ref.run);
    const swapped = bootAndMove();
    const before = E.stat(0);
    const same = E.load(base, 0);
    ok(same.rc === 1 && same.diag === '', 'hot swap: the identical source returns 1, got ' + same.rc);
    ok(E.stat(9) === 0 && E.stat(7) > 0, 'hot swap: no global is reset (kept ' + E.stat(7) + ', reset ' + E.stat(9) + ')');
    ok(E.stat(0) === before && before === frame0, 'hot swap: the frame counter is kept: ' + before + ' then ' + E.stat(0));
    ok(frames(swapped.run, 40).join() === refFrames.join(), 'hot swap: the screen after the swap is the screen of an unswapped run');
    const swappedNext = playMove(swapped.run);
    ok(JSON.stringify(swappedNext) === JSON.stringify(refNext), 'hot swap: the next move scores, spends and settles as in the unswapped run');

    // one move played the same way with and without a changed PTS_POP: only the score differs
    const plain = bootAndMove().first;
    const tunedRun = bootToBoard(base);
    const tuned = E.load(patched(base, { PTS_POP: 25 }), 0);
    ok(tuned.rc === 1 && tuned.diag === '' && E.stat(9) === 0, 'hot swap: a changed tuning const swaps in place: rc ' + tuned.rc + ', reset ' + E.stat(9));
    const after = playMove(tunedRun);
    ok(after.board === plain.board && after.score > plain.score, 'hot swap: PTS_POP 25 applies to the next settle (score ' + plain.score + ' became ' + after.score + ', same board)');
    note('hot swap in house 3 after its first move: board, score and screen kept, a changed const applies');
  }

  // ---- 9. a full album: the pity counter stays inside its three bits across Parcels (2.6 slot 21) ----
  {
    const wl = 1464598528 + 1;
    const sum = (w) => { let c = 0; for (let i = 0; i < 26; i++) c = (c * 31 + w[i]) & 0x7fffffff; return c; };
    const w = new Array(64).fill(0);
    w[0] = wl; w[1] = 1 + 3 * 64 + 15 * 65536 + 3 * 1048576; w[2] = 1; w[7] = 10; w[8] = 10; w[13] = 63; w[14] = 63;
    w[19] = (3 + 127 * 8) + (3 + 127 * 8) * 1024 + (3 + 127 * 8) * 1048576;
    w[21] = 7 * 262144;
    w[63] = sum(w);
    E.M._ec_set_limits(2000000, 10000000, 256);
    E.M._ec_set_seed(31);
    E.setSaves(w);
    ok(E.load(patched(SOURCE, { BOT_TRACE: 1 }), 1).rc === 0, 'pity: cold load');
    const run = (mask, n) => { for (let t = 0; t < n; t++) E.tick(t === 0 ? mask : 0); };
    run(0, 20); run(BTN.A, 4); run(0, 10); run(BTN.UP, 4); run(0, 30);
    const slots = [];
    for (let parcel = 0; parcel < 3; parcel++) {
      for (let tap = 0; tap < 3; tap++) { run(BTN.A, 3); run(0, 5); }
      run(0, 60); run(BTN.A, 3); run(0, 10);
      slots.push(E.saves()[21]);
    }
    ok(slots.every((v) => v <= 3 * 262144), 'pity: slot 21 after three Parcels of a full album ' + slots.join(', ') + ' (at most ' + 3 * 262144 + ')');
    ok(((E.saves()[25] >> 5) & 1048575) === 3, 'pity: three Parcels were opened, serial ' + ((E.saves()[25] >> 5) & 1048575));
    // a roll that lands on a shiny keepsake moves on to an unowned one while any is left
    const partial = new Array(64).fill(0);
    partial[0] = wl; partial[1] = 64 + 15 * 65536; partial[2] = 1; partial[7] = 10; partial[13] = 7 + (7 << 6); partial[19] = 3 + 100 * 8;
    const popcount = (v) => { let n = 0; for (let b = v & 63; b; b >>= 1) n += b & 1; return n; };
    const gained = [];
    for (let salt = 1; salt <= 12; salt++) {
      const saved = partial.slice();
      saved[25] = salt * 33554432;
      saved[63] = sum(saved);
      E.setSaves(saved);
      E.load(patched(SOURCE, { BOT_TRACE: 1 }), 1);
      run(0, 20); run(BTN.A, 4); run(0, 10); run(BTN.UP, 4); run(0, 30);
      for (let tap = 0; tap < 3; tap++) { run(BTN.A, 3); run(0, 5); }
      run(0, 60);
      gained.push(popcount(E.saves()[13]) - 3);
    }
    ok(gained.every((n) => n === 1), 'pity: a Parcel opened over three shiny keepsakes always finds a new one, gains ' + gained.join(','));
    note('pity stays clamped');
  }

  // ---- 10. the prize screens wait for their animations: A on the results finishes a beat, a tap on the mantel does not skip a reveal ----
  {
    const statusFields = ['mode', 'beat', 'rt', 'oshow', 'mt', 'hp0', 'hpb0', 'hosts', 'house', 'wick', 'sel'];
    const statusExpr = { mode: 'g_mode', beat: 'g_r_beat', rt: 'g_r_t', oshow: 'g_o_show ? 1 : 0', mt: 'g_screen_t', hp0: 'hp[0]', hpb0: 'hp_before[0]', hosts: 'g_hosts', house: 'g_house', wick: 'g_wick_x', sel: 'g_sel_house' };
    // Wick is moved off the lane while a house is played, so only the route back can put him at the house just played
    const withStatus = (src) => src.replace('    draw_screen();\n}', '    draw_screen();\n    dbg_status();\n}') + '\nfn dbg_status() {\n    if (g_mode == M_BOARD || g_mode == M_RESULTS) { g_wick_x = 0; }\n    trace("M");\n' + statusFields.map((f) => '    tracen(' + statusExpr[f] + ');').join('\n') + '\n}\n';
    const watch = (src, seed, saves) => {
      E.M._ec_set_limits(2000000, 10000000, 256);
      E.M._ec_set_seed(seed);
      E.setSaves(saves || new Array(64).fill(0));
      const r = E.load(src, 1);
      ok(r.rc === 0, 'screens: cold load ' + r.diag.slice(0, 120));
      const run = { lines: [], st: null };
      run.pump = (mask) => {
        E.tick(mask);
        const ls = E.log().split('\n').filter((x) => x !== ''); E.logClear();
        const at = ls.lastIndexOf('M');
        if (at >= 0) { run.st = {}; statusFields.forEach((f, i) => { run.st[f] = +ls[at + 1 + i]; }); ls.splice(at); }
        for (const x of ls) run.lines.push(x);
        return run.st;
      };
      return run;
    };
    const intro = [].concat(new Array(29).fill(0), [BTN.START], new Array(29).fill(0), [BTN.A], new Array(34).fill(0), [BTN.A], [0]);

    // the goal bot plays house 1 on the fast build until the results screen is up
    const fast = { BOT_TRACE: 1, START_HOUSE: 0, SWAP_T: 1, POP_T: 1, RISE_MAX: 96, HINT_IDLE: 0, END_HOLD: 1 };
    const results = watch(withStatus(patched(SOURCE, fast)), 1000);
    let queue = intro.slice(), rs = 31, st = null;
    const rand = (n) => { rs = (Math.imul(rs, 1664525) + 1013904223) >>> 0; return (rs >>> 8) % n; };
    for (let t = 0; t < 6000 && !(st && st.mode === 4); t++) {
      st = results.pump(queue.length ? queue.shift() : 0);
      while (results.lines.length && !['S', 'R', 'E'].includes(results.lines[0])) results.lines.shift();
      const need = results.lines[0] === 'E' ? END_LINES : SETTLE_LINES;
      if (results.lines.length >= need) {
        const blk = results.lines.splice(0, need);
        if (blk[0] === 'S') {
          const { b, l } = decodeBoard(blk, 5);
          const m = chooseGoal(b, l, { house: 0, moves: +blk[2], left: [+blk[3], +blk[4]] }, false, rand);
          if (m) queue = moveQueue(+blk[5 + 2 * N], m.a, m.c);
        }
      }
    }
    ok(st && st.mode === 4 && st.beat === 0, 'screens: the results screen came up at beat 0');
    if (st && st.mode === 4) {
      const tap = () => { results.pump(BTN.A); return results.pump(0); };
      st = tap();
      ok(st.beat === 0 && st.rt < RESULTS_A_GUARD, 'screens: a tap at the start of the summary is ignored, beat ' + st.beat + ' rt ' + st.rt);
      for (let t = 0; t < RESULTS_A_GUARD; t++) st = results.pump(0);
      st = tap();
      ok(st.beat === 1, 'screens: A on the summary goes to the cuddle beat, beat ' + st.beat);
      st = tap();
      ok(st.beat === 1 && st.rt < RESULTS_A_GUARD, 'screens: a tap at the start of the cuddle is ignored, rt ' + st.rt);
      for (let t = 0; t < RESULTS_A_GUARD; t++) st = results.pump(0);
      st = tap();
      ok(st.beat === 1 && st.rt >= 70, 'screens: A during the cuddle finishes it and stays on it: beat ' + st.beat + ' rt ' + st.rt);
      st = tap();
      ok(st.beat === 2 && st.rt < 5, 'screens: the next A moves to the Glints beat: beat ' + st.beat + ' rt ' + st.rt);
      for (let t = 0; t < RESULTS_A_GUARD; t++) st = results.pump(0);
      st = tap();
      ok(st.beat === 2 && st.rt >= 70, 'screens: A just after the guard finishes the Glints beat instead of skipping it: beat ' + st.beat + ' rt ' + st.rt);
      ok(st.hpb0 === 10 && st.hp0 >= st.hpb0, 'screens: hearts are counted from the start of the house: before ' + st.hpb0 + ' now ' + st.hp0);
      // the summary's last A leaves the results for the lane (or the mantel, when a Parcel is warm): Wick is at the house just played, and the next house is selected after a win
      const played = st.house;
      for (let n = 0; n < 40 && st.mode === 4; n++) { for (let t = 0; t < 80; t++) results.pump(0); st = tap(); }
      ok(st.mode === 1 || st.mode === 5, 'screens: the results lead to the lane or the mantel, mode ' + st.mode);
      const wickAt = 8 + played * 32 + 9;
      ok(st.wick >= wickAt && st.wick <= wickAt + 4, 'screens: after the results Wick stands at the house just played, or has taken a step toward the next: ' + st.wick + ' for house ' + (played + 1));
      for (let n = 0; n < 6 && st.mode === 5; n++) { for (let t = 0; t < 50; t++) results.pump(0); results.pump(BTN.B); st = results.pump(0); }
      ok(st.mode === 1 && st.wick >= wickAt && st.wick <= wickAt + 8, 'screens: leaving the mantel keeps Wick where he stood: mode ' + st.mode + ' wick ' + st.wick);
    }

    // the mantel: a warm Parcel opened by three taps stays open until its reveal has played
    const sum = (w) => { let c = 0; for (let i = 0; i < 26; i++) c = (c * 31 + w[i]) & 0x7fffffff; return c; };
    const w = new Array(64).fill(0);
    w[0] = 1464598528 + 1; w[1] = 1 + 15 * 65536; w[2] = 1; w[7] = 10; w[19] = 3 + 100 * 8;
    w[63] = sum(w);
    const mantel = watch(withStatus(patched(SOURCE, { BOT_TRACE: 1 })), 9, w);
    const pumpN = (n) => { for (let t = 0; t < n; t++) mantel.pump(0); return mantel.st; };
    pumpN(20); mantel.pump(BTN.A); pumpN(10); mantel.pump(BTN.UP); pumpN(30);
    ok(mantel.st.mode === 5, 'screens: UP on the lane opens the mantel');
    for (let t = 0; t < 3; t++) { mantel.pump(BTN.A); pumpN(2); }
    ok(mantel.st.oshow === 1, 'screens: three taps open the Parcel');
    mantel.pump(BTN.A);
    ok(pumpN(1).oshow === 1, 'screens: a fourth tap 3 ticks into the reveal does not close it');
    mantel.pump(BTN.B);
    ok(pumpN(1).oshow === 1, 'screens: B does not close it either');
    pumpN(50); mantel.pump(BTN.A);
    ok(pumpN(1).oshow === 0, 'screens: A after the reveal closes it');

    // a replay seats the befriended friends, but not the one the sleeper of house 10 still holds
    const replay = new Array(64).fill(0);
    replay[0] = 1464598528 + 1; replay[1] = 192 + 15 * 65536; replay[2] = 349525; replay[7] = 10;
    replay[63] = sum(replay);
    const lane = watch(withStatus(patched(SOURCE, { BOT_TRACE: 1 })), 9, replay);
    const laneN = (n) => { for (let t = 0; t < n; t++) lane.pump(0); return lane.st; };
    laneN(20); lane.pump(BTN.A);
    laneN(2); lane.pump(BTN.LEFT); laneN(2); lane.pump(BTN.A);
    ok(laneN(5).mode === 1, 'screens: A on the lane at once is ignored, mode ' + lane.st.mode);
    laneN(LANE_A_GUARD); lane.pump(BTN.A);
    ok(laneN(5).mode === 2, 'screens: A on the lane after the guard opens the goal card, mode ' + lane.st.mode);
    lane.pump(BTN.A);
    ok(laneN(5).mode === 2, 'screens: A on the goal card at once is ignored, mode ' + lane.st.mode);
    laneN(CARD_A_GUARD); lane.pump(BTN.A);
    laneN(5);
    ok(lane.st.house === 9 && (lane.st.hosts & 2) === 0, 'screens: a replay of house 10 seats Pip only, hosts ' + lane.st.hosts + ' house ' + lane.st.house);
    note('results and mantel wait for their animations');
  }

  await tutorials(E);
  await screenTips(E);
  await saveDiscipline(E);
  await suspendedBoard(E);
  await basket(E);
  await helpers(E);
  await routing(E);
  await routingNights(E);
  await wishes(E);
  await probes(E);

  console.log(failures ? 'warmlings_test: FAIL (' + failures + ' failures)' : 'warmlings_test: PASS');
  process.exit(failures ? 1 : 0);
}

// ---- 13. tutorials (3.8): the only section run with TIPS 1 ----
// a tip's number in a `T` record (plan 2.4): sightings keep 150000..209999, T15 is 210000 onward; T15 is seen in slot 1's spare album flag, bit 26, because slot 23's bit 21 is the migration bit
const tipBit = (t) => (t < 15 ? t : t + 6);
const tipCode = (t) => tipBit(t) * 10000;
const isTipRecord = (code) => code < 150000 || code >= 210000;
const tipSeenIn = (w, t) => (t === 15 ? (w[1] >> 26) & 1 : (w[23] >> t) & 1);
const tipTable = (name) => SOURCE.match(new RegExp('^const ' + name + ': i64\\[\\d+\\] = \\[([^\\]]*)\\];', 'm'))[1].split(',').map((x) => BigInt(x.trim()));
function tipSession(E, src, seed, saves) {
  E.M._ec_set_limits(2000000, 10000000, 256);
  E.M._ec_set_seed(seed);
  E.setSaves(saves || new Array(64).fill(0));
  const r = E.load(src, 1);
  const s = { rc: r.rc, diag: r.diag, lines: [], blocks: [], tips: [], screen: [], tick: 0, peak: 0 };
  s.pump = (mask) => {
    const rc = E.tick(mask); s.tick++;
    s.peak = Math.max(s.peak, E.stat(1));
    if (rc !== 0 && !s.trapped) { s.trapped = true; ok(false, 'tips: tick ' + s.tick + ' rc ' + rc + ' ' + E.diag().slice(0, 200)); }
    const l = E.log(); if (l) { E.logClear(); for (const x of l.split('\n')) if (x) s.lines.push(x); }
    for (;;) {
      if (!s.lines.length) break;
      const tag = s.lines[0];
      if (tag === 'T') { if (s.lines.length < 2) break; s.lines.shift(); s.tips.push({ code: +s.lines.shift(), tick: s.tick }); continue; }
      if (tag === 'N') { if (s.lines.length < 2) break; s.lines.shift(); s.screen.push({ code: +s.lines.shift(), tick: s.tick }); continue; }
      if (tag === 'V') { s.flashes = (s.flashes || 0) + 1; s.lines.shift(); continue; }
      if (tag !== 'S' && tag !== 'R' && tag !== 'E') { s.lines.shift(); continue; }
      const need = tag === 'E' ? END_LINES : SETTLE_LINES;
      if (s.lines.length < need) break;
      s.blocks.push(s.lines.splice(0, need));
    }
  };
  s.intro = () => { for (let t = 1; t <= 96; t++) s.pump(t === 30 ? BTN.START : (t === 60 || t === 95) ? BTN.A : 0); };
  s.settle = (limit) => { for (let t = 0; t < (limit || 3000); t++) { const i = s.blocks.findIndex((b) => b[0] === 'S'); if (i >= 0) return s.blocks.splice(0, i + 1).pop(); s.pump(0); } return null; };
  s.play = (blk, a, c) => { s.blocks.length = 0; for (const m of moveQueue(+blk[5 + 2 * N], a, c).slice(2)) s.pump(m); };
  return s;
}
// a frame-by-frame probe: it traces V on every frame that newly shows the caption of a later step the tip has no pointer for
const withFlashProbe = (src) => src.replace('    draw_screen();\n}', '    draw_screen();\n    dbg_flash();\n}') + '\nglobal dbg_cap: i64 = -1;\nfn dbg_flash() {\n    if (g_cap != dbg_cap && g_tip >= 0 && g_tip_step > 0 && g_ptr < 0 && g_cap == g_tip * 4 + g_tip_step) { trace("V"); }\n    dbg_cap = g_cap;\n}\n';
const FAST = { SWAP_T: 1, POP_T: 1, RISE_MAX: 96, HINT_IDLE: 0 };
const withTips = (extra) => patched(SOURCE, Object.assign({ TIPS: 1, BOT_TRACE: 1 }, FAST, extra || {}));
const glintSave = (houses, friends) => {
  const w = new Array(64).fill(0); let g = 0;
  for (let h = 0; h < houses; h++) g += 1 << (2 * h);
  w[0] = 1464598528 + 1; w[1] = houses + (friends || 1) * 64 + 15 * 65536; w[2] = g; w[7] = 10;
  if (houses >= 3) w[21] = 1;
  let c = 0; for (let i = 0; i < 26; i++) c = (c * 31 + w[i]) & 0x7fffffff; w[63] = c;
  return w;
};

// opens the pause menu's TIPS book on a save and reports its page count, the page RIGHT stops on and whether B closes it
function bookOpen(E, saves, seed, framesAt) {
  const src = withTips().replace('    draw_screen();\n}', '    draw_screen();\n    dbg_book();\n}') + '\nfn dbg_book() {\n    trace("M");\n    tracen(g_book ? 1 : 0);\n    tracen(book_pages());\n    tracen(g_book_page);\n    tracen(g_paused ? 1 : 0);\n}\n';
  const s = tipSession(E, src, seed, saves);
  let st = null;
  const pump = (m) => { E.tick(m); const ls = E.log().split('\n').filter(Boolean); E.logClear(); const at = ls.lastIndexOf('M'); if (at >= 0) st = { open: +ls[at + 1], pages: +ls[at + 2], page: +ls[at + 3], paused: +ls[at + 4] }; };
  for (let i = 0; i < 30; i++) pump(0);
  pump(BTN.A); for (let i = 0; i < 6; i++) pump(0);
  for (let i = 0; i < 25; i++) pump(0);
  pump(BTN.A); for (let i = 0; i < 40; i++) pump(0);
  pump(BTN.A); for (let i = 0; i < 100; i++) pump(0);
  pump(BTN.START); for (let i = 0; i < 400 && !st.paused; i++) pump(0);
  pump(BTN.DOWN); pump(0); pump(BTN.DOWN); pump(0); pump(BTN.A); pump(0); pump(0);
  const opened = { open: st.open, pages: st.pages };
  const frames = {};
  for (let i = 0; i < 20; i++) { pump(BTN.RIGHT); pump(0); if ((framesAt || []).includes(st.page)) frames[st.page] = Array.from(E.fb()); }
  const last = st.page;
  pump(BTN.B); pump(0);
  return { open: opened.open, pages: opened.pages, last, closed: st.open, frames };
}

async function tutorials(E) {
  const HOUSE = tipTable('TIP_HOUSE').map(Number), MOVE = tipTable('TIP_MOVE').map(Number), PIECES = tipTable('TIP_PIECES'), ROWS = tipTable('TIP_ROWS'), EVENTS = tipTable('TIP_EVENTS').map(Number);
  const houseCount = +SOURCE.match(/^const HOUSES: i64 = (\d+);/m)[1];
  const tipsHere = HOUSE.map((h, t) => t).filter((t) => HOUSE[t] < houseCount);
  const waits = (t) => [0, 1, 2].filter((i) => ((EVENTS[t] >> (5 * i)) & 31) !== 0).length;

  // every tip table has the 16 entries of tips 0..15, and tip_bit puts T15 past the six sightings
  {
    const sizes = ['TIP_HOUSE', 'TIP_MOVE', 'TIP_RUN', 'TIP_SEED', 'TIP_PIECES', 'TIP_EVENTS', 'TIP_ICON', 'TIP_ICON_OVER'].map((n) => tipTable(n).length);
    ok(sizes.every((n) => n === 16) && ROWS.length === 64, 'tips: every tip table has 16 entries and TIP_ROWS 64: ' + sizes.join() + ' ' + ROWS.length);
    const probe = withTips().replace('    draw_screen();\n}', '    draw_screen();\n    dbg_bits();\n}') + '\nfn dbg_bits() {\n    trace("B");\n    tracen(tip_bit(0));\n    tracen(tip_bit(14));\n    tracen(tip_bit(15));\n}\n';
    const s0 = tipSession(E, probe, 1);
    E.tick(0);
    const log = E.log().split('\n').filter(Boolean);
    const at = log.indexOf('B');
    ok(s0.rc === 0 && at >= 0 && log.slice(at + 1, at + 4).join() === '0,14,21', 'tips: tip_bit maps T0 to 0, T14 to 14 and T15 to 21: ' + log.slice(at, at + 4).join() + ' ' + s0.diag);
    E.logClear();
  }

  // every caption line fits the plate: 139 px by textw in a probe cart made from the cart's own switches
  {
    const body = SOURCE.slice(SOURCE.indexOf('fn tip_text('), SOURCE.indexOf('fn combo_list()')) + SOURCE.slice(SOURCE.indexOf('fn screen_tip_text('), SOURCE.indexOf('fn screen_tip_bracket()'));
    const lines = [...body.matchAll(/text\("([^"]*)"\)/g)].flatMap((m) => m[1].split('\\n'));
    const probe = '@entry\nfn boot() -> i64 {\n' + lines.map((l) => '    tracen(textw("' + l + '"));').join('\n') + '\n    return 1;\n}\n@on_tick\nfn tick() { }\n';
    const r = E.load(probe, 1);
    E.tick(0);
    const widths = E.log().split('\n').filter(Boolean).map(Number); E.logClear();
    ok(r.rc === 0 && widths.length === lines.length && widths.every((w) => w <= 139), 'tips: every caption and title line is at most 139 px wide (widest ' + Math.max(...widths) + ', ' + lines.length + ' lines)');
  }

  for (const t of tipsHere) {
    const h = HOUSE[t];
    const src = withTips({ START_HOUSE: h });
    const s = tipSession(E, src, 5000 + t);
    ok(s.rc === 0 && !s.diag, 'tip ' + t + ': compiles');
    s.intro();
    let blk = s.settle();
    ok(!!blk, 'tip ' + t + ': the house settled');
    if (!blk) continue;
    const { b } = decodeBoard(blk, 5);
    const bad = [];
    for (let c = 0; c < N * N; c++) {
      if ((b[c] & 7) === 7) continue;
      let want = Number((ROWS[t * 4 + Math.floor(c / 16)] >> BigInt(3 * (c % 16))) & 7n);
      for (let i = 0; i < 4; i++) { const v = Number((PIECES[t] >> BigInt(13 * i)) & 8191n); if (v > 0 && (v & 63) === c) want = v >> 6; }
      if (b[c] !== want) bad.push(c + ':' + b[c] + '/' + want);
    }
    ok(bad.length === 0, 'tip ' + t + ': the first board is the scripted board: ' + bad.join(' '));
    ok(+blk[5 + 2 * N] === (MOVE[t] >> 6) && +blk[6 + 2 * N] === MOVE[t], 'tip ' + t + ': the cursor and the hint are on the scripted move');
    ok(s.tips.length === 1 && s.tips[0].code === tipCode(t), 'tip ' + t + ': its first caption shows at once: ' + JSON.stringify(s.tips));
    // the pointer's move, then the pointer after every settle, until the tip ends
    let moves = 0;
    const unpointed = [];
    while (moves < 14 && !s.tips.some((x) => x.code === tipCode(t) + 9900) && blk) {
      const hint = +blk[6 + 2 * N], pointer = +blk[7 + 2 * N];
      if (+blk[8 + 2 * N] >= 0 && pointer < 0) unpointed.push(moves);
      s.play(blk, hint >> 6, hint & 63);
      blk = s.settle();
      moves++;
      if (t === 15 && moves === 1) {
        // the scripted run scrubs the one clump above it: one of house 31's three SWEEP steps done, the other two clumps sunk a row, the house goes on
        ok(!!blk && !s.blocks.some((x) => x[0] === 'E'), 'tip 15: the house goes on after the scripted move');
        if (blk) {
          const clumps = decodeBoard(blk, 5).b.map((v, c) => (isClump(v) ? c : -1)).filter((c) => c >= 0);
          ok(+blk[3] === 2 && clumps.join() === '12,28', 'tip 15: the scripted move scrubs the clump above its run and no other: SWEEP left ' + blk[3] + ', clumps at ' + clumps.join());
        }
      }
    }
    ok(unpointed.length === 0, 'tip ' + t + ': while the pointer is followed, a settle with the tip running always has a pointer: after move ' + unpointed.join());
    if (!blk && process.env.WL_DEBUG) console.log('DEBUG tip ' + t + ' lines ' + JSON.stringify(s.lines.slice(0, 12)) + ' blocks ' + s.blocks.map((b) => b[0]).join() + ' tick ' + s.tick);
    const steps = s.tips.map((x) => x.code).filter(isTipRecord);
    const want = [tipCode(t)];
    for (let i = 1; i <= waits(t); i++) want.push(tipCode(t) + i * 100);
    want.push(tipCode(t) + 9900);
    ok(steps.length === want.length && steps.every((c, i) => i === 0 || i === steps.length - 1 ? c === want[i] : Math.floor(c / 100) === want[i] / 100), 'tip ' + t + ': every step shows in order and the tip ends: ' + JSON.stringify(steps) + ' after ' + moves + ' moves');
    ok(moves <= 3 + waits(t), 'tip ' + t + ': following the pointer finishes it within ' + (3 + waits(t)) + ' moves, took ' + moves);
    ok(tipSeenIn(E.saves(), t) === 1, 'tip ' + t + ': its seen bit is set (slot ' + (t === 15 ? 1 : 23) + ')');
  }
  note('tips: ' + tipsHere.length + ' scripted boards, steps, pointer and slot 23');

  // B with nothing lifted ends a tip; B with a piece lifted drops it and the tip stays; the start of a tip never takes a swap away
  {
    const t = 3, h = HOUSE[t];
    const s = tipSession(E, withTips({ START_HOUSE: h }), 77);
    s.intro();
    const blk = s.settle();
    s.pump(BTN.A); s.pump(0); s.pump(BTN.B); s.pump(0); s.pump(0);
    ok(!s.tips.some((x) => x.code === tipCode(t) + 9900) && tipSeenIn(E.saves(), t) === 0, 'tip skip: B with a piece lifted only drops it');
    s.pump(BTN.B); s.pump(0); s.pump(0);
    ok(s.tips.some((x) => x.code === tipCode(t) + 9900) && tipSeenIn(E.saves(), t) === 1, 'tip skip: B with nothing lifted ends the tip and marks it seen');
    ok(!!blk && true, 'tip skip: ran');
  }

  // another matching move while a tip waits on its first step: the brackets come back only while the scripted move still makes the step's event, and following them shows it; otherwise the tip ends at once
  {
    const bad = [];
    let followed = 0;
    for (const t of tipsHere) {
      const makes = [4, 5, 6, 16].includes(EVENTS[t] & 31);
      HOUSE_KINDS = kindsOf(HOUSE[t]);
      const first = tipSession(E, withTips({ START_HOUSE: HOUSE[t] }), 6000 + t);
      first.intro();
      const start = first.settle();
      if (!start) { bad.push(t + ' no board'); continue; }
      const { b, l } = decodeBoard(start, 5);
      const others = legalMoves(b, l).filter((m) => m.a * 64 + m.c !== MOVE[t]);
      for (const m of makes ? others : others.slice(0, 1).concat(others.slice(-1))) {
        const s = tipSession(E, withTips({ START_HOUSE: HOUSE[t] }), 6000 + t);
        s.intro();
        const blk = s.settle();
        s.play(blk, m.a, m.c);
        let next = s.settle();
        const stepCode = (x) => x.code > tipCode(t) && x.code < tipCode(t) + 9900;
        const ended = s.tips.some((x) => x.code === tipCode(t) + 9900);
        const advanced = s.tips.some(stepCode);
        const label = t + ' ' + m.a + '-' + m.c;
        if (!advanced && !ended) {
          if (!next || +next[6 + 2 * N] !== MOVE[t]) { bad.push(label + ' no brackets'); continue; }
          s.play(next, MOVE[t] >> 6, MOVE[t] & 63);
          next = s.settle();
          followed++;
          if (!s.tips.some(stepCode)) bad.push(label + ' the restored brackets show no ' + (EVENTS[t] & 31));
        }
      }
    }
    ok(bad.length === 0, 'tip pointer: after another matching move the brackets return only while they make the first event, or the tip ends: ' + bad.join(', '));
    ok(followed > 0, 'tip pointer: some restored brackets were followed');
  }

  // off the pointer's path: the tip is run with one to three moves of the player's own, then the pointer is followed
  {
    const TICK_CAP = 550000;
    const done = (s, t) => s.tips.some((x) => x.code === tipCode(t) + 9900);
    const stepShown = (s, t) => s.tips.some((x) => x.code > tipCode(t) && x.code < tipCode(t) + 9900);
    const offPath = (t, seq) => {
      HOUSE_KINDS = kindsOf(HOUSE[t]);
      const s = tipSession(E, withFlashProbe(withTips({ START_HOUSE: HOUSE[t] })), 6000 + t);
      s.intro();
      let blk = s.settle();
      const bare = [];
      for (const [a, c] of seq) { if (!blk || done(s, t) || stepShown(s, t)) break; s.play(blk, a, c); blk = s.settle(); }
      const restored = !!blk && !done(s, t) && !stepShown(s, t) && +blk[7 + 2 * N] === MOVE[t];
      let moves = 0;
      while (blk && moves < 14 && !done(s, t)) {
        if (+blk[8 + 2 * N] >= 0 && +blk[9 + 2 * N] > 0 && +blk[10 + 2 * N] >= 0 && +blk[7 + 2 * N] < 0) bare.push(moves);
        const hint = +blk[6 + 2 * N];
        s.play(blk, hint >> 6, hint & 63);
        blk = s.settle();
        moves++;
      }
      return { s, restored, bare, event: stepShown(s, t), flashes: s.flashes || 0 };
    };
    const firstMoves = (t) => {
      HOUSE_KINDS = kindsOf(HOUSE[t]);
      const s = tipSession(E, withTips({ START_HOUSE: HOUSE[t] }), 6000 + t);
      s.intro();
      const { b, l } = decodeBoard(s.settle(), 5);
      return legalMoves(b, l).filter((m) => m.a * 64 + m.c !== MOVE[t]).map((m) => [m.a, m.c]);
    };
    const heavy = [], bareCaptions = [], flashed = [];
    let runs = 0;
    for (const t of [5, 6, 8].filter((x) => tipsHere.includes(x))) {
      for (const move of firstMoves(t)) {
        const r = offPath(t, [move]);
        runs++;
        if (r.s.peak >= TICK_CAP) heavy.push(t + ' ' + move.join('-') + ' ' + r.s.peak);
        if (r.bare.length) bareCaptions.push(t + ' ' + move.join('-'));
        if (r.flashes) flashed.push(t + ' ' + move.join('-'));
      }
    }
    const crash = offPath(6, [[9, 17], [12, 13], [36, 44]]);
    if (crash.s.peak >= TICK_CAP) heavy.push('6 9-17 12-13 36-44 ' + crash.s.peak);
    ok(heavy.length === 0, 'tip pointer: the search after off moves stays under ' + TICK_CAP + ' units in a tick (' + runs + ' one-move paths on tips 5, 6 and 8, and the three-move path that once trapped): ' + heavy.join(', '));
    ok(bareCaptions.length === 0, 'tip pointer: a later step shows its caption only while a move makes its event: ' + bareCaptions.join(', '));
    ok(flashed.length === 0, 'tip pointer: no frame shows a later step\'s caption while the tip has no pointer for it, the cascade included: ' + flashed.join(', '));

    // B with the caption hidden skips nothing the player was shown: the tip ends for this visit and its bit stays clear
    if (tipsHere.includes(5)) {
      HOUSE_KINDS = kindsOf(HOUSE[5]);
      const s = tipSession(E, withTips({ START_HOUSE: HOUSE[5] }), 6005);
      s.intro();
      let blk = s.settle();
      s.play(blk, 5, 13);
      blk = s.settle();
      const hidden = +blk[8 + 2 * N] === 5 && +blk[9 + 2 * N] > 0 && +blk[7 + 2 * N] < 0 && +blk[10 + 2 * N] < 0;
      ok(hidden, 'tip skip: the off move 5-13 on tip 5 reaches a later step with no pointer and no caption');
      s.pump(BTN.B); s.pump(0); s.pump(0);
      ok(s.tips.some((x) => x.code === 5 * 10000 + 9900) && ((E.saves()[23] >> 5) & 1) === 0, 'tip skip: B with the caption hidden ends the tip for this visit and leaves its bit clear');
    }

    // every restored bracket leads to the step's event: the restored move makes the runs of the scripted board through the same cells
    const strided = (list, every) => list.filter((_, i) => i % every === 0);
    const KNOWN = { 1: [[[44, 52], [35, 43]], [[51, 52], [35, 43]]], 9: [[[21, 22], [10, 18]], [[21, 22], [41, 49]], [[48, 56], [41, 49]], [[50, 58], [43, 51]], [[51, 59], [42, 50]]] };
    const misleading = [];
    let restoredPairs = 0;
    for (const t of [1, 9].filter((x) => tipsHere.includes(x))) {
      const pairs = KNOWN[t].slice();
      for (const first of strided(firstMoves(t), 3)) {
        const s = tipSession(E, withTips({ START_HOUSE: HOUSE[t] }), 6000 + t);
        s.intro();
        s.play(s.settle(), first[0], first[1]);
        const cur = s.settle();
        if (!cur || done(s, t) || stepShown(s, t) || +cur[7 + 2 * N] !== MOVE[t]) continue;
        const { b, l } = decodeBoard(cur, 5);
        for (const m of strided(legalMoves(b, l).filter((x) => x.a * 64 + x.c !== MOVE[t]), 3)) pairs.push([first, [m.a, m.c]]);
      }
      for (const pair of pairs) {
        const r = offPath(t, pair);
        if (!r.restored) continue;
        restoredPairs++;
        if (!r.event) misleading.push(t + ' ' + pair.map((m) => m.join('-')).join(' then '));
      }
    }
    ok(misleading.length === 0, 'tip pointer: after two off moves every restored bracket leads to the step\'s event: ' + misleading.join(', '));
    ok(restoredPairs > 0, 'tip pointer: some two-move paths were restored (' + restoredPairs + ')');
  }

  // a tip that ended without finishing runs again on the next play of its house, a house won in wave 1 does not run its tip, and slot 23 keeps its migration bit
  {
    const t = 3, h = HOUSE[t];
    const sumOf = (w) => { let c = 0; for (let i = 0; i < 26; i++) c = (c * 31 + w[i]) & 0x7fffffff; return c; };
    const ends = (word) => {
      const w = glintSave(h + 1);
      w[23] = word; w[63] = sumOf(w);
      const s = tipSession(E, withTips({}), 7000 + t, w);
      for (let i = 0; i < 30; i++) s.pump(0);
      s.pump(BTN.A); for (let i = 0; i < 6; i++) s.pump(0);
      s.pump(BTN.LEFT); for (let i = 0; i < 25; i++) s.pump(0);
      s.pump(BTN.A); for (let i = 0; i < 35; i++) s.pump(0);
      s.pump(BTN.A);
      s.settle();
      return s.tips.length > 0 && s.tips[0].code === tipCode(t);
    };
    ok(!ends(0), 'tip rerun: a save without the migration bit counts a house with Glints as seen');
    ok(ends(2097152), 'tip rerun: a save with the migration bit and no tip bit runs the tip of a house with Glints');
    ok(!ends(2097152 + (1 << t)), 'tip rerun: with its bit set the tip does not run');
  }

  // a replay (the house has Glints) shows no tip and does not start from the scripted board; SELECT on the goal card plays it again and leaves slot 23 alone
  {
    const t = 3, h = HOUSE[t];
    const w = glintSave(h + 1);
    const s = tipSession(E, withTips(), 88, w);
    for (let i = 0; i < 30; i++) s.pump(0);
    s.pump(BTN.A); for (let i = 0; i < 6; i++) s.pump(0);
    s.pump(BTN.LEFT); for (let i = 0; i < 25; i++) s.pump(0);
    s.pump(BTN.A); for (let i = 0; i < 35; i++) s.pump(0);
    s.pump(BTN.A);
    const blk = s.settle();
    ok(!!blk && s.tips.length === 0, 'tip replay: a house with Glints shows no tip: ' + JSON.stringify(s.tips));
    const { b } = decodeBoard(blk, 5);
    const scripted = [];
    for (let c = 0; c < N * N; c++) scripted.push(Number((ROWS[t * 4 + Math.floor(c / 16)] >> BigInt(3 * (c % 16))) & 7n));
    ok(b.filter((v, c) => (v & 7) !== 7 && (v & 7) !== scripted[c]).length > 10, 'tip replay: its board is a seeded board, not the scripted one');
    const again = tipSession(E, withTips(), 89, w);
    for (let i = 0; i < 30; i++) again.pump(0);
    again.pump(BTN.A); for (let i = 0; i < 6; i++) again.pump(0);
    again.pump(BTN.LEFT); for (let i = 0; i < 25; i++) again.pump(0);
    again.pump(BTN.A); for (let i = 0; i < 35; i++) again.pump(0);
    again.pump(BTN.SELECT); for (let i = 0; i < 40; i++) again.pump(0);
    const first = again.settle();
    ok(!!first && again.tips.length >= 1 && again.tips[0].code === tipCode(t), 'tip replay: SELECT on the goal card plays the tip again: ' + JSON.stringify(again.tips));
    ok(E.saves()[23] === 0, 'tip replay: slot 23 is untouched by a replay');
  }

  // a lucky GROW, BELLOWS or POTBELLY in a replay of house 1 shows its caption once and sets its bit
  {
    const w = glintSave(1);
    const seen = new Set();
    let after = 0;
    for (let seed = 1; seed <= 8; seed++) {
      const s = tipSession(E, withTips(), 300 + seed, w);
      for (let i = 0; i < 30; i++) s.pump(0);
      s.pump(BTN.A); for (let i = 0; i < 6; i++) s.pump(0);
      s.pump(BTN.LEFT); for (let i = 0; i < 25; i++) s.pump(0);
      s.pump(BTN.A); for (let i = 0; i < 35; i++) s.pump(0);
      s.pump(BTN.A);
      let blk = s.settle(), moves = 0;
      while (blk && moves < 12) {
        const hint = +blk[6 + 2 * N];
        s.play(blk, hint >> 6, hint & 63);
        blk = s.settle(); moves++;
      }
      for (const x of s.tips) { ok(x.code >= 150000 && x.code < 210000, 'sighting: only sightings show in a replay: ' + x.code); }
      const codes = s.tips.map((x) => x.code);
      ok(new Set(codes).size === codes.length, 'sighting: each shows once: ' + codes.join());
      ok(codes.length <= 2, 'sighting: at most two a house: ' + codes.join());
      for (const c of codes) { seen.add(c); ok(((E.saves()[23] >> (c / 10000 - 15 + 15)) & 1) === 1, 'sighting ' + c + ': its bit is set'); }
      after += codes.length;
    }
    ok(after > 0, 'sighting: at least one lucky event was captioned in eight plays: ' + [...seen].join());
  }

  // the TIPS book pages through the tips that count seen, plus the combos
  {
    const seenTips = HOUSE.filter((h) => h < 4).length;
    const st = bookOpen(E, glintSave(4), 91);
    ok(st && st.open === 1 && st.pages === seenTips + 1, 'tips book: opens from the pause menu with one page per tip counted seen and the combos: ' + JSON.stringify(st) + ' want ' + (seenTips + 1));
    ok(st.last === seenTips, 'tips book: RIGHT stops on the last page, page ' + st.last);
    ok(st.closed === 0, 'tips book: B closes it');
  }
  note('tips: skip, replay, SELECT, sightings and the book');

  // ---- 14. a version-1 save: a real save of the wave-1 cart (houses 1 to 7 won) loads with its progress and the tip rules of 2.6 ----
  {
    const fixture = new Array(64).fill(0);
    [1464598529, 983111, 10682, 0, 0, 347, 0, 14680323, 0, 0, 0, 0, 0, 103, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 212, 369098996].forEach((v, i) => { fixture[i] = v; });
    fixture[63] = 2043844625;
    const sum = (w) => { let c = 0; for (let i = 0; i < 26; i++) c = (c * 31 + w[i]) & 0x7fffffff; return c; };
    ok(sum(fixture) === fixture[63], 'version 1: the pinned fixture has its checksum');
    const s = tipSession(E, withTips(), 500, fixture);
    s.pump(0);
    ok(JSON.stringify(E.saves()) === JSON.stringify(fixture), 'version 1: loading writes no word');
    for (let i = 0; i < 40; i++) s.pump(0);
    ok(JSON.stringify(E.saves()) === JSON.stringify(fixture), 'version 1: 40 idle ticks write no word');
    s.lines.length = 0;
    E.M._ec_reset(); E.tick(0);
    const l = E.log().split('\n'); E.logClear();
    const at = l.indexOf('L');
    ok(at >= 0 && l.slice(at + 1, at + 5).join(' ') === '7 347 1 0', 'version 1: the lane line is 7 houses, 347 Buttons, Pip, no Parcel: ' + l.slice(at, at + 5).join(' '));
    // the lane opens at house 8, which runs T7 first; T0 to T6 count seen (their houses have Glints)
    const t = tipSession(E, withTips(), 501, fixture);
    t.intro();
    let blk = t.settle();
    ok(!!blk && t.tips.length === 1 && t.tips[0].code === 70000, 'version 1: house 8 opens on tip 7: ' + JSON.stringify(t.tips));
    let moves = 0;
    while (blk && moves < 12 && !t.tips.some((x) => x.code === 79900)) { const hint = +blk[6 + 2 * N]; t.play(blk, hint >> 6, hint & 63); blk = t.settle(); moves++; }
    const w2 = E.saves();
    ok(w2[23] === 2097152 + 255, 'version 1: slot 23 holds the migration bit, tips 0 to 6 (their houses have Glints) and bit 7: ' + w2[23]);
    ok(w2.slice(54, 63).every((v) => v === 0) && w2[63] === sum(w2), 'version 1: slots 54..62 stay 0 and slot 63 holds the checksum');
    ok(w2[26] === SB_MAGIC && w2[53] === boardSum(w2), 'version 1: the settle after the tip ended keeps the board: slot 26 magic, slot 53 its checksum');
    for (const h of [0, 3, 6]) ok(((w2[2] >> (2 * h)) & 3) === ((fixture[2] >> (2 * h)) & 3), 'version 1: the Glints of house ' + (h + 1) + ' survive');
    ok(w2[5] === 347 || w2[5] > 347, 'version 1: the Buttons survive');
    // every tip bit set (and its checksum fixed): no tip anywhere
    const all = fixture.slice(); all[23] = 2097151; all[63] = sum(all);
    const u = tipSession(E, withTips(), 502, all);
    u.intro();
    ok(!!u.settle() && u.tips.length === 0, 'version 1: with every tip bit set nothing shows: ' + JSON.stringify(u.tips));
    const book = bookOpen(E, fixture, 503);
    ok(book.open === 1 && book.pages === 8, 'version 1: the TIPS book has tips 0 to 6 and the combos, 8 pages: ' + JSON.stringify(book));
    // slot 23's bit 21 is the migration bit and never T15; T15 is seen in slot 1's flag bit 26 alone
    {
      const migrated = fixture.slice(); migrated[23] = 4194303; migrated[63] = sum(migrated);
      const flagged = migrated.slice(); flagged[1] += 67108864; flagged[63] = sum(flagged);
      const a = bookOpen(E, migrated, 504), b = bookOpen(E, flagged, 505);
      ok(a.open === 1 && a.pages === 16, 'version 1: slot 23 with every bit of 0..21 set has 15 tip pages and the combos, no T15 page: ' + JSON.stringify(a));
      ok(b.open === 1 && b.pages === 17, 'version 1: slot 1\'s flag bit 26 adds the T15 page: ' + JSON.stringify(b));
    }
    // a second real wave-1 save: ten houses won, Pip and Coalby, a Parcel; the lane opens at house 11, which runs the frost tip with both friends seated
    {
      const ten = new Array(64).fill(0);
      [1464598529, 983242, 616890, 0, 0, 480, 0, 23073169, 8396965, 0, 0, 0, 0, 4276335, 0, 0, 0, 0, 0, 66, 0, 0, 0, 0, 393, 369099124].forEach((v, i) => { ten[i] = v; });
      ten[63] = 743310295;
      ok(sum(ten) === ten[63], 'version 1 (ten houses): the pinned fixture has its checksum');
      const v = tipSession(E, withTips(), 504, ten);
      v.pump(0);
      ok(JSON.stringify(E.saves()) === JSON.stringify(ten), 'version 1 (ten houses): loading writes no word');
      v.intro();
      let b2 = v.settle();
      ok(!!b2 && v.tips.length === 1 && v.tips[0].code === 90000, 'version 1 (ten houses): house 11 opens on tip 9: ' + JSON.stringify(v.tips));
      const seated = b2 ? decodeBoard(b2, 5).b.filter((x) => x >= 32 && (x & 7) !== 7).map((x) => x & 7).sort().join() : '';
      ok(seated === '1,2', 'version 1 (ten houses): Pip and Coalby are seated: ' + seated);
      let n2 = 0;
      while (b2 && n2 < 12 && !v.tips.some((x) => x.code === 99900)) { const hint = +b2[6 + 2 * N]; v.play(b2, hint >> 6, hint & 63); b2 = v.settle(); n2++; }
      const after = E.saves();
      const changed = after.map((x, i) => x !== ten[i] ? i : -1).filter((i) => i >= 0);
      const outside = changed.filter((i) => i < 26 || i > 53);
      ok(outside.join() === '20,21,23,63' && after[21] === 1 && after[23] === 2097152 + 1023 && after[26] === SB_MAGIC && after[53] === boardSum(after), 'version 1 (ten houses): outside the suspended board only slots 20 and 21 (night 1 begins at the lane), 23 (the migration bit, tips 0 to 8 and bit 9) and the checksum change, and the settle that follows a move keeps the board: ' + changed.join() + ' slot 23 ' + after[23]);
    }
    // wave 2 saves (plan 2.6): a real save of the wave 2 cart with 23 houses won, Coalby hosting but never befriended
    {
      const sum = (w) => { let c = 0; for (let i = 0; i < 26; i++) c = (c * 31 + w[i]) & 0x7fffffff; return c; };
      const base = [1464598529, 983383, 357913941, 22229, 0, 229, 0, 11555104, 9437323, 13635793, 0, 0, 0, 8209, 0, 4, 0, 0, 0, 65, 0, 0, 0, 0, 413, 369098923];
      const cases = [
        { name: 'W2A', edit: {}, checksum: 367060613, night: 1, tips: 2097152 + 16383 },
        { name: 'W2B', edit: { 23: 2097151, 21: 524288 }, checksum: 1242096324, night: 524289, tips: 4194303 },
      ];
      for (const c of cases) {
        const w = new Array(64).fill(0);
        base.forEach((v, i) => { w[i] = v; });
        for (const k of Object.keys(c.edit)) w[k] = c.edit[k];
        w[63] = sum(w);
        ok(w[63] === c.checksum, c.name + ': the pinned fixture has its checksum: ' + w[63]);
        const s = tipSession(E, withTips({ TIPS: 0 }), 506, w);
        for (let i = 0; i < 41; i++) s.pump(0);
        ok(JSON.stringify(E.saves()) === JSON.stringify(w), c.name + ': loading and 40 title ticks write no word');
        s.lines.length = 0;
        E.M._ec_reset(); E.tick(0);
        const l = E.log().split('\n'); E.logClear();
        const at = l.indexOf('L');
        ok(at >= 0 && l.slice(at + 1, at + 5).join(' ') === '23 229 5 1', c.name + ': the lane line is 23 houses, 229 Buttons, Pip and Curl, a paper Parcel: ' + l.slice(at, at + 5).join(' '));
        s.pump(BTN.START); s.pump(0);
        for (let i = 0; i < 60; i++) s.pump(0);
        const after = E.saves();
        const changed = after.map((x, i) => x !== w[i] ? i : -1).filter((i) => i >= 0);
        ok(changed.join() === '20,21,23,63' && after[21] === c.night && after[23] === c.tips && after[63] === sum(after), c.name + ': the lane entry writes night 1 (slots 20 and 21), the tip migration (slot 23) and the checksum, and nothing else: ' + changed.join() + ' slot 21 ' + after[21] + ' slot 23 ' + after[23]);
      }
    }
    note('version 1: progress, tip bits, no extra writes, the book');
  }
}


// ---- 15. rules probes: the cart's own functions run on boards the probe sets up, and the result is read back ----
// ---- 13b. save discipline (plan 6.4): nothing is written between a move's swap and its settle, and START on a busy board opens the pause at the next idle tick ----
async function saveDiscipline(E) {
  const withPhase = (src) => src.replace('    draw_screen();\n}', '    draw_screen();\n    dbg_phase();\n}') + '\nfn dbg_phase() {\n    trace("Q");\n    tracen(g_mode);\n    tracen(g_phase);\n    tracen(g_paused ? 1 : 0);\n    tracen(g_moves);\n}\n';
  // a session that follows the hint and records every tick that changed a save word, with the board's phase after that tick
  const session = (opt, seed, saves) => {
    const src = withPhase(patched(SOURCE, Object.assign({ BOT_TRACE: 1 }, opt)));
    E.M._ec_set_limits(2000000, 10000000, 256);
    E.M._ec_set_seed(seed);
    E.setSaves(saves || new Array(64).fill(0));
    const r = E.load(src, 1);
    ok(r.rc === 0 && !r.diag, 'save discipline: compiles ' + r.diag.slice(0, 120));
    const s = { lines: [], blocks: [], tips: [], writes: [], st: null, tick: 0, prev: E.saves() };
    s.pump = (mask) => {
      E.tick(mask); s.tick++;
      const ls = E.log().split('\n').filter(Boolean); E.logClear();
      const at = ls.lastIndexOf('Q');
      if (at >= 0) { s.st = { mode: +ls[at + 1], phase: +ls[at + 2], paused: +ls[at + 3], moves: +ls[at + 4] }; ls.splice(at, 5); }
      for (const x of ls) s.lines.push(x);
      for (;;) {
        if (!s.lines.length) break;
        const tag = s.lines[0];
        if (tag === 'T') { if (s.lines.length < 2) break; s.lines.shift(); s.tips.push(+s.lines.shift()); continue; }
        if (tag !== 'S' && tag !== 'R' && tag !== 'E') { s.lines.shift(); continue; }
        const need = tag === 'E' ? END_LINES : SETTLE_LINES;
        if (s.lines.length < need) break;
        s.blocks.push(s.lines.splice(0, need));
      }
      const w = E.saves();
      const changed = w.map((v, i) => v !== s.prev[i] ? i : -1).filter((i) => i >= 0);
      if (changed.length && s.st) s.writes.push({ tick: s.tick, slots: changed.join(), mode: s.st.mode, phase: s.st.phase, paused: s.st.paused });
      s.prev = w;
      return s.st;
    };
    s.intro = () => { for (let t = 1; t <= 96; t++) s.pump(t === 30 ? BTN.START : (t === 60 || t === 95) ? BTN.A : 0); };
    s.settle = (limit) => { for (let t = 0; t < (limit || 3000); t++) { const i = s.blocks.findIndex((b) => b[0] === 'S'); if (i >= 0) return s.blocks.splice(0, i + 1).pop(); s.pump(0); } return null; };
    // the presses of a move, the last of which starts the swap; the session is then in the swap phase
    s.move = (blk, a, c) => { s.blocks.length = 0; for (const m of moveQueue(+blk[5 + 2 * N], a, c).slice(2)) s.pump(m); };
    return s;
  };
  const onBoard = (w) => w.mode === 3;
  // P_END (6) is the one busy phase that may write: entering it keeps the board with the ended flag (3.6.1)
  const midCascade = (w) => onBoard(w) && w.phase !== 0 && w.phase !== 6;
  const hintMove = (blk) => { const hint = +blk[6 + 2 * N]; return [hint >> 6, hint & 63]; };
  const FAST_RUN = { TIPS: 1, SWAP_T: 1, POP_T: 1, RISE_MAX: 96, HINT_IDLE: 0 };

  // every tip played to its end, then eight replays of house 1 with their lucky sightings: no write while the board is busy
  {
    const HOUSE = tipTable('TIP_HOUSE').map(Number);
    const houseCount = +SOURCE.match(/^const HOUSES: i64 = (\d+);/m)[1];
    const bad = [];
    let tipEnds = 0, sightings = 0, written = 0;
    for (let t = 0; t < HOUSE.length; t++) {
      if (HOUSE[t] >= houseCount) continue;
      const s = session(Object.assign({ START_HOUSE: HOUSE[t] }, FAST_RUN), 6000 + t);
      s.intro();
      let blk = s.settle(), moves = 0;
      while (blk && moves < 14 && !s.tips.includes(tipCode(t) + 9900)) { const [a, c] = hintMove(blk); s.move(blk, a, c); blk = s.settle(); moves++; }
      if (s.tips.includes(tipCode(t) + 9900)) tipEnds++;
      for (const x of s.writes.filter((v) => midCascade(v))) bad.push('tip ' + t + ' tick ' + x.tick + ' slots ' + x.slots + ' phase ' + x.phase);
      written += s.writes.length;
      ok(tipSeenIn(E.saves(), t) === 1, 'save discipline: tip ' + t + ' is in the save after the settle that follows its end');
    }
    const w = glintSave(1);
    for (let seed = 1; seed <= 8; seed++) {
      const s = session(FAST_RUN, 300 + seed, w);
      for (let i = 0; i < 30; i++) s.pump(0);
      s.pump(BTN.A); for (let i = 0; i < 6; i++) s.pump(0);
      s.pump(BTN.LEFT); for (let i = 0; i < 25; i++) s.pump(0);
      s.pump(BTN.A); for (let i = 0; i < 35; i++) s.pump(0);
      s.pump(BTN.A);
      let blk = s.settle(), moves = 0;
      while (blk && moves < 12) { const [a, c] = hintMove(blk); s.move(blk, a, c); blk = s.settle(); moves++; }
      sightings += s.tips.filter((c) => c >= 150000 && c < 210000).length;
      for (const x of s.writes.filter((v) => midCascade(v))) bad.push('replay ' + seed + ' tick ' + x.tick + ' slots ' + x.slots + ' phase ' + x.phase);
      for (const c of s.tips.filter((v) => v >= 150000 && v < 210000)) ok(((E.saves()[23] >> (c / 10000)) & 1) === 1, 'save discipline: sighting ' + c + ' is in the save by the next settle');
    }
    ok(bad.length === 0, 'save discipline: no word is written while the board is busy: ' + bad.slice(0, 6).join(' | '));
    ok(tipEnds > 8 && sightings > 0 && written > 0, 'save discipline: the run covered tip ends (' + tipEnds + '), sightings (' + sightings + ') and writes (' + written + ')');
  }

  // START on a busy board waits for the board: a valid move, a swap that makes no match, and START on an idle board
  {
    const R = rules(5);
    const real = { START_HOUSE: 2, TIPS: 0 };
    const idleStart = session(real, 41);
    idleStart.intro();
    idleStart.settle();
    idleStart.pump(BTN.START);
    ok(idleStart.pump(0).paused === 1, 'queued pause: START on an idle board pauses at once');

    // 4 ticks after the press that starts the swap, START; the pause opens on the first idle tick, with the move spent
    const valid = session(real, 42);
    valid.intro();
    let blk = valid.settle();
    const movesBefore = valid.st.moves, [a, c] = hintMove(blk);
    valid.move(blk, a, c);
    ok(valid.st.phase === 1, 'queued pause: the last press of a move starts the swap, phase ' + valid.st.phase);
    for (let i = 0; i < 4; i++) valid.pump(0);
    ok(valid.st.phase !== 0 && valid.st.paused === 0, 'queued pause: still busy 4 ticks into the move');
    valid.pump(BTN.START);
    let early = valid.st.paused === 1, ticks = 0;
    while (!valid.st.paused && ticks < 400) { valid.pump(0); ticks++; if (valid.st.phase !== 0 && valid.st.paused) early = true; }
    ok(valid.st.paused === 1 && valid.st.phase === 0 && !early, 'queued pause: after a valid move the pause opens on an idle board, phase ' + valid.st.phase + ' paused ' + valid.st.paused + ' after ' + ticks + ' ticks');
    ok(valid.st.moves === movesBefore - 1, 'queued pause: the move was spent: ' + movesBefore + ' to ' + valid.st.moves);
    ok(valid.writes.filter(midCascade).length === 0, 'queued pause: nothing was written while the board was busy');

    // the pause list: MUSIC (the fifth item) writes at idle, and RESUME goes back to the board
    const musicBefore = (E.saves()[1] >> 16) & 15;
    for (let i = 0; i < 4; i++) { valid.pump(BTN.DOWN); valid.pump(0); }
    valid.pump(BTN.A); valid.pump(0);
    ok(musicBefore === 15 && ((E.saves()[1] >> 16) & 15) === 0, 'queued pause: MUSIC from a queued pause writes the volume: ' + musicBefore + ' to ' + ((E.saves()[1] >> 16) & 15));
    const musicWrite = valid.writes[valid.writes.length - 1];
    ok(musicWrite && musicWrite.phase === 0 && musicWrite.paused === 1, 'queued pause: the volume was written on an idle board with the pause open: ' + JSON.stringify(musicWrite));

    // a swap that makes no match goes back to idle without a settle: the pause still opens, and no move is spent
    const failed = session(real, 43);
    failed.intro();
    blk = failed.settle();
    const { b, l } = decodeBoard(blk, 5);
    let pair = null;
    for (let i = 0; i < N * N && !pair; i++) {
      if (i % N < N - 1 && R.movableAt(b, l, i) && R.movableAt(b, l, i + 1) && !R.swapGain(b, l, i, i + 1)) pair = [i, i + 1];
    }
    const failedBefore = failed.st.moves;
    failed.move(blk, pair[0], pair[1]);
    for (let i = 0; i < 4; i++) failed.pump(0);
    ok(failed.st.phase !== 0 && failed.st.paused === 0, 'queued pause: a swap with no match is busy 4 ticks in, phase ' + failed.st.phase);
    failed.pump(BTN.START);
    let earlyFailed = false;
    ticks = 0;
    while (!failed.st.paused && ticks < 400) { failed.pump(0); ticks++; if (failed.st.phase !== 0 && failed.st.paused) earlyFailed = true; }
    ok(failed.st.paused === 1 && failed.st.phase === 0 && !earlyFailed, 'queued pause: after a swap with no match the pause opens on the first idle tick, phase ' + failed.st.phase + ' after ' + ticks + ' ticks');
    ok(failed.st.moves === failedBefore, 'queued pause: a swap with no match spends no move: ' + failedBefore + ' to ' + failed.st.moves);

    // RESUME, then START again opens the pause at once, because the board is idle
    failed.pump(BTN.A); failed.pump(0);
    ok(failed.st.paused === 0, 'queued pause: RESUME closes it');
  }
  note('save discipline: no write mid-cascade, START queues to the first idle tick');
}

// ---- 13d. the suspended board (3.6, plan 6.4): kept after a move, closed or resumed from the goal card ----
// a save with houses 1..lit lit (one Glint each), Pip, music on, and optionally a paper Parcel on the mantel; with house 3 lit it has had its first night (slot 21 = 1, no wishes), so the lane entry begins none
function sbFixture(lit, opt) {
  const o = opt || {};
  const w = new Array(64).fill(0);
  w[0] = 1464598528 + 1;
  w[1] = lit + (o.friends || 1) * 64 + 15 * 65536;
  for (let h = 0; h < lit; h++) { if (h < 45) w[2 + Math.floor(h / 15)] |= 1 << (2 * (h % 15)); else w[24] |= 1 << (21 + 2 * (h - 45)); }
  w[5] = o.buttons || 0;
  w[7] = 10;
  w[19] = o.parcel ? 1 : 0;
  w[21] = o.night === undefined ? (lit >= 3 ? 1 : 0) : o.night;
  w[23] = o.tips === undefined ? 2097152 : o.tips;
  w[63] = mainSum(w);
  return w;
}

// what a kept board's words hold (3.6.3), read the way the plan says and not the way the cart writes them
function decodeSaved(w) {
  const cells = [], layers = [];
  for (let c = 0; c < 64; c++) {
    const v = (w[31 + Math.floor(c / 3)] >> (10 * (c % 3))) & 1023;
    cells.push(v & 63); layers.push({ soot: (v >> 6) & 3, frost: (v >> 8) & 3 });
  }
  return {
    magic: w[26], house: w[27] & 63, moves: (w[27] >> 6) & 63, score: ((w[27] >> 12) & 65535) * 10, breath: (w[27] >> 28) & 3, ended: (w[27] >> 30) & 1,
    hosts: w[28] & 63, woken: (w[28] >> 6) & 15, thawed: (w[28] >> 10) & 63, gathered: (w[28] >> 16) & 31, warmth: (w[28] >> 21) & 127, used: (w[28] >> 28) & 7,
    rng: w[29], tricks: [w[30] & 31, (w[30] >> 5) & 31, (w[30] >> 10) & 31], buttons: (w[30] >> 15) & 127, chain: (w[30] >> 22) & 31, breathKind: (w[30] >> 27) & 7,
    gains: [(w[52] >> 10) & 127, (w[52] >> 17) & 127, (w[52] >> 24) & 127], cells, layers,
  };
}
// plan 2.2's save code of a piece byte and its cell byte
function plannedCode(v, l) {
  const k = v & 7, spc = (v >> 3) & 3, size = (v >> 5) & 3;
  if (!k) return 0;
  if (k === 7) return 43 + 2 * spc + ((l >> 5) & 1);
  return size ? 24 + (k - 1) * 3 + size : (k - 1) * 4 + spc + 1;
}

const Q_FIELDS = ['mode', 'phase', 'paused', 'moves', 'tip', 'sel', 'ask', 'house', 'breath', 'breathKind', 'used', 'buttons', 'matches', 'front', 'flown', 'warmGain', 'befriended', 'hosts', 'waits', 'score', 'pick', 'sayLeft', 'h0', 'h1', 'h2', 'own', 'show', 'panel', 'armed', 'hpick', 'lift', 'cursor', 'pausei', 'screenTip', 'screenT'];
const Q_PROBE = '\nfn dbg_q() {\n    trace("Q");\n' + [
  'g_mode', 'g_phase', 'g_paused ? 1 : 0', 'g_moves', 'g_tip', 'g_sel_house', 'g_card_ask ? 1 : 0', 'g_house', 'g_breath_moves', 'g_breath_kind', 'g_used',
  'g_buttons', 'g_life_matches', 'mantel_warmth[0]', 'g_btn_house', 'g_warm_gain', 'g_befriended ? 1 : 0', 'g_hosts', 'board_waits() ? 1 : 0', 'g_score',
  'g_basket_i', 'g_basket_say_t', 'helpers[0]', 'helpers[1]', 'helpers[2]', 'g_decor_own', 'g_decor_show',
  'g_helper_panel ? 1 : 0', 'g_armed_helper', 'g_helper_i', 'g_sel', 'g_cx + g_cy * N', 'g_pause_i', 'g_screen_tip', 'g_screen_tip_t',
].map((x) => '    tracen(' + x + ');\n').join('') + '}\n';
const withQ = (src) => src.replace('    draw_screen();\n}', '    draw_screen();\n    dbg_q();\n}') + Q_PROBE;

// a run of the cart with a record of every tick: the screen state `q` after it, the settles `blocks`, the ends, the tips and the words it changed
function sbSession(E, src, seed, saves) {
  E.M._ec_set_limits(2000000, 10000000, 256);
  E.M._ec_set_seed(seed);
  E.setSaves(saves || new Array(64).fill(0));
  const r = E.load(src, 1);
  ok(r.rc === 0 && !r.diag, 'suspended board: compiles ' + r.diag.slice(0, 160));
  const s = { q: null, y: null, wishes: [], blocks: [], stirs: 0, ends: [], tips: [], screen: [], tunes: [], notes: [], writes: [], tick: 0, taken: 0, prev: E.saves() };
  const take = () => {
    const ls = E.log().split('\n').filter(Boolean); E.logClear();
    for (let i = 0; i < ls.length;) {
      const tag = ls[i];
      if (tag === 'Q') { s.q = {}; Q_FIELDS.forEach((k, j) => { s.q[k] = +ls[i + 1 + j]; }); i += 1 + Q_FIELDS.length; }
      else if (tag === 'Y') { s.y = {}; Y_FIELDS.forEach((k, j) => { s.y[k] = +ls[i + 1 + j]; }); i += 1 + Y_FIELDS.length; }
      else if (tag === 'W') { s.wishes.push(+ls[i + 1]); i += 2; }
      else if (tag === 'N') { s.screen.push({ code: +ls[i + 1], tick: s.tick }); i += 2; }
      else if (tag === 'J') { s.tunes.push(+ls[i + 1]); i += 2; }
      else if (tag === 'Z') { s.z = ls.slice(i + 1, i + 1 + Z_LINES).map(Number); i += 1 + Z_LINES; }
      else if (tag === 'S') { s.blocks.push(ls.slice(i, i + SETTLE_LINES)); i += SETTLE_LINES; }
      else if (tag === 'R') { s.stirs++; i += SETTLE_LINES; }
      else if (tag === 'E') { s.ends.push(ls.slice(i, i + END_LINES)); i += END_LINES; }
      else if (tag === 'T') { s.tips.push(+ls[i + 1]); i += 2; }
      else if (tag === 'L') { s.loaded = ls.slice(i + 1, i + 5).map(Number); i += 5; }
      else { s.notes.push(ls[i]); i += 1; }
    }
  };
  s.pump = (mask) => {
    const rc = E.tick(mask); s.tick++;
    if (rc !== 0 && !s.trapped) { s.trapped = true; ok(false, 'suspended board: tick ' + s.tick + ' rc ' + rc + ' ' + E.diag().slice(0, 200)); }
    take();
    const w = E.saves();
    const changed = [];
    for (let i = 0; i < w.length; i++) if (w[i] !== s.prev[i]) changed.push(i);
    if (changed.length) s.writes.push({ tick: s.tick, slots: changed, q: s.q });
    s.prev = w;
  };
  s.wait = (n) => { for (let i = 0; i < n; i++) s.pump(0); };
  s.press = (mask, after) => { s.pump(mask); s.wait(after === undefined ? 1 : after); };
  // a cold start: the title, START to the lane, A to the goal card, A to the board (or to the waiting board's resume)
  s.toBoard = () => { s.wait(29); s.pump(BTN.START); s.wait(LANE_A_GUARD + 4); s.pump(BTN.A); s.wait(CARD_A_GUARD + 4); s.pump(BTN.A); };
  s.reset = () => { E.M._ec_reset(); take(); s.pump(0); s.prev = E.saves(); };
  // the next settle after those already taken, or null
  s.settle = (limit) => {
    for (let t = 0; t < (limit || 3000); t++) {
      if (s.blocks.length > s.taken) return s.blocks[s.taken++];
      if (s.q && ((s.q.mode === 3 && s.q.phase === 6) || s.q.mode === 4)) return null;
      s.pump(0);
    }
    return null;
  };
  // a tip's first press must not be the B that ends it
  s.skipB = false;
  s.move = (blk, a, c) => { const q = moveQueue(+blk[5 + 2 * N], a, c); for (const m of (s.skipB ? q.slice(2) : q)) s.pump(m); };
  return s;
}

// the goal-reading player of play(), as steps: decide(blk) gives the move for a settle and uses the player's random numbers the way play() does
function sbBot(house, seed) {
  let rs = seed >>> 0 || 1;
  const rand = (n) => { rs = (Math.imul(rs, 1664525) + 1013904223) >>> 0; return (rs >>> 8) % n; };
  return {
    decide(blk) {
      HOUSE_KINDS = kindsOf(house);
      const { b, l } = decodeBoard(blk, 5);
      const m = chooseGoal(b, l, { house, moves: +blk[2], left: [+blk[3], +blk[4]] }, false, rand);
      if (!m) return null;
      return rand(2) ? [m.c, m.a] : [m.a, m.c];
    },
  };
}


// ---- 15. helpers on the board (3.2): the pause menu's HELPERS, WARM MILK, KETTLE, HEARTH BREATH, and the Parcels that hold them ----
// a snapshot of every cell, its layers, the hearts, the tricks and three counters (the PRNG draws, the refills and the no-match cues) on every tick
const Z_LINES = 138;
const Z_PROBE = '\nglobal dbg_brnd: i64 = 0;\nglobal dbg_new: i64 = 0;\nglobal dbg_cue: i64 = 0;\nglobal dbg_put_done: bool = false;\nfn dbg_z() {\n    trace("Z");\n    for (let mut c: i64 = 0; c < NC; c += 1) { tracen(bd[c] as i64); }\n    for (let mut c: i64 = 0; c < NC; c += 1) { tracen(soot_layers[c] as i64); }\n' +
  ['hp[0]', 'hp[1]', 'hp[2]', 'hp[3]', 'hp[4]', 'hp[5]', 'g_tricks', 'dbg_brnd', 'dbg_new', 'dbg_cue'].map((x) => '    tracen(' + x + ');\n').join('') + '}\n';
// the cart with the snapshots; `put` (statements) runs once on the first idle board 20 ticks in, `each` (statements) on every tick
function helperCart(put, each, extra) {
  let src = withQ(patched(SOURCE, Object.assign({ BOT_TRACE: 1 }, extra || {})));
  const swap = (a, b) => { if (src.split(a).length !== 2) throw new Error('helpers: probe anchor ' + a.slice(0, 40)); src = src.replace(a, b); };
  swap('fn brnd(n: i64) -> i64 {\n', 'fn brnd(n: i64) -> i64 {\n    dbg_brnd += 1;\n');
  swap('fn new_kind() -> i64 {\n', 'fn new_kind() -> i64 {\n    dbg_new += 1;\n');
  swap('fn no_match_cue() { ', 'fn no_match_cue() { dbg_cue += 1; ');
  swap('    dbg_q();\n}', '    dbg_q();\n    dbg_z();\n    dbg_put();\n}');
  return src + Z_PROBE + '\nfn dbg_put() {\n' + (each || '') + '    if (dbg_put_done || g_mode != M_BOARD || g_phase != P_IDLE || g_t < 20 || g_moves != g_moves_total) { return; }\n    dbg_put_done = true;\n' + (put || '') + '}\n';
}
const putCells = (list) => list.map(([c, v, l]) => '    bd[' + c + '] = ' + v + ' as u8;\n    soot_layers[' + c + '] = ' + (l || 0) + ' as u8;\n').join('');
const zOf = (s) => ({ b: s.z.slice(0, 64), l: s.z.slice(64, 128), hp: s.z.slice(128, 134), tricks: s.z[134], brnd: s.z[135], fresh: s.z[136], cues: s.z[137] });
// the cursor to cell `to`, the short way round
function walkCursor(s, to) {
  const steps = (from, t) => { const f = (t - from + N) % N; return f <= N - f ? [f, 1] : [N - f, -1]; };
  const cur = s.q.cursor;
  const [nx, dx] = steps(cur % N, to % N), [ny, dy] = steps(Math.floor(cur / N), Math.floor(to / N));
  for (let i = 0; i < nx; i++) s.press(dx > 0 ? BTN.RIGHT : BTN.LEFT, 1);
  for (let i = 0; i < ny; i++) s.press(dy > 0 ? BTN.DOWN : BTN.UP, 1);
}
// START on an idle board, down to HELPERS, A: the panel is open
function openHelperPanel(s) { s.press(BTN.START, 3); for (let i = 0; i < 3; i++) s.press(BTN.DOWN, 1); s.press(BTN.A, 2); }
// the panel is open: pick a row and press A
function useHelperRow(s, row) { for (let i = 0; i < row; i++) s.press(BTN.DOWN, 1); s.press(BTN.A, 3); }
// the first plain treat of a settle block
function firstTreat(blk) { const { b } = decodeBoard(blk, 5); for (let c = 0; c < N * N; c++) if (b[c] >= 1 && b[c] <= 5) return c; return -1; }
// a swap played from wherever the cursor stands now
function playMove(s, a, c) { for (const m of moveQueue(s.q.cursor, a, c)) s.pump(m); }
// the same text drawn alone on a black screen; every lit pixel of it must carry its colour in the frame. Loads the reference cart, so call it after the session is done
function overlay(E, frame, text, x, y, colour) {
  const src = '@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() {\n    cls(0);\n    color(' + colour + ');\n    cursor(' + x + ', ' + y + ');\n    text("' + text + '");\n}\n';
  E.M._ec_set_limits(2000000, 10000000, 256);
  const r = E.load(src, 1);
  ok(r.rc === 0, 'helpers: the reference text compiles: ' + r.diag.slice(0, 80));
  E.tick(0);
  const ref = E.fb();
  let lit = 0, bad = 0;
  for (let i = 0; i < ref.length; i++) if (ref[i] !== 0) { lit++; if (frame[i] !== ref[i]) bad++; }
  return { lit, bad };
}
const haveColour = (frame, x0, x1, y0, y1, colour) => { for (let y = y0; y <= y1; y++) for (let x = x0; x <= x1; x++) if (frame[y * 160 + x] === colour) return true; return false; };

async function suspendedBoard(E) {
  let kept = null;
  const cart = (extra) => withQ(patched(SOURCE, Object.assign({ BOT_TRACE: 1 }, extra || {})));
  const sameBlock = (p, q) => p.length === q.length && p.every((v, i) => i === 5 + 2 * N || v === q[i]);
  // the words of a kept board agree with the settle line of the same tick, cell by cell
  const agrees = (w, blk) => {
    const d = decodeSaved(w);
    const { b, l } = decodeBoard(blk, 5);
    const bad = [];
    if (d.magic !== SB_MAGIC) bad.push('magic');
    if (d.score !== +blk[1]) bad.push('score ' + d.score + ' vs ' + blk[1]);
    if (d.moves !== +blk[2]) bad.push('moves ' + d.moves + ' vs ' + blk[2]);
    for (let c = 0; c < 64; c++) {
      if (d.cells[c] !== plannedCode(b[c], l[c])) bad.push('cell ' + c + ' code ' + d.cells[c] + ' vs ' + plannedCode(b[c], l[c]));
      if (d.layers[c].soot !== (l[c] & 3) || d.layers[c].frost !== ((l[c] >> 2) & 3)) bad.push('cell ' + c + ' layers');
    }
    return bad;
  };

  // after a move the settle keeps the board; before the first move nothing is kept; nothing is written between a swap and its settle
  {
    const s = sbSession(E, cart({ START_HOUSE: 2 }), 61, null);
    s.toBoard();
    let blk = s.settle();
    ok(!!blk && E.saves()[26] === 0, 'suspended board: no board is kept before the first move: slot 26 is ' + E.saves()[26]);
    ok(s.q.waits === 0, 'suspended board: nothing waits while the board is in play');
    const bot = sbBot(2, 5);
    HOUSE_KINDS = kindsOf(2);
    const bad = [];
    let settled = 0;
    for (let i = 0; i < 4; i++) {
      s.move(blk, ...bot.decide(blk));
      blk = s.settle();
      if (!blk) break;
      settled++;
      const w = E.saves();
      bad.push(...agrees(w, blk).map((x) => 'settle ' + (i + 1) + ': ' + x));
      if (w[53] !== boardSum(w)) bad.push('settle ' + (i + 1) + ': slot 53 is not the checksum of 26..52');
      if (w[63] !== mainSum(w)) bad.push('settle ' + (i + 1) + ': slot 63 is not the checksum of 0..25');
      if (w.slice(54, 63).some((v) => v !== 0)) bad.push('slots 54..62 are written');
    }
    ok(settled === 4 && bad.length === 0, 'suspended board: after each of four moves the words decode to the settle line (' + settled + ' settled): ' + bad.slice(0, 6).join(' | '));
    ok(s.writes.filter((x) => x.q.mode === 3 && x.q.phase !== 0 && x.q.phase !== 6).length === 0, 'suspended board: no slot changes between a move\'s swap and its settle: ' + JSON.stringify(s.writes.filter((x) => x.q.mode === 3 && x.q.phase !== 0 && x.q.phase !== 6).slice(0, 2)));
    const first = s.writes.find((x) => x.slots.includes(26));
    ok(first && [26, 27, 28, 29, 30, 53].every((i) => first.slots.includes(i)), 'suspended board: the first write of a house writes the suspend words: ' + (first ? first.slots.join() : 'none'));
    const later = s.writes.filter((x) => x.slots.includes(27)).slice(1);
    ok(later.length > 0 && later.every((x) => !x.slots.includes(26)), 'suspended board: later writes leave the magic word alone: ' + later.slice(0, 2).map((x) => x.slots.join()).join(' | '));
    kept = E.saves();
  }

  // a reset at the first idle shows no waiting board
  {
    const s = sbSession(E, cart({ START_HOUSE: 2 }), 63, null);
    s.toBoard();
    ok(!!s.settle(), 'suspended board: the first settle');
    s.reset();
    s.wait(29); s.pump(BTN.START); s.wait(LANE_A_GUARD + 4); s.pump(BTN.A); s.wait(2);
    ok(s.q.mode === 2 && s.q.waits === 0 && E.saves()[26] === 0, 'suspended board: a reset before the first move leaves nothing waiting: ' + JSON.stringify(s.q));
  }

  // a damaged block drops only the board; the main block and everything above slot 53 do not matter to it
  {
    const boot = (words) => { const s = sbSession(E, cart({ START_HOUSE: 2 }), 62, words); s.wait(40); return s; };
    const whole = boot(kept.slice());
    ok(whole.q.waits === 1 && !whole.notes.some((x) => /not readable/.test(x)) && JSON.stringify(E.saves()) === JSON.stringify(kept), 'suspended board: an intact block waits on the title and loading writes nothing: ' + JSON.stringify(whole.notes));
    const flipped = kept.slice(); flipped[40] ^= 4;
    const dropped = boot(flipped);
    ok(dropped.notes.some((x) => /suspended board not readable/.test(x)) && dropped.q.waits === 0, 'suspended board: one flipped bit in slot 40 drops the board with a trace line: ' + JSON.stringify(dropped.notes));
    ok(JSON.stringify(dropped.loaded) === JSON.stringify(whole.loaded) && dropped.loaded[0] >= 2, 'suspended board: the main save loads whole after the board is dropped: ' + JSON.stringify(dropped.loaded) + ' vs ' + JSON.stringify(whole.loaded));
    ok(JSON.stringify(E.saves()) === JSON.stringify(flipped), 'suspended board: nothing is written at load, even when the block is dropped');
    const strewn = kept.slice(); strewn[60] = 12345;
    const apart = boot(strewn);
    ok(apart.q.waits === 1 && !apart.notes.some((x) => /not readable/.test(x)) && JSON.stringify(E.saves()) === JSON.stringify(strewn), 'suspended board: a word in 54..62 changes nothing');
    const wrongMagic = kept.slice(); wrongMagic[26] ^= 1;
    ok(boot(wrongMagic).q.waits === 0, 'suspended board: a changed magic word drops the board');
    const mainFlipped = kept.slice(); mainFlipped[5] ^= 8;
    const fresh = boot(mainFlipped);
    ok(fresh.notes.some((x) => /save: not readable, starting new/.test(x)) && fresh.q.waits === 0, 'suspended board: a flipped bit in slot 5 starts a new game: ' + JSON.stringify(fresh.notes));
    fresh.pump(BTN.START); fresh.wait(2);
    const after = E.saves();
    ok(after[26] === 0 && after[0] === 1464598529 && after[63] === mainSum(after), 'suspended board: a new game writes slot 26 = 0: ' + after[26]);
  }

  // the screen after a tick as the card draws it: the rightmost lit column of the bottom line, and whether a row band holds a colour
  const lastColumn = (y0, y1) => { const fb = E.fb(); let x = -1; for (let y = y0; y <= y1; y++) for (let c = 0; c < 160; c++) if (fb[y * 160 + c] !== 1) x = Math.max(x, c); return x; };
  const hasColour = (y0, y1, colour) => { const fb = E.fb(); for (let y = y0; y <= y1; y++) for (let c = 0; c < 160; c++) if (fb[y * 160 + c] === colour) return true; return false; };
  const GLOW = 13, FLAME = 10, MIST = 6, AMBER = 12, CINDER = 8;

  // the title, then the lane (the waiting house is selected), then A on its card, then A: carries on
  const carryOn = (s, label) => {
    s.wait(29); s.pump(BTN.START); s.wait(2);
    const lane = { mode: s.q.mode, sel: s.q.sel };
    s.wait(LANE_A_GUARD + 2); s.pump(BTN.A); s.wait(2);
    const card = { mode: s.q.mode, waits: s.q.waits, ask: s.q.ask };
    s.wait(CARD_A_GUARD + 2);
    return { lane, card };
  };
  // from the lane (LEAVE HOUSE puts the player there with the house selected) to the card
  const laneToCard = (s) => { s.wait(LANE_A_GUARD + 2); s.pump(BTN.A); s.wait(2); s.wait(CARD_A_GUARD + 2); };
  const leaveHouse = (s) => { s.press(BTN.START, 2); for (let i = 0; i < 5; i++) s.press(BTN.DOWN, 1); s.press(BTN.A, 2); };

  // (a), (b): the goal player plays `after` moves, leaves (a reset, or LEAVE HOUSE), carries on, and plays `more`; the settles after the resume equal an uninterrupted run's
  const uninterrupted = (house, seed, moves) => {
    const s = sbSession(E, cart(), seed, sbFixture(house, { parcel: true }));
    s.toBoard();
    const bot = sbBot(house, seed + 1);
    let blk = s.settle();
    const blocks = [blk];
    for (let i = 0; i < moves && blk; i++) { const mv = bot.decide(blk); if (!mv) break; s.move(blk, ...mv); blk = s.settle(); if (blk) blocks.push(blk); }
    return blocks;
  };
  const interrupted = (house, seed, after, more, how) => {
    const s = sbSession(E, cart(), seed, sbFixture(house, { parcel: true }));
    s.toBoard();
    const bot = sbBot(house, seed + 1);
    let blk = s.settle();
    const blocks = [blk];
    for (let i = 0; i < after; i++) { s.move(blk, ...bot.decide(blk)); blk = s.settle(); blocks.push(blk); }
    const saved = E.saves();
    const owed = { buttons: s.q.buttons, front: s.q.front, matches: s.q.matches, hosts: s.q.hosts, befriended: s.q.befriended };
    const out = { fails: [], blocks: [], saved };
    if (how === 'reset') {
      s.reset();
      s.wait(29); s.pump(BTN.START); s.wait(2);
      if (s.q.mode !== 1 || s.q.sel !== house) out.fails.push('the title did not open the lane on house ' + (house + 1) + ': ' + JSON.stringify(s.q));
      s.wait(LANE_A_GUARD + 2); s.pump(BTN.A); s.wait(2);
    } else {
      leaveHouse(s);
      if (s.q.mode !== 1 || s.q.buttons !== owed.buttons || s.q.front !== owed.front || s.q.matches !== owed.matches) out.fails.push('LEAVE HOUSE with a kept board credited or did not reach the lane: ' + JSON.stringify(s.q) + ' ' + JSON.stringify(owed));
      if (E.saves()[26] !== SB_MAGIC) out.fails.push('LEAVE HOUSE dropped the board');
      s.wait(LANE_A_GUARD + 2); s.pump(BTN.A); s.wait(2);
    }
    if (s.q.mode !== 2 || s.q.waits !== 1) out.fails.push('the card of the waiting house did not show: ' + JSON.stringify(s.q));
    if (lastColumn(134, 141) < 130 || !hasColour(126, 133, GLOW)) out.fails.push('the card does not offer CARRY ON and LEFT OFF');
    s.wait(CARD_A_GUARD + 2);
    const w0 = s.writes.length;
    s.pump(BTN.A);
    const r1 = s.settle();
    out.writes = s.writes.slice(w0);
    if (!r1) { out.fails.push('no settle after the resume'); return out; }
    if (s.q.tip !== -1 || s.tips.length) out.fails.push('a tip ran on the resumed board');
    if (!sameBlock(r1, blocks[after])) out.fails.push('the settle after the resume is not the settle before it');
    if (s.q.hosts !== owed.hosts || s.q.befriended !== owed.befriended) out.fails.push('the host places or the befriended goal changed over the resume: ' + owed.hosts + '/' + owed.befriended + ' to ' + s.q.hosts + '/' + s.q.befriended);
    if (house === 39 && after > 1 && owed.hosts === 0) out.fails.push('house 40 had no host place to keep');
    out.blocks.push(r1);
    blk = r1;
    for (let i = 0; i < more && blk; i++) { const mv = bot.decide(blk); if (!mv) break; s.move(blk, ...mv); blk = s.settle(); if (blk) out.blocks.push(blk); }
    out.sess = s;
    return out;
  };
  const compareRuns = (label, house, seed, after, more, how, whole) => {
    const full = whole || uninterrupted(house, seed, after + more);
    const run = interrupted(house, seed, after, more, how);
    const bad = run.fails.slice();
    if (run.writes && run.writes.length) bad.push('the resume wrote ' + JSON.stringify(run.writes.map((x) => x.slots)));
    let compared = 0;
    for (let i = 1; i < run.blocks.length && after + i < full.length; i++) {
      compared++;
      if (!sameBlock(run.blocks[i], full[after + i])) bad.push('settle ' + i + ' after the resume differs from the uninterrupted run: ' + run.blocks[i].filter((v, j) => v !== full[after + i][j] && j !== 5 + 2 * N).length + ' lines');
    }
    ok(bad.length === 0 && compared >= 3, label + ' (' + compared + ' settles compared of ' + full.length + ' and ' + run.blocks.length + '): ' + bad.slice(0, 4).join(' | '));
    return run;
  };
  for (const house of [2, 30, 39, 49]) {
    // the board of house 40 is played from a seed whose goal player befriends Lulu while the other goal is still open
    const seed = house === 39 ? 401 : 200 + house;
    const full = uninterrupted(house, seed, 14);
    let after = Math.max(1, Math.min(4, full.length - 5));
    if (house === 39) {
      const woke = full.findIndex((blk) => decodeBoard(blk, 5).b.some((v) => (v & 7) === 5 && ((v >> 5) & 3) !== 0));
      ok(woke >= 1, 'suspended board: the goal player wakes Lulu on house 40: settle ' + woke);
      if (woke >= 1) {
        after = woke;
        ok(+full[woke][3] === 1, 'suspended board: when Lulu has woken the FRIEND goal is still open: ' + full[woke][3]);
      }
    }
    compareRuns('suspended board (a): house ' + (house + 1) + ', a reset, START, A, A carries on', house, seed, after, 4, 'reset', full);
    compareRuns('suspended board (b): house ' + (house + 1) + ', LEAVE HOUSE keeps the board and the card carries on', house, seed, after, 4, 'leave', full);
    if (house === 39) {
      const done = full.findIndex((blk) => +blk[3] === 0 && +blk[4] > 0);
      if (ok(done >= 1 && done + 2 < full.length, 'suspended board: Lulu befriended with the other goal still open: settle ' + done)) {
        compareRuns('suspended board (a): house 40 after Lulu tricked, the FRIEND goal stays done', house, seed, done, Math.min(3, full.length - done - 1), 'reset', full);
      }
    }
  }

  // (c) a reset while the house is ending resumes at the results, and what the house earned is credited exactly once
  {
    const house = 2, seed = 291;
    const finish = (interrupt) => {
      const s = sbSession(E, cart(), seed, sbFixture(house, { parcel: true }));
      s.toBoard();
      const bot = sbBot(house, seed + 1);
      let blk = s.settle();
      for (let i = 0; i < 40 && blk; i++) { s.move(blk, ...bot.decide(blk)); blk = s.settle(); }
      const kept = E.saves();
      const ended = { flag: (kept[27] >> 30) & 1, magic: kept[26], sum: kept[53] === boardSum(kept) };
      if (interrupt) {
        s.wait(3);
        s.reset();
        const r = carryOn(s);
        ended.lane = r.lane; ended.card = r.card;
        s.pump(BTN.A);
        s.wait(2);
      } else {
        for (let t = 0; t < 120 && !s.ends.length; t++) s.pump(0);
      }
      const words = E.saves();
      const e = s.ends[0];
      s.wait(30);
      return { ended, words, e, mode: s.q.mode, later: E.saves(), tick: s.tick };
    };
    const plain = finish(false), cut = finish(true);
    ok(plain.ended.flag === 1 && plain.ended.magic === SB_MAGIC && plain.ended.sum, 'suspended board (c): entering the end keeps the board with the ended flag: ' + JSON.stringify(plain.ended));
    ok(cut.ended.card && cut.ended.card.waits === 1, 'suspended board (c): the ended board waits on its card');
    ok(cut.mode === 4 && !!cut.e, 'suspended board (c): the resume of an ended board goes straight to the results (mode ' + cut.mode + ')');
    ok(!!plain.e && !!cut.e && plain.e.join() === cut.e.join(), 'suspended board (c): the results line equals the uninterrupted run\'s: ' + (plain.e || []).join() + ' / ' + (cut.e || []).join());
    const same = (a, b) => a.slice(0, 26).join() === b.slice(0, 26).join() && a[63] === b[63];
    ok(same(plain.words, cut.words), 'suspended board (c): Buttons, lifetime matches, front warmth and every main word equal the uninterrupted run\'s: ' + plain.words.slice(0, 26).map((v, i) => v !== cut.words[i] ? i + ':' + v + '/' + cut.words[i] : '').filter(Boolean).join(' '));
    ok(plain.words[26] === 0 && cut.words[26] === 0 && same(plain.later, cut.later), 'suspended board (c): the results drop the board and credit once: slot 26 ' + plain.words[26] + '/' + cut.words[26]);
  }

  // (d) closing a waiting board credits what wave 2's LEAVE HOUSE credits: from another house's card, and from START on its own card
  {
    const house = 10, seed = 301;
    const waiting = () => {
      const s = sbSession(E, cart(), seed, sbFixture(house, { parcel: true, buttons: 5 }));
      s.toBoard();
      const bot = sbBot(house, seed + 1);
      let blk = s.settle();
      let n = 0;
      while (n < 9 && (n < 3 || s.q.flown === 0)) { s.move(blk, ...bot.decide(blk)); blk = s.settle(); n++; }
      const owed = { buttons: s.q.buttons + Math.min(s.q.flown, 127), front: Math.min(s.q.front + Math.min(s.q.warmGain, 127), 127), matches: s.q.matches + Math.min(s.q.warmGain, 127), flown: s.q.flown, warm: s.q.warmGain };
      leaveHouse(s);
      return { s, owed };
    };
    {
      const { s, owed } = waiting();
      ok(owed.warm > 0 && s.q.mode === 1 && E.saves()[26] === SB_MAGIC, 'suspended board (d): a board with warmth ' + owed.warm + ' and ' + owed.flown + ' flown Buttons waits after LEAVE HOUSE');
      s.press(BTN.LEFT, 14);
      s.wait(LANE_A_GUARD); s.pump(BTN.A); s.wait(2);
      ok(s.q.mode === 2 && s.q.sel === house - 1 && s.q.waits === 1, 'suspended board (d): another house\'s card while a board waits: ' + JSON.stringify(s.q));
      ok(hasColour(126, 133, MIST) && lastColumn(134, 141) < 100, 'suspended board (d): that card warns and offers only A: LIGHT IT');
      s.wait(CARD_A_GUARD); s.pump(BTN.A); s.wait(2);
      ok(s.q.mode === 3 && s.q.house === house - 1 && E.saves()[26] === 0, 'suspended board (d): A there starts that house and drops the waiting board: ' + JSON.stringify(s.q));
      ok(s.q.buttons === owed.buttons && s.q.front === owed.front && s.q.matches === owed.matches, 'suspended board (d): closing it credited what LEAVE HOUSE would have: ' + [s.q.buttons, s.q.front, s.q.matches].join() + ' want ' + [owed.buttons, owed.front, owed.matches].join());
    }
    {
      const { s, owed } = waiting();
      s.wait(LANE_A_GUARD + 2); s.pump(BTN.A); s.wait(2); s.wait(CARD_A_GUARD + 2);
      s.pump(BTN.START); s.wait(2);
      ok(s.q.mode === 2 && s.q.ask === 1 && hasColour(126, 133, FLAME), 'suspended board (d): START on the waiting card asks: ' + JSON.stringify(s.q));
      s.pump(BTN.B); s.wait(2);
      ok(s.q.mode === 2 && s.q.ask === 0 && s.q.waits === 1 && E.saves()[26] === SB_MAGIC && lastColumn(134, 141) >= 130, 'suspended board (d): B drops the question and the board still waits');
      s.pump(BTN.START); s.wait(2);
      ok(s.q.ask === 1, 'suspended board (d): START asks again');
      s.pump(BTN.A); s.wait(2);
      ok(s.q.mode === 3 && s.q.house === house && s.q.moves === MOVES[house] && E.saves()[26] === 0, 'suspended board (d): A closes it and starts the house afresh: ' + JSON.stringify(s.q));
      ok(s.q.buttons === owed.buttons && s.q.front === owed.front && s.q.matches === owed.matches, 'suspended board (d): the question\'s A credited the same: ' + [s.q.buttons, s.q.front, s.q.matches].join() + ' want ' + [owed.buttons, owed.front, owed.matches].join());
    }
  }

  // (e) a hot swap with a board waiting writes nothing, and the card still offers CARRY ON
  {
    const src = cart();
    const s = sbSession(E, src, 311, sbFixture(2, { parcel: true }));
    s.toBoard();
    const bot = sbBot(2, 312);
    let blk = s.settle();
    for (let i = 0; i < 2; i++) { s.move(blk, ...bot.decide(blk)); blk = s.settle(); }
    const moves = s.q.moves;
    leaveHouse(s);
    const words = E.saves();
    let swap = E.load(src, 0);
    ok(swap.rc === 1 && swap.diag === '' && E.stat(9) === 0, 'suspended board (e): the swap with a board waiting keeps every global: rc ' + swap.rc + ' reset ' + E.stat(9));
    s.wait(5);
    ok(JSON.stringify(E.saves()) === JSON.stringify(words) && s.q.waits === 1, 'suspended board (e): the swap and the ticks after it write nothing');
    s.wait(LANE_A_GUARD); s.pump(BTN.A); s.wait(2 + CARD_A_GUARD);
    swap = E.load(src, 0);
    s.wait(2);
    ok(swap.rc === 1 && s.q.mode === 2 && s.q.waits === 1 && lastColumn(134, 141) >= 130 && JSON.stringify(E.saves()) === JSON.stringify(words), 'suspended board (e): a swap on the card keeps CARRY ON on offer');
    s.pump(BTN.A); s.wait(2);
    ok(s.q.mode === 3 && s.q.moves === moves && s.q.house === 2, 'suspended board (e): A after the swap carries on with ' + moves + ' moves left: ' + JSON.stringify(s.q));
  }

  // (f) while a tip runs nothing reaches 26..53; after it ends the next settle after a move keeps the board; a resume sets no tip up, and the next house still runs its own
  {
    const s = sbSession(E, withQ(withTips({ START_HOUSE: 5 })), 6005, null);
    s.skipB = true;
    for (let t = 1; t <= 96; t++) s.pump(t === 30 ? BTN.START : (t === 60 || t === 95) ? BTN.A : 0);
    let blk = s.settle();
    ok(s.q.tip === 5, 'suspended board (f): tip 5 runs on the first play of house 6: ' + s.q.tip);
    s.move(blk, 5, 13);
    blk = s.settle();
    ok(s.q.tip === 5 && E.saves()[26] === 0 && !s.writes.some((x) => x.slots.some((i) => i >= 26 && i <= 53)), 'suspended board (f): a settle while the tip runs keeps nothing');
    s.pump(BTN.B); s.wait(2);
    ok(s.q.tip === -1 && ((E.saves()[23] >> 5) & 1) === 0, 'suspended board (f): B with the caption hidden ends the tip and leaves its bit clear: tip ' + s.q.tip);
    const hint = +blk[6 + 2 * N];
    s.move(blk, hint >> 6, hint & 63);
    blk = s.settle();
    const w = E.saves();
    ok(w[26] === SB_MAGIC && w[53] === boardSum(w) && agrees(w, blk).length === 0, 'suspended board (f): the next settle after a move keeps the board');
    ok(s.writes.filter((x) => x.slots.some((i) => i >= 26 && i <= 53)).length === 1, 'suspended board (f): the first write of 26..53 is that settle\'s');
    s.reset();
    const tipsBefore = s.tips.length;
    carryOn(s);
    s.pump(BTN.A);
    const r1 = s.settle();
    ok(!!r1 && s.q.tip === -1 && s.tips.length === tipsBefore && ((E.saves()[23] >> 5) & 1) === 0, 'suspended board (f): the resume sets no tip up on a house whose tip is unseen: tip ' + s.q.tip + ', records ' + (s.tips.length - tipsBefore));
    leaveHouse(s);
    s.press(BTN.LEFT, 14);
    s.wait(LANE_A_GUARD); s.pump(BTN.A); s.wait(CARD_A_GUARD + 2); s.pump(BTN.A); s.wait(3);
    ok(s.q.mode === 3 && s.q.house === 4 && s.q.tip === 4 && s.tips.includes(40000), 'suspended board (f): the next house with an unseen tip, played after the resume, runs it: tip ' + s.q.tip + ' house ' + s.q.house);
  }

  // (g), (h) START in the middle of a move waits for the settle, which has already kept the board; MUSIC from that pause writes the volume alone
  {
    const s = sbSession(E, cart(), 141, sbFixture(2, { parcel: true }));
    s.toBoard();
    const bot = sbBot(2, 142);
    let blk = s.settle();
    s.move(blk, ...bot.decide(blk));
    s.wait(4);
    ok(s.q.phase !== 0 && s.q.paused === 0, 'suspended board (g): the move is busy 4 ticks in');
    s.pump(BTN.START);
    let early = false, ticks = 0;
    while (!s.q.paused && ticks < 600) { s.pump(0); ticks++; if (s.q.phase !== 0 && s.q.paused) early = true; }
    blk = s.settle();
    ok(s.q.paused === 1 && s.q.phase === 0 && !early, 'suspended board (g): the pause opens on an idle board after ' + ticks + ' ticks');
    ok(E.saves()[26] === SB_MAGIC && agrees(E.saves(), blk).length === 0, 'suspended board (g): the settle kept the board before the pause opened');
    for (let i = 0; i < 4; i++) s.press(BTN.DOWN, 1);
    const w0 = s.writes.length;
    s.press(BTN.A, 2);
    const mw = s.writes.slice(w0);
    ok(mw.length === 1 && mw[0].slots.every((i) => i === 1 || i === 63) && mw[0].q.phase === 0 && mw[0].q.paused === 1, 'suspended board (h): MUSIC from the queued pause writes only slot 1 and the checksum, on an idle board: ' + JSON.stringify(mw.map((x) => x.slots)));
    ok(s.writes.filter((x) => x.q.mode === 3 && x.q.phase !== 0 && x.q.phase !== 6).length === 0, 'suspended board (h): nothing was written while the board was busy');
  }

  // (i): the title opens on the waiting house; the lane's door blinks
  {
    const s = sbSession(E, cart(), 151, sbFixture(10, { parcel: true }));
    s.wait(29); s.pump(BTN.START); s.wait(2);
    ok(s.q.mode === 1 && s.q.sel === 10 && s.q.waits === 0, 'suspended board (i): with nothing waiting the title opens on the first unlit house: ' + JSON.stringify(s.q));
    for (let i = 0; i < 8; i++) s.press(BTN.LEFT, 14);
    ok(s.q.sel === 2, 'suspended board (i): walked to house 3');
    s.wait(10); s.pump(BTN.A); s.wait(CARD_A_GUARD + 4); s.pump(BTN.A);
    const bot = sbBot(2, 152);
    let blk = s.settle();
    for (let i = 0; i < 2; i++) { s.move(blk, ...bot.decide(blk)); blk = s.settle(); }
    s.reset();
    s.wait(29); s.pump(BTN.START); s.wait(2);
    ok(s.q.mode === 1 && s.q.sel === 2 && s.q.waits === 1, 'suspended board (i): the title opens on the waiting house, not the first unlit one: ' + JSON.stringify(s.q));
    s.wait(10);
    const sel = s.q.sel;
    const cam = Math.min(Math.max(8 + sel * 32 + 9 - 80, 0), 50 * 32 + 16 - 160);
    const door = (h) => 8 + h * 32 + 10 - cam;
    const seen = new Set(), other = new Set();
    for (let i = 0; i < 80; i++) { s.pump(0); const fb = E.fb(); seen.add(fb[101 * 160 + door(sel)]); other.add(fb[101 * 160 + door(sel - 1)]); }
    ok(seen.has(AMBER) && seen.has(CINDER) && other.size === 1 && other.has(CINDER), 'suspended board (i): the waiting house\'s door blinks AMBER and CINDER, the next door stays CINDER: ' + [...seen].join('/') + ' vs ' + [...other].join('/'));
  }

  // (i), (j): a real helper spent before the first move keeps the board; its used bit, and HEARTH BREATH's moves left and kind, survive a resume
  {
    const w = sbFixture(2, { parcel: true });
    w[22] = 1024; w[63] = mainSum(w);
    const s = sbSession(E, cart(), 161, w);
    s.toBoard();
    const first = s.settle();
    ok(!!first && E.saves()[26] === 0, 'suspended board (i): no board before the helper is spent');
    s.wait(30);
    const cell = firstTreat(first), kind = decodeBoard(first, 5).b[cell];
    openHelperPanel(s); useHelperRow(s, 2);
    walkCursor(s, cell); s.press(BTN.A, 3);
    let d = decodeSaved(E.saves());
    ok(E.saves()[26] === SB_MAGIC && d.moves === MOVES[2] && d.used === 4 && d.breath === 3 && d.breathKind === kind && E.saves()[53] === boardSum(E.saves()) && ((E.saves()[22] >> 10) & 31) === 0, 'suspended board (i): a helper spent before the first move keeps the board: ' + JSON.stringify({ used: d.used, breath: d.breath, kind: d.breathKind, want: kind, moves: d.moves }));
    s.reset();
    carryOn(s); s.pump(BTN.A);
    ok(!!s.settle() && s.q.used === 4 && s.q.breath === 3 && s.q.breathKind === kind && s.q.moves === MOVES[2] && s.q.h2 === 0, 'suspended board (j): a resume before the first move shows the helper used and the breath at 3 of kind ' + kind + ': ' + JSON.stringify(s.q));
    const shots = [];
    openHelperPanel(s); s.press(BTN.DOWN, 1); s.press(BTN.DOWN, 1);
    shots.push({ frame: Array.from(E.fb()), text: 'ONE OF EACH HELPER PER HOUSE', x: 24, y: 95, colour: 5, label: 'the used row says why' });
    s.press(BTN.START, 1); s.press(BTN.START, 3);
    ok(s.q.paused === 0, 'suspended board (j): START twice closes the panel and the pause');
    shots.push({ frame: Array.from(E.fb()), text: '3', x: 141, y: 27, colour: 6, label: 'the indicator after a resume reads 3' });
    const bot = sbBot(2, 162);
    const blk = s.blocks[s.blocks.length - 1];
    const m = bot.decide(blk);
    playMove(s, ...m);
    ok(!!s.settle() && s.q.breath === 2, 'suspended board (j): one move after the pick the count reads 2: ' + s.q.breath);
    s.reset();
    carryOn(s); s.pump(BTN.A);
    ok(!!s.settle() && s.q.used === 4 && s.q.breath === 2 && s.q.breathKind === kind, 'suspended board (j): a resume shows 2 left, the kind and the helper used: ' + JSON.stringify(s.q));
    s.wait(2);
    shots.push({ frame: Array.from(E.fb()), text: '2', x: 141, y: 27, colour: 6, label: 'the indicator after a second resume reads 2' });
    for (const sh of shots) { const r = overlay(E, sh.frame, sh.text, sh.x, sh.y, sh.colour); ok(r.lit > 0 && r.bad === 0, 'suspended board (j): ' + sh.label + ': ' + r.bad + ' of ' + r.lit + ' pixels differ'); }
  }

  // cells with an unknown code restore as empty and the rise refills them; a board saved under another hole mask never puts a piece in a hole
  {
    const make = (house, seed, src, fixture, moves) => {
      const s = sbSession(E, src, seed, fixture);
      s.toBoard();
      const bot = sbBot(house, seed + 1);
      let blk = s.settle();
      for (let i = 0; i < moves; i++) { s.move(blk, ...bot.decide(blk)); blk = s.settle(); }
      return E.saves();
    };
    const resumeOf = (src, words, seed) => { const s = sbSession(E, src, seed, words); carryOn(s); s.pump(BTN.A); return { s, r1: s.settle() }; };
    const words = make(2, 171, cart(), sbFixture(2, { parcel: true }), 3);
    const damaged = words.slice();
    const c = 10, slot = 31 + Math.floor(c / 3), shift = 10 * (c % 3);
    damaged[slot] = (damaged[slot] & ~(63 << shift)) | (60 << shift);
    damaged[53] = boardSum(damaged);
    const { r1 } = resumeOf(cart(), damaged, 172);
    const { b, l } = r1 ? decodeBoard(r1, 5) : { b: [0], l: [0] };
    HOUSE_KINDS = kindsOf(2);
    ok(!!r1 && b.every((v, i) => v !== 0 || (l[i] & 16)) && rules(HOUSE_KINDS).standing(b) < 0 && rules(HOUSE_KINDS).moves(b, l).length > 0, 'suspended board: a cell with an unknown code comes back as a piece, with no run standing');

    const holesOf = (src, h, v) => src.replace(/^const LV_HOLES: i64\[50\] = \[([^\]]*)\];/m, (m0, list) => 'const LV_HOLES: i64[50] = [' + list.split(',').map((x, i) => (i === h ? String(v) : x.trim())).join(', ') + '];');
    const held = make(12, 181, holesOf(cart(), 12, 0), sbFixture(12, { parcel: true }), 2);
    const { r1: r2 } = resumeOf(cart(), held, 182);
    const board = r2 ? decodeBoard(r2, 5) : { b: [0], l: [0] };
    const holes = board.l.filter((v) => (v & 16) !== 0).length;
    ok(!!r2 && holes > 0 && board.l.every((v, i) => !(v & 16) || board.b[i] === 0), 'suspended board: a board saved with no holes and resumed under house 13\'s holes puts no piece in them (' + holes + ' holes)');
  }
  note('suspended board: carried on from the card after a reset or LEAVE HOUSE, credited once when closed, tips, hot swap, title and door');
}

// ---- 13c. every return to the lane goes through enter_lane (plan 3.4) ----
async function routing(E) {
  const enterAt = SOURCE.indexOf('fn enter_lane()');
  const setAt = SOURCE.indexOf('g_mode = M_LANE;');
  ok(enterAt >= 0 && setAt > enterAt && setAt < SOURCE.indexOf('\n}\n', enterAt) && SOURCE.indexOf('g_mode = M_LANE;', setAt + 1) < 0, 'routing: enter_lane is the only code that sets the lane mode');

  // Wick is moved to the left edge while a house, the card or the album is up, so only a route through enter_lane puts him back at the selected house
  const probe = patched(SOURCE, { BOT_TRACE: 1 }).replace('    draw_screen();\n}', '    draw_screen();\n    dbg_route();\n}')
    + '\nfn dbg_route() {\n    if (g_mode == M_CARD || g_mode == M_ALBUM || g_mode == M_BOARD) { g_wick_x = 0; }\n    trace("M");\n    tracen(g_mode);\n    tracen(g_wick_x);\n    tracen(g_sel_house);\n    tracen(g_paused ? 1 : 0);\n}\n';
  const sum = (w) => { let c = 0; for (let i = 0; i < 26; i++) c = (c * 31 + w[i]) & 0x7fffffff; return c; };
  const fixture = new Array(64).fill(0);
  fixture[0] = 1464598528 + 1; fixture[1] = 3 + 64 + 15 * 65536; fixture[2] = 1 + 4 + 16; fixture[7] = 10;
  fixture[63] = sum(fixture);
  const run = () => {
    E.M._ec_set_limits(2000000, 10000000, 256);
    E.M._ec_set_seed(77);
    E.setSaves(fixture.slice());
    const r = E.load(probe, 1);
    ok(r.rc === 0 && !r.diag, 'routing: compiles ' + r.diag.slice(0, 120));
    const s = { st: null };
    s.pump = (mask, n) => { for (let i = 0; i < (n || 1); i++) { E.tick(mask); const ls = E.log().split('\n').filter(Boolean); E.logClear(); const at = ls.lastIndexOf('M'); if (at >= 0) s.st = { mode: +ls[at + 1], wick: +ls[at + 2], sel: +ls[at + 3], paused: +ls[at + 4] }; mask = 0; } return s.st; };
    s.wait = (n) => s.pump(0, n);
    return s;
  };
  const target = (house) => 8 + house * 32 + 9;
  const MODE = { lane: 1, card: 2, board: 3, mantel: 5, album: 6 };

  // the title's START selects the first house without Glints and puts Wick there
  let s = run();
  s.wait(29); s.pump(BTN.START); s.wait(2);
  ok(s.st.mode === MODE.lane && s.st.sel === 3 && s.st.wick === target(3), 'routing: the title\'s START: Wick at the first unlit house: ' + JSON.stringify(s.st));
  // the goal card's B
  s.wait(LANE_A_GUARD + 2); s.pump(BTN.A); s.wait(2);
  ok(s.st.mode === MODE.card, 'routing: A opens the goal card, mode ' + s.st.mode);
  s.wait(3); s.pump(BTN.B); s.wait(1);
  ok(s.st.mode === MODE.lane && s.st.wick === target(3), 'routing: the goal card\'s B: ' + JSON.stringify(s.st));
  // the album's B
  s.pump(BTN.DOWN); s.wait(3);
  ok(s.st.mode === MODE.album, 'routing: DOWN opens the album, mode ' + s.st.mode);
  s.pump(BTN.B); s.wait(1);
  ok(s.st.mode === MODE.lane && s.st.wick === target(3), 'routing: the album\'s B: ' + JSON.stringify(s.st));
  // the mantel's B leaves Wick where he stood: LEFT starts a walk, and UP five ticks into it keeps its place
  s.wait(30); s.pump(BTN.LEFT); s.wait(4);
  const walking = s.st.wick;
  ok(walking < target(3) && walking > target(2), 'routing: Wick is mid-walk to house 3: ' + walking);
  s.pump(BTN.UP); s.wait(3);
  ok(s.st.mode === MODE.mantel, 'routing: UP opens the mantel, mode ' + s.st.mode);
  s.pump(BTN.B); s.wait(1);
  ok(s.st.mode === MODE.lane && s.st.wick >= walking - 4 && s.st.wick <= walking, 'routing: the mantel\'s B keeps Wick where he stood (' + walking + '): ' + JSON.stringify(s.st));
  // LEAVE HOUSE: from the board, through a pause on an idle board
  s.wait(30); s.pump(BTN.A); s.wait(CARD_A_GUARD + 2); s.pump(BTN.A); s.wait(2);
  ok(s.st.mode === MODE.card || s.st.mode === MODE.board, 'routing: the second house opens its card or board, mode ' + s.st.mode);
  if (s.st.mode === MODE.card) { s.wait(CARD_A_GUARD); s.pump(BTN.A); s.wait(2); }
  ok(s.st.mode === MODE.board, 'routing: the board is up, mode ' + s.st.mode);
  const house = s.st.sel;
  s.wait(100); s.pump(BTN.START);
  for (let i = 0; i < 400 && !s.st.paused; i++) s.pump(0);
  ok(s.st.paused === 1, 'routing: the pause opened');
  for (let i = 0; i < 5; i++) { s.pump(BTN.DOWN); s.pump(0); }
  s.pump(BTN.A); s.wait(1);
  ok(s.st.mode === MODE.lane && s.st.wick === target(house), 'routing: LEAVE HOUSE puts Wick at the house just left: ' + JSON.stringify(s.st) + ' want ' + target(house));
  note('routing: the title, the goal card, the album, the mantel and LEAVE HOUSE reach the lane through enter_lane');
}

// ---- 17. nights, wishes and candles (3.4): the tables, the roll, carry-over, counting and pay, the Wish List, the lane bar and the card ----
const Y_FIELDS = ['night', 'since', 'candles', 'waiting', 'carried', 'w0', 'w1', 'w2', 'n0', 'n1', 'n2', 'callT', 'callFriend', 'hp0', 'm0', 'm1', 'm2', 'buttons', 'mode', 'hp1', 'pity', 'streak'];
const Y_PROBE = '\nfn dbg_y() {\n    trace("Y");\n' + [
  'g_night', 'g_since_night', 'g_candles', 'g_waiting', 'g_carried', 'wish_id[0]', 'wish_id[1]', 'wish_id[2]', 'wish_n[0]', 'wish_n[1]', 'wish_n[2]', 'g_wish_call_t', 'g_wish_friend',
  'hp[0]', 'mantel_wrap[0]', 'mantel_wrap[1]', 'mantel_wrap[2]', 'g_buttons', 'g_mode', 'hp[1]', 'g_pity', 'g_streak',
].map((x) => '    tracen(' + x + ');\n').join('') + '}\n';
// the cart with the screen record Q and the night record Y on every tick. `each` (statements) runs on every tick; `put` (statements) runs once on the first idle board 20 ticks in, after a P record
function nightCart(put, each, extra, edit) {
  let src = patched(SOURCE, Object.assign({ BOT_TRACE: 1 }, extra || {}));
  if (edit) src = edit(src);
  const anchor = '    draw_screen();\n}';
  if (src.split(anchor).length !== 2) throw new Error('wishes: tick anchor');
  src = src.replace(anchor, '    draw_screen();\n    dbg_put();\n    dbg_q();\n    dbg_y();\n}');
  return src + Q_PROBE + Y_PROBE + '\nglobal dbg_put_done: bool = false;\nfn dbg_put() {\n' + (each || '') +
    '    if (dbg_put_done || g_mode != M_BOARD || g_phase != P_IDLE || g_t < 20 || g_moves != g_moves_total) { return; }\n    dbg_put_done = true;\n    trace("P");\n' + (put || '') + '}\n';
}
const rowsWord = (ids, ns) => ids.reduce((a, id, i) => a + (id + ns[i] * 32) * 1024 ** i, 0);
const nightWord = (o) => (o.night || 0) + (o.since || 0) * 4096 + (o.candles || 0) * 32768 + (o.pity || 0) * 262144 + (o.streak || 0) * 2097152 + (o.waiting || 0) * 33554432 + (o.carried || 0) * 134217728;
const WISH_SALT = 11;
// a save with houses 1..lit lit and the night state of `o`: night, since, candles, pity, streak, waiting, carried, rows [[id, progress]...], friends, buttons, mantel (slot 19)
function nightFixture(lit, o) {
  o = o || {};
  const w = sbFixture(lit, { friends: o.friends || 1, buttons: o.buttons || 0, night: 0, tips: o.tips });
  w[19] = o.mantel || 0;
  if (o.rows) w[20] = rowsWord(o.rows.map((r) => r[0]), o.rows.map((r) => r[1]));
  w[21] = nightWord(o);
  w[25] = WISH_SALT * 33554432;
  if (o.own) w[13] = o.own;
  if (o.flags) w[1] += o.flags * 1048576;
  w[63] = mainSum(w);
  return w;
}
const FULL_MANTEL = 1 + 1024 + 1048576;
const palette = (frame, x0, x1, y0, y1) => { const seen = new Set(); for (let y = y0; y <= y1; y++) for (let x = x0; x <= x1; x++) seen.add(frame[y * 160 + x]); return seen; };

async function wishes(E, rollsOnly) {
  const WISHES = constant('WISHES'), WISH_BUTTONS = constant('WISH_BUTTONS'), HP_WISH = constant('HP_WISH'), STAR_CANDLES = constant('STAR_CANDLES');
  const FRIEND = table('WISH_FRIEND'), CODE = table('WISH_CODE'), GOAL = table('WISH_GOAL'), OPENS = table('WISH_HOUSE'), FITS = table('WISH_FITS'), HELPS = table('WISH_HELPS');
  const VOID = 0, NIGHT = 1, SLATE = 3, STEEL = 4, MIST = 6, FROST = 7, CINDER = 8, FLAME = 10, AMBER = 12, GLOW = 13;
  const MODE = { lane: 1, card: 2, board: 3, results: 4, mantel: 5, wishes: 9 };
  const shots = [];
  const shot = (text, x, y, colour, label, absent) => shots.push({ frame: Array.from(E.fb()), text, x, y, colour, label, absent: !!absent });

  // ---- the tables are the rule, recomputed from the cart's own house tables (3.4.3) ----
  const cellsOf = (mask) => { const cells = new Set(); for (let b = 0; b < 32; b++) { if ((mask >> b) & 1) { cells.add((b >> 2) * N + (b & 3)); cells.add((b >> 2) * N + N - 1 - (b & 3)); } } return cells; };
  const bytesIn = (v) => { let n = 0; for (let x = BigInt(v); x > 0n; x >>= 8n) n++; return n; };
  const SOOT1 = table('LV_SOOT1'), SOOT2 = table('LV_SOOT2'), FROST1 = table('LV_FROST1'), FROST2 = table('LV_FROST2'), HOLES = table('LV_HOLES'), SLEEP = table('LV_SLEEP'), CLUMPS = table('LV_CLUMPS'), HOSTS = table('LV_HOSTS');
  const features = (h) => {
    const holes = cellsOf(HOLES[h]);
    const layer = (mask) => new Set([...cellsOf(mask)].filter((c) => !holes.has(c)));
    const frost1 = layer(FROST1[h]), frost2 = layer(FROST2[h]);
    return { hosts: HOSTS[h], kinds: kindsOf(h), soot: layer(SOOT1[h]).size + layer(SOOT2[h]).size + bytesIn(CLUMPS[h]), frost: frost1.size + [...frost2].filter((c) => frost1.has(c)).length, kindlings: bytesIn(SLEEP[h]) - (sleepover(h) ? 1 : 0) };
  };
  const FEATURES = Array.from({ length: HOUSE_COUNT }, (x, h) => features(h));
  const typeOf = (w) => { const c = CODE[w]; return c === 50 ? 'five' : c === 21 || (c >= 31 && c <= 35) ? 'host' : c === 10 ? 'soot' : c === 15 ? 'frost' : c === 11 || c === 12 ? 'kindling' : c > 40 && c < 47 ? 'kind' : 'any'; };
  const supply = (w, h) => { const t = typeOf(w); return t === 'soot' ? FEATURES[h].soot : t === 'frost' ? FEATURES[h].frost : t === 'kindling' ? FEATURES[h].kindlings : 0; };
  const helps = (w, h) => {
    const t = typeOf(w), f = FEATURES[h];
    if (t === 'host') return ((f.hosts >> (FRIEND[w] - 1)) & 1) === 1;
    if (t === 'soot' || t === 'frost' || t === 'kindling') return supply(w, h) > 0;
    if (t === 'kind') return CODE[w] - 40 <= f.kinds;
    if (t === 'five') return f.kinds === 5;
    return true;
  };
  const fits = (w, h) => {
    if (!helps(w, h)) return false;
    const t = typeOf(w), span = [h, h + 1, h + 2].filter((k) => k < HOUSE_COUNT);
    if (t === 'host') return span.filter((k) => helps(w, k)).length >= Math.min(2, span.length);
    if (t === 'soot' || t === 'frost' || t === 'kindling') return span.reduce((a, k) => a + supply(w, k), 0) >= GOAL[w];
    return true;
  };
  {
    const bits = (rule) => Array.from({ length: HOUSE_COUNT }, (x, h) => { let v = 0; for (let w = 0; w < WISHES; w++) if (rule(w, h)) v += 2 ** w; return v; });
    const wantFits = bits(fits), wantHelps = bits(helps);
    const bad = [];
    if (FRIEND.length !== WISHES || CODE.length !== WISHES || GOAL.length !== WISHES || OPENS.length !== WISHES) bad.push('a WISH_ table is not ' + WISHES + ' long');
    if (FITS.length !== HOUSE_COUNT || HELPS.length !== HOUSE_COUNT) bad.push('WISH_FITS or WISH_HELPS is not ' + HOUSE_COUNT + ' long');
    for (let h = 0; h < HOUSE_COUNT; h++) {
      if (FITS[h] !== wantFits[h]) bad.push('WISH_FITS[' + h + '] ' + FITS[h] + ' want ' + wantFits[h]);
      if (HELPS[h] !== wantHelps[h]) bad.push('WISH_HELPS[' + h + '] ' + HELPS[h] + ' want ' + wantHelps[h]);
    }
    if (bad.length || args.indexOf('--wish-tables') >= 0) {
      console.log('const WISH_FITS: i64[' + HOUSE_COUNT + '] = [' + wantFits.join(', ') + '];');
      console.log('const WISH_HELPS: i64[' + HOUSE_COUNT + '] = [' + wantHelps.join(', ') + '];');
    }
    ok(bad.length === 0, 'wishes: WISH_FITS and WISH_HELPS are what 3.4.3 gives for the house tables (the right lines are printed above): ' + bad.slice(0, 4).join(', '));
    const range = [];
    if (new Set(CODE).size !== WISHES) range.push('two wishes count the same code');
    if (OPENS.some((h) => h < 0 || h >= HOUSE_COUNT)) range.push('a wish opens at a house that does not exist');
    if (FRIEND.some((f) => f < 1 || f > 5)) range.push('a wish has a speaker out of 1..5 (Granny\'s wishes are wave 4)');
    if (GOAL.some((g) => g < 1 || g > 31)) range.push('a goal does not fit its 5 bits');
    ok(range.length === 0 && WISHES === 22, 'wishes: 22 wishes with their own codes, houses, speakers and goals: ' + range.join(', '));
  }

  // ---- the roll: the cart's roll_wishes against a second copy, over chains of nights and a grid of states ----
  const nightRoll = (night, salt, k) => {
    let x = ((BigInt(night) + BigInt(salt) * 4096n) * 2654435761n + BigInt(k) * 40503n + 977n) & 0x7fffffffn;
    x = ((x ^ (x >> 13n)) * 1274126177n) & 0x7fffffffn;
    return Number((x ^ (x >> 16n)) >> 4n);
  };
  const TIERS = { fit: 4, last: 2, voice: 1 };
  const rollModel = (s, tiers) => {
    const tier = tiers || TIERS;
    const ids = s.ids.slice(), ns = s.ns.slice();
    let carried = s.carried, last = 0;
    for (let i = 0; i < 3; i++) {
      const done = ids[i] === 0 || ns[i] >= GOAL[ids[i] - 1];
      if (ids[i] > 0) last |= 1 << (ids[i] - 1);
      if (done || ((carried >> i) & 1)) { ids[i] = 0; ns[i] = 0; carried &= ~(1 << i); } else { carried |= 1 << i; }
    }
    const first = Math.min(s.lit, HOUSE_COUNT - 1);
    const fit = first < s.lit ? -1 : FITS[first];
    for (let i = 0; i < 3; i++) {
      if (ids[i] > 0) continue;
      let taken = 0, voices = 0;
      for (let j = 0; j < 3; j++) if (ids[j] > 0) { taken |= 1 << (ids[j] - 1); voices |= 1 << (FRIEND[ids[j] - 1] - 1); }
      let best = -1, bestKey = 0;
      for (let w = 0; w < WISHES; w++) {
        if (((s.friends >> (FRIEND[w] - 1)) & 1) === 0 || OPENS[w] >= s.lit || ((taken >> w) & 1)) continue;
        const weight = (((fit >> w) & 1) === 1 ? 0 : tier.fit) + (((last >> w) & 1) === 1 ? tier.last : 0) + (((voices >> (FRIEND[w] - 1)) & 1) ? tier.voice : 0);
        const key = weight * 2147483648 + nightRoll(s.night, s.salt, i * 32 + w);
        if (best < 0 || key < bestKey) { best = w; bestKey = key; }
      }
      ids[i] = best + 1;
    }
    return { ids, ns, carried };
  };
  // a chain of nights: each night's list is played to a pattern (some rows done, some part way) and rolled again
  const chain = (friends, salt, nights, lit) => {
    const steps = [];
    let st = { night: 1, salt, friends, lit: lit || HOUSE_COUNT, ids: [0, 0, 0], ns: [0, 0, 0], carried: 0 };
    for (let night = 1; night <= nights; night++) {
      st = Object.assign({}, st, { night });
      const want = rollModel(st);
      steps.push({ st, want });
      st = Object.assign({}, st, { ids: want.ids.slice(), carried: want.carried, ns: want.ids.map((id, i) => (id === 0 ? 0 : (night + i) % 3 === 0 ? GOAL[id - 1] : Math.min(GOAL[id - 1] - 1, night % 5))) });
    }
    return steps;
  };
  const scenarios = [];
  for (const [friends, salt, nights] of [[31, 17, 50], [7, 40, 50], [1, 3, 20], [31, 0, 50], [15, 63, 30]]) for (const step of chain(friends, salt, nights)) scenarios.push(step);
  // part of the street lit, with last night's list to avoid and carried rows: every tier of the key matters
  for (const lit of [4, 6, 9, 12, 17, 25, 31, 41]) for (const [friends, salt] of [[31, 21], [7, 33], [15, 2]]) for (const step of chain(friends, salt, 14, lit)) scenarios.push(step);
  for (const lit of [3, 6, 10, 17, 25, 33, 41, 47, 50]) for (const friends of [1, 3, 7, 15, 31]) for (const night of [1, 2, 9]) {
    const st = { night, salt: 5, friends, lit, ids: [0, 0, 0], ns: [0, 0, 0], carried: 0 };
    scenarios.push({ st, want: rollModel(st) });
  }
  // carry-over by hand: three unfinished wishes stay once with their progress and are gone the night after; a done one is replaced at once
  const hand = [
    { night: 4, salt: 9, friends: 31, lit: 50, ids: [3, 9, 14], ns: [1, 2, 3], carried: 0 },
    { night: 5, salt: 9, friends: 31, lit: 50, ids: [3, 9, 14], ns: [1, 2, 3], carried: 7 },
    { night: 6, salt: 9, friends: 31, lit: 50, ids: [3, 9, 14], ns: [GOAL[2], 2, 3], carried: 0 },
    { night: 7, salt: 9, friends: 31, lit: 50, ids: [3, 9, 14], ns: [GOAL[2], 2, 3], carried: 4 },
  ];
  for (const st of hand) scenarios.push({ st, want: rollModel(st) });
  // states found by search where a changed weight of the key (+4 not fitting, +2 last night, +1 same speaker) changes the roll, so the cart's weights are pinned
  {
    let seed = 12345;
    const rand = (n) => { seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0; return (seed >>> 8) % n; };
    for (const [name, variant] of [['fit 2', { fit: 2 }], ['fit 1', { fit: 1 }], ['last 1', { last: 1 }], ['last 4', { last: 4 }], ['voice 2', { voice: 2 }], ['voice 0', { voice: 0 }]]) {
      let found = 0;
      for (let tries = 0; tries < 40000 && found < 4; tries++) {
        const ids = [];
        while (ids.length < 3) { const id = 1 + rand(WISHES); if (!ids.includes(id)) ids.push(id); }
        const st = { night: 1 + rand(60), salt: rand(64), friends: (1 + rand(31)) | 1, lit: 3 + rand(48), ids, ns: ids.map((id) => rand(GOAL[id - 1] + 1)), carried: rand(8) };
        const want = rollModel(st);
        if (JSON.stringify(want) !== JSON.stringify(rollModel(st, Object.assign({}, TIERS, variant)))) { scenarios.push({ st, want }); found++; }
      }
      ok(found === 4, 'wishes: four states tell the key\'s weights from ' + name + ' (found ' + found + ')');
    }
  }
  {
    const pack = (a) => a[0] + a[1] * 32 + a[2] * 1024;
    const got = [];
    for (let at = 0; at < scenarios.length; at += 40) {
      const part = scenarios.slice(at, at + 40);
      const calls = part.map(({ st }) => '    dbg_one(' + [st.night, st.salt, st.friends, st.lit, pack(st.ids), pack(st.ns), st.carried].join(', ') + ');\n').join('');
      let src = patched(SOURCE, { BOT_TRACE: 1 });
      const anchor = '    trace_loaded();\n';
      if (src.split(anchor).length !== 2) throw new Error('wishes: boot anchor');
      src = src.replace(anchor, anchor + '    dbg_rolls();\n');
      src += '\nfn dbg_one(night: i64, salt: i64, friends: i64, lit: i64, ids: i64, ns: i64, carried: i64) {\n    g_night = night;\n    g_salt = salt;\n    g_friends = friends;\n' +
        '    for (let mut h: i64 = 0; h < HOUSES; h += 1) { glints[h] = h < lit ? 1 : 0; }\n' +
        '    for (let mut i: i64 = 0; i < 3; i += 1) { wish_id[i] = (ids >> (5 * i)) & 31; wish_n[i] = (ns >> (5 * i)) & 31; }\n' +
        '    g_carried = carried;\n    roll_wishes();\n' +
        '    tracen(wish_id[0] + wish_id[1] * 32 + wish_id[2] * 1024 + (wish_n[0] + wish_n[1] * 32 + wish_n[2] * 1024) * 32768 + g_carried * 1073741824);\n}\n' +
        '\nfn dbg_rolls() {\n    trace("A");\n' + calls + '}\n';
      E.M._ec_set_limits(2000000, 10000000, 256);
      E.M._ec_set_seed(5000);
      E.setSaves(new Array(64).fill(0));
      E.logClear();
      const r = E.load(src, 1);
      ok(r.rc === 0 && !r.diag, 'wishes: the roll probe compiles: ' + r.diag.slice(0, 120));
      const text = E.log();
      const lines = text.split('\n').filter(Boolean);
      const found = lines.indexOf('A');
      ok(found >= 0 && !text.includes('[log full]') && lines.length - found - 1 === part.length, 'wishes: the roll probe traced ' + (lines.length - found - 1) + ' of ' + part.length + ' rolls');
      got.push(...lines.slice(found + 1).map(Number));
    }
    const bad = [];
    scenarios.forEach(({ st, want }, i) => {
      const v = got[i];
      const have = { ids: [v & 31, (v >> 5) & 31, (v >> 10) & 31], ns: [Math.floor(v / 32768) & 31, Math.floor(v / 1048576) & 31, Math.floor(v / 33554432) & 31], carried: Math.floor(v / 1073741824) & 7 };
      if (JSON.stringify(have) !== JSON.stringify(want)) bad.push('roll ' + i + ' (night ' + st.night + ', friends ' + st.friends + ', lit ' + st.lit + '): ' + JSON.stringify(have) + ' want ' + JSON.stringify(want));
    });
    ok(bad.length === 0, 'wishes: the cart\'s roll equals the second copy over ' + scenarios.length + ' states: ' + bad.slice(0, 3).join(' | '));
    // what the rule promises, read from the second copy
    const props = [];
    for (const [friends, salt, nights] of [[31, 17, 50], [7, 40, 50], [31, 0, 50], [15, 63, 30]]) {
      const speakersWanted = Math.min(3, [1, 2, 3, 4, 5].filter((f) => (friends >> (f - 1)) & 1).length);
      let prev = null;
      for (const { st, want } of chain(friends, salt, nights)) {
        const ids = want.ids;
        if (ids.some((id) => id < 1 || id > WISHES) || new Set(ids).size !== 3) props.push('night ' + st.night + ' (friends ' + friends + ') has rows ' + ids.join());
        else if (speakersWanted === 3 && new Set(ids.map((id) => FRIEND[id - 1])).size !== 3) props.push('night ' + st.night + ' (friends ' + friends + ') has speakers ' + ids.map((id) => FRIEND[id - 1]).join());
        if (prev) {
          const repeats = ids.filter((id, i) => !((want.carried >> i) & 1) && prev.includes(id));
          if (repeats.length) props.push('night ' + st.night + ' (friends ' + friends + ') repeats ' + repeats.join());
        }
        prev = ids;
      }
    }
    ok(props.length === 0, 'wishes: nights 1 to 50 with every house lit give three different wishes, three speakers when three friends are in, and no new row repeats last night\'s list: ' + props.slice(0, 3).join(' | '));
    const [a, b, c, d] = hand.map(rollModel);
    ok(JSON.stringify(a.ids) === '[3,9,14]' && JSON.stringify(a.ns) === '[1,2,3]' && a.carried === 7, 'wishes: three unfinished wishes stay once with their progress, each marked carried: ' + JSON.stringify(a));
    ok(b.ids.every((id) => ![3, 9, 14].includes(id)) && b.ns.every((n) => n === 0) && b.carried === 0, 'wishes: a wish carried once is gone at the next night: ' + JSON.stringify(b));
    ok(c.ids[0] !== 3 && c.ns[0] === 0 && c.ids[1] === 9 && c.ns[1] === 2 && c.ids[2] === 14 && c.ns[2] === 3 && c.carried === 6, 'wishes: a done wish is replaced at once while the unfinished ones stay: ' + JSON.stringify(c));
    ok(d.ids[0] !== 3 && d.ids[1] === 9 && d.ns[1] === 2 && d.ids[2] !== 14 && d.ns[2] === 0 && d.carried === 2, 'wishes: a done wish is replaced, the unfinished one stays and the one carried already is gone: ' + JSON.stringify(d));
    ok(scenarios.every(({ want }) => want.ids.every((id) => id <= WISHES)), 'wishes: Granny\'s ids (22 to 25) never appear');
  }

  if (rollsOnly) { note('wishes: the tables and ' + scenarios.length + ' rolls'); return; }

  // ---- a night begins on the lane entry, once; a reload reads the same list ----
  const laneFrom = (saves, src, seed) => { const s = sbSession(E, src || nightCart(), seed || 5100, saves); s.wait(29); s.pump(BTN.START); s.wait(3); return s; };
  const rowsOf = (s) => [s.y.w0, s.y.w1, s.y.w2];
  {
    const w = nightFixture(3, {});
    const s = sbSession(E, nightCart(), 5100, w);
    s.wait(29);
    ok(s.y.night === 0 && rowsOf(s).every((x) => x === 0) && s.writes.length === 0, 'wishes: the title has no night yet and writes nothing');
    s.pump(BTN.START); s.wait(3);
    const wrote = [...new Set(s.writes.flatMap((x) => x.slots))].sort((a, b) => a - b);
    const model = rollModel({ night: 1, salt: WISH_SALT, friends: 1, lit: 3, ids: [0, 0, 0], ns: [0, 0, 0], carried: 0 });
    ok(s.q.mode === MODE.lane && s.y.night === 1 && s.y.since === 0 && s.y.carried === 0, 'wishes: the lane entry with house 3 lit begins night 1: ' + JSON.stringify(s.y));
    ok(JSON.stringify(rowsOf(s)) === JSON.stringify(model.ids) && model.ids.every((id) => id >= 1 && id <= 4), 'wishes: night 1 holds three of Pip\'s four open wishes, as the rule rolls them: ' + rowsOf(s).join() + ' want ' + model.ids.join());
    ok(wrote.join() === '20,21,63', 'wishes: a night begun writes slots 20, 21 and 63 and nothing else: ' + wrote.join());
    const saved = E.saves();
    ok(saved[20] === rowsWord(model.ids, [0, 0, 0]) && saved[21] === 1, 'wishes: slot 20 holds the rows and slot 21 the night: ' + saved[20] + ' ' + saved[21]);
    s.wait(100);
    ok(JSON.stringify(E.saves()) === JSON.stringify(saved) && s.y.night === 1, 'wishes: standing on the lane rolls and writes nothing more');
    s.reset(); s.wait(29); s.pump(BTN.START); s.wait(3);
    ok(JSON.stringify(rowsOf(s)) === JSON.stringify(model.ids) && s.y.night === 1 && JSON.stringify(E.saves()) === JSON.stringify(saved), 'wishes: a reset after the night\'s write reads the same list and writes nothing: ' + rowsOf(s).join());
    const other = sbSession(E, nightCart(), 5101, w);
    other.wait(29); other.pump(BTN.START); other.wait(3);
    ok(JSON.stringify(rowsOf(other)) === JSON.stringify(model.ids), 'wishes: the same night, salt and open set give the same list on another PRNG seed');
  }
  {
    const s = laneFrom(nightFixture(2, {}), nightCart(), 5102);
    ok(s.q.mode === MODE.lane && s.y.night === 0 && s.writes.length === 0, 'wishes: with house 3 not lit no night begins and nothing is written');
    s.press(BTN.B, 3);
    ok(s.q.mode === MODE.lane, 'wishes: B on the lane does nothing before night 1, mode ' + s.q.mode);
    shot('SELECT: BASKET', 4, 134, MIST, 'before night 1 the last hint line is SELECT: BASKET alone');
    shot('B: WISHES', 4, 134, MIST, 'before night 1 there is no B: WISHES', true);
    ok(palette(Array.from(E.fb()), 60, 100, 3, 9).size === 1, 'wishes: no candle count in the top bar before night 1');
  }

  // ---- counting: the rows a code reaches, the pay for a done wish, a done list ----
  const start = (put, o, seed, edit) => {
    const s = sbSession(E, nightCart(put, '', undefined, edit), seed || 5200, nightFixture(2, o || {}));
    s.toBoard();
    s.first = s.settle();
    for (let i = 0; i < 900 && !s.notes.includes('P'); i++) s.pump(0);
    ok(!!s.first && s.notes.includes('P'), 'wishes: the probe ran on an idle board');
    s.pump(0);
    return s;
  };
  const traced = (s) => { const at = s.notes.indexOf('C'); return at < 0 ? [] : s.notes.slice(at + 1).filter((x) => /^-?\d+$/.test(x)).map(Number); };
  const rows3 = (ids, ns) => '    wish_id[0] = ' + ids[0] + '; wish_id[1] = ' + ids[1] + '; wish_id[2] = ' + ids[2] + ';\n    wish_n[0] = ' + ns[0] + '; wish_n[1] = ' + ns[1] + '; wish_n[2] = ' + ns[2] + ';\n';
  const trace3 = '    tracen(wish_n[0]);\n    tracen(wish_n[1]);\n    tracen(wish_n[2]);\n';
  {
    // each wish moves on its own code once and on no other
    const put = '    trace("C");\n    for (let mut w: i64 = 0; w < WISHES; w += 1) {\n        wish_id[0] = w + 1; wish_id[1] = (w + 1) % WISHES + 1; wish_id[2] = (w + 2) % WISHES + 1;\n' +
      '        wish_n[0] = 0; wish_n[1] = 0; wish_n[2] = 0;\n        wish_count(WISH_CODE[w]);\n' + trace3 + '        wish_count(99);\n        tracen(wish_n[0]);\n    }\n' +
      rows3([4, 8, 13], [0, 0, 0]) + '    for (let mut c: i64 = 0; c < 64; c += 1) { if (c != 41 && c != 10 && c != 52) { wish_count(c); } }\n' + trace3 +
      '    wish_count(41);\n    wish_count(10);\n    wish_count(52);\n' + trace3;
    const t = traced(start(put, {}, 5201));
    const per = [];
    for (let w = 0; w < WISHES; w++) per.push(t.slice(4 * w, 4 * w + 4).join(''));
    ok(t.length === 4 * WISHES + 6 && per.every((x) => x === '1001'), 'wishes: each wish moves by one on its own code, its two neighbours and no other row move, and a code nobody holds moves nothing: ' + per.join(' '));
    ok(t.slice(4 * WISHES).join() === '0,0,0,1,1,1', 'wishes: a code no row holds moves no row; each held code moves its own row by one: ' + t.slice(4 * WISHES).join());
  }
  {
    // codes 2 and 3 also count by friend: 20 + f is a growth of friend f, 30 + f a trick of friend f
    const put = '    trace("C");\n    bd[0] = piece(1, 0, 2);\n' + rows3([3, 14, 0], [0, 0, 0]) + '    ev(2, 0);\n' + trace3 +
      '    bd[0] = piece(2, 0, 2);\n    ev(2, 0);\n' + trace3 +
      '    bd[0] = piece(1, 0, 2);\n' + rows3([2, 22, 7], [0, 0, 0]) + '    ev(3, 0);\n' + trace3 +
      '    bd[0] = piece(2, 0, 2);\n    ev(3, 0);\n' + trace3;
    const t = traced(start(put, {}, 5202));
    ok(t.join() === '1,1,0,1,2,0,1,1,0,1,2,1', 'wishes: a growth of Pip moves FEED ME and FEED FRIENDS, one of Coalby only FEED FRIENDS; a trick of Pip moves ZIGZAG TWICE and 6 FRIEND TRICKS, one of Coalby BIG YAWN TWICE too: ' + t.join());
  }
  {
    // the pop: every treat of the kind that goes, plain or special; a friend and a frozen treat do not count
    const put = '    trace("C");\n    ns_n = 0;\n    for (let mut c: i64 = 0; c < NC; c += 1) { mark[c] = 0 as u8; soot_layers[c] = 0 as u8; }\n' +
      '    for (let mut c: i64 = 0; c < 5; c += 1) { bd[c] = 1 as u8; mark[c] = 1 as u8; }\n' +
      '    bd[5] = 2 as u8; mark[5] = 1 as u8;\n    bd[6] = 2 as u8; mark[6] = 1 as u8;\n    bd[7] = piece(1, SP_BELLOWS, 0); mark[7] = 1 as u8;\n' +
      '    bd[8] = piece(1, 0, 1); mark[8] = 1 as u8;\n    bd[9] = 3 as u8; soot_layers[9] = 4 as u8; mark[9] = 1 as u8;\n' + rows3([4, 9, 12], [0, 0, 0]) + '    resolve_pop();\n' + trace3;
    const t = traced(start(put, {}, 5203));
    ok(t.join() === '6,2,0', 'wishes: a pop of five SPARKs and a special one, two COALNUTs, a grown friend and a frozen TWIG moves the SPARK wish by 6 and the COALNUT wish by 2: ' + t.join());
  }
  {
    // a chain counts at its fifth link only, once (the goal is lifted so the wish does not finish)
    const put = '    trace("C");\n' + rows3([1, 0, 0], [0, 0, 0]) + '    for (let mut k: i64 = 1; k <= 8; k += 1) { g_chain = k; run_n = 0; ns_n = 0; start_pop(); tracen(wish_n[0]); }\n';
    const t = traced(start(put, {}, 5204, (src) => { if (!/^const WISH_GOAL: i64\[22\] = \[1,/m.test(src)) throw new Error('wishes: WISH_GOAL starts with 1'); return src.replace(/^const WISH_GOAL: i64\[22\] = \[1,/m, 'const WISH_GOAL: i64[22] = [9,'); }));
    ok(t.join() === '0,0,0,0,1,1,1,1', 'wishes: a chain counts at its fifth link only, once: ' + t.join());
  }
  for (const [label, moves, end, want, since] of [['won with 4 moves left', 4, 1, 1, 1], ['won with 3 moves left', 3, 1, 0, 1], ['lost with 4 moves left', 4, 2, 0, 0]]) {
    const put = '    trace("C");\n' + rows3([13, 0, 0], [0, 0, 0]) + '    g_end = ' + end + ';\n    g_moves = ' + moves + ';\n    begin_results();\n    tracen(wish_n[0]);\n    tracen(g_since_night);\n';
    const t = traced(start(put, { night: 1, since: 0 }, 5205));
    ok(t.join() === want + ',' + since, 'wishes: a house ' + label + ' moves LIGHT 2 WITH 4 MOVES LEFT by ' + want + ' and the houses since the night by ' + since + ': ' + t.join());
  }
  {
    const s = start('    trace("C");\n    wish_count(53);\n    tracen(wish_n[0]);\n', {}, 5206);
    ok(traced(s).join() === '0', 'wishes: code 53 is counted and no wave 3 wish holds it');
    const sites = [['fn start_pop()', 'wish_count(50)'], ['fn resolve_pop()', 'wish_count(40 + kind_of(c))'], ['fn begin_results()', 'wish_count(52)'], ['fn open_front()', 'wish_count(53)'], ['fn ev(code: i64, c: i64)', 'wish_count(code)']];
    for (const [fn, call] of sites) { const at = SOURCE.indexOf(fn); ok(at >= 0 && SOURCE.slice(at, SOURCE.indexOf('\n}\n', at)).includes(call), 'wishes: ' + fn + ' counts through ' + call); }
  }
  {
    // a wish done: 10 Buttons and 15 heart points to its speaker once, the heart jingle, the strip, a trace; the next settle writes it
    const put = rows3([3, 14, 22], [5, 0, 0]) + '    wish_count(21);\n';
    const s = start(put, {}, 5207);
    ok(s.y.n0 === 6 && s.y.n1 === 0 && s.y.buttons === WISH_BUTTONS && s.y.hp0 === 10 + HP_WISH && s.y.candles === 0, 'wishes: FEED ME 6 TIMES done pays ' + WISH_BUTTONS + ' Buttons and ' + HP_WISH + ' heart points to Pip, and the list is not done: ' + JSON.stringify(s.y));
    ok(s.y.callT >= 85 && s.y.callT <= 90 && s.y.callFriend === 1 && s.wishes.join() === '2', 'wishes: the strip waits about 90 ticks for Pip, the trace says wish 2: ' + JSON.stringify({ t: s.y.callT, f: s.y.callFriend, w: s.wishes }));
    shot('PIP', 4, 133, AMBER, 'the strip names Pip in his colour');
    shot(': WISH DONE!', 16, 133, GLOW, 'the strip says WISH DONE!');
    s.wait(80);
    shot(': WISH DONE!', 16, 133, GLOW, 'the strip is still up 80 ticks later');
    s.wait(12);
    ok(s.y.callT === 0, 'wishes: the strip counts down to 0 in 90 ticks, callT ' + s.y.callT);
    shot(': WISH DONE!', 16, 133, GLOW, 'and gone after 90', true);
    const again = start(rows3([3, 14, 22], [5, 0, 0]) + '    wish_count(21);\n    wish_count(21);\n    wish_count(21);\n', {}, 5208);
    ok(again.y.n0 === 6 && again.y.buttons === WISH_BUTTONS && again.y.hp0 === 10 + HP_WISH && again.wishes.join() === '2', 'wishes: a done wish pays once, however often its code comes again: ' + JSON.stringify({ n: again.y.n0, b: again.y.buttons, h: again.y.hp0, w: again.wishes }));
    // the pay is written at the next settle, with the rows
    const settled = start(put, {}, 5207);
    ok(E.saves()[5] === 0, 'wishes: nothing is written at the moment a wish is done');
    const m = sbBot(2, 9).decide(settled.first);
    let moved = null;
    if (m) { settled.move(settled.first, m[0], m[1]); moved = settled.settle(); }
    const w = E.saves();
    ok(!!moved && w[5] === WISH_BUTTONS && (w[7] & 4095) >= 10 + HP_WISH && (w[20] & 1023) === 3 + 6 * 32, 'wishes: the next settle writes the Buttons, the hearts and the rows: ' + JSON.stringify({ moved: !!moved, b: w[5], hp: w[7] & 4095, rows: w[20] & 1023 }));
  }
  {
    // the pay goes to the wish's own speaker: Coalby's wish pays Coalby, and his name is on the strip in MIST
    const s = start(rows3([10, 14, 22], [2, 0, 0]) + '    wish_count(7);\n', { friends: 3 }, 5211);
    ok(s.y.n0 === 3 && s.y.hp1 === HP_WISH && s.y.hp0 === 10 && s.y.callFriend === 2 && s.wishes.join() === '9', 'wishes: FIRE 3 BELLOWS done pays Coalby ' + HP_WISH + ' heart points and not Pip: ' + JSON.stringify({ n: s.y.n0, hp1: s.y.hp1, hp0: s.y.hp0, f: s.y.callFriend, w: s.wishes }));
    shot('COALBY', 4, 133, MIST, 'a friend that is not Pip is named in MIST');
    shot(': WISH DONE!', 28, 133, GLOW, 'the strip follows the longer name');
  }
  {
    // the strip waits while a helper is armed (its prompt keeps the line) and counts down once it is put away
    const s = start('    helpers[0] = 1;\n    g_armed_helper = 0;\n' + rows3([3, 14, 22], [5, 0, 0]) + '    wish_count(21);\n', {}, 5212);
    s.wait(30);
    ok(s.y.callT >= 85 && s.y.buttons === WISH_BUTTONS, 'wishes: the strip does not count down while a helper is armed: ' + s.y.callT);
    shot('WARM MILK: A PICKS, B STOPS', 4, 133, AMBER, 'the armed prompt keeps the line while a wish waits');
    s.press(BTN.B, 12);
    ok(s.y.callT > 0 && s.y.callT < 80, 'wishes: the strip counts down once the helper is put away: ' + s.y.callT);
  }
  {
    // the rows and the night's other fields round-trip through slots 20 and 21
    const rows = [[3, 5], [14, 7], [22, 3]];
    const fields = { night: 7, since: 2, candles: 5, pity: 2, streak: 9, waiting: 3, carried: 5 };
    const put = rows3(rows.map((r) => r[0]), rows.map((r) => r[1])) + '    g_night = 7;\n    g_since_night = 2;\n    g_candles = 5;\n    g_pity = 2;\n    g_streak = 9;\n    g_waiting = 3;\n    g_carried = 5;\n    save_all();\n';
    const s = start(put, { friends: 3 }, 5213);
    const w = E.saves();
    ok(w[20] === rowsWord(rows.map((r) => r[0]), rows.map((r) => r[1])) && w[21] === nightWord(fields), 'wishes: slots 20 and 21 hold the rows and the night fields as the plan lays them out: ' + w[20] + ' ' + w[21]);
    s.reset(); s.wait(29); s.pump(BTN.START); s.wait(3);
    ok(rowsOf(s).join() === '3,14,22' && [s.y.n0, s.y.n1, s.y.n2].join() === '5,7,3' && s.y.night === 7 && s.y.since === 2 && s.y.candles === 5 && s.y.pity === 2 && s.y.streak === 9 && s.y.waiting === 3 && s.y.carried === 5, 'wishes: a reset reads them back: ' + JSON.stringify(s.y));
  }
  {
    // all three: a candle, a ribbon Parcel, then waiting when the mantel is full and warming the front Parcel when one already waits
    const s = start('    bd[0] = piece(1, 0, 2);\n' + rows3([3, 14, 22], [5, 15, 6]) + '    g_candles = 3;\n    ev(2, 0);\n', {}, 5209);
    ok(s.y.candles === 4 && s.y.m0 === 3 && s.y.waiting === 0 && s.wishes.join() === '2,104', 'wishes: the last wish of three gives a candle and a ribbon Parcel on the mantel, traced as 100 + candles: ' + JSON.stringify({ c: s.y.candles, m: s.y.m0, w: s.y.waiting, t: s.wishes }));
    const full = '    trace("C");\n    bd[0] = piece(1, 0, 2);\n    g_candles = 3;\n' + rows3([3, 14, 22], [5, 15, 6]) + '    ev(2, 0);\n    tracen(g_waiting);\n    tracen(g_candles);\n    tracen(mantel_warmth[0]);\n' +
      rows3([3, 14, 22], [5, 15, 6]) + '    ev(2, 0);\n    tracen(g_waiting);\n    tracen(g_candles);\n    tracen(mantel_warmth[0]);\n    mantel_warmth[0] = 99;\n    open_front();\n    tracen(g_waiting);\n    tracen(mantel_wrap[0]);\n    tracen(mantel_wrap[1]);\n    tracen(mantel_wrap[2]);\n';
    const f = start(full, { mantel: FULL_MANTEL }, 5210);
    ok(traced(f).join() === '1,4,0,1,5,8,0,1,1,3', 'wishes: with a full mantel the ribbon waits (bit 0); a second list lights its candle and warms the front Parcel by 8; the next opening lands the ribbon: ' + traced(f).join());
  }

  // ---- the Wish List screen, the lane's candle and hints, the card's wish lines ----
  {
    const rows = [[3, 2], [10, 3], [13, 1]];
    const ids = rows.map((r) => r[0] - 1);
    const saves = nightFixture(3, { friends: 7, night: 1, candles: 3, rows });
    const s = laneFrom(saves, nightCart(), 5300);
    s.wait(LANE_A_GUARD);
    shot('3/7', 68, 3, AMBER, 'the top bar shows the candles: 3/7');
    shot('LEFT RIGHT: WALK  A: GO  START: MENU', 4, 118, MIST, 'the first hint line');
    shot('UP: MANTEL  DOWN: ALBUM', 4, 126, MIST, 'the second hint line');
    shot('B: WISHES  SELECT: BASKET', 4, 134, MIST, 'once night 1 has begun the last hint line names B');
    ok(palette(Array.from(E.fb()), 60, 65, 3, 9).size > 1, 'wishes: the candle sprite is in the top bar');
    s.press(BTN.B, 3);
    ok(s.q.mode === MODE.wishes && s.y.mode === MODE.wishes, 'wishes: B on the lane opens the Wish List, mode ' + s.q.mode);
    const tryHouse = (w) => { if ((HELPS[3] >> w) & 1) return 3; for (let k = 0; k < 3; k++) { if ((HELPS[k] >> w) & 1) return k; } return -1; };
    shot('WISH LIST', 62, 4, AMBER, 'the title');
    shot('NIGHT 1', 118, 4, STEEL, 'the night number');
    [['PIP:', 30, 18, FROST], ['COALBY:', 30, 44, FROST], ['CURL:', 30, 70, FROST],
      ['FEED ME 6 TIMES', 30, 26, MIST], ['FIRE 3 BELLOWS', 30, 52, GLOW], ['LIGHT 2 WITH 4 MOVES LEFT', 30, 78, MIST],
      ['2/6', 124, 32, MIST], ['DONE', 124, 58, GLOW], ['1/2', 124, 84, MIST],
      ['10', 152, 24, AMBER], ['10', 152, 76, AMBER],
      ['ALL 3: A CANDLE AND A RIBBON PARCEL', 6, 96, MIST], ['7 CANDLES: A STAR PARCEL', 52, 108, MIST], ['B: BACK', 6, 134, FROST]]
      .forEach(([text, x, y, colour]) => shot(text, x, y, colour, 'the Wish List: ' + text));
    [0, 2].forEach((i) => { const h = tryHouse(ids[i]); ok(h >= 0, 'wishes: wish ' + ids[i] + ' has a house to try'); if (h >= 0) shot('TRY NO. ' + (h + 1), 98, 18 + 26 * i, STEEL, 'the Wish List points row ' + i + ' at house ' + (h + 1)); });
    const list = Array.from(E.fb());
    shots.push({ frame: list, text: 'TRY NO. 4', x: 98, y: 44, colour: STEEL, label: 'a done wish has no TRY line', absent: true });
    ok(!palette(list, 144, 159, 50, 56).has(AMBER), 'wishes: a done wish shows no Button reward');
    for (let i = 0; i < 7; i++) {
      const seen = palette(list, 6 + i * 6, 6 + i * 6 + 4, 106, 112);
      seen.delete(NIGHT);
      if (i < 3) ok([...seen].some((c) => c !== SLATE), 'wishes: candle ' + (i + 1) + ' is lit');
      else ok(seen.size === 1 && seen.has(SLATE), 'wishes: candle ' + (i + 1) + ' is unlit (SLATE only): ' + [...seen].join());
    }
    shots.push({ frame: list, text: 'A PARCEL WAITS FOR A MANTEL SPOT', x: 6, y: 120, colour: FLAME, label: 'no waiting line without a waiting Parcel', absent: true });
    s.press(BTN.A, 2);
    ok(s.q.mode === MODE.wishes, 'wishes: A at once does not leave the Wish List');
    s.wait(LANE_A_GUARD);
    s.press(BTN.A, 2);
    ok(s.q.mode === MODE.lane, 'wishes: A after the guard goes back to the lane, mode ' + s.q.mode);
    s.press(BTN.B, 3);
    ok(s.q.mode === MODE.wishes, 'wishes: B opens it again');
    s.press(BTN.B, 2);
    ok(s.q.mode === MODE.lane && JSON.stringify(E.saves()) === JSON.stringify(saves), 'wishes: B goes back, and looking at the Wish List writes nothing');
    // the goal card lists the unfinished wishes this house helps, from y 76
    s.wait(LANE_A_GUARD); s.pump(BTN.A); s.wait(3);
    ok(s.q.mode === MODE.card && s.q.sel === 3, 'wishes: A opens the card of house 4, mode ' + s.q.mode + ' sel ' + s.q.sel);
    const lines = [];
    rows.forEach((r) => { const w = r[0] - 1; if (r[1] < GOAL[w] && ((HELPS[3] >> w) & 1)) lines.push([w, r[1]]); });
    const names = ['', 'PIP', 'COALBY', 'CURL', 'PUFF', 'LULU'];
    const texts = { 2: 'FEED ME 6 TIMES', 12: 'LIGHT 2 WITH 4 MOVES LEFT' };
    ok(lines.length === 2, 'wishes: house 4 helps both unfinished wishes: ' + JSON.stringify(lines));
    lines.forEach(([w, n], i) => shot(names[FRIEND[w]] + ': ' + texts[w] + ' ' + n + '/' + GOAL[w], 8, 76 + 8 * i, AMBER, 'the card lists wish ' + w));
    shot('FRIENDS ON THE BOARD', 8, 92, MIST, 'the friends line sits below the wish lines');
    shots.push({ frame: Array.from(E.fb()), text: 'COALBY: FIRE 3 BELLOWS 3/3', x: 8, y: 84, colour: AMBER, label: 'the card does not list a done wish', absent: true });
  }
  {
    // three wishes this house helps: only two lines fit above FRIENDS ON THE BOARD; under SHOW ME AGAIN only one
    const rows3w = [[3, 1], [13, 1], [14, 1]];
    const names = ['', 'PIP', 'COALBY', 'CURL'];
    const lineOf = (id, n) => names[FRIEND[id - 1]] + ': ' + ({ 3: 'FEED ME 6 TIMES', 13: 'LIGHT 2 WITH 4 MOVES LEFT', 14: 'FEED FRIENDS 15 TIMES' })[id] + ' ' + n + '/' + GOAL[id - 1];
    const s = laneFrom(nightFixture(3, { friends: 7, night: 1, rows: rows3w }), nightCart(), 5304);
    s.wait(LANE_A_GUARD); s.pump(BTN.A); s.wait(3);
    ok(s.q.mode === MODE.card && rows3w.every((r) => (HELPS[3] >> (r[0] - 1)) & 1), 'wishes: house 4 helps all three wishes');
    shot(lineOf(3, 1), 8, 76, AMBER, 'the first of three wish lines');
    shot(lineOf(13, 1), 8, 84, AMBER, 'the second of three wish lines');
    shot('FRIENDS ON THE BOARD', 8, 92, MIST, 'the third wish line is left out');
    ok(!palette(Array.from(E.fb()), 8, 150, 92, 99).has(AMBER), 'wishes: no third wish line is drawn over FRIENDS ON THE BOARD');
    const again = sbSession(E, nightCart('', '', { TIPS: 1 }), 5305, nightFixture(3, { friends: 7, night: 1, rows: rows3w, tips: 2147483647 }));
    again.wait(29); again.pump(BTN.START); again.wait(LANE_A_GUARD + 3); again.pump(BTN.A); again.wait(3);
    shot('SELECT: SHOW ME AGAIN', 8, 76, AMBER, 'the card offers SHOW ME AGAIN when the tip was seen');
    shot(lineOf(3, 1), 8, 84, AMBER, 'under SHOW ME AGAIN the first wish line starts at y 84');
    shot('FRIENDS ON THE BOARD', 8, 92, MIST, 'and only one wish line fits there');
  }
  {
    // a Parcel that waits for a mantel spot says so on the Wish List
    const s = laneFrom(nightFixture(3, { friends: 1, night: 1, waiting: 1, mantel: FULL_MANTEL, rows: [[1, 0], [2, 0], [3, 0]] }), nightCart(), 5301);
    s.press(BTN.B, 3);
    ok(s.q.mode === MODE.wishes && s.y.waiting === 1, 'wishes: a waiting ribbon Parcel loads from slot 21, bit 25');
    shot('A PARCEL WAITS FOR A MANTEL SPOT', 6, 120, FLAME, 'the Wish List says a Parcel waits for a mantel spot');
  }

  // ---- the star Parcel (3.5): seven candles, 100 Buttons, a keepsake that is always new, a helper, a sparkle ----
  {
    // six candles and one wish left: finishing it lands the ribbon and the star, and the candles go to 0 when the star lands
    const last = rows3([3, 14, 22], [5, 15, 6]) + '    g_candles = 6;\n    wish_count(21);\n';
    const s = start(last, { friends: 1, candles: 6 }, 5500);
    ok(s.y.candles === 0 && s.y.waiting === 0 && s.y.m0 === 3 && s.y.m1 === 4 && s.wishes.join() === '2,107', 'wishes: the seventh candle lands the ribbon and the star on the mantel and the candles go back to 0: ' + JSON.stringify({ c: s.y.candles, w: s.y.waiting, m: [s.y.m0, s.y.m1, s.y.m2], t: s.wishes }));
    // a full mantel queues both (slot 21 bits 25 and 26), the Wish List keeps showing seven and says a Parcel waits; each opening delivers one
    const queued = start('    trace("C");\n' + rows3([3, 14, 22], [5, 15, 6]) + '    g_candles = 6;\n    wish_count(21);\n    tracen(g_waiting);\n    tracen(g_candles);\n    save_all();\n    mantel_warmth[0] = 99;\n    open_front();\n    tracen(g_waiting);\n    tracen(g_candles);\n    tracen(mantel_wrap[2]);\n    mantel_warmth[0] = 99;\n    open_front();\n    tracen(g_waiting);\n    tracen(g_candles);\n    tracen(mantel_wrap[1]);\n    tracen(mantel_wrap[2]);\n', { friends: 1, candles: 6, mantel: FULL_MANTEL }, 5501);
    ok(traced(queued).join() === '3,7,2,7,3,0,0,3,4', 'wishes: with a full mantel the ribbon and the star both wait with seven candles showing; the next opening lands the ribbon, the one after the star and the candles go to 0: ' + traced(queued).join());
    ok(((E.saves()[21] >> 25) & 3) === 0, 'wishes: nothing waits once both have landed');
    const waiting = laneFrom(nightFixture(3, { friends: 1, night: 1, candles: 7, waiting: 2, mantel: FULL_MANTEL, rows: [[1, 0], [2, 0], [3, 0]] }), nightCart(), 5502);
    ok(waiting.y.waiting === 2 && waiting.y.candles === 7, 'wishes: a waiting star loads from slot 21, bit 26');
    waiting.press(BTN.B, 3);
    shot('3/7', 68, 3, AMBER, 'the lane shows 7 candles while the star waits', true);
    shot('A PARCEL WAITS FOR A MANTEL SPOT', 6, 120, FLAME, 'the Wish List says the waiting star waits for a mantel spot');
  }
  {
    // opening the star: exactly 100 Buttons, a new keepsake and one helper, on every seed; with nothing new left, the same Buttons and a helper, and the pity counter stays at most PITY
    const PITY = constant('PITY');
    const open = (o, seed) => traced(start('    trace("C");\n    mantel_wrap[0] = 4;\n    mantel_warmth[0] = 99;\n    tracen(g_buttons);\n    tracen(own[0]);\n    tracen(helpers[0] + helpers[1] + helpers[2]);\n    open_front();\n    tracen(g_buttons);\n    tracen(own[0]);\n    tracen(helpers[0] + helpers[1] + helpers[2]);\n    tracen(g_pity);\n    tracen(g_o_state);\n', o, seed));
    const bits = (v) => v.toString(2).replace(/0/g, '').length;
    const bad = [];
    for (let seed = 5600; seed < 5630; seed++) {
      const pity = seed % 3;
      const t = open({ friends: 1, own: 31, flags: 1, pity }, seed);
      if (t[3] - t[0] !== 100 || t[4] !== 63 || t[5] - t[2] !== 1 || t[6] !== 0 || t[7] !== 1) bad.push('seed ' + seed + ' pity ' + pity + ': ' + t.join());
    }
    ok(bad.length === 0, 'wishes: opening the star on 30 seeds gives exactly 100 Buttons, the one keepsake still missing and one helper, whatever the pity: ' + bad.slice(0, 3).join(' | '));
    const stuck = [];
    for (let seed = 5700; seed < 5720; seed++) {
      const pity = seed % (PITY + 1);
      const t = open({ friends: 1, own: 63, flags: 1, pity }, seed);
      if (t[3] - t[0] !== 100 || t[4] !== 63 || t[5] - t[2] !== 1 || t[6] > PITY || t[6] !== Math.min(pity + 1, PITY) || t[7] === 1) stuck.push('seed ' + seed + ' pity ' + pity + ': ' + t.join());
    }
    ok(stuck.length === 0, 'wishes: with nothing new left the star still gives 100 Buttons and a helper, and the pity counter never passes ' + PITY + ': ' + stuck.slice(0, 3).join(' | '));
    ok(bits(63) === 6, 'wishes: an album page holds six keepsakes');
    // the same through the mantel: three taps on a warm star
    const via = laneFrom(nightFixture(3, { night: 1, mantel: 4 + 8 * 60, own: 31, flags: 1 }), nightCart(), 5900);
    via.press(BTN.UP, 3);
    for (let t = 0; t < 3; t++) via.press(BTN.A, 2);
    via.wait(10);
    const after = E.saves();
    ok(after[5] === 100 && (after[13] & 63) === 63 && (after[19] & 1023) === 0, 'wishes: three taps on a warm star give 100 Buttons and the missing keepsake and leave the mantel empty: ' + JSON.stringify({ b: after[5], own: after[13] & 63, mantel: after[19] }));
    // a paper Parcel keeps its 10 to 20 Buttons: the star's rule is its own
    const paper = traced(start('    trace("C");\n    mantel_wrap[0] = 1;\n    mantel_warmth[0] = 99;\n    tracen(g_buttons);\n    open_front();\n    tracen(g_buttons);\n', { friends: 1, own: 31, flags: 1 }, 5750));
    ok(paper[1] - paper[0] >= 10 && paper[1] - paper[0] <= 20, 'wishes: a paper Parcel still pays 10 to 20 Buttons: ' + paper.join());
  }
  {
    // wrap 4 loads as a star, wraps above it as an empty spot
    for (const [wrap, want] of [[4, 4], [5, 0], [7, 0]]) {
      const s = laneFrom(nightFixture(3, { night: 1, mantel: wrap + 8 * 99 }), nightCart(), 5800 + wrap);
      ok(s.y.m0 === want && s.writes.length === 0, 'wishes: a mantel wrap of ' + wrap + ' loads as ' + want + ' without a write: ' + s.y.m0);
    }
    // the sparkle: a SPARK pixel round the star's box that moves every 8 frames, on the lane's top bar and on the mantel; no other wrap has one
    const spots = (wrap, ticks, region) => {
      const s = laneFrom(nightFixture(3, { night: 1, mantel: wrap }), nightCart(), 5810);
      const seen = [];
      for (let t = 0; t < ticks; t++) {
        s.pump(0);
        const f = E.fb(), at = [];
        for (let y = region[2]; y <= region[3]; y++) for (let x = region[0]; x <= region[1]; x++) if (f[y * 160 + x] === 14 && (x < 110 || x > 121 || y < 1 || y > 12)) at.push(x + ',' + y);
        seen.push(at.join(';'));
      }
      return seen;
    };
    const star = spots(4, 80, [108, 124, 0, 14]);
    const runs = [];
    star.forEach((x, i) => { if (i === 0 || x !== star[i - 1]) runs.push({ x, n: 1 }); else runs[runs.length - 1].n++; });
    const steps = new Set(star.filter((x) => x));
    ok(steps.size === 8 && star.every((x) => x.split(';').filter(Boolean).length === 1) && runs.slice(1, -1).every((r) => r.n === 8), 'wishes: the star on the top bar has one SPARK pixel round its box that takes 8 places and stays 8 frames at each: ' + steps.size + ' places, runs ' + runs.map((r) => r.n).join());
    ok(spots(3, 80, [108, 124, 0, 14]).every((x) => x === ''), 'wishes: a ribbon Parcel has no sparkle round its box');
    ok(spots(2, 80, [108, 124, 0, 14]).every((x) => x === ''), 'wishes: a string Parcel has no sparkle round its box');
    // on the mantel screen the sparkle visits eight places that a string Parcel's frames do not
    const onMantel = (wrap) => {
      const s = laneFrom(nightFixture(3, { night: 1, mantel: wrap }), nightCart(), 5811);
      s.press(BTN.UP, 3);
      const seen = new Set();
      for (let t = 0; t < 64; t++) { s.pump(0); const f = E.fb(); for (let i = 0; i < f.length; i++) if (f[i] === 14) seen.add(i); }
      return seen;
    };
    const string = onMantel(2), starry = onMantel(4);
    ok(starry.size - string.size === 8, 'wishes: the mantel screen sparkles round the star in eight places: ' + starry.size + ' SPARK places against ' + string.size + ' for a string Parcel');
  }

  {
    // a row whose id is not a wish reads as empty, and loading and standing on the lane write nothing
    const saves = nightFixture(3, { night: 1, since: 2, candles: 5, pity: 3, streak: 9, carried: 6, rows: [[31, 5], [3, 2], [0, 7]] });
    const s = laneFrom(saves, nightCart(), 5302);
    s.wait(40);
    ok(rowsOf(s).join() === '0,3,0' && s.y.n1 === 2 && s.y.night === 1 && s.y.since === 2 && s.y.candles === 5 && s.y.carried === 6, 'wishes: a row id above ' + WISHES + ' loads as an empty row, the other fields as saved: ' + JSON.stringify(s.y));
    ok(s.writes.length === 0, 'wishes: loading a night and 40 lane ticks write nothing');
    const big = nightFixture(3, { night: 1, pity: 7 });
    const t = laneFrom(big, nightCart(), 5303);
    ok(t.q.mode === MODE.lane && t.writes.length === 0 && t.y.pity === constant('PITY'), 'wishes: a pity above PITY loads clamped to PITY, without a write: ' + t.y.pity);
  }

  for (const sh of shots) {
    const r = overlay(E, sh.frame, sh.text, sh.x, sh.y, sh.colour);
    if (sh.absent) ok(r.lit > 0 && r.bad > 0, 'wishes: ' + sh.label);
    else ok(r.lit > 0 && r.bad === 0, 'wishes: ' + sh.label + ': ' + r.bad + ' of ' + r.lit + ' pixels differ');
  }
  void VOID; void CINDER;
  note('wishes: the tables, ' + scenarios.length + ' rolls, carry-over, counting and pay, the Wish List, the lane bar and the card');
}

// ---- 19. routing (3.4.1): from each route into the lane, with a night due, the lane entry begins the night ----
async function routingNights(E) {
  const NIGHT_HOUSES = constant('NIGHT_HOUSES'), MANTEL_OPEN_GUARD = constant('MANTEL_OPEN_GUARD');
  const MODE = { lane: 1, card: 2, board: 3, results: 4, mantel: 5, wishes: 9, befriend: 7 };
  // every tick off the lane the houses-since counter is forced to `due`, so any way back to the lane meets a due night
  const forced = (due) => '    if (g_mode != M_LANE && g_night > 0) { g_since_night = ' + due + '; }\n';
  const session = (put, due, saves, seed) => sbSession(E, nightCart(put || '', forced(due), undefined), seed || 5400, saves);
  const rowsFilled = (s) => [s.y.w0, s.y.w1, s.y.w2].every((id) => id >= 1 && id <= 6);
  // the lane routes from one session: each arrival begins the next night with fresh rows and a write of exactly 20, 21 and 63
  {
    const s = session('', NIGHT_HOUSES, nightFixture(3, { night: 1 }));
    let expect = 1;
    const arrive = (label) => {
      expect++;
      const wrote = [...new Set(s.writes.filter((x) => x.tick > arrived).flatMap((x) => x.slots))].sort((a, b) => a - b);
      ok(s.q.mode === MODE.lane && s.y.night === expect && s.y.since === 0 && rowsFilled(s), 'routing: ' + label + ' begins night ' + expect + ': ' + JSON.stringify({ mode: s.q.mode, night: s.y.night, since: s.y.since, rows: [s.y.w0, s.y.w1, s.y.w2] }));
      ok(wrote.includes(21) && wrote.includes(63) && wrote.every((i) => i === 20 || i === 21 || i === 63), 'routing: ' + label + ' writes slots 21 and 63, and 20 when the rows change, and nothing else: ' + wrote.join());
    };
    let arrived = 0;
    const mark = () => { arrived = s.tick; };
    s.wait(29);
    ok(s.y.night === 1, 'routing: night 1 is on the title');
    mark(); s.pump(BTN.START); s.wait(3); arrive('the title\'s START');
    mark(); s.wait(LANE_A_GUARD); s.pump(BTN.A); s.wait(3);
    ok(s.q.mode === MODE.card, 'routing: A opens the goal card, mode ' + s.q.mode);
    s.wait(3); s.pump(BTN.B); s.wait(3); arrive('the goal card\'s B');
    mark(); s.pump(BTN.DOWN); s.wait(3);
    ok(s.q.mode === 6, 'routing: DOWN opens the album, mode ' + s.q.mode);
    s.pump(BTN.B); s.wait(3); arrive('the album\'s B');
    mark(); s.pump(BTN.UP); s.wait(3);
    ok(s.q.mode === MODE.mantel, 'routing: UP opens the mantel, mode ' + s.q.mode);
    s.pump(BTN.B); s.wait(3); arrive('the mantel\'s B');
    mark(); s.pump(BTN.SELECT); s.wait(3);
    ok(s.q.mode === 8, 'routing: SELECT opens the Basket, mode ' + s.q.mode);
    s.pump(BTN.B); s.wait(3); arrive('the Basket\'s B');
    mark(); s.pump(BTN.B); s.wait(3);
    ok(s.q.mode === MODE.wishes, 'routing: B opens the Wish List, mode ' + s.q.mode);
    s.pump(BTN.B); s.wait(3); arrive('the Wish List\'s B');
    mark(); s.pump(BTN.B); s.wait(LANE_A_GUARD + 2);
    ok(s.q.mode === MODE.wishes, 'routing: B opens the Wish List again, mode ' + s.q.mode);
    s.pump(BTN.A); s.wait(3); arrive('the Wish List\'s A');
    mark(); s.pump(BTN.START); s.wait(3);
    ok(s.q.mode === 0, 'routing: START on the lane opens the title, mode ' + s.q.mode);
    s.pump(BTN.START); s.wait(3); arrive('the title\'s START from the lane');
    // LEAVE HOUSE, through a pause on an idle board
    s.wait(LANE_A_GUARD); s.pump(BTN.A); s.wait(CARD_A_GUARD + 2); s.pump(BTN.A); s.wait(3);
    if (s.q.mode === MODE.card) { s.wait(CARD_A_GUARD); s.pump(BTN.A); s.wait(3); }
    ok(s.q.mode === MODE.board, 'routing: the board is up, mode ' + s.q.mode);
    s.wait(100); mark(); s.pump(BTN.START);
    for (let i = 0; i < 400 && !s.q.paused; i++) s.pump(0);
    ok(s.q.paused === 1, 'routing: the pause opened');
    for (let i = 0; i < 5; i++) { s.pump(BTN.DOWN); s.pump(0); }
    s.pump(BTN.A); s.wait(3);
    arrive('LEAVE HOUSE');
  }
  // a night that is not due does not begin: the same routes with the counter held one short
  {
    const s = session('', NIGHT_HOUSES - 1, nightFixture(3, { night: 1 }));
    s.wait(29); s.pump(BTN.START); s.wait(3);
    s.wait(LANE_A_GUARD); s.pump(BTN.A); s.wait(3); s.wait(3); s.pump(BTN.B); s.wait(3);
    s.pump(BTN.B); s.wait(3); s.pump(BTN.B); s.wait(3);
    ok(s.q.mode === MODE.lane && s.y.night === 1 && s.writes.length === 0, 'routing: with the houses since one short of due no night begins and nothing is written: ' + JSON.stringify(s.y));
  }
  // the results: a lost house, then a won Sleepover with a befriending, then a won house whose Parcel is warm
  const home = (s, house) => { s.wait(29); s.pump(BTN.START); s.wait(LANE_A_GUARD + 4); s.pump(BTN.A); s.wait(CARD_A_GUARD + 4); s.pump(BTN.A); for (let i = 0; i < 900 && !s.notes.includes('P'); i++) s.pump(0); ok(s.notes.includes('P') && s.q.house === house, 'routing: the probe ran on the board of house ' + (house + 1) + ': ' + s.q.house); s.pump(0); };
  const leave = (s) => {
    const seen = [];
    for (let i = 0; i < 60 && (s.q.mode === MODE.results || s.q.mode === MODE.befriend); i++) {
      seen.push(s.q.mode);
      s.wait(90); s.pump(BTN.A); s.wait(2);
    }
    return seen;
  };
  {
    const s = session('    g_end = 2;\n    begin_results();\n', NIGHT_HOUSES, nightFixture(3, { night: 1 }));
    home(s, 3);
    const before = s.y.night;
    ok(s.q.mode === MODE.results, 'routing: a lost house shows the results, mode ' + s.q.mode);
    const seen = leave(s);
    ok(s.q.mode === MODE.lane && s.y.night === before + 1 && s.y.since === 0 && rowsFilled(s) && !seen.includes(MODE.befriend), 'routing: the results of a lost house lead to the lane and begin the night: ' + JSON.stringify({ seen, mode: s.q.mode, night: s.y.night, before }));
  }
  {
    const s = session('    g_befriended = true;\n    g_end = 1;\n    g_moves = 3;\n    begin_results();\n', NIGHT_HOUSES, nightFixture(9, { night: 1 }));
    home(s, 9);
    const before = s.y.night;
    ok(s.q.mode === MODE.results, 'routing: a won Sleepover shows the results, mode ' + s.q.mode);
    const seen = leave(s);
    let guard = 0;
    while (s.q.mode === MODE.mantel && guard++ < 6) { s.wait(60); s.pump(BTN.B); s.wait(2); }
    ok(seen.includes(MODE.befriend), 'routing: the Sleepover\'s results pass the befriending screen: ' + seen.join());
    ok(s.q.mode === MODE.lane && s.y.night >= before + 1 && s.y.since === 0 && rowsFilled(s), 'routing: the befriending screen\'s A reaches the lane and begins the night: ' + JSON.stringify({ seen, mode: s.q.mode, night: s.y.night, before }));
  }
  {
    // a won house leaves a warm front Parcel: the lane entry begins the night and the mantel opens at once; its B and the reveal's end both come back through the lane
    const s = session('    mantel_wrap[0] = 3;\n    mantel_warmth[0] = 40;\n    g_end = 1;\n    g_moves = 3;\n    begin_results();\n', NIGHT_HOUSES, nightFixture(3, { night: 1 }));
    home(s, 3);
    const before = s.y.night;
    leave(s);
    ok(s.q.mode === MODE.mantel && s.y.night === before + 1, 'routing: a warm Parcel after the results opens the mantel, and the night began first: ' + JSON.stringify({ mode: s.q.mode, night: s.y.night, before }));
    s.wait(MANTEL_OPEN_GUARD + 2);
    for (let t = 0; t < 3; t++) { s.pump(BTN.A); s.wait(2); }
    s.wait(50);
    ok(s.q.mode === MODE.mantel, 'routing: three taps open the Parcel, mode ' + s.q.mode);
    const mid = s.y.night;
    s.pump(BTN.A); s.wait(3);
    ok(s.q.mode === MODE.lane && s.y.night === mid + 1 && s.y.since === 0, 'routing: closing the opening\'s reveal comes back through the lane and begins the night: ' + JSON.stringify({ mode: s.q.mode, night: s.y.night, mid }));
  }
  note('routing: every way back to the lane begins a due night: the title, the card, the album, the mantel, the Basket, the Wish List, LEAVE HOUSE, the results, the befriending screen and a mantel opening');
}

// ---- 12. screen tips (3.9.3): T22..T30 on the lane, in the Basket, on the card and on the board ----
const BOARD_TIPS_SEEN = 4194303;
const tipBitOf = (t) => 2 ** t;
async function screenTips(E) {
  const TICKS = constant('SCREEN_TIP_TICKS');
  const AMBER = 12, MIST = 6, GLOW = 13, FROST = 7;
  const MODE = { lane: 1, card: 2, board: 3, results: 4, mantel: 5, album: 6, basket: 8, wishes: 9 };
  const shots = [];
  const cart = (extra, put, each) => nightCart(put || '', each || '', Object.assign({ TIPS: 1 }, extra || {}));
  const fixture = (lit, o, slots) => { const w = nightFixture(lit, Object.assign({ tips: BOARD_TIPS_SEEN }, o)); for (const k of Object.keys(slots || {})) w[+k] = slots[k]; w[63] = mainSum(w); return w; };
  const toLane = (s) => { s.wait(29); s.pump(BTN.START); s.wait(1); };
  const codes = (s) => s.screen.map((x) => x.code).join();
  const seenBit = (t) => Math.floor(E.saves()[23] / tipBitOf(t)) % 2;
  const plateAt = (frame, y) => { for (let x = 0; x < 160; x++) if (frame[y * 160 + x] !== AMBER) return false; return true; };
  // how many ticks of a 30 tick window show every one of `pixels` in AMBER, and how many do not
  const blinks = (s, pixels) => {
    let on = 0, off = 0;
    for (let i = 0; i < 30; i++) { s.pump(0); const f = E.fb(); if (pixels.every(([x, y]) => f[y * 160 + x] === AMBER)) on++; else off++; }
    return { on, off };
  };
  const amberIn = (f, x0, x1, y0, y1) => { let n = 0; for (let y = y0; y <= y1; y++) for (let x = x0; x <= x1; x++) if (f[y * 160 + x] === AMBER) n++; return n; };
  const cornersOf = (x, y, w, h) => [[x, y], [x + w - 1, y], [x, y + h - 1], [x + w - 1, y + h - 1]];
  const lines = (frame, y, a, b, x) => { shots.push({ frame, text: a, x: x || 17, y: y + 4, colour: MIST, label: 'the plate at ' + y + ': ' + a }); shots.push({ frame, text: b, x: x || 17, y: y + 10, colour: MIST, label: 'the plate at ' + y + ': ' + b }); };
  ok(TICKS === 600, 'screen tips: a tip counts 600 ticks (ten seconds): ' + TICKS);

  // raised from state in the order T22, T23, T28, T29, each marked once; each mark writes slots 23 and 63 and nothing else
  {
    const s = sbSession(E, cart({ SCREEN_TIP_TICKS: 60 }), 6100, fixture(3, { night: 2, candles: 1 }, { 22: 1 }));
    toLane(s);
    const first = Array.from(E.fb());
    ok(plateAt(first, 122), 'screen tips: the lane\'s plate sits at y 122');
    lines(first, 122, 'GRANNY GRATE SELLS HELPERS FOR', 'BUTTONS. USE ONE FROM PAUSE.');
    for (let i = 0; i < 5; i++) { s.wait(70); s.pump(BTN.START); s.wait(2); s.pump(BTN.START); s.wait(2); }
    ok(codes(s) === '2200,2299,2300,2399,2800,2899,2900,2999', 'screen tips: the lane raises T22, T23, T28 and T29 in turn, each marked once, then nothing: ' + codes(s));
    ok(s.tips.length === 0, 'screen tips: no T record carries a screen tip: ' + s.tips.length);
    const marks = s.writes.filter((x) => x.slots.includes(23));
    ok(marks.length === 4 && s.writes.every((x) => x.slots.join() === '23,63'), 'screen tips: each mark writes slots 23 and 63 and nothing else: ' + JSON.stringify(s.writes.map((x) => x.slots)));
    ok(E.saves()[23] === BOARD_TIPS_SEEN + tipBitOf(22) + tipBitOf(23) + tipBitOf(28) + tipBitOf(29), 'screen tips: slot 23 holds bits 22, 23, 28 and 29: ' + E.saves()[23]);
  }

  // 600 counted ticks, the candle count's bracket, and a reload keeps the mark
  {
    const s = sbSession(E, cart(), 6101, fixture(3, { night: 1 }));
    toLane(s);
    const shown = s.screen[0].tick;
    const frame = Array.from(E.fb());
    lines(frame, 122, 'NIGHT FALLS! YOUR FRIENDS MADE', 'WISHES. B ON THE LANE SHOWS THEM.');
    ok(palette(frame, 5, 10, 129, 135).size > 1, 'screen tips: T23\'s plate carries the candle');
    const bl = blinks(s, cornersOf(58, 1, 28, 11));
    ok(bl.on >= 15 && bl.off >= 5, 'screen tips: T23\'s bracket on the candle count blinks 20 ticks on and 10 off: ' + JSON.stringify(bl));
    s.wait(TICKS - 4 - 30);
    ok(codes(s) === '2300' && s.q.screenTip === 23, 'screen tips: T23 is still up one tick before its 600th: ' + codes(s) + ' t ' + s.q.screenT);
    s.wait(8);
    ok(codes(s) === '2300,2399' && s.screen[1].tick - shown === TICKS - 1 && seenBit(23) === 1 && s.q.screenTip === -1, 'screen tips: T23 is marked on its 600th counted tick: ' + JSON.stringify(s.screen));
    s.reset(); toLane(s); s.wait(5);
    ok(codes(s) === '2300,2399' && s.q.screenTip === -1 && seenBit(23) === 1, 'screen tips: after a reset the marked tip does not come back: ' + codes(s));
  }

  // leaving the screen clears a tip unmarked, and the next entry shows it again
  {
    const s = sbSession(E, cart(), 6102, fixture(3, { night: 1 }));
    toLane(s); s.wait(58);
    const before = E.saves()[23];
    s.pump(BTN.DOWN); s.wait(2);
    ok(s.q.mode === MODE.album && s.q.screenTip === -1 && codes(s) === '2300' && E.saves()[23] === before, 'screen tips: leaving the lane at tick 60 clears T23 unmarked: ' + JSON.stringify({ mode: s.q.mode, tip: s.q.screenTip, codes: codes(s) }));
    s.pump(BTN.B); s.wait(2);
    ok(s.q.mode === MODE.lane && s.q.screenTip === 23 && s.q.screenT <= 3 && codes(s) === '2300,2300', 'screen tips: coming back shows T23 again from zero: ' + JSON.stringify({ tip: s.q.screenTip, t: s.q.screenT, codes: codes(s) }));
  }

  // B marks the tip; on the lane B also opens the Wish List, elsewhere it does nothing else
  {
    const s = sbSession(E, cart(), 6103, fixture(3, { night: 1 }));
    toLane(s); s.wait(5); s.pump(BTN.B); s.wait(2);
    ok(s.q.mode === MODE.wishes && codes(s) === '2300,2399' && seenBit(23) === 1, 'screen tips: B on the lane marks T23 and opens the Wish List: ' + JSON.stringify({ mode: s.q.mode, codes: codes(s) }));
    const b = sbSession(E, cart(), 6104, fixture(2, {}));
    toLane(b); b.wait(LANE_A_GUARD + 2); b.pump(BTN.SELECT); b.wait(3);
    ok(b.q.mode === MODE.basket && codes(b) === '2200', 'screen tips: the Basket raises T22 on entry: ' + codes(b) + ' mode ' + b.q.mode);
    const frame = Array.from(E.fb());
    ok(plateAt(frame, 114), 'screen tips: in the Basket the plate sits at y 114, between the item\'s lines and the control line');
    shots.push({ frame, text: 'WARM MILK', x: 4, y: 96, colour: GLOW, label: 'the Basket\'s T22 plate leaves the picked name readable' });
    shots.push({ frame, text: 'D-PAD: PICK  A: BUY  B: BACK', x: 4, y: 134, colour: FROST, label: 'the Basket\'s T22 plate leaves the control line readable' });
    shots.push({ frame, text: 'WHAT CAN I FIND YOU?', x: 4, y: 108, colour: MIST, label: 'the Basket\'s T22 plate leaves Granny\'s line readable' });
    lines(frame, 114, 'GRANNY GRATE SELLS HELPERS FOR', 'BUTTONS. USE ONE FROM PAUSE.');
    const bl = blinks(b, cornersOf(2, 27, 104, 15));
    ok(bl.on >= 15 && bl.off >= 5, 'screen tips: T22\'s bracket stands on the three helpers in the Basket: ' + JSON.stringify(bl));
    b.pump(BTN.B); b.wait(2);
    ok(b.q.mode === MODE.basket && codes(b) === '2200,2299' && seenBit(22) === 1, 'screen tips: B in the Basket marks T22 and stays: ' + JSON.stringify({ mode: b.q.mode, codes: codes(b) }));
    b.pump(BTN.B); b.wait(2);
    ok(b.q.mode === MODE.lane, 'screen tips: the next B leaves the Basket: mode ' + b.q.mode);
  }

  // decorations: T27 comes after T22, on entry when one is owned and at once when one is bought; its bracket stands on the owned item's mark
  {
    const owned = 32768 + 8388608;
    const a = sbSession(E, cart(), 6105, fixture(2, { buttons: 200 }, { 22: owned }));
    toLane(a); a.wait(LANE_A_GUARD + 2); a.pump(BTN.SELECT); a.wait(3);
    ok(codes(a) === '2200', 'screen tips: with a decoration owned and T22 unseen the Basket raises T22 first: ' + codes(a));
    a.pump(BTN.B); a.wait(2); a.pump(BTN.B); a.wait(2); a.pump(BTN.SELECT); a.wait(3);
    ok(a.q.mode === MODE.basket && codes(a) === '2200,2299,2700', 'screen tips: the next entry raises T27: ' + codes(a));
    let mostly = 0;
    for (let i = 0; i < 30; i++) { a.pump(0); mostly += amberIn(E.fb(), 20, 26, 50, 56); }
    ok(mostly === 0, 'screen tips: no bracket while the pick is on a helper: ' + mostly);
    a.pump(BTN.DOWN); a.wait(1);
    const lit = [];
    for (let i = 0; i < 30; i++) { a.pump(0); lit.push(amberIn(E.fb(), 20, 26, 50, 56)); }
    ok(Math.max(...lit) >= 6 && Math.min(...lit) === 0, 'screen tips: on the owned WOODPILE the bracket stands on its mark and blinks: ' + Math.max(...lit) + ' ' + Math.min(...lit));
    a.pump(BTN.B); a.wait(2);
    ok(a.q.mode === MODE.basket && codes(a) === '2200,2299,2700,2799' && seenBit(27) === 1, 'screen tips: B marks T27 and stays: ' + codes(a));
    let after = 0;
    for (let i = 0; i < 30; i++) { a.pump(0); after += amberIn(E.fb(), 20, 26, 50, 56); }
    ok(after === 0, 'screen tips: the bracket is gone with the tip: ' + after);

    const b = sbSession(E, cart(), 6106, fixture(2, { buttons: 200 }, { 23: BOARD_TIPS_SEEN + tipBitOf(22) }));
    toLane(b); b.wait(LANE_A_GUARD + 2); b.pump(BTN.SELECT); b.wait(3);
    ok(codes(b) === '', 'screen tips: with T22 seen and nothing owned the Basket raises nothing: ' + codes(b));
    b.pump(BTN.DOWN); b.wait(LANE_A_GUARD); b.pump(BTN.A); b.wait(3);
    ok(codes(b) === '2700' && E.saves()[22] >> 15 === 1 + 256, 'screen tips: buying a decoration raises T27: ' + codes(b) + ' slot 22 ' + E.saves()[22]);
    const win = [];
    for (let i = 0; i < 30; i++) { b.pump(0); win.push(amberIn(E.fb(), 20, 26, 50, 56)); }
    ok(Math.max(...win) >= 6 && Math.min(...win) === 0, 'screen tips: the bought decoration\'s mark carries the bracket: ' + Math.max(...win) + ' ' + Math.min(...win));
    const frame = Array.from(E.fb());
    lines(frame, 114, 'LANE THINGS YOU BUY STAND THERE. A', 'ON ONE YOU OWN SHOWS OR HIDES IT.');
  }

  // a Parcel that holds a helper: T22 at the next lane entry, before any visit to the Basket
  {
    const table100 = SOURCE.replace(/^const WRAP_BOOSTER: i64\[5\] = \[[^\]]*\];/m, 'const WRAP_BOOSTER: i64[5] = [0, 100, 100, 100, 100];');
    const w = sbFixture(2, { tips: BOARD_TIPS_SEEN }); w[19] = 1 + 100 * 8; w[63] = mainSum(w);
    const s = sbSession(E, withQ(patched(table100, { BOT_TRACE: 1, TIPS: 1 })), 6107, w);
    s.wait(29); s.pump(BTN.START); s.wait(LANE_A_GUARD + 4); s.pump(BTN.UP); s.wait(30);
    for (let t = 0; t < 3; t++) { s.pump(BTN.A); s.wait(2); }
    s.wait(110);
    ok(codes(s) === '' && s.q.mode === MODE.mantel && (E.saves()[22] & 32767) > 0, 'screen tips: the opened Parcel holds a helper and no tip has shown: ' + codes(s) + ' slot 22 ' + E.saves()[22]);
    s.pump(BTN.A); s.wait(3);
    ok(s.q.mode === MODE.lane && codes(s) === '2200', 'screen tips: T22 shows at the lane entry after the opening: ' + codes(s) + ' mode ' + s.q.mode);
  }

  // a list finished on a board: T28 at the lane entry after the results
  {
    const rows3 = '    wish_id[0] = 3; wish_id[1] = 14; wish_id[2] = 22;\n    wish_n[0] = 5; wish_n[1] = 15; wish_n[2] = 6;\n';
    const put = '    bd[0] = piece(1, 0, 2);\n' + rows3 + '    ev(2, 0);\n    g_end = 1;\n    g_moves = 3;\n    begin_results();\n';
    const s = sbSession(E, cart({}, put), 6108, fixture(3, { night: 1 }, { 23: BOARD_TIPS_SEEN + tipBitOf(23) }));
    s.wait(29); s.pump(BTN.START); s.wait(LANE_A_GUARD + 4); s.pump(BTN.A); s.wait(CARD_A_GUARD + 4); s.pump(BTN.A);
    for (let i = 0; i < 900 && !s.notes.includes('P'); i++) s.pump(0);
    s.pump(0);
    ok(s.y.candles === 1 && s.q.mode === MODE.results && codes(s) === '', 'screen tips: the list is done at the results, a candle lit, and no tip shows yet: ' + JSON.stringify({ c: s.y.candles, mode: s.q.mode, codes: codes(s) }));
    for (let i = 0; i < 60 && s.q.mode === MODE.results; i++) { s.wait(90); s.pump(BTN.A); s.wait(2); }
    ok(s.q.mode === MODE.lane && codes(s) === '2800', 'screen tips: T28 shows at the next lane entry: ' + codes(s) + ' mode ' + s.q.mode);
    lines(Array.from(E.fb()), 122, 'ALL THREE WISHES: A CANDLE! SEVEN', 'CANDLES BRING A STAR PARCEL.');
  }

  // the waiting board's card: T30, hidden while START asks its question
  {
    const k = sbSession(E, withQ(patched(SOURCE, { BOT_TRACE: 1, START_HOUSE: 2 })), 61, null);
    k.toBoard();
    let blk = k.settle();
    const bot = sbBot(2, 5);
    HOUSE_KINDS = kindsOf(2);
    k.move(blk, ...bot.decide(blk)); blk = k.settle();
    const kept = E.saves();
    ok(kept[26] === SB_MAGIC, 'screen tips: a board is kept for the card test');
    const s = sbSession(E, cart({ START_HOUSE: 2 }), 6109, kept.slice());
    s.wait(29); s.pump(BTN.START); s.wait(LANE_A_GUARD + 4); s.pump(BTN.A); s.wait(3);
    ok(s.q.mode === MODE.card && codes(s) === '3000', 'screen tips: the waiting board\'s card raises T30: ' + codes(s) + ' mode ' + s.q.mode);
    const frame = Array.from(E.fb());
    ok(plateAt(frame, 54), 'screen tips: the card\'s plate sits at y 54');
    lines(frame, 54, 'YOUR BOARD WAITED FOR YOU. A', 'CARRIES ON; START IS A NEW BOARD.');
    const bl = blinks(s, cornersOf(7, 132, 44, 9));
    ok(bl.on >= 15 && bl.off >= 5, 'screen tips: T30\'s bracket stands on A: CARRY ON: ' + JSON.stringify(bl));
    s.pump(BTN.START); s.wait(2);
    ok(s.q.ask === 1 && !plateAt(Array.from(E.fb()), 54), 'screen tips: the question hides the plate: ask ' + s.q.ask);
    const t0 = s.q.screenT;
    s.wait(20);
    ok(s.q.screenT === t0, 'screen tips: the tip does not count while the question shows: ' + t0 + ' ' + s.q.screenT);
    s.pump(BTN.B); s.wait(2);
    ok(s.q.ask === 0 && codes(s) === '3000' && s.q.mode === MODE.card, 'screen tips: B answers the question and marks nothing: ' + codes(s));
    s.pump(BTN.B); s.wait(2);
    ok(s.q.mode === MODE.card && codes(s) === '3000,3099' && seenBit(30) === 1, 'screen tips: B on the card marks T30 and stays: ' + JSON.stringify({ mode: s.q.mode, codes: codes(s) }));
    s.pump(BTN.B); s.wait(2);
    ok(s.q.mode === MODE.lane, 'screen tips: the next B leaves the card');
  }

  // on the board: T24 and T26 at arming, T25 at use; B marks the tip and the pick stays armed; a wave 2 caption or a pause stops the count
  {
    const FASTBOARD = { SWAP_T: 1, POP_T: 1, RISE_MAX: 96, HINT_IDLE: 0 };
    const seenAll = { 23: BOARD_TIPS_SEEN + tipBitOf(22) + tipBitOf(23) };
    const start = (lit, put, seed, slots) => {
      const s = sbSession(E, cart(FASTBOARD, put), seed, fixture(lit, { night: 1 }, Object.assign({}, seenAll, slots || {})));
      s.wait(29); s.pump(BTN.START); s.wait(LANE_A_GUARD + 4); s.pump(BTN.A); s.wait(CARD_A_GUARD + 4); s.pump(BTN.A);
      for (let i = 0; i < 900 && !s.notes.includes('P'); i++) s.pump(0);
      ok(s.notes.includes('P') && s.q.mode === MODE.board, 'screen tips: the probe ran on a board: mode ' + s.q.mode);
      s.pump(0);
      return s;
    };
    const s = start(2, '    use_helper(0);\n', 6110);
    ok(codes(s) === '2400' && s.q.armed === 0 && s.q.screenTip === 24, 'screen tips: arming WARM MILK raises T24: ' + codes(s) + ' armed ' + s.q.armed);
    const frame = Array.from(E.fb());
    ok(plateAt(frame, 122), 'screen tips: the board\'s plate sits at y 122');
    lines(frame, 122, 'PICK A FRIEND WITH A. WARM MILK', 'GROWS IT ONE SIZE, NO TRICK.');
    const cell = s.q.cursor, cx = 4 + (cell % N) * 12, cy = 24 + Math.floor(cell / N) * 12;
    const bl = blinks(s, cornersOf(cx, cy, 12, 12));
    ok(bl.on >= 15 && bl.off >= 5, 'screen tips: T24\'s bracket stands on the cursor cell: ' + JSON.stringify(bl));
    s.pump(BTN.B); s.wait(2);
    ok(codes(s) === '2400,2499' && s.q.armed === 0 && seenBit(24) === 0, 'screen tips: B marks T24 and WARM MILK stays armed: ' + JSON.stringify({ codes: codes(s), armed: s.q.armed }));
    s.pump(BTN.B); s.wait(2);
    ok(s.q.armed === -1, 'screen tips: the next B puts WARM MILK down: armed ' + s.q.armed);
    // a board's mark is written by the settle after the next move, not before
    s.wait(30);
    ok(seenBit(24) === 0, 'screen tips: a mark made on the board is not written at once');
    const blk = s.blocks[s.blocks.length - 1];
    HOUSE_KINDS = kindsOf(2);
    s.taken = s.blocks.length;
    s.move(blk, ...sbBot(2, 9).decide(blk));
    ok(!!s.settle() && seenBit(24) === 1, 'screen tips: the settle after a move writes it');

    const h = start(2, '    use_helper(2);\n', 6111);
    ok(codes(h) === '2600', 'screen tips: arming HEARTH BREATH raises T26: ' + codes(h));
    lines(Array.from(E.fb()), 122, 'PICK A TREAT WITH A. FOR 3 MOVES,', 'NO NEW ONES OF ITS KIND BUBBLE UP.');
    h.pump(BTN.B); h.wait(2);
    ok(codes(h) === '2600,2699' && h.q.armed === 2, 'screen tips: B marks T26 and HEARTH BREATH stays armed: ' + codes(h));

    const k = start(4, '    use_helper(1);\n    g_wish_call_t = 60;\n    trace("K");\n    tracen(ev_cell[19] % 64);\n', 6112, { 22: 32 });
    const at = k.notes.indexOf('K');
    const warmed = at >= 0 ? +k.notes[at + 1] : -1;
    ok(codes(k) === '2500' && warmed >= 0 && k.q.h1 === 0, 'screen tips: using KETTLE raises T25: ' + codes(k) + ' cell ' + warmed + ' helpers ' + k.q.h1);
    lines(Array.from(E.fb()), 122, 'KETTLE! EVERY SLEEPY ONE IS ROSY.', 'ONE MORE MATCH BESIDE ONE WAKES IT.');
    const wx = 4 + (warmed % N) * 12, wy = 24 + Math.floor(warmed / N) * 12;
    const kb = blinks(k, cornersOf(wx, wy, 12, 12));
    ok(kb.on >= 15 && kb.off >= 5, 'screen tips: T25\'s bracket stands on the first warmed cell: ' + JSON.stringify(kb));
    ok(k.y.callT === 60, 'screen tips: a WISH DONE! call waits while the plate covers the strip: ' + k.y.callT);
    k.pump(BTN.B); k.wait(5);
    ok(codes(k) === '2500,2599' && k.y.callT < 60, 'screen tips: B marks T25 and the call goes on: ' + codes(k) + ' ' + k.y.callT);

    // a wave 2 caption hides the plate and the count waits; so does a pause
    const c = start(2, '    g_cap = 4;\n    g_cap_t = 150;\n    use_helper(0);\n', 6113);
    c.wait(100);
    ok(codes(c) === '2400' && c.q.screenT === 0, 'screen tips: while a caption covers the strip the tip does not count: ' + c.q.screenT);
    c.wait(80);
    ok(c.q.screenT > 20 && c.q.screenT < 80, 'screen tips: once the caption goes the count starts: ' + c.q.screenT);
    c.pump(BTN.START);
    for (let i = 0; i < 400 && !c.q.paused; i++) c.pump(0);
    const frozen = c.q.screenT;
    c.wait(60);
    ok(c.q.paused === 1 && c.q.screenT === frozen, 'screen tips: a paused game does not count: ' + frozen + ' ' + c.q.screenT);
    c.pump(BTN.START); c.wait(40);
    ok(c.q.paused === 0 && c.q.screenT > frozen, 'screen tips: the count goes on after the pause: ' + c.q.screenT);
  }

  // TIPS 0 shows none
  {
    const s = sbSession(E, nightCart('', '', {}), 6114, fixture(3, { night: 2, candles: 1 }, { 22: 1, 23: 2097152 }));
    toLane(s); s.wait(40);
    ok(codes(s) === '' && s.q.screenTip === -1 && !plateAt(Array.from(E.fb()), 122), 'screen tips: with TIPS 0 none shows: ' + codes(s));
  }

  // the TIPS book: one page for each screen tip seen, after the board tips
  {
    const w = glintSave(4); w[23] = BOARD_TIPS_SEEN + tipBitOf(22) + tipBitOf(30); w[63] = mainSum(w);
    const book = bookOpen(E, w, 6115, [15, 16]);
    ok(book.open === 1 && book.pages === 15 + 2 + 1 && book.last === 17 && book.closed === 0, 'screen tips: the TIPS book has T0..T14, the two screen tips seen and the combos, 18 pages: ' + JSON.stringify({ open: book.open, pages: book.pages, last: book.last }));
    lines(book.frames[15] || [], 26, 'GRANNY GRATE SELLS HELPERS FOR', 'BUTTONS. USE ONE FROM PAUSE.', 8);
    lines(book.frames[16] || [], 26, 'YOUR BOARD WAITED FOR YOU. A', 'CARRIES ON; START IS A NEW BOARD.', 8);
    const w0 = glintSave(4); w0[23] = BOARD_TIPS_SEEN; w0[63] = mainSum(w0);
    const none = bookOpen(E, w0, 6116);
    ok(none.pages === 15 + 1, 'screen tips: with no screen tip seen the book has 16 pages: ' + none.pages);
  }

  for (const sh of shots) {
    if (!sh.frame.length) { ok(false, 'screen tips: ' + sh.label + ': no frame'); continue; }
    const r = overlay(E, sh.frame, sh.text, sh.x, sh.y, sh.colour);
    ok(r.lit > 0 && r.bad === 0, 'screen tips: ' + sh.label + ': ' + r.bad + ' of ' + r.lit + ' pixels differ');
  }
  note('screen tips: T22..T30 raised from state, 600 counted ticks, B, brackets, the plates, the book and a reload');
}

async function probes(E) {
  const SPECIAL = { BELLOWS: 1, POT: 2, LANTERN: 3 };
  const piece = (k, s, w) => k + s * 8 + w * 32;
  const C = (x, y) => y * N + x;
  const CLUMP = piece(7, 2, 0);
  const scenes = [
    // 0..5: the six pairs, sa then sb after the swap
    { setup: [[C(3, 4), piece(2, SPECIAL.BELLOWS, 0)], [C(4, 4), piece(3, SPECIAL.BELLOWS, 0)]], call: 'g_sa = 35; g_sb = 36; start_combo();' },
    { setup: [[C(3, 5), piece(2, SPECIAL.BELLOWS, 0)], [C(4, 5), piece(4, SPECIAL.POT, 0)]], call: 'g_sa = 43; g_sb = 44; start_combo();' },
    { setup: [[C(3, 4), piece(2, SPECIAL.POT, 0)], [C(4, 4), piece(3, SPECIAL.POT, 0)], [C(5, 5), piece(1, 0, 1)]], call: 'g_sa = 35; g_sb = 36; start_combo();' },
    { setup: [[C(2, 6), piece(2, SPECIAL.LANTERN, 0)], [C(3, 6), piece(3, SPECIAL.BELLOWS, 0)]], call: 'g_sa = 50; g_sb = 51; start_combo();' },
    { setup: [[C(2, 6), piece(2, SPECIAL.LANTERN, 0)], [C(3, 6), piece(4, SPECIAL.POT, 0)]], call: 'g_sa = 50; g_sb = 51; start_combo();' },
    { setup: [[C(2, 6), piece(2, SPECIAL.LANTERN, 0)], [C(3, 6), piece(5, SPECIAL.LANTERN, 0)], [C(0, 0), piece(1, 0, 1)], [C(6, 6), 7 + 0 * 8], [C(0, 7), 7]], call: 'g_sa = 50; g_sb = 51; start_combo();' },
    // 6: tick it off, one of each kind, and two of each with the upgrade
    { setup: [[C(3, 3), piece(3, 0, 1)]], call: 'tick_off(27, 1);' },
    { setup: [[C(3, 3), piece(3, 0, 1)]], call: 'tick_off(27, 2);' },
    // 8: sneeze scrubs soot and thaws frost within reach and nowhere else
    { setup: [[C(3, 3), piece(4, 0, 1)]], layers: [[C(2, 2), 2], [C(5, 5), 2 + 8], [C(7, 7), 2], [C(0, 3), 4], [C(1, 1), 1 + 4]], call: 'sneeze(27, 2);' },
    // 9: gather counts popped treats of the goal's kind
    { setup: [], marks: [[C(1, 1), 4], [C(2, 2), 4], [C(3, 3), 4], [C(4, 4), 4], [C(5, 1), 4], [C(6, 6), 4]], call: 'g_gather_kind = 2; g_goal_k[0] = G_GATHER; g_goal_t[0] = 2020; resolve_pop();' },
    // 10: LANTERN NIGHT through the pop: a kindling beside a lifted treat warms one step and stays asleep
    { setup: [[C(2, 6), piece(2, SPECIAL.LANTERN, 0)], [C(3, 6), piece(5, SPECIAL.LANTERN, 0)], [C(5, 1), 7]], call: 'g_sa = 50; g_sb = 51; start_combo(); resolve_pop();' },
    // 11: two clumps stacked sink together, the lower one first, and a piece rises through both
    { setup: [[C(3, 2), CLUMP], [C(3, 3), CLUMP]], call: 'sink_clumps();' },
    // 12: a clump on the hearth row, above a kindling, above frost and above a gap stays
    { setup: [[C(3, 7), CLUMP], [C(1, 1), CLUMP], [C(1, 2), 7], [C(5, 1), CLUMP], [C(6, 1), CLUMP], [C(6, 2), 0]], layers: [[C(5, 2), 4], [C(6, 2), 16]], call: 'sink_clumps();' },
    // 13: a mark beside a clump scrubs it (20 points, one soot less) and leaves a clump that no mark touches
    { setup: [[C(4, 3), CLUMP], [C(0, 0), CLUMP]], marks: [[C(4, 4), 1]], pre: 'g_soot_left = 3;', call: 'warm_sleepers();' },
    // 14: on the hearth row a scrubbed clump flies a Button
    { setup: [[C(4, 7), CLUMP]], marks: [[C(3, 7), 1]], pre: 'g_soot_left = 1;', call: 'warm_sleepers();' },
    // 15: a blast that marks a clump scrubs it and never fires it as a potbelly
    { setup: [[C(3, 3), CLUMP]], marks: [[C(3, 3), 4]], pre: 'g_soot_left = 1;', call: 'resolve_marks(); resolve_pop();' },
    // 16: SWEEP counts a clump as one layer of soot
    { setup: [[C(2, 2), CLUMP], [C(5, 5), CLUMP]], layers: [[C(1, 1), 2]], call: '' },
    // 17..20: WARM WINGS from cell 27 warms the farthest kindling or sleeper two steps
    { setup: [[C(7, 7), 7], [C(0, 0), 7]], call: 'warm_wings(27, false);' },
    { setup: [[C(0, 0), 7], [C(6, 0), 7]], call: 'warm_wings(27, false);' },
    { setup: [[C(7, 7), 7], [C(0, 0), 7]], layers: [[C(7, 7), 32]], call: 'warm_wings(27, false);' },
    { setup: [[C(7, 7), 15], [C(1, 1), 7]], pre: 'g_house = 39;', call: 'warm_wings(27, false);' },
    // 21..23: with none on the board her column pops, three columns at three hearts, and a clump is never taken for a kindling
    { setup: [[C(6, 6), CLUMP]], call: 'warm_wings(27, false);' },
    { setup: [[C(6, 6), CLUMP]], call: 'warm_wings(27, true);' },
    { setup: [], call: 'warm_wings(24, true);' },
    // 24..27: a Sleepover house seats its sleeper first; houses 41 and 50 and an ordinary house seat none
    { setup: [], call: 'apply_layout(39);' },
    { setup: [], call: 'apply_layout(40);' },
    { setup: [], call: 'apply_layout(49);' },
    { setup: [], call: 'apply_layout(8);' },
  ];
  const cell = (c) => `bd[${c[0]}] = ${c[1]};`;
  const lines = [];
  lines.push('global dbg_n: i64 = 0;');
  const EXTRA = ['g_soot_left', 'g_btn_house', 'bt_t[0] as i64', 'g_score', 'count_soot()', 'g_woken', 'g_hosts'];
  lines.push('fn dbg_dump() {\n    trace("D");\n    for (let mut c: i64 = 0; c < NC; c += 1) { tracen(mark[c] as i64); tracen(bd[c] as i64); tracen(soot_layers[c] as i64); }\n    tracen(g_gathered);\n    tracen(goal_left(0));\n' + EXTRA.map((f) => '    tracen(' + f + ');').join('\n') + '\n}');
  lines.push('fn dbg_clear() {\n    g_kinds = 5;\n    g_house = 0;\n    g_chain = 1;\n    g_gathered = 0;\n    g_soot_left = 0;\n    g_btn_house = 0;\n    g_score = 0;\n    g_woken = 0;\n    g_hosts = 1;\n    bt_i = 0;\n    for (let mut i: i64 = 0; i < 4; i += 1) { bt_t[i] = 0; }\n    run_n = 0;\n    ns_n = 0;\n    for (let mut c: i64 = 0; c < NC; c += 1) { bd[c] = ((c % 8 + 2 * (c / 8)) % 5 + 1) as u8; soot_layers[c] = 0; mark[c] = 0; off[c] = 0; }\n}');
  lines.push('fn dbg_run() {\n    if (dbg_n >= ' + scenes.length + ') { return; }\n    dbg_clear();');
  scenes.forEach((sc, i) => {
    lines.push('    if (dbg_n == ' + i + ') {');
    for (const c of sc.setup) lines.push('        ' + cell(c));
    for (const [c, v] of sc.layers || []) lines.push('        soot_layers[' + c + '] = ' + v + ';');
    for (const [c, v] of sc.marks || []) lines.push('        mark[' + c + '] = ' + v + ';');
    if (sc.pre) lines.push('        ' + sc.pre);
    if (sc.call) lines.push('        ' + sc.call);
    lines.push('        dbg_dump();\n    }');
  });
  lines.push('    dbg_n += 1;\n}');
  const cardProbe = 'fn dbg_cards() {\n    trace("K");\n    for (let mut h: i64 = 0; h < HOUSES; h += 1) { tracen(card_caption(h)); }\n    g_call = 0;\n    g_chain = 10;\n    start_pop();\n    tracen(g_call_n);\n    g_call = 40;\n    g_call_n = COMBO_CALL + 3;\n    g_chain = 2;\n    start_pop();\n    tracen(g_call_n);\n    g_call = 0;\n    start_pop();\n    tracen(g_call_n);\n}';
  const src = patched(SOURCE, { BOT_TRACE: 1 }).replace('    draw_screen();\n}', '    draw_screen();\n    dbg_run();\n    if (dbg_n == ' + scenes.length + ') { dbg_cards(); dbg_n += 1; }\n}') + '\n' + lines.join('\n') + '\n' + cardProbe + '\n';
  E.M._ec_set_limits(2000000, 10000000, 256);
  E.M._ec_set_seed(31);
  E.setSaves(new Array(64).fill(0));
  const r = E.load(src, 1);
  ok(r.rc === 0 && !r.diag, 'probes: compile ' + r.diag.slice(0, 200));
  const dumps = [];
  let cards = null;
  for (let t = 0; t < scenes.length + 3; t++) {
    E.tick(0);
    const ls = E.log().split('\n').filter(Boolean); E.logClear();
    for (let i = 0; i < ls.length; i++) {
      if (ls[i] === 'D') { dumps.push(ls.slice(i + 1, i + 1 + 64 * 3 + 2 + EXTRA.length).map(Number)); i += 64 * 3 + 2 + EXTRA.length; }
      else if (ls[i] === 'K') { cards = ls.slice(i + 1, i + 1 + HOUSE_COUNT + 3).map(Number); i += HOUSE_COUNT + 3; }
    }
  }
  ok(dumps.length === scenes.length && !!cards, 'probes: every scene reported, ' + dumps.length + ' of ' + scenes.length);
  if (dumps.length !== scenes.length || !cards) return;
  const mark = (d, c) => d[c * 3], bd = (d, c) => d[c * 3 + 1], lay = (d, c) => d[c * 3 + 2];
  const kindAt = (c) => ((c % 8) + 2 * Math.floor(c / 8)) % 5 + 1;
  const marked = (d) => { const o = []; for (let c = 0; c < 64; c++) if (mark(d, c) & 4) o.push(c); return o; };
  const same = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);
  const cols = (x0, x1, y0, y1) => { const o = []; for (let y = y0; y <= y1; y++) for (let x = x0; x <= x1; x++) o.push(C(x, y)); return o.sort((a, b) => a - b); };
  // CHIMNEY DRAFT: the swap's column and both neighbours, floor to ceiling
  ok(same(marked(dumps[0]), cols(3, 5, 0, 7)), 'combo CHIMNEY DRAFT: three full columns: ' + marked(dumps[0]).join());
  // STOKED STOVE: a 3-wide strip from the pot's row up melts into the pot's kind, nothing is blasted but the pair
  {
    const d = dumps[1];
    ok(same(marked(d), [C(3, 5), C(4, 5)]), 'combo STOKED STOVE: only the pair is blasted: ' + marked(d).join());
    const bad = cols(3, 5, 0, 5).filter((c) => c !== C(3, 5) && c !== C(4, 5) && (bd(d, c) & 31) !== 4);
    ok(bad.length === 0, 'combo STOKED STOVE: the strip melts into the pot kind: ' + bad.join());
    ok(bd(d, C(2, 0)) === kindAt(C(2, 0)) && bd(d, C(4, 6)) === kindAt(C(4, 6)), 'combo STOKED STOVE: nothing outside the strip melts');
  }
  // STOVE BLOOM: the 5x5 melts into the kind, a friend inside grows one size
  {
    const d = dumps[2];
    const bad = cols(2, 6, 2, 6).filter((c) => c !== C(3, 4) && c !== C(4, 4) && c !== C(5, 5) && (bd(d, c) & 31) !== 3);
    ok(bad.length === 0, 'combo STOVE BLOOM: the 5x5 melts into the kind: ' + bad.join());
    ok(bd(d, C(5, 5)) === piece(1, 0, 2), 'combo STOVE BLOOM: a friend inside grows from Tiny to Plump: ' + bd(d, C(5, 5)));
  }
  // FLARE: the lantern's column and every treat of its kind
  {
    const d = dumps[3];
    const want = new Set(cols(2, 2, 0, 7));
    for (let c = 0; c < 64; c++) if (kindAt(c) === 2) want.add(c);
    want.add(C(3, 6));
    const got = marked(d);
    ok(got.includes(C(2, 6)) && cols(2, 2, 0, 7).every((c) => got.includes(c)) && [...want].every((c) => got.includes(c)), 'combo FLARE: the column and the whole kind: ' + got.length + ' cells');
    ok(got.every((c) => want.has(c) || c === C(3, 6)), 'combo FLARE: nothing else is blasted');
  }
  // WARM ROW: the lantern's row melts into the pot's kind, then the pot's kind is lifted
  {
    const d = dumps[4];
    const bad = cols(0, 7, 6, 6).filter((c) => c !== C(2, 6) && c !== C(3, 6) && !(mark(d, c) & 4) && (bd(d, c) & 31) !== 4);
    ok(bad.length === 0, 'combo WARM ROW: the row melts into the pot kind: ' + bad.join());
    ok(marked(d).filter((c) => c !== C(2, 6) && c !== C(3, 6)).every((c) => (bd(d, c) & 7) === 4), 'combo WARM ROW: only the pot kind is lifted');
  }
  // LANTERN NIGHT: both kinds lift, friends grow, a sleeper next to the blast warms; the rest of the board stays
  {
    const d = dumps[5];
    const got = marked(d);
    const kinds = new Set(got.filter((c) => c !== C(2, 6) && c !== C(3, 6)).map((c) => bd(d, c) & 7));
    ok([...kinds].every((k) => k === 2 || k === 5) && got.length > 2 && got.length < 40, 'combo LANTERN NIGHT: only the two lantern kinds lift, not the whole board: ' + got.length + ' cells');
    ok(bd(d, C(0, 0)) === piece(1, 0, 2), 'combo LANTERN NIGHT: a friend grows one size: ' + bd(d, C(0, 0)));
    const popped = dumps[10];
    ok(bd(popped, C(5, 1)) === 7 && (lay(popped, C(5, 1)) & 32) !== 0, 'combo LANTERN NIGHT: a kindling beside a lifted treat warms one step and stays asleep: ' + bd(popped, C(5, 1)) + '/' + lay(popped, C(5, 1)));
  }
  // TICK IT OFF: the nearest treat of every kind, two of each with the upgrade, never the friend itself
  for (const [n, per] of [[6, 1], [7, 2]]) {
    const d = dumps[n];
    const want = [];
    for (let k = 1; k <= 5; k++) {
      const used = new Set();
      for (let i = 0; i < per; i++) {
        let best = -1, near = 99;
        for (let c = 0; c < 64; c++) {
          if (c === C(3, 3) || used.has(c) || kindAt(c) !== k) continue;
          const dist = Math.abs(c % 8 - 3) + Math.abs(Math.floor(c / 8) - 3);
          if (dist < near) { best = c; near = dist; }
        }
        if (best >= 0) { used.add(best); want.push(best); }
      }
    }
    want.sort((a, b) => a - b);
    ok(same(marked(d), want), 'tick it off, ' + per + ' of each kind: marked ' + marked(d).join() + ' want ' + want.join());
  }
  // SNEEZE: soot and frost go within reach 2 and stay beyond it
  {
    const d = dumps[8];
    ok(lay(d, C(2, 2)) === 0 && lay(d, C(5, 5)) === 0 && lay(d, C(1, 1)) === 0, 'sneeze: soot and frost within reach are gone: ' + [lay(d, C(2, 2)), lay(d, C(5, 5)), lay(d, C(1, 1))].join());
    ok(lay(d, C(7, 7)) === 2 && lay(d, C(0, 3)) === 4, 'sneeze: soot and frost beyond reach stay: ' + [lay(d, C(7, 7)), lay(d, C(0, 3))].join());
  }
  // GATHER: only popped treats of the goal's kind count
  {
    const d = dumps[9], n = d[64 * 3];
    let want = 0;
    for (const c of [C(1, 1), C(2, 2), C(3, 3), C(4, 4), C(5, 1), C(6, 6)]) if (kindAt(c) === 2) want++;
    ok(n === want && want > 0, 'gather: ' + n + ' of the kind counted, want ' + want);
    ok(d[64 * 3 + 1] === Math.max(0, 20 - want), 'gather: the goal has ' + (20 - want) + ' left, reads ' + d[64 * 3 + 1]);
  }
  // sinking soot (plan 3.5): a clump sinks one row a move, a mark beside it scrubs it, and on the hearth row that flies a Button
  {
    const extra = (d, k) => d[64 * 3 + 2 + k];
    const [SOOT_LEFT, BUTTONS, BUTTON_FLIGHT, SCORE, SOOT, WOKEN, HOSTS] = [0, 1, 2, 3, 4, 5, 6];
    let d = dumps[11];
    ok(bd(d, C(3, 3)) === CLUMP && bd(d, C(3, 4)) === CLUMP && bd(d, C(3, 2)) === kindAt(C(3, 4)), 'clump: two stacked clumps sink one row each, the lower first, and the piece below rises through both: ' + [C(3, 2), C(3, 3), C(3, 4)].map((c) => bd(d, c)).join());
    d = dumps[12];
    ok(bd(d, C(3, 7)) === CLUMP && bd(d, C(1, 1)) === CLUMP && bd(d, C(1, 2)) === 7 && bd(d, C(5, 1)) === CLUMP && bd(d, C(5, 2)) === kindAt(C(5, 2)) && bd(d, C(6, 1)) === CLUMP && bd(d, C(6, 2)) === 0,
      'clump: one on the hearth row, above a kindling, above frost or above a gap stays');
    d = dumps[13];
    ok(bd(d, C(4, 3)) === 0 && bd(d, C(0, 0)) === CLUMP && extra(d, SOOT_LEFT) === 2 && extra(d, SCORE) === 20 && extra(d, BUTTONS) === 0 && extra(d, BUTTON_FLIGHT) === 0,
      'clump: a mark beside it scrubs it for 20 points and one soot less, a clump no mark touches stays, and no Button flies above the hearth row: ' + [bd(d, C(4, 3)), extra(d, SOOT_LEFT), extra(d, SCORE), extra(d, BUTTONS)].join());
    d = dumps[14];
    ok(bd(d, C(4, 7)) === 0 && extra(d, BUTTONS) === 1 && extra(d, BUTTON_FLIGHT) > 0 && extra(d, SCORE) === 20 && extra(d, SOOT_LEFT) === 0, 'clump: scrubbed on the hearth row it drops one Button: ' + [extra(d, BUTTONS), extra(d, BUTTON_FLIGHT), extra(d, SCORE)].join());
    d = dumps[15];
    const around = [];
    for (let y = 2; y <= 4; y++) for (let x = 2; x <= 4; x++) if (C(x, y) !== C(3, 3)) around.push(C(x, y));
    ok(bd(d, C(3, 3)) === 0 && around.every((c) => bd(d, c) === kindAt(c)) && extra(d, SOOT_LEFT) === 0 && extra(d, BUTTONS) === 0 && extra(d, SCORE) >= 20, 'clump: a blast on it scrubs it, never fires it as a potbelly and scores at least the scrub: ' + [bd(d, C(3, 3)), extra(d, SCORE)].join());
    ok(extra(dumps[16], SOOT) === 4, 'clump: SWEEP counts a clump as one layer of soot: ' + extra(dumps[16], SOOT));
    // WARM WINGS
    d = dumps[17];
    ok(bd(d, C(7, 7)) === 0 && extra(d, WOKEN) === 1 && bd(d, C(0, 0)) === 7 && lay(d, C(0, 0)) === 0, 'WARM WINGS: the farthest grey kindling wakes in one trick, a nearer one is left: ' + [bd(d, C(7, 7)), extra(d, WOKEN), bd(d, C(0, 0))].join());
    d = dumps[18];
    ok(bd(d, C(0, 0)) === 0 && bd(d, C(6, 0)) === 7 && extra(d, WOKEN) === 1, 'WARM WINGS: a tie goes to the first cell in order: ' + [bd(d, C(0, 0)), bd(d, C(6, 0))].join());
    d = dumps[19];
    ok(bd(d, C(7, 7)) === 0 && extra(d, WOKEN) === 1 && bd(d, C(0, 0)) === 7 && lay(d, C(0, 0)) === 0, 'WARM WINGS: a rosy kindling wakes with the first step and is not warmed twice: ' + [bd(d, C(7, 7)), extra(d, WOKEN)].join());
    d = dumps[20];
    ok(bd(d, C(7, 7)) === piece(5, 0, 1) && (extra(d, HOSTS) & 16) !== 0 && extra(d, WOKEN) === 0 && bd(d, C(1, 1)) === 7, 'WARM WINGS: the farthest sleeper wakes into the street friend: ' + [bd(d, C(7, 7)), extra(d, HOSTS)].join());
    d = dumps[21];
    ok(same(marked(d), cols(3, 3, 0, 7)) && bd(d, C(6, 6)) === CLUMP && extra(d, WOKEN) === 0, 'WARM WINGS: with no kindling or sleeper her column pops, and a clump is not one: ' + marked(d).join());
    ok(same(marked(dumps[22]), cols(2, 4, 0, 7)), 'WARM WINGS: at three hearts three columns pop: ' + marked(dumps[22]).length + ' cells');
    ok(same(marked(dumps[23]), cols(0, 1, 0, 7)), 'WARM WINGS: at the edge only the columns that exist pop: ' + marked(dumps[23]).length + ' cells');
    // Sleepover houses: the ninth house of streets 1 to 4 holds one sleeper (sub 1), no house of street 5 does
    const sleepers = (dump) => { const o = []; for (let c = 0; c < 64; c++) if ((bd(dump, c) & 7) === 7 && ((bd(dump, c) >> 3) & 3) === 1) o.push(c); return o; };
    ok(sleepers(dumps[24]).join() === '35', 'Sleepover: house 40 seats its sleeper on cell 35: ' + sleepers(dumps[24]).join());
    ok(sleepers(dumps[25]).length === 0 && sleepers(dumps[26]).length === 0 && sleepers(dumps[27]).length === 0, 'Sleepover: houses 41 and 50 and an ordinary house seat no sleeper: ' + [25, 26, 27].map((i) => sleepers(dumps[i]).join('+')).join('/'));
  }
  // goal cards: no house shows a caption that points at a board that is not there; a goal with no tip shows none
  {
    const tipText = {};
    for (const m of SOURCE.matchAll(/case (\d+): text\("([^"]*)"\)/g)) if (+m[1] < 64) tipText[+m[1]] = m[2];
    const caps = cards.slice(0, HOUSE_COUNT);
    const bad = caps.map((id, h) => id >= 0 && (!tipText[id] || /\bHERE\b|PUSH IT|TRY HERE/.test(tipText[id])) ? 'house ' + (h + 1) + ' caption ' + id : '').filter(Boolean);
    ok(bad.length === 0 && caps.every((id) => id !== 0), 'goal cards: no card shows a pointing caption or the first tip: ' + bad.join(' | '));
    ok(caps[17] === -1, 'goal cards: house 18 (points only) shows no caption: ' + caps[17]);
    ok(caps[19] === 37 && caps[29] === 53, 'goal cards: the Sleepovers show the thaw captions of their streets: ' + caps[19] + ' ' + caps[29]);
    ok(caps[23] === 57 && caps[25] === 57, 'goal cards: the gather houses show the gather caption: ' + caps[23] + ' ' + caps[25]);
    const chain = cards.slice(HOUSE_COUNT);
    ok(chain[0] === 10 && chain[1] === 103 && chain[2] === 2, 'callouts: a 10-chain stays a chain, a showing combo plate survives a link, a plain link shows the chain: ' + chain.join());
  }
  note('probes: six combos, tick it off, sneeze, gather and the goal cards');
}

// ---- 16. Granny's Basket (3.1, layout B): shelves, buying, showing and hiding, saves, the lane frame ----
async function basket(E) {
  const SHELF_MOVE = table('SHELF_MOVE'), PRICE = table('PRICE'), DECOR_X = table('DECOR_X'), DECOR_Y = table('DECOR_Y');
  const BOOST_MAX = constant('BOOST_MAX'), BEAT_TICKS = constant('BEAT_TICKS');
  const cart = (extra) => withQ(patched(SOURCE, Object.assign({ BOT_TRACE: 1 }, extra || {})));
  const MODE = { lane: 1, album: 6, basket: 8 };
  const slot22 = (h, own, show) => h[0] + h[1] * 32 + h[2] * 1024 + own * 32768 + show * 8388608;
  const fixture = (o) => {
    const w = sbFixture(3, { buttons: o.buttons || 0 });
    w[22] = o.slot22 || 0;
    w[63] = mainSum(w);
    return w;
  };
  const lane = (saves, src) => { const s = sbSession(E, src || cart(), 4100, saves); s.wait(29); s.pump(BTN.START); s.wait(LANE_A_GUARD + 4); return s; };
  const open = (s) => { s.press(BTN.SELECT, LANE_A_GUARD + 3); };
  // the presses that walk the pick from `from` to `to`, found over the cart's own movement table
  const path = (from, to) => {
    const seen = new Map([[from, []]]), queue = [from];
    while (queue.length) {
      const i = queue.shift();
      if (i === to) return seen.get(i);
      for (let d = 0; d < 4; d++) { const j = SHELF_MOVE[i * 4 + d]; if (!seen.has(j)) { seen.set(j, seen.get(i).concat(1 << d)); queue.push(j); } }
    }
    return null;
  };
  const goTo = (s, i) => { for (const m of path(s.q.pick, i)) { s.press(m, 1); } };
  const changed = (a, b) => a.map((v, i) => (v !== b[i] ? i : -1)).filter((i) => i >= 0);

  // entering, walking the shelves without wrapping, and leaving
  {
    const s = lane(fixture({}));
    ok(s.q.mode === MODE.lane, 'basket: the lane is up before SELECT, mode ' + s.q.mode);
    const house = s.q.sel;
    s.press(BTN.START, 3);
    ok(s.q.mode === MODE.lane || s.q.mode === 0, 'basket: START on the lane is not the Basket');
    s.wait(5);
    if (s.q.mode === 0) { s.press(BTN.START, 3); }
    open(s);
    ok(s.q.mode === MODE.basket && s.q.pick === 0 && s.q.sayLeft > 0, 'basket: SELECT on the lane opens it with no Buttons, on the first helper, with Granny\'s line: ' + JSON.stringify({ mode: s.q.mode, pick: s.q.pick, say: s.q.sayLeft }));
    const walk = (mask) => { s.press(mask, 1); return s.q.pick; };
    ok(walk(BTN.DOWN) === 3 && walk(BTN.DOWN) === 7 && walk(BTN.DOWN) === 7, 'basket: DOWN goes shelf by shelf and stops on the last: ' + s.q.pick);
    ok(walk(BTN.UP) === 3 && walk(BTN.LEFT) === 3, 'basket: UP climbs, LEFT stops at the shelf\'s first item (no wrap): ' + s.q.pick);
    ok(walk(BTN.RIGHT) === 4 && walk(BTN.RIGHT) === 5 && walk(BTN.RIGHT) === 6 && walk(BTN.RIGHT) === 6, 'basket: RIGHT stops at the shelf\'s last item (no wrap): ' + s.q.pick);
    ok(walk(BTN.UP) === 2 && walk(BTN.UP) === 2 && walk(BTN.RIGHT) === 2 && walk(BTN.LEFT) === 1 && walk(BTN.LEFT) === 0 && walk(BTN.LEFT) === 0, 'basket: UP from the right edge of a shelf keeps the nearest column; the helper shelf has three: ' + s.q.pick);
    ok(s.q.sayLeft === 0, 'basket: a move of the pick ends Granny\'s line');
    s.press(BTN.START, 3);
    ok(s.q.mode === MODE.basket, 'basket: START does nothing');
    s.press(BTN.B, 2);
    ok(s.q.mode === MODE.lane && s.q.sel === house, 'basket: B goes back to the lane at the same house: ' + JSON.stringify({ mode: s.q.mode, sel: s.q.sel }));
    ok(E.saves().every((v, i) => v === fixture({})[i]), 'basket: visiting writes nothing');
  }

  // each screen plays its tune: the lane lamplit, the Basket and the album knitpurl
  {
    const names = [...SOURCE.matchAll(/^fn tune_(\w+)\(\) \{/gm)].map((m) => m[1]);
    let src = cart();
    names.forEach((n, i) => { src = src.replace('fn tune_' + n + '() {', 'fn tune_' + n + '() {\n    trace("J");\n    tracen(' + i + ');'); });
    const s = lane(fixture({}), src);
    const now = () => names[s.tunes[s.tunes.length - 1]];
    ok(names.includes('knitpurl') && now() === 'lamplit', 'music: the lane plays lamplit: ' + now());
    open(s);
    ok(s.q.mode === MODE.basket && now() === 'knitpurl', 'music: the Basket plays knitpurl: ' + now());
    s.press(BTN.B, 2);
    ok(s.q.mode === MODE.lane && now() === 'lamplit', 'music: back on the lane plays lamplit: ' + now());
    s.press(BTN.DOWN, 2);
    ok(s.q.mode === MODE.album && now() === 'knitpurl', 'music: the album plays knitpurl: ' + now());
    s.press(BTN.B, 2);
    ok(s.q.mode === MODE.lane && now() === 'lamplit', 'music: back from the album plays lamplit: ' + now());
  }

  // A is ignored until LANE_A_GUARD ticks after entering
  {
    const s = lane(fixture({ buttons: 100 }));
    s.pump(BTN.SELECT); s.wait(3);
    s.press(BTN.A, 2);
    ok(s.q.buttons === 100 && s.q.h0 === 0, 'basket: A at once buys nothing: ' + JSON.stringify({ buttons: s.q.buttons, h0: s.q.h0 }));
    s.wait(LANE_A_GUARD);
    s.press(BTN.A, 2);
    ok(s.q.buttons === 60 && s.q.h0 === 1, 'basket: A after the guard buys WARM MILK for 40: ' + JSON.stringify({ buttons: s.q.buttons, h0: s.q.h0 }));
  }

  // each item, bought with exactly its price: slots 5 and 22 change as 3.1 says, and only 5, 22 and 63 are written
  for (let i = 0; i < 11; i++) {
    const start = fixture({ buttons: PRICE[i] + 7 });
    const s = lane(start);
    open(s);
    goTo(s, i);
    const before = E.saves();
    s.press(BTN.A, 2);
    const after = E.saves();
    const want22 = i < 3 ? slot22([i === 0 ? 1 : 0, i === 1 ? 1 : 0, i === 2 ? 1 : 0], 0, 0) : slot22([0, 0, 0], 1 << (i - 3), 1 << (i - 3));
    ok(s.q.buttons === 7 && after[5] === 7 && after[22] === want22, 'basket: item ' + i + ' takes ' + PRICE[i] + ' and gives its thing (slot 22 = ' + after[22] + ', want ' + want22 + ', Buttons ' + after[5] + ')');
    ok(changed(before, after).join() === '5,22,63', 'basket: item ' + i + ' writes only slots 5, 22 and 63: ' + changed(before, after).join());
    ok(s.q.sayLeft > 0, 'basket: Granny answers a purchase');
    // one Button short: nothing is written and nothing changes
    const poor = lane(fixture({ buttons: PRICE[i] - 1 }));
    open(poor);
    goTo(poor, i);
    const b2 = E.saves();
    poor.press(BTN.A, 2);
    ok(changed(b2, E.saves()).length === 0 && poor.q.buttons === PRICE[i] - 1 && poor.q.sayLeft > 0, 'basket: item ' + i + ' one Button short writes nothing and Granny says so');
  }

  // a helper at the cap of 9 is refused, and nothing is written
  {
    const s = lane(fixture({ buttons: 500, slot22: slot22([BOOST_MAX, 3, 0], 0, 0) }));
    open(s);
    const before = E.saves();
    s.press(BTN.A, 2);
    ok(changed(before, E.saves()).length === 0 && s.q.h0 === BOOST_MAX && s.q.buttons === 500 && s.q.sayLeft > 0, 'basket: WARM MILK at ' + BOOST_MAX + ' is refused and writes nothing: ' + JSON.stringify({ h0: s.q.h0, buttons: s.q.buttons }));
  }

  // an owned decoration toggles between shown and hidden, and a toggle writes only slots 22 and 63
  {
    const s = lane(fixture({ slot22: slot22([0, 0, 0], 0b101, 0b101) }));
    open(s);
    goTo(s, 3);
    for (const want of [0b100, 0b101, 0b100]) {
      const before = E.saves();
      s.press(BTN.A, 2);
      ok(s.q.show === want && s.q.own === 0b101 && changed(before, E.saves()).join() === '22,63', 'basket: A on an owned decoration toggles its shown bit: ' + JSON.stringify({ show: s.q.show, own: s.q.own, wrote: changed(before, E.saves()).join() }));
    }
    goTo(s, 4);
    const before = E.saves();
    s.press(BTN.A, 2);
    ok(s.q.own === 0b101 && changed(before, E.saves()).length === 0, 'basket: A on a decoration not owned and too dear writes nothing');
  }

  // slot 22 on load: counts cap at 9, the shown bits are masked by the owned ones, and loading writes nothing
  {
    const w = fixture({ slot22: slot22([31, 31, 12], 0b00000101, 0b11111111) });
    const s = lane(w);
    ok(s.q.h0 === BOOST_MAX && s.q.h1 === BOOST_MAX && s.q.h2 === BOOST_MAX && s.q.own === 5 && s.q.show === 5, 'basket: slot 22 loads capped and masked: ' + JSON.stringify({ h: [s.q.h0, s.q.h1, s.q.h2], own: s.q.own, show: s.q.show }));
    s.wait(40);
    ok(JSON.stringify(E.saves()) === JSON.stringify(w), 'basket: a load and 40 lane ticks write nothing');
    const old = lane(fixture({}));
    ok(old.q.h0 + old.q.h1 + old.q.h2 + old.q.own + old.q.show === 0, 'basket: a save with slot 22 at 0 has no helpers and no decorations');
  }

  // a decoration changes the lane frame in its own box when shown, and a hidden or unowned one changes nothing
  {
    const probe = (house) => cart() + '\nfn dbg_cam() {\n    if (g_mode == M_LANE && g_screen_t == 3) { g_sel_house = ' + house + '; g_wick_x = 8 + ' + house + ' * 32 + 9; }\n}\n';
    const frameOf = (house, slot) => {
      const src = probe(house).replace('    draw_screen();\n    dbg_q();', '    draw_screen();\n    dbg_cam();\n    dbg_q();');
      const s = lane(fixture({ slot22: slot }), src);
      s.wait(8);
      return Array.from(E.fb());
    };
    const bad = [];
    for (let d = 0; d < 8; d++) {
      const house = Math.max(0, Math.min(HOUSE_COUNT - 1, Math.round((DECOR_X[d] + 6 - 9 - 8) / 32)));
      const cam = Math.min(Math.max(8 + house * 32 + 9 - 80, 0), HOUSE_COUNT * 32 + 16 - 160);
      const bit = 1 << d;
      const none = frameOf(house, 0), hidden = frameOf(house, slot22([0, 0, 0], bit, 0)), shown = frameOf(house, slot22([0, 0, 0], bit, bit));
      let outside = 0, inside = 0;
      for (let i = 0; i < none.length; i++) {
        if (none[i] === shown[i]) continue;
        const x = i % 160, y = Math.floor(i / 160);
        if (x >= DECOR_X[d] - cam && x < DECOR_X[d] - cam + 12 && y >= DECOR_Y[d] && y < DECOR_Y[d] + 12) inside++; else outside++;
      }
      if (inside === 0 || outside !== 0) bad.push('decoration ' + d + ' shown: ' + inside + ' pixels in its box, ' + outside + ' outside');
      if (hidden.some((v, i) => v !== none[i])) bad.push('decoration ' + d + ' hidden changed the frame');
    }
    ok(bad.length === 0, 'basket: a shown decoration changes the lane frame only in its box, a hidden one not at all: ' + bad.join(' | '));
  }

  // the picked item's description line and the A label follow its state: the frame band equals the same text drawn alone
  {
    const NIGHT = 1, MIST = 6, FROST = 7;
    const band = (text, y, colour) => {
      const src = '@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() {\n    cls(' + NIGHT + ');\n    color(' + colour + ');\n    cursor(4, ' + y + ');\n    text("' + text + '");\n}\n';
      E.M._ec_set_limits(2000000, 10000000, 256);
      const r = E.load(src, 1);
      ok(r.rc === 0, 'basket: the reference text compiles: ' + r.diag.slice(0, 80));
      E.tick(0);
      return Array.from(E.fb().slice(y * 160, (y + 9) * 160));
    };
    const cases = [
      { pick: 0, slot: 0, buttons: 0, desc: 'A FRIEND YOU PICK GROWS A SIZE', verb: 'BUY' },
      { pick: 1, slot: 0, buttons: 0, desc: 'EVERY SLEEPY ONE GETS ROSY CHEEKS', verb: 'BUY' },
      { pick: 2, slot: 0, buttons: 0, desc: 'FOR 3 MOVES, NO NEW ONES OF A KIND', verb: 'BUY' },
      { pick: 3, slot: 0, buttons: 0, desc: 'A DECORATION FOR THE LANE', verb: 'BUY' },
      { pick: 3, slot: slot22([0, 0, 0], 1, 1), buttons: 0, desc: 'ON THE LANE. A: SHOW OR HIDE', verb: 'HIDE' },
      { pick: 10, slot: slot22([0, 0, 0], 128, 0), buttons: 0, desc: 'ON THE LANE. A: SHOW OR HIDE', verb: 'SHOW' },
    ];
    const got = cases.map((c) => {
      const s = lane(fixture({ slot22: c.slot, buttons: c.buttons }));
      open(s);
      goTo(s, c.pick);
      s.wait(BEAT_TICKS + 2);
      const fb = Array.from(E.fb());
      return { c, desc: fb.slice(108 * 160, 117 * 160), label: fb.slice(134 * 160, 143 * 160) };
    });
    const bad = [];
    for (const g of got) {
      const wantDesc = band(g.c.desc, 108, MIST), wantLabel = band('D-PAD: PICK  A: ' + g.c.verb + '  B: BACK', 134, FROST);
      if (JSON.stringify(wantDesc) !== JSON.stringify(g.desc)) bad.push('item ' + g.c.pick + ' description');
      if (JSON.stringify(wantLabel) !== JSON.stringify(g.label)) bad.push('item ' + g.c.pick + ' A label ' + g.c.verb);
    }
    ok(bad.length === 0, 'basket: the description line and the A label follow the picked item\'s state: ' + bad.join(', '));
  }

  // a hot swap in the Basket keeps it, and a changed PRICE applies at once
  {
    const src = cart();
    const s = lane(fixture({ buttons: 5 }), src);
    open(s);
    s.press(BTN.A, 2);
    ok(s.q.buttons === 5 && s.q.h0 === 0, 'basket: 5 Buttons do not buy WARM MILK at its price');
    const cheap = src.replace(/^const PRICE: i64\[11\] = \[\d+,/m, 'const PRICE: i64[11] = [5,');
    ok(cheap !== src, 'basket: the PRICE line was found');
    const swap = E.load(cheap, 0);
    s.wait(3);
    ok(swap.rc === 1 && swap.diag === '' && E.stat(9) === 0 && s.q.mode === MODE.basket && s.q.pick === 0, 'basket: a hot swap keeps the Basket and its pick: rc ' + swap.rc + ' reset ' + E.stat(9) + ' mode ' + s.q.mode);
    s.press(BTN.A, 2);
    ok(s.q.h0 === 1 && s.q.buttons === 0, 'basket: the changed PRICE applies at once: ' + JSON.stringify({ h0: s.q.h0, buttons: s.q.buttons }));
  }
  note('basket: shelves, every purchase and refusal, toggles, slot 22 on load, the lane frame, the text lines and a hot swap');
}

async function helpers(E) {
  const BREATH_MOVES = constant('BREATH_MOVES'), BOOST_MAX = constant('BOOST_MAX');
  const WRAP_BOOSTER = table('WRAP_BOOSTER');
  const MIST = 6, FROST = 7, FOG = 5, GLOW = 13, AMBER = 12, STEEL = 4, FLAME = 10;
  const NAMES = ['WARM MILK', 'KETTLE', 'HEARTH BREATH'];
  const shots = [];
  const shot = (s, text, x, y, colour, label) => shots.push({ frame: Array.from(E.fb()), text, x, y, colour, label });
  const slot22 = (h) => h[0] + h[1] * 32 + h[2] * 1024;
  const start = (h, put, each, seed) => {
    const w = sbFixture(2, {});
    w[22] = slot22(h); w[63] = mainSum(w);
    const s = sbSession(E, helperCart(put, each), seed || 4200, w);
    s.toBoard();
    ok(!!s.settle(), 'helpers: the first board settles');
    s.wait(30);
    return s;
  };
  const board = (s) => zOf(s);
  const sameBoard = (a, b) => a.b.every((v, i) => v === b.b[i]) && a.l.every((v, i) => v === b.l[i]);
  const spendWrites = (s, from) => s.writes.slice(from).every((x) => x.slots.every((i) => i === 22 || (i >= 26 && i <= 53) || i === 63));
  const FRIENDS = [[18, 33], [20, 66], [22, 99], [24, 4]];
  const friendsPut = putCells(FRIENDS);

  // the pause list, the panel's rows, UP and DOWN, B and START
  {
    const s = start([2, 2, 2], friendsPut + putCells([[40, 7]]));
    const w0 = s.writes.length;
    s.press(BTN.START, 3);
    ok(s.q.paused === 1 && s.q.panel === 0 && s.q.pausei === 0, 'helpers: START on an idle board opens the pause list: ' + JSON.stringify({ paused: s.q.paused, panel: s.q.panel }));
    for (let i = 0; i < 7; i++) s.press(BTN.DOWN, 1);
    ok(s.q.pausei === 5, 'helpers: the pause list has six items, DOWN stops on the sixth: ' + s.q.pausei);
    for (let i = 0; i < 2; i++) s.press(BTN.UP, 1);
    ok(s.q.pausei === 3, 'helpers: HELPERS is the fourth item, after TIPS: ' + s.q.pausei);
    s.press(BTN.A, 2);
    ok(s.q.panel === 1 && s.q.hpick === 0, 'helpers: A on HELPERS opens the panel on its first row: ' + JSON.stringify({ panel: s.q.panel, hpick: s.q.hpick }));
    s.press(BTN.DOWN, 1); s.press(BTN.DOWN, 1); s.press(BTN.DOWN, 1);
    ok(s.q.hpick === 2, 'helpers: the panel has three rows: ' + s.q.hpick);
    s.press(BTN.UP, 1);
    ok(s.q.hpick === 1, 'helpers: UP goes back a row');
    s.press(BTN.B, 2);
    ok(s.q.panel === 0 && s.q.paused === 1 && s.q.pausei === 3, 'helpers: B goes back to the pause list on HELPERS: ' + JSON.stringify({ panel: s.q.panel, paused: s.q.paused, pausei: s.q.pausei }));
    s.press(BTN.A, 2);
    ok(s.q.panel === 1 && s.q.hpick === 0, 'helpers: the panel opens on its first row each time');
    s.press(BTN.START, 2);
    ok(s.q.panel === 0 && s.q.paused === 1, 'helpers: START in the panel goes back to the pause list');
    s.press(BTN.START, 2);
    ok(s.q.paused === 0, 'helpers: START closes the pause from any item');
    ok(s.writes.length === w0, 'helpers: looking at the panel writes nothing');
    // row colours and counts: the picked usable row GLOW, a usable one MIST
    s.press(BTN.START, 3); for (let i = 0; i < 3; i++) s.press(BTN.DOWN, 1); s.press(BTN.A, 2);
    const f = Array.from(E.fb());
    ok(haveColour(f, 40, 112, 62, 70, GLOW) && !haveColour(f, 40, 112, 62, 70, MIST), 'helpers: the picked usable row\'s name is GLOW');
    ok(haveColour(f, 40, 112, 73, 81, MIST) && !haveColour(f, 40, 112, 73, 81, GLOW), 'helpers: a usable row\'s name is MIST');
    for (let i = 0; i < 3; i++) shot(s, 'x2', 118, 62 + 11 * i, FROST, 'row ' + i + ' shows x2');
    s.press(BTN.DOWN, 1);
    const blank = Array.from(E.fb());
    ok(blank.slice(95 * 160, 103 * 160).every((v, i) => { const x = i % 160; return x < 22 || x > 137 || v === 0; }), 'helpers: a usable row\'s reason line is blank');
  }

  // the reasons, in order: nothing owned, every friend Glowing, no sleepy ones, a tip
  {
    const cases = [
      { label: 'none owned', h: [0, 2, 2], put: friendsPut, row: 0, text: 'NONE LEFT. GRANNY HAS MORE', colour: STEEL },
      { label: 'every friend Glowing', h: [2, 2, 2], put: '    for (let mut c: i64 = 0; c < NC; c += 1) { if (size_of(c) != 0) { bd[c] = piece(kind_of(c), 0, 3) as u8; } }\n', row: 0, text: 'EVERY FRIEND IS GLOWING', colour: STEEL },
      { label: 'no sleepy ones', h: [2, 2, 2], put: '    for (let mut c: i64 = 0; c < NC; c += 1) { if (fixed(c) && spc_of(c) <= SUB_SLEEPER) { soot_layers[c] = ((soot_layers[c] as i64) | WARM_BIT) as u8; } }\n', row: 1, text: 'NO SLEEPY ONES ON THIS BOARD', colour: STEEL },
      { label: 'a tip runs', h: [2, 2, 2], put: friendsPut, each: '    if (g_helper_panel) { g_tip = 0; }\n', row: 0, text: 'NOT DURING A TIP', colour: STEEL },
    ];
    for (const c of cases) {
      const s = start(c.h, c.put, c.each);
      const w0 = s.writes.length, cues = zOf(s).cues;
      openHelperPanel(s);
      for (let i = 0; i < c.row; i++) s.press(BTN.DOWN, 1);
      s.wait(2);
      shot(s, c.text, 24, 95, FOG, 'the reason for ' + c.label);
      const f = Array.from(E.fb());
      const y = 62 + 11 * c.row;
      ok(haveColour(f, 40, 112, y, y + 8, STEEL) && !haveColour(f, 40, 112, y, y + 8, GLOW) && !haveColour(f, 40, 112, y, y + 8, MIST), 'helpers: ' + c.label + ': the row\'s name is STEEL');
      const before = board(s);
      s.press(BTN.A, 3);
      ok(s.q.panel === 1 && s.q.paused === 1 && zOf(s).cues === cues + 1 && sameBoard(before, board(s)) && s.writes.length === w0, 'helpers: ' + c.label + ': A on the row gives the no-match cue and changes nothing: ' + JSON.stringify({ panel: s.q.panel, cues: zOf(s).cues - cues }));
    }
  }

  // WARM MILK: arms a pick, grows the picked friend one size and nothing else
  {
    const s = start([2, 0, 0], friendsPut);
    const z0 = board(s), score0 = s.q.score, w0 = s.writes.length;
    ok(z0.b[18] === 33 && z0.b[20] === 66 && z0.b[22] === 99 && z0.b[24] === 4, 'helpers: the probe put a Tiny, a Plump and a Glowing friend and a treat');
    openHelperPanel(s); useHelperRow(s, 0);
    ok(s.q.paused === 0 && s.q.armed === 0 && s.q.h0 === 2 && s.q.used === 0 && s.writes.length === w0, 'helpers: WARM MILK arms a pick and spends nothing yet: ' + JSON.stringify({ armed: s.q.armed, h0: s.q.h0, used: s.q.used }));
    shot(s, 'WARM MILK: A PICKS, B STOPS', 4, 133, AMBER, 'the WARM MILK prompt');
    s.press(BTN.START, 3);
    ok(s.q.paused === 1 && s.q.armed === 0, 'helpers: START while a pick is armed pauses with the pick still armed');
    s.press(BTN.A, 3);
    ok(s.q.paused === 0 && s.q.armed === 0, 'helpers: RESUME goes back to the armed pick');
    const cues = zOf(s).cues;
    walkCursor(s, 22); s.pump(BTN.A); const liftGlowing = s.q.lift; s.wait(2);
    ok(s.q.armed === 0 && liftGlowing === -1 && zOf(s).cues === cues + 1 && s.q.h0 === 2 && s.q.used === 0 && sameBoard(z0, board(s)), 'helpers: A on a Glowing friend gives the no-match cue and spends nothing: ' + JSON.stringify({ armed: s.q.armed, lift: s.q.lift, cues: zOf(s).cues - cues }));
    walkCursor(s, 24); s.pump(BTN.A); const liftTreat = s.q.lift; s.wait(2);
    ok(s.q.armed === 0 && liftTreat === -1 && zOf(s).cues === cues + 2 && s.q.h0 === 2 && sameBoard(z0, board(s)), 'helpers: A on a treat gives the cue too, and does not lift it: ' + JSON.stringify({ armed: s.q.armed, lift: s.q.lift }));
    s.press(BTN.B, 2);
    ok(s.q.armed === -1 && s.q.h0 === 2 && s.q.used === 0 && zOf(s).cues === cues + 2 && sameBoard(z0, board(s)) && s.writes.length === w0, 'helpers: B stops the pick and spends nothing, no cue');
    s.press(BTN.A, 2);
    ok(s.q.lift === 24, 'helpers: after B the cursor lifts a treat again: ' + s.q.lift);
    s.press(BTN.B, 2);
    openHelperPanel(s); useHelperRow(s, 0);
    ok(s.q.armed === 0, 'helpers: the pick can be armed again after B');
    walkCursor(s, 18);
    const w1 = s.writes.length;
    s.pump(BTN.A); const liftPicked = s.q.lift; s.wait(2);
    const z1 = board(s);
    ok(liftPicked === -1, 'helpers: the A that picks does not also lift the friend: ' + liftPicked);
    const grown = z1.b.map((v, i) => (v !== z0.b[i] ? i : -1)).filter((i) => i >= 0);
    ok(grown.join() === '18' && z1.b[18] === 65 && z1.l.every((v, i) => v === z0.l[i]), 'helpers: WARM MILK grew exactly the picked Tiny friend to Plump: ' + grown.join());
    ok(s.q.score === score0 && z1.tricks === z0.tricks && z1.hp.join() === z0.hp.join(), 'helpers: no points, no trick, no heart points: ' + JSON.stringify({ score: [score0, s.q.score], hp: [z0.hp.join(), z1.hp.join()] }));
    ok(s.q.armed === -1 && s.q.h0 === 1 && s.q.used === 1 && s.q.moves === MOVES[2], 'helpers: one is spent and its used bit set: ' + JSON.stringify({ h0: s.q.h0, used: s.q.used }));
    const sw = s.writes.slice(w1);
    const d = decodeSaved(E.saves());
    ok(sw.length === 1 && spendWrites(s, w1) && sw[0].slots.includes(22) && sw[0].slots.includes(26) && sw[0].slots.includes(53) && sw[0].slots.includes(63) && (E.saves()[22] & 31) === 1 && d.used === 1 && d.cells[18] === 26 && d.moves === MOVES[2] && E.saves()[53] === boardSum(E.saves()) && E.saves()[63] === mainSum(E.saves()), 'helpers: spending writes the count and keeps the board before the first move: ' + JSON.stringify({ slots: sw.map((x) => x.slots.join()), used: d.used, cell18: d.cells[18] }));
    openHelperPanel(s);
    shot(s, 'ONE OF EACH HELPER PER HOUSE', 24, 95, FOG, 'a used WARM MILK says why');
    const cues2 = zOf(s).cues;
    s.press(BTN.A, 3);
    ok(s.q.panel === 1 && zOf(s).cues === cues2 + 1 && s.q.h0 === 1, 'helpers: a second WARM MILK in a house is refused with the cue');
  }
  // a Plump friend grows to Glowing without a trick
  {
    const s = start([1, 0, 0], friendsPut);
    const z0 = board(s), score0 = s.q.score;
    openHelperPanel(s); useHelperRow(s, 0);
    walkCursor(s, 20); s.press(BTN.A, 3);
    const z1 = board(s);
    ok(z1.b[20] === 98 && z1.b.every((v, i) => i === 20 || v === z0.b[i]) && s.q.score === score0 && z1.tricks === z0.tricks && z1.hp.join() === z0.hp.join(), 'helpers: a Plump friend reaches Glowing with no trick and no points: ' + z1.b[20]);
  }

  // the cart ships with tips on: with every tip seen, spending two helpers and playing a move raises no tip, no sighting and no trap
  {
    const w = sbFixture(2, { tips: 2147483647 });
    w[22] = slot22([1, 0, 1]); w[63] = mainSum(w);
    const s = sbSession(E, helperCart('', '', { TIPS: 1 }), 4600, w);
    s.toBoard();
    const first = s.settle();
    s.wait(30);
    const { b } = decodeBoard(first, 5);
    const friend = b.findIndex((v) => ((v >> 5) & 3) >= 1 && ((v >> 5) & 3) <= 2 && (v & 7) <= 5);
    const treat = b.findIndex((v) => v >= 1 && v <= 5);
    ok(friend >= 0 && s.q.tip === -1, 'helpers (tips on): a friend is on the board and no tip runs: ' + friend + ' tip ' + s.q.tip);
    openHelperPanel(s); useHelperRow(s, 0);
    walkCursor(s, friend); s.press(BTN.A, 3);
    openHelperPanel(s); useHelperRow(s, 2);
    walkCursor(s, treat); s.press(BTN.A, 3);
    ok(s.q.h0 === 0 && s.q.h2 === 0 && s.q.used === 5 && s.q.breath === BREATH_MOVES, 'helpers (tips on): WARM MILK and HEARTH BREATH are spent: ' + JSON.stringify({ h0: s.q.h0, h2: s.q.h2, used: s.q.used, breath: s.q.breath }));
    const bot = sbBot(2, 4601);
    playMove(s, ...bot.decide(first));
    ok(!!s.settle() && s.q.phase === 0 && s.q.mode === 3 && s.q.tip === -1 && s.tips.length === 0 && !s.trapped && s.q.breath === BREATH_MOVES - 1, 'helpers (tips on): the next move settles to idle with no tip and no trap: ' + JSON.stringify({ phase: s.q.phase, tip: s.q.tip, tips: s.tips, trapped: !!s.trapped, breath: s.q.breath }));
  }

  // KETTLE: acts at once, every grey kindling and sleeper turns rosy and none wakes
  {
    const put = putCells(FRIENDS.slice(0, 1)) + putCells([[40, 7], [42, 15], [44, 7, 32], [46, 23], [48, 7, 0]]);
    const s = start([0, 2, 0], put);
    const z0 = board(s), score0 = s.q.score, w0 = s.writes.length;
    const sleepy = [...Array(64).keys()].filter((c) => (z0.b[c] & 7) === 7 && ((z0.b[c] >> 3) & 3) <= 1 && !(z0.l[c] & 32));
    ok(sleepy.includes(40) && sleepy.includes(42) && sleepy.includes(48) && !sleepy.includes(44) && !sleepy.includes(46), 'helpers: the probe put grey kindling, a grey sleeper, a rosy kindling and a clump: ' + sleepy.join());
    openHelperPanel(s); useHelperRow(s, 1);
    const z1 = board(s);
    const bad = [];
    for (let c = 0; c < 64; c++) {
      if (z1.b[c] !== z0.b[c]) bad.push('cell ' + c + ' changed');
      const want = sleepy.includes(c) ? z0.l[c] | 32 : z0.l[c];
      if (z1.l[c] !== want) bad.push('cell ' + c + ' layers ' + z1.l[c] + ' want ' + want);
    }
    ok(bad.length === 0 && s.q.score === score0 && z1.hp.join() === z0.hp.join() && z1.tricks === z0.tricks, 'helpers: KETTLE makes every grey kindling and sleeper rosy, wakes none, no points: ' + bad.slice(0, 4).join(' | '));
    ok(s.q.paused === 0 && s.q.armed === -1 && s.q.h1 === 1 && s.q.used === 2, 'helpers: KETTLE acts at once and is spent: ' + JSON.stringify({ paused: s.q.paused, armed: s.q.armed, h1: s.q.h1, used: s.q.used }));
    const d = decodeSaved(E.saves());
    const kept = [];
    for (let c = 0; c < 64; c++) if (d.cells[c] !== plannedCode(z1.b[c], z1.l[c])) kept.push(c);
    ok(spendWrites(s, w0) && s.writes.length === w0 + 1 && d.used === 2 && kept.length === 0 && ((E.saves()[22] >> 5) & 31) === 1, 'helpers: the spend keeps the board with the rosy cheeks: ' + kept.join());
    openHelperPanel(s); s.press(BTN.DOWN, 1);
    shot(s, 'ONE OF EACH HELPER PER HOUSE', 24, 95, FOG, 'a used KETTLE says why');
  }

  // HEARTH BREATH: refusals, B, the pick, and three moves of refills that never draw the kind (the first and the last kind of the house, so a draw that skips the wrong end shows)
  for (const wantKind of [1, 5]) {
    const s = start([0, 0, 2], putCells([[40, 7], [41, 0, 16]]) + '    bd[18] = 33 as u8;\n');
    const z0 = board(s), w0 = s.writes.length;
    openHelperPanel(s); useHelperRow(s, 2);
    ok(s.q.armed === 2 && s.q.h2 === 2 && s.q.used === 0, 'helpers: HEARTH BREATH arms a pick: ' + s.q.armed);
    shot(s, 'HEARTH BREATH: A PICKS, B STOPS', 4, 133, AMBER, 'the HEARTH BREATH prompt');
    const cues = zOf(s).cues;
    walkCursor(s, 40); s.pump(BTN.A); const liftFixed = s.q.lift; s.wait(2);
    walkCursor(s, 41); s.pump(BTN.A); const liftHole = s.q.lift; s.wait(2);
    ok(s.q.armed === 2 && zOf(s).cues === cues + 2 && s.q.h2 === 2 && s.q.breath === 0 && liftFixed === -1 && liftHole === -1 && s.writes.length === w0, 'helpers: A on a fixed cell or a hole gives the cue, lifts nothing and spends nothing: ' + JSON.stringify({ cues: zOf(s).cues - cues, lift: [liftFixed, liftHole] }));
    s.press(BTN.B, 2);
    ok(s.q.armed === -1 && s.q.h2 === 2 && s.q.breath === 0 && s.q.used === 0 && s.writes.length === w0, 'helpers: B before the pick leaves the count unchanged');
    const treat = [...Array(64).keys()].find((c) => z0.b[c] === wantKind);
    const kind = z0.b[treat];
    ok(treat !== undefined, 'helpers: the board has a plain treat of kind ' + wantKind);
    openHelperPanel(s); useHelperRow(s, 2);
    walkCursor(s, treat);
    const idle0 = Array.from(E.fb());
    s.press(BTN.A, 3);
    ok(s.q.armed === -1 && s.q.h2 === 1 && s.q.used === 4 && s.q.breath === BREATH_MOVES && s.q.breathKind === kind, 'helpers: the pick sets the kind and ' + BREATH_MOVES + ' moves and spends one: ' + JSON.stringify({ breath: s.q.breath, kind: s.q.breathKind, want: kind }));
    const d = decodeSaved(E.saves());
    ok(d.used === 4 && d.breath === BREATH_MOVES && d.breathKind === kind && E.saves()[26] === SB_MAGIC && spendWrites(s, w0), 'helpers: the spend keeps the board with the breath: ' + JSON.stringify({ used: d.used, breath: d.breath, kind: d.breathKind }));
    shot(s, String(BREATH_MOVES), 141, 27, MIST, 'the indicator reads ' + BREATH_MOVES);
    const f3 = Array.from(E.fb());
    ok(f3[34 * 160 + 129] === FLAME && f3[26 * 160 + 139] === FLAME && idle0[34 * 160 + 129] !== FLAME && idle0[26 * 160 + 139] !== FLAME, 'helpers: the picked kind is struck through with a FLAME line while it runs');
    // three moves, every tick watched
    const trail = [];
    const pump0 = s.pump;
    s.pump = (m) => { pump0(m); trail.push(zOf(s)); };
    const count = (z) => z.b.filter((v) => v !== 0 && (v & 7) === kind).length;
    const bot = sbBot(2, 4301);
    let blk = s.blocks[s.blocks.length - 1];
    const zBefore = board(s);
    const reads = [], saved = [];
    for (let i = 0; i < BREATH_MOVES; i++) {
      playMove(s, ...bot.decide(blk));
      blk = s.settle();
      if (!blk) break;
      reads.push(s.q.breath); saved.push(decodeSaved(E.saves()).breath);
      s.wait(2);
      if (s.q.breath > 0) shot(s, String(s.q.breath), 141, 27, MIST, 'the indicator after move ' + (i + 1));
    }
    ok(reads.join() === [2, 1, 0].join() && saved.join() === reads.join(), 'helpers: the count reads 2, 1, 0 after the three moves and the kept board agrees: ' + reads.join() + ' / ' + saved.join());
    let rose = 0;
    for (let i = 1; i < trail.length; i++) if (count(trail[i]) > count(trail[i - 1])) rose++;
    ok(trail.length > 100 && rose === 0 && count(trail[0]) <= count(zBefore), 'helpers: no piece of the picked kind enters the board during the three moves (' + trail.length + ' ticks watched, ' + rose + ' rises)');
    const zAfter = board(s);
    ok(s.stirs === 0 && zAfter.fresh - zBefore.fresh > 0 && zAfter.brnd - zBefore.brnd === zAfter.fresh - zBefore.fresh, 'helpers: one PRNG draw per refilled cell: ' + (zAfter.brnd - zBefore.brnd) + ' draws, ' + (zAfter.fresh - zBefore.fresh) + ' refills, ' + s.stirs + ' stirs');
    const idle3 = Array.from(E.fb());
    const regionSame = (a, b) => { for (let y = 26; y <= 35; y++) for (let x = 129; x <= 146; x++) if (a[y * 160 + x] !== b[y * 160 + x]) return false; return true; };
    ok(regionSame(idle3, idle0), 'helpers: the indicator is gone after the third move');
    // the kind comes back after the breath
    let back = 0;
    const tail = [];
    s.pump = (m) => { pump0(m); tail.push(zOf(s)); };
    for (let i = 0; i < 4; i++) { blk = s.blocks[s.blocks.length - 1]; const m = bot.decide(blk); if (!m) break; playMove(s, ...m); if (!s.settle()) break; }
    for (let i = 1; i < tail.length; i++) if (count(tail[i]) > count(tail[i - 1])) back++;
    ok(back > 0, 'helpers: after the breath the kind is drawn again (' + back + ' rises in ' + tail.length + ' ticks)');
  }
  // the same first move without the helper draws one PRNG number per refill too, and the kind comes back
  {
    const s = start([0, 0, 0], '');
    const bot = sbBot(2, 4301);
    const first = s.blocks[s.blocks.length - 1];
    const kind = decodeBoard(first, 5).b[firstTreat(first)];
    const count = (z) => z.b.filter((v) => v !== 0 && (v & 7) === kind).length;
    const trail = [];
    const pump0 = s.pump;
    s.pump = (m) => { pump0(m); trail.push(zOf(s)); };
    const zBefore = board(s);
    let blk = first, rose = 0;
    for (let i = 0; i < BREATH_MOVES; i++) { playMove(s, ...bot.decide(blk)); blk = s.settle(); if (!blk) break; }
    for (let i = 1; i < trail.length; i++) if (count(trail[i]) > count(trail[i - 1])) rose++;
    const zAfter = board(s);
    ok(rose > 0 && s.stirs === 0 && zAfter.brnd - zBefore.brnd === zAfter.fresh - zBefore.fresh, 'helpers: without the helper the same moves do bring the kind back (' + rose + ' rises) and draw once per refill: ' + (zAfter.brnd - zBefore.brnd) + ' draws, ' + (zAfter.fresh - zBefore.fresh) + ' refills');
  }

  // a refill that must dodge a run never lands on the picked kind: cells 25 and 26 hold kind 5, so a 5 at cell 27 would make a run and the dodge turns it to the next kind, which is kind 1
  {
    const put = '    g_breath_moves = 3;\n    g_breath_kind = 1;\n    bd[25] = 5 as u8;\n    bd[26] = 5 as u8;\n    bd[27] = 0 as u8;\n    let mut seen: i64 = 0;\n    for (let mut i: i64 = 0; i < 60; i += 1) { seen = seen | (1 << random_kind_at(27)); }\n    trace("U");\n    tracen(seen);\n    g_breath_moves = 0;\n    g_breath_kind = 0;\n';
    const s = start([0, 0, 0], put);
    const at = s.notes.indexOf('U');
    const seen = at >= 0 ? +s.notes[at + 1] : -1;
    ok(at >= 0 && seen > 0 && (seen & ~0b11100) === 0, 'helpers: sixty refills at a cell whose kind 5 would make a run draw only kinds 2, 3 and 4 while kind 1 is held back: ' + (seen >= 0 ? seen.toString(2) : 'no trace'));
  }

  // Parcels: a helper now and then, never more than 9, the same on every load
  {
    // index 0 is no Parcel at all, so a lookup that is one off lands on the wrong end
    const table100 = SOURCE.replace(/^const WRAP_BOOSTER: i64\[5\] = \[[^\]]*\];/m, 'const WRAP_BOOSTER: i64[5] = [0, 100, 100, 100, 100];');
    const table0 = SOURCE.replace(/^const WRAP_BOOSTER: i64\[5\] = \[[^\]]*\];/m, 'const WRAP_BOOSTER: i64[5] = [100, 0, 0, 0, 0];');
    ok(table100 !== SOURCE && table0 !== SOURCE && WRAP_BOOSTER.join() === '0,10,20,40,100', 'helpers: WRAP_BOOSTER is 0, 10, 20, 40, 100: ' + WRAP_BOOSTER.join());
    const open = (src, h, seed, wrap) => {
      const w = sbFixture(2, {});
      w[19] = wrap + 100 * 8; w[22] = slot22(h); w[63] = mainSum(w);
      const s = sbSession(E, withQ(patched(src, { BOT_TRACE: 1 })), seed, w);
      s.wait(29); s.pump(BTN.START); s.wait(LANE_A_GUARD + 4); s.pump(BTN.UP); s.wait(30);
      ok(s.q.mode === 5, 'helpers: UP on the lane opens the mantel, mode ' + s.q.mode);
      for (let t = 0; t < 3; t++) { s.pump(BTN.A); s.wait(2); }
      s.wait(110);
      ok(((E.saves()[25] >> 5) & 1048575) === 1, 'helpers: the Parcel of wrap ' + wrap + ' was opened, serial ' + ((E.saves()[25] >> 5) & 1048575) + ' mode ' + s.q.mode);
      return s;
    };
    const a = open(table100, [0, 0, 0], 4400, 1);
    const got = E.saves()[22];
    const counts = [got & 31, (got >> 5) & 31, (got >> 10) & 31];
    const which = counts.findIndex((n) => n === 1);
    ok(counts.reduce((x, y) => x + y, 0) === 1 && which >= 0, 'helpers: a Parcel with the helper roll at 100 gains exactly one helper: ' + counts.join());
    shot(a, '+1 ' + NAMES[which], 22, 128, GLOW, 'the opened Parcel names the helper');
    shot(a, 'A: CLOSE', 120, 128, MIST, 'A: CLOSE moved to the right');
    const withHelper = Array.from(E.fb());
    const icon = new Set();
    for (let y = 127; y < 135; y++) for (let x = 12; x < 20; x++) icon.add(withHelper[y * 160 + x]);
    ok(icon.size >= 2, 'helpers: the helper\'s icon is drawn at (12, 127)');
    const b = open(table100, [0, 0, 0], 4411, 1);
    ok(E.saves()[22] === got, 'helpers: the same Parcel on another PRNG seed holds the same helper: ' + E.saves()[22] + ' vs ' + got);
    const c = open(table100, [BOOST_MAX, BOOST_MAX, BOOST_MAX], 4422, 3);
    ok(E.saves()[22] === slot22([BOOST_MAX, BOOST_MAX, BOOST_MAX]), 'helpers: at 9 a helper stays at 9: ' + E.saves()[22]);
    const none = open(table0, [0, 0, 0], 4433, 1);
    ok(E.saves()[22] === 0, 'helpers: with the roll at 0 no helper comes');
    shot(none, '+1', 22, 128, GLOW, 'no helper line');
    shot(none, 'A: CLOSE', 120, 128, MIST, 'A: CLOSE stays at the right');
    const noneFrame = shots.splice(shots.length - 2, 2);
    const noHelper = overlay(E, noneFrame[0].frame, '+1', 22, 128, GLOW);
    ok(noHelper.lit > 0 && noHelper.bad > 0, 'helpers: a Parcel with no helper has no +1 line');
    shots.push(noneFrame[1]);
  }

  for (const sh of shots) {
    const r = overlay(E, sh.frame, sh.text, sh.x, sh.y, sh.colour);
    ok(r.lit > 0 && r.bad === 0, 'helpers: ' + sh.label + ': ' + r.bad + ' of ' + r.lit + ' pixels differ');
  }
  note('helpers: the panel and its reasons, WARM MILK, KETTLE, HEARTH BREATH over three moves, the Parcels and a resume');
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

async function hashesOnly(E) {
  const r = await play(E, patched(SOURCE, { BOT_TRACE: 1, START_HOUSE: 6 }), HASH_RUN);
  ok(r.fails.length === 0, 'hash run: ' + r.fails.join(' | '));
  note('frame hashes ' + JSON.stringify(r.fnv));
  await wishes(E, true);
  console.log(failures ? 'warmlings_test: FAIL (' + failures + ' failures)' : 'warmlings_test: PASS');
  process.exit(failures ? 1 : 0);
}

// ---- 6.3: the win table (not part of the default run) ----
// per house and policy: wins with a 95% interval, the share of the house's moves a won house used, Glints, score percentiles of the wins
const wilson = (k, n) => {
  if (!n) return [0, 0];
  const z = 1.96, p = k / n, d = 1 + z * z / n, mid = (p + z * z / (2 * n)) / d, half = z * Math.sqrt(p * (1 - p) / n + z * z / (4 * n * n)) / d;
  return [Math.round(100 * (mid - half)), Math.round(100 * (mid + half))];
};
const meanCi = (xs) => {
  if (!xs.length) return [0, 0];
  const m = xs.reduce((a, b) => a + b, 0) / xs.length;
  const sd = Math.sqrt(xs.reduce((a, b) => a + (b - m) * (b - m), 0) / Math.max(1, xs.length - 1));
  return [Math.round(100 * m), Math.round(196 * sd / Math.sqrt(xs.length))];
};
async function tune(E) {
  const fast = { SWAP_T: 1, POP_T: 1, RISE_MAX: 96, HINT_IDLE: 0 };
  const policies = args.indexOf('--policies') >= 0 ? args[args.indexOf('--policies') + 1].split(',') : ['greedy', 'goal', 'stall', 'random'];
  const share2 = {};
  for (let h = 0; h < HOUSE_COUNT; h++) {
    if (ONLY ? !ONLY.includes(h) : (RAW && h !== 0 && h !== 1 && h !== 6)) continue;
    for (const policy of policies) {
      let wins = 0, n = 0;
      const g = [0, 0, 0, 0], scores = [], used = [], won = [], left = [];
      for (let s = 0; s < TUNE_SEEDS; s++) {
        let src = patched(SOURCE, Object.assign({ BOT_TRACE: 1, START_HOUSE: h }, fast, FIRST_PLAY ? { TIPS: 1 } : {}));
        const tipHere = FIRST_PLAY ? tipTable('TIP_HOUSE').findIndex((x) => Number(x) === h) : -1;
        if (FIRST_PLAY && tipHere >= 0 && TIP_SEED_OVERRIDE[tipHere] !== undefined) src = src.replace(/^const TIP_SEED: i64\[(\d+)\] = \[([^\]]*)\];/m, (m0, size, list) => 'const TIP_SEED: i64[' + size + '] = [' + list.split(',').map((x, i) => i === tipHere ? TIP_SEED_OVERRIDE[tipHere] : x.trim()).join(', ') + '];');
        if (RAW) src = src.replace(/^const LV_GOAL_A: i64\[10\] = .*$/m, 'const LV_GOAL_A: i64[10] = [199999, 199999, 199999, 199999, 199999, 199999, 199999, 199999, 199999, 199999];').replace(/^const LV_GOAL_B: i64\[10\] = .*$/m, 'const LV_GOAL_B: i64[10] = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0];');
        const r = await play(E, src, { seed: 1000 + s * 7 + h, botSeed: 31 + s, ticks: 4000, badPct: 0, policy, house: h, stopAfterEnds: 1, followTip: FIRST_PLAY });
        if (r.ends.length) {
          const e = r.ends[0]; n++; scores.push(e.score);
          if (e.won) { wins++; g[e.glints]++; used.push(1 - e.movesLeft / MOVES[h]); won.push(e.score); left.push(e.movesLeft); }
        }
      }
      const at = (xs, p) => { const v = xs.slice().sort((a, b) => a - b); return v.length ? v[Math.min(v.length - 1, Math.floor(v.length * p))] : 0; };
      if (RAW) { console.log('house ' + (h + 1) + ' ' + policy + ' score p10/p25/p50/p75/p90 ' + [0.1, 0.25, 0.5, 0.75, 0.9].map((p) => at(scores, p)).join('/')); continue; }
      const [lo, hi] = wilson(wins, n), [mu, ci] = meanCi(used);
      const two = wins ? Math.round(100 * (g[2] + g[3]) / wins) : 0;
      share2[h + ':' + policy] = two;
      console.log('house ' + (h + 1) + ' ' + policy + ': wins ' + wins + '/' + n + ' (' + Math.round(100 * wins / Math.max(1, n)) + '%, ' + lo + '-' + hi + ') moves used ' + mu + '% +-' + ci +
        ' | glints 1/2/3 ' + g[1] + '/' + g[2] + '/' + g[3] + ' (2+ ' + two + '%, 3 ' + (wins ? Math.round(100 * g[3] / wins) : 0) + '%) | won moves left p50/p85 ' + at(left, 0.5) + '/' + at(left, 0.85) + ', score p50 ' + at(won, 0.5));
    }
    if (policies.includes('goal') && policies.includes('greedy') && !RAW) {
      const goal = share2[h + ':goal'], greedy = share2[h + ':greedy'];
      const shares = 'glints: house ' + (h + 1) + ' the goal-reading player earns 2+ Glints as often as the greedy one (' + goal + '% against ' + greedy + '%)';
      if (TUNE_SEEDS < MIN_GLINT_SEEDS) note(shares + ', not checked below ' + MIN_GLINT_SEEDS + ' seeds');
      else ok(goal >= greedy, shares);
    }
  }
  console.log(failures ? 'warmlings_test --tune: ' + failures + ' checks failed' : (TUNE_SEEDS < MIN_GLINT_SEEDS ? 'warmlings_test --tune: glint checks need ' + MIN_GLINT_SEEDS + ' seeds' : 'warmlings_test --tune: glint checks passed'));
}

main().catch((e) => { console.log('ERR ' + (e && e.stack || e)); process.exit(1); });
