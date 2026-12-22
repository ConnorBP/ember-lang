'use strict';
// glacier_slide_test.cjs <repo root> <module.js>
// GLACIER SLIDE (market/carts/glacier_slide/cart.ember): the level data and the real cart, checked against each other.
//   1. model: a JS port of the cart's slide rules (ice, walls, drifts, thin ice, holes, gems, gusts, portals, ice
//      blocks) and a BFS over (player, whole grid). LV/PAR/stage_name are read straight out of the committed
//      cart.ember, so these are the bytes that ship. Every stage must be solvable, PAR must equal the BFS optimum,
//      no reachable slide may loop, stages 1-8 must equal the 1.0.0 constants (saves and goldens stay valid), no two
//      stages may be flips of each other, the first stage of each new tile class must use only that class and have
//      no dead ends, and the names must be unique, short and upper case.
//   2. replay: every BFS-optimal solution is played through the committed console module with real button masks.
//      Every stage must clear at par (final mode SUMMIT, every stage a par star).
//   3. fuzz: seeded random presses on every stage; after every press the cart's mode, position, gem count and grid
//      rows must equal the model (deaths are followed through the reload, a win must show CLEARED/SUMMIT).
//   4. negative control: the same fuzz against a cart with a gust direction swapped must fail.
const fs = require('fs');
const path = require('path');

const root = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const modulePath = path.resolve(process.argv[3] || path.join(root, 'web/console/ember_console.js'));
const cartPath = path.join(root, 'market/carts/glacier_slide/cart.ember');
const cart = fs.readFileSync(cartPath, 'utf8');

const failures = [];
const check = (ok, what) => { if (!ok) { failures.push(what); console.log('  FAIL ' + what); } };

const W = 10, H = 8;
const ICE = 0, WALL = 1, DRIFT = 2, BEACON = 3, GEM = 4, THIN = 5, HOLE = 6, START = 7, BLOCK = 12, PORTAL = 13;
const DIRS = [[-1, 0], [1, 0], [0, -1], [0, 1]]; // button bits 0=L 1=R 2=U 3=D
const DNAME = 'LRUD';
const STEP_CAP = 2000;
const inb = (x, y) => x >= 0 && x < W && y >= 0 && y < H;

// ---------------- the model ----------------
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
// returns {kind: bump|kick|stop|win|dead|loop, g, x, y, steps}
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
    if (steps > STEP_CAP) return { kind: 'loop', g, x: gx, y: gy, steps };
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
function solve(g0, sx, sy) {
  const start = skey(sx, sy, g0);
  const info = new Map([[start, { x: sx, y: sy, g: g0, dist: 0, parent: null, d: -1 }]]);
  let queue = [start];
  let head = 0;
  let par = null, pathStr = null, loops = 0;
  const wins = [];
  const preds = new Map();
  while (head < queue.length) {
    const sk = queue[head++];
    const s = info.get(sk);
    for (let d = 0; d < 4; d++) {
      const r = move(s.g, s.x, s.y, d);
      if (r.kind === 'bump' || r.kind === 'dead') continue;
      if (r.kind === 'loop') { loops++; continue; }
      if (r.kind === 'win') {
        wins.push(sk);
        if (par === null) {
          par = s.dist + 1;
          let p = [DNAME[d]];
          for (let k = sk; info.get(k).parent !== null; k = info.get(k).parent) p.push(DNAME[info.get(k).d]);
          pathStr = p.reverse().join('');
        }
        continue;
      }
      const nk = skey(r.x, r.y, r.g);
      if (!preds.has(nk)) preds.set(nk, []);
      preds.get(nk).push(sk);
      if (!info.has(nk)) { info.set(nk, { x: r.x, y: r.y, g: r.g, dist: s.dist + 1, parent: sk, d }); queue.push(nk); }
    }
  }
  let traps = null;
  if (par !== null) {
    const good = new Set();
    const stack = wins.slice();
    while (stack.length) { const k = stack.pop(); if (good.has(k)) continue; good.add(k); for (const p of preds.get(k) || []) stack.push(p); }
    traps = info.size - good.size;
  }
  return { states: info.size, par, path: pathStr, loops, traps };
}

// ---------------- reading the cart ----------------
function arr(name) {
  const m = new RegExp('const\\s+' + name + '\\s*:\\s*i64\\s*\\[(\\d+)\\]\\s*=\\s*\\[([^\\]]*)\\]').exec(cart);
  if (!m) throw new Error('no const ' + name);
  const v = m[2].split(',').map((s) => s.trim()).filter((s) => s.length).map(Number);
  if (v.length !== Number(m[1])) throw new Error(name + ' length mismatch');
  return v;
}
const PAR = arr('PAR'), LV = arr('LV');
const NS = Number(/const\s+NS\s*:\s*i64\s*=\s*(\d+)/.exec(cart)[1]);
const names = [];
{
  const m = /fn\s+stage_name\s*\([^)]*\)\s*\{([\s\S]*?)\n\}/.exec(cart);
  const body = m[1];
  for (const [, k, v] of body.matchAll(/case\s+(\d+)\s*:\s*text\("([^"]*)"\)/g)) names[Number(k)] = v;
  const d = /default\s*:\s*text\("([^"]*)"\)/.exec(body);
  names[NS - 1] = d ? d[1] : undefined;
}
const stages = [];
for (let k = 0; k < NS; k++) {
  const cells = [];
  for (let y = 0; y < H; y++) {
    const row = LV[k * H + y];
    check(row < 2 ** (W * 4), 'stage ' + (k + 1) + ' row ' + y + ' uses bits past x=9');
    for (let x = 0; x < W; x++) cells.push(Math.floor(row / 16 ** x) % 16);
  }
  stages.push(cells);
}
function startOf(k) {
  const g = stages[k].slice();
  const i = g.indexOf(START);
  if (i >= 0) { g[i] = ICE; return { g, x: i % W, y: Math.floor(i / W) }; }
  return { g, x: 0, y: k === 3 ? 1 : 0 }; // the 1.0 cart starts stage 4 at (0,1)
}

// ---------------- 1. level data ----------------
const SHIPPED_PAR = [4, 6, 9, 9, 8, 11, 14, 15];
const SHIPPED_LV = [
  0x100000, 0, 0x100, 0x10000000, 0x10000, 0x100000010, 0x100000, 0x3000100,
  0x1000000, 0x400000, 0x10, 0x10000000, 0x10000, 0x400, 0x100000, 0x30000010,
  0x1000000000, 0x4001000, 0x200000, 0x10000010, 0x10000, 0x40000200, 0x100000, 0x3001,
  0x1000400010, 0x100000, 0x100002000, 0x4000001, 0x10000, 0x2000040, 0x1000010000, 0x10000300,
  0x10005000, 0x10000, 0x1004050010, 0x200000, 0x10500400, 0x200, 0x1005000, 0x3000100,
  0x40010000, 0x10000600, 0x20000, 0x60040010, 0x100000, 0x40000200, 0x10000, 0x30000060,
  0x4001005000, 0x10000, 0x100050020, 0x4006000, 0x200500001, 0x100400, 0x10060000, 0x3000010,
  0x4001050000, 0x2000010, 0x100500400, 0x400006000, 0x50010020, 0x600000, 0x20004010, 0x10300000];

console.log('glacier_slide_test: ' + NS + ' stages');
check(PAR.length === NS && LV.length === NS * H, 'PAR/LV lengths must match NS');
check(NS >= 8, 'NS');
check(JSON.stringify(LV.slice(0, 64)) === JSON.stringify(SHIPPED_LV) && JSON.stringify(PAR.slice(0, 8)) === JSON.stringify(SHIPPED_PAR),
  'stages 1-8 differ from the 1.0.0 LV/PAR constants');

const solved = [];
for (let k = 0; k < NS; k++) {
  const c = stages[k], tag = 'stage ' + (k + 1) + ' ' + names[k];
  check(c.filter((v) => v === BEACON).length === 1, tag + ': needs exactly one beacon');
  check(c.filter((v) => v === START).length <= 1, tag + ': more than one start marker');
  const np = c.filter((v) => v === PORTAL).length;
  check(np === 0 || np === 2, tag + ': portal count ' + np);
  check(c.every((v) => v <= PORTAL), tag + ': unknown tile');
  const s = startOf(k);
  const sc = s.g[s.y * W + s.x];
  check(sc === ICE, tag + ': bad start cell');
  const r = solve(s.g, s.x, s.y);
  solved.push(r);
  check(r.loops === 0, tag + ': reachable infinite slide');
  check(r.par !== null, tag + ': UNSOLVABLE');
  check(r.par === PAR[k], tag + ': PAR ' + PAR[k] + ' != BFS optimum ' + r.par);
  if (process.env.GLACIER_VERBOSE) console.log(String(k + 1).padStart(2) + ' ' + String(names[k]).padEnd(14) + ' par=' + PAR[k] + ' states=' + r.states + ' traps=' + r.traps + ' ' + r.path);
}
// no flip duplicates
{
  const FH = { 8: 9, 9: 8 }, FV = { 10: 11, 11: 10 };
  const syms = (c) => {
    const g = c.map((v) => (v === START ? 0 : v));
    const at = (x, y) => g[y * W + x];
    const mk = (fx, fy) => {
      const o = [];
      for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
        let v = at(fx ? W - 1 - x : x, fy ? H - 1 - y : y);
        if (fx) v = FH[v] !== undefined ? FH[v] : v;
        if (fy) v = FV[v] !== undefined ? FV[v] : v;
        o.push(v);
      }
      return o.join(',');
    };
    return [mk(0, 0), mk(1, 0), mk(0, 1), mk(1, 1)];
  };
  const seen = new Map();
  stages.forEach((c, k) => {
    const sy = syms(c);
    for (const s of sy) if (seen.has(s)) { check(false, 'stage ' + (k + 1) + ' duplicates stage ' + (seen.get(s) + 1) + ' up to a flip'); break; }
    seen.set(sy[0], k);
  });
}
// tutorial-first: the first stage with gusts / portals / blocks uses only that class and has no dead ends
{
  const classes = { gust: (v) => v >= 8 && v <= 11, portal: (v) => v === PORTAL, block: (v) => v === BLOCK };
  const first = {};
  stages.forEach((c, k) => {
    for (const [cn, f] of Object.entries(classes)) {
      if (first[cn] === undefined && c.some(f)) {
        first[cn] = k;
        const others = Object.entries(classes).filter(([o, of]) => o !== cn && c.some(of)).map(([o]) => o);
        check(others.length === 0, 'stage ' + (k + 1) + ' introduces ' + cn + ' together with ' + others.join(','));
        check(solved[k].traps === 0, 'stage ' + (k + 1) + ' (first ' + cn + ' stage) has states with no way to win');
      }
    }
  });
}
// names
{
  check(names.length === NS && names.every((n) => typeof n === 'string'), 'stage_name must name every stage (' + names.length + ' of ' + NS + ')');
  check(new Set(names).size === names.length, 'stage names are not unique');
  names.forEach((n, k) => check(/^[A-Z ]{1,13}$/.test(n || ''), 'stage ' + (k + 1) + ' name ' + JSON.stringify(n) + ': want 1..13 chars of A-Z and space'));
}

// ---------------- the real cart in the committed console module ----------------
const L = 1, R = 2, U = 4, D = 8, B = 32, ST = 64, SEL = 128;
const FIELDS = ['m', 'lv', 'gx', 'gy', 'gm', 'stc', 'hi', 'sc', 'cur', 'op'];
function instrument(src) {
  const head = '@on_tick\nfn tick(){';
  if (src.indexOf(head) < 0 || src.indexOf(head) !== src.lastIndexOf(head)) throw new Error('cannot find @on_tick fn tick()');
  const trace = FIELDS.map((f) => 'tracen(' + f + ');').join('') + Array.from({ length: H }, (_, i) => 'tracen(bd[' + i + ']);').join('');
  return src.replace(head, 'fn gl_inner(){') + '\n@on_tick\nfn tick(){ gl_inner(); ' + trace + ' }\n';
}

async function openConsole(src) {
  const M = await require(modulePath)();
  const enc = new TextEncoder();
  const saves = () => M._ec_saves() >> 2;
  const api = {
    s: null,
    start(preset) {
      const p = saves();
      for (let i = 0; i < M._ec_save_count(); i++) M.HEAP32[p + i] = 0;
      (preset || []).forEach((v, i) => { M.HEAP32[p + i] = v; });
      M._ec_set_limits(50000000, 50000000, 256);
      M._ec_set_seed(1);
      M._ec_log_clear();
      const bytes = enc.encode(instrument(src));
      const bp = M._ec_src_buffer(bytes.length);
      if (!bp) throw new Error('source too large');
      M.HEAPU8.set(bytes, bp);
      const rc = M._ec_load(bytes.length, 1);
      const diag = M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len());
      if (rc !== 0) throw new Error('load failed rc ' + rc + ': ' + diag);
      const errs = diag.split('\n').filter((row) => row && !row.startsWith('warn'));
      if (errs.length) throw new Error('diag records: ' + errs.join(' | '));
      M._ec_log_clear();
    },
    peak: 0,
    save(i) { return M.HEAP32[saves() + i]; },
    tick(mask) {
      const rc = M._ec_tick(mask);
      const u = M._ec_stat(1);
      if (u > api.peak) api.peak = u;
      if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
      const v = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len()).split('\n').filter((s) => s.length).map(Number);
      M._ec_log_clear();
      if (v.length !== FIELDS.length + H) throw new Error('bad trace length ' + v.length);
      const s = {};
      FIELDS.forEach((f, i) => { s[f] = v[i]; });
      s.bd = v.slice(FIELDS.length);
      api.s = s;
      return s;
    },
    wait(n) { for (let i = 0; i < n; i++) api.tick(0); },
    tap(mask) { api.tick(mask); api.tick(0); },
  };
  return api;
}
const M_TITLE = 0, M_PLAY = 1, M_CLEARED = 2, M_SUMMIT = 3, M_SELECT = 4;
const ALL_OPEN = [0, NS, 0, 0];
const encodeRows = (g) => {
  const rows = [];
  for (let y = 0; y < H; y++) { let v = 0; for (let x = 0; x < W; x++) v += g[y * W + x] * 16 ** x; rows.push(v); }
  return rows;
};

// tiny seeded PRNG
function mulberry(a) { return () => { a = (a + 0x6D2B79F5) | 0; let t = Math.imul(a ^ (a >>> 15), 1 | a); t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t; return ((t ^ (t >>> 14)) >>> 0) / 4294967296; }; }

// plays one random run on stage k (reached through the select screen, all stages open); returns the first mismatch or null
function fuzzOne(C, k, seed, nmoves) {
  C.start(ALL_OPEN);
  C.wait(30); C.tap(ST); C.wait(12);
  if (C.s.m !== M_SELECT || C.s.cur !== NS - 1) return 'select screen not open on the continue stage (m=' + C.s.m + ' cur=' + C.s.cur + ')';
  for (let i = 0; i < NS - 1 - k; i++) C.tap(L);
  if (C.s.cur !== k) return 'cursor on ' + C.s.cur + ', wanted ' + k;
  C.tap(ST); C.wait(12);
  if (C.s.lv !== k || C.s.m !== M_PLAY) return 'could not reach stage ' + (k + 1) + ' (lv=' + C.s.lv + ' m=' + C.s.m + ')';
  const rng = mulberry(k * 1000 + seed);
  const s0 = startOf(k);
  let g = s0.g, x = s0.x, y = s0.y;
  for (let i = 0; i < nmoves; i++) {
    const d = Math.floor(rng() * 4);
    const r = move(g, x, y, d);
    C.tap(1 << d);
    C.wait(3 * r.steps + 8);
    const s = C.s;
    if (r.kind === 'win') {
      const want = k === NS - 1 ? M_SUMMIT : M_CLEARED;
      return s.m === want ? null : 'move ' + (i + 1) + ': win expected m=' + want + ' got ' + s.m;
    }
    if (r.kind === 'dead') { C.wait(30); g = s0.g; x = s0.x; y = s0.y; }
    else { g = r.g; x = r.x; y = r.y; }
    if (r.kind !== 'dead') {
      const rows = encodeRows(g);
      if (s.m !== M_PLAY || s.gx !== x || s.gy !== y || s.gm !== g.filter((v) => v === GEM).length || rows.some((v, j) => v !== s.bd[j])) {
        return 'move ' + (i + 1) + ' ' + DNAME[d] + ': cart m=' + s.m + ' at ' + s.gx + ',' + s.gy + ' gm=' + s.gm + ' bd=' + s.bd.join(',') +
          ' / model at ' + x + ',' + y + ' bd=' + rows.join(',');
      }
    } else if (C.s.m !== M_PLAY || C.s.gx !== s0.x || C.s.gy !== s0.y) {
      return 'move ' + (i + 1) + ': death did not reload the stage (m=' + C.s.m + ')';
    }
  }
  return null;
}

(async () => {
  const C = await openConsole(cart);

  // 2. replay every BFS-optimal solution at par, from a fresh save: title, select (cursor on stage 1), stage 1...
  C.start();
  C.wait(30); C.tap(ST); C.wait(12);
  check(C.s.m === M_SELECT && C.s.cur === 0 && C.s.op === 1, 'fresh save: select screen m=' + C.s.m + ' cur=' + C.s.cur + ' op=' + C.s.op);
  C.tap(R); C.tap(D); C.tap(U); C.tap(L);
  check(C.s.cur === 0, 'fresh save: the cursor moved onto a locked stage (cur=' + C.s.cur + ')');
  C.tap(ST); C.wait(12);
  for (let k = 0; k < NS; k++) {
    const s0 = startOf(k);
    check(C.s.m === M_PLAY && C.s.lv === k, 'replay: expected to be playing stage ' + (k + 1) + ' (m=' + C.s.m + ' lv=' + C.s.lv + ')');
    let g = s0.g, x = s0.x, y = s0.y, last = null;
    for (const ch of solved[k].path) {
      const d = DNAME.indexOf(ch);
      const r = move(g, x, y, d);
      C.tap(1 << d);
      C.wait(3 * r.steps + 8);
      g = r.g; x = r.x; y = r.y; last = r;
    }
    check(C.s.m === (k === NS - 1 ? M_SUMMIT : M_CLEARED), 'replay stage ' + (k + 1) + ' ' + names[k] + ': not cleared (m=' + C.s.m + ')');
    check(C.s.stc === k + 1, 'replay stage ' + (k + 1) + ': not cleared at par (stc=' + C.s.stc + ')');
    if (k < NS - 1) { C.wait(30); C.tap(ST); C.wait(12); }
  }
  check(C.s.m === M_SUMMIT && C.s.lv === NS - 1 && C.s.stc === NS, 'replay: final state m=' + C.s.m + ' lv=' + C.s.lv + ' stc=' + C.s.stc);
  check(C.save(0) === C.s.sc && C.s.sc > 0, 'replay: save slot 0 (best score) is ' + C.save(0) + ', score ' + C.s.sc);
  check(C.save(1) === NS && C.save(2) === (1 << 20) - 1 && C.save(3) === (1 << 20) - 1,
    'replay: save slots 1-3 are ' + [C.save(1), C.save(2), C.save(3)] + ', want ' + [NS, (1 << 20) - 1, (1 << 20) - 1]);
  check(C.s.op === NS, 'replay: op ' + C.s.op);
  // SUMMIT: START opens the select screen on the last stage, B goes to the title, START again to select
  C.wait(40); C.tap(ST); C.wait(4);
  check(C.s.m === M_SELECT && C.s.cur === NS - 1, 'summit START: m=' + C.s.m + ' cur=' + C.s.cur);
  C.tap(D); C.tap(R);
  check(C.s.cur === NS - 1, 'select: cursor passed the last open stage (cur=' + C.s.cur + ')');
  C.tap(U); C.tap(U); C.tap(U); C.tap(U); C.tap(U); C.tap(U);
  check(C.s.cur === 7, 'select: U x6 from stage 40 should stop on stage 8 (cur=' + C.s.cur + ')');
  C.tap(B);
  check(C.s.m === M_TITLE, 'select B: m=' + C.s.m);
  // the saves persist: a reboot with them opens on the last stage
  const keep = [C.save(0), C.save(1), C.save(2), C.save(3)];
  C.start(keep);
  C.wait(30); C.tap(ST); C.wait(12);
  check(C.s.m === M_SELECT && C.s.cur === NS - 1 && C.s.op === NS, 'reload: select m=' + C.s.m + ' cur=' + C.s.cur + ' op=' + C.s.op);

  // 2b. SEL while playing opens the select screen on the current stage
  C.start(ALL_OPEN);
  C.wait(30); C.tap(ST); C.wait(12); for (let i = 0; i < NS - 1 - 4; i++) C.tap(L); C.tap(ST); C.wait(12);
  check(C.s.m === M_PLAY && C.s.lv === 4, 'select: expected to play stage 5 (m=' + C.s.m + ' lv=' + C.s.lv + ')');
  C.tap(SEL);
  check(C.s.m === M_SELECT && C.s.cur === 4, 'play SEL: m=' + C.s.m + ' cur=' + C.s.cur);
  C.tap(B); check(C.s.m === M_PLAY && C.s.lv === 4, 'select B from play resumes the stage (m=' + C.s.m + ' lv=' + C.s.lv + ')');
  // moves and score survive a SEL + A on the same stage
  C.tap(R); C.wait(40);
  const gx0 = C.s.gx, gy0 = C.s.gy;
  C.tap(SEL); C.wait(4); C.tap(ST); C.wait(12);
  check(C.s.m === M_PLAY && C.s.lv === 4 && (gx0 !== startOf(4).x || gy0 !== startOf(4).y) && C.s.gx === gx0 && C.s.gy === gy0, 'SEL + A on the same stage resumes in place (m=' + C.s.m + ' at ' + C.s.gx + ',' + C.s.gy + ' want ' + gx0 + ',' + gy0 + ')');
  C.tap(SEL); C.wait(4); C.tap(L); C.tap(ST); C.wait(12);
  check(C.s.m === M_PLAY && C.s.lv === 3, 'SEL + another stage restarts there (lv=' + C.s.lv + ')');
  C.start(ALL_OPEN); C.wait(30); C.tap(ST); C.wait(12); C.tap(B); check(C.s.m === M_TITLE, 'select B from the title flow returns to the title (m=' + C.s.m + ')');

  // 2c. a 1.0.0 save (best score only): it opens stages 1-8 (slot 1 = 8), continue is stage 8, and clearing stage 1 at par keeps slot 0
  C.start([1485, 0, 0, 0]);
  C.wait(30); C.tap(ST); C.wait(12);
  check(C.s.m === M_SELECT && C.s.cur === 7 && C.s.op === 8, 'old save: select m=' + C.s.m + ' cur=' + C.s.cur + ' op=' + C.s.op);
  check(C.save(1) === 8, 'old save: migration saved slot 1 = ' + C.save(1));
  for (let i = 0; i < 7; i++) C.tap(L);
  check(C.s.cur === 0, 'old save: cursor back on stage 1 (cur=' + C.s.cur + ')');
  C.tap(ST); C.wait(12);
  {
    const s0 = startOf(0);
    let g = s0.g, x = s0.x, y = s0.y;
    for (const ch of solved[0].path) {
      const d = DNAME.indexOf(ch);
      const r = move(g, x, y, d);
      C.tap(1 << d); C.wait(3 * r.steps + 8);
      g = r.g; x = r.x; y = r.y;
    }
  }
  check(C.s.m === M_CLEARED && C.s.stc === 1, 'old save: stage 1 not cleared at par (m=' + C.s.m + ')');
  check(JSON.stringify([0, 1, 2, 3].map((i) => C.save(i))) === JSON.stringify([1485, 8, 1, 0]),
    'old save: slots are ' + [0, 1, 2, 3].map((i) => C.save(i)) + ', want 1485,8,1,0');

  // 3. differential fuzz, every stage
  let fuzzFails = 0;
  for (let k = 0; k < NS; k++) {
    for (let seed = 0; seed < 2; seed++) {
      const bad = fuzzOne(C, k, seed, 30);
      if (bad) { fuzzFails++; check(false, 'fuzz stage ' + (k + 1) + ' ' + names[k] + ' seed ' + seed + ': ' + bad); }
    }
  }

  check(C.peak > 0 && C.peak < 400000, 'work units: peak per tick ' + C.peak + ' (budget 2,000,000; test limit 400,000)');

  // 4. negative control: swap the gust directions in the cart; the fuzz must notice
  const mutated = cart.replace('dx=t==8?-1:(t==9?1:0)', 'dx=t==8?1:(t==9?-1:0)');
  check(mutated !== cart, 'negative control: gust line not found');
  const CN = await openConsole(mutated);
  let caught = 0;
  const gustStage = stages.findIndex((c) => c.some((v) => v >= 8 && v <= 11));
  for (let k = gustStage; k < Math.min(NS, gustStage + 4); k++) for (let seed = 0; seed < 2; seed++) if (fuzzOne(CN, k, seed, 30)) caught++;
  check(caught > 0, 'negative control: a swapped gust direction was not caught by the fuzz');

  if (failures.length) { console.log('glacier_slide_test: FAIL (' + failures.length + ')'); process.exit(1); }
  console.log('glacier_slide_test: PASS');
})().catch((e) => { console.log('glacier_slide_test: ERROR ' + (e && e.stack || e)); process.exit(1); });
