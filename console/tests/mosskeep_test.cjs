'use strict';
// mosskeep_test.cjs <repo root> <module.js>
// MOSSKEEP's second chamber (the Flooded Cloister) played through the console ABI from node, with real inputs.
// The cart source is read from console/carts, so this does not need the module to be rebuilt.
//   1. clear: from a fresh entry, push both blocks onto the plates, take the Solar Lance, light the brazier across
//      the lava with a lance bolt, walk through the brazier gate to the key, open the door and leave east.
//      (A pillar under the brazier gate once made the key unreachable.)
//   2. retry: die after doing all of that; "RETRY CHAMBER" puts the chamber and the player back to how they were on
//      entry: puzzles, gates, key, upgrade, score, max HP, lighting.
//   3. retry after re-entry: progress made on an earlier visit (plates, lance, brazier) is kept, and the lighting
//      comes back exactly as it was when the chamber was entered.
//   4. the Ember Aqueduct (third chamber): its floor switch opens the gate at (11,11), and the shard and heal in the
//      south vault behind it can be reached. (A pillar above that gate once walled the vault off.)
// The test sends commands through save slots 61-63 (the cart reads them with load()), and the instrumented tick
// prints the state with tracen. The only commands that skip play are: start a run, enter a chamber, and die.
const fs = require('fs');
const path = require('path');

const root = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const modulePath = path.resolve(process.argv[3] || path.join(root, 'web/console/ember_console.js'));
const cart = fs.readFileSync(path.join(root, 'console/carts/mosskeep.ember'), 'utf8');

const L = 1, R = 2, U = 4, D = 8, A = 16;
const M_PLAY = 2, M_OVER = 4;
const T_GATE_CL = 6, T_GATE_OP = 7, T_PORTAL = 12, T_UBRAZ = 17, T_SPIKE_CYC = 18;
const S_OP = 61, S_A = 62, S_B = 63, S_TILES = 60;
const OP_START = 1, OP_ENTER = 2, OP_DIE = 5, OP_INVULN = 6;
const RM = ['sw', 'plate', 'brazDone', 'brazMask', 'crack', 'heal', 'stele', 'door', 'key', 'rel', 'upg'];

const failures = [];
const check = (ok, what) => { if (!ok) { failures.push(what); console.log('  FAIL ' + what); } };

function instrument(src) {
  const head = '@on_tick\nfn tick() {';
  if (src.indexOf(head) < 0 || src.indexOf(head) !== src.lastIndexOf(head)) throw new Error('cannot find @on_tick fn tick()');
  const driver = `
global mk_inv: i64 = 0;
fn mk_b(v: bool) -> i64 { return v ? 1 : 0; }
fn mk_drive() {
    let op: i64 = load(${S_OP} as i64);
    let a: i64 = load(${S_A} as i64);
    let b: i64 = load(${S_B} as i64);
    if (op == ${OP_START}) { enter_play_from_intro(); }
    else if (op == ${OP_ENTER}) { enter_room(a, b); }
    else if (op == ${OP_DIE}) { mk_inv = 0; g_inv = 0; g_hp = 1; damage_player(g_px / FP, g_py / FP); }
    else if (op == ${OP_INVULN}) { mk_inv = a; }
    if (mk_inv != 0 && g_mode == M_PLAY) { g_inv = 60; }
}
fn mk_lit_hash(room: i64) -> i64 {
    let base: i64 = room * 432;
    let mut h: i64 = 7;
    for (let mut i: i64 = 0; i < 432; i += 1) {
        h = (h * 31 + (g_room_lit[base + i] as i64)) % 1000000007;
        h = (h * 31 + (g_room_meta[base + i] as i64)) % 1000000007;
    }
    return h;
}
fn mk_dump() {
    let r: i64 = g_room;
    tracen(g_mode); tracen(g_mode_t); tracen(r); tracen(g_px); tracen(g_py); tracen(g_hp); tracen(g_keys);
    tracen(g_score); tracen(g_max_hp); tracen(g_has_lance); tracen(g_has_ward); tracen(mk_b(g_dead)); tracen(g_dir);
    tracen(rm_sw_done[r]); tracen(rm_plate_done[r]); tracen(rm_braz_done[r]); tracen(rm_braz_mask[r]);
    tracen(rm_crack_done[r]); tracen(rm_heal_used[r]); tracen(rm_stele_read[r]); tracen(rm_door_open[r]);
    tracen(rm_key_taken[r]); tracen(rm_rel_mask[r]); tracen(rm_upg_taken[r]);
    tracen(mk_lit_hash(r)); tracen(g_room_dirty[r]);
    for (let mut i: i64 = 0; i < 2; i += 1) { tracen(blocks[i].active); tracen(blocks[i].tx); tracen(blocks[i].ty); }
    if (load(${S_TILES} as i64) != 0) {
        for (let mut ty: i64 = 0; ty < 18; ty += 1) {
            for (let mut tx: i64 = 0; tx < 24; tx += 1) {
                let solid: i64 = mk_b(tm_has_flag(tx, ty, TM_SOLID));
                let haz: i64 = mk_b(tm_has_flag(tx, ty, TM_HAZARD));
                tracen(tm_get(tx, ty) + solid * 256 + haz * 512);
            }
        }
    }
}
@on_tick
fn tick() { mk_drive(); mk_tick_inner(); mk_dump(); }
`;
  return src.replace(head, 'fn mk_tick_inner() {') + driver;
}

const BASE_FIELDS = 32;
function parseDump(text) {
  const v = text.split('\n').filter((s) => s.length).map(Number);
  if (v.length !== BASE_FIELDS && v.length !== BASE_FIELDS + 432) throw new Error('bad dump length ' + v.length + ': ' + text.slice(0, 300));
  const s = {
    mode: v[0], modeT: v[1], room: v[2], px: Math.floor(v[3] / 256), py: Math.floor(v[4] / 256), hp: v[5], keys: v[6],
    score: v[7], maxHp: v[8], lance: v[9], ward: v[10], dead: v[11] === 1, dir: v[12], rm: {}, litHash: v[24], litDirty: v[25],
    blocks: [{ active: v[26], tx: v[27], ty: v[28] }, { active: v[29], tx: v[30], ty: v[31] }],
  };
  RM.forEach((k, i) => { s.rm[k] = v[13 + i]; });
  if (v.length > BASE_FIELDS) s.tiles = v.slice(BASE_FIELDS);
  return s;
}

async function openConsole() {
  const factory = require(modulePath);
  const M = await factory();
  const enc = new TextEncoder();
  const saves = () => M._ec_saves() >> 2;
  const api = {
    s: null,
    start() {
      const p = saves();
      for (let i = 0; i < M._ec_save_count(); i++) M.HEAP32[p + i] = 0;
      M._ec_set_limits(50000000, 50000000, 256);
      M._ec_set_seed(1);
      M._ec_log_clear();
      const bytes = enc.encode(instrument(cart));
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
    tick(mask, op = 0, a = 0, b = 0, tiles = false) {
      const p = saves();
      M.HEAP32[p + S_OP] = op; M.HEAP32[p + S_A] = a; M.HEAP32[p + S_B] = b; M.HEAP32[p + S_TILES] = tiles ? 1 : 0;
      const rc = M._ec_tick(mask);
      M.HEAP32[p + S_OP] = 0;
      if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
      const text = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len());
      M._ec_log_clear();
      api.s = parseDump(text);
      return api.s;
    },
  };
  return api;
}

// ---- a walking bot: shortest tile path, then cardinal presses with the 8x8 box kept inside each tile ----
function inside(s, t) { return s.px >= t[0] * 12 && s.px <= t[0] * 12 + 4 && s.py >= t[1] * 12 && s.py <= t[1] * 12 + 4; }
function tileOf(s) { return [Math.floor((s.px + 4) / 12), Math.floor((s.py + 4) / 12)]; }

function findPath(C, goal) {
  const s = C.tick(0, 0, 0, 0, true);
  const start = tileOf(s);
  const blocked = (x, y) => {
    if (x < 0 || y < 0 || x >= 24 || y >= 18) return true;
    if (x === goal[0] && y === goal[1]) return false;
    const v = s.tiles[y * 24 + x];
    const t = v & 255;
    if ((v & 256) || (v & 512) || t === T_PORTAL || t === T_SPIKE_CYC) return true;
    return s.blocks.some((b) => b.active && b.tx === x && b.ty === y);
  };
  const key = (x, y) => y * 24 + x;
  const prev = new Map([[key(start[0], start[1]), null]]);
  const q = [start];
  while (q.length) {
    const [x, y] = q.shift();
    if (x === goal[0] && y === goal[1]) {
      const path = [];
      for (let k = key(x, y); k !== null; k = prev.get(k)) path.unshift([k % 24, Math.floor(k / 24)]);
      return path;
    }
    for (const [dx, dy] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) {
      const nx = x + dx, ny = y + dy;
      if (!blocked(nx, ny) && !prev.has(key(nx, ny))) { prev.set(key(nx, ny), key(x, y)); q.push([nx, ny]); }
    }
  }
  return null;
}

function towards(v, lo, hi, minus, plus) { return v < lo ? plus : (v > hi ? minus : 0); }

// Walks to tile `goal`; returns true when the player stands in it.
function walkTo(C, goal, what) {
  const path = findPath(C, goal);
  if (!path) { check(false, what + ': no walkable path to tile ' + goal.join(',')); return false; }
  for (let i = 1; i < path.length; i++) {
    const from = path[i - 1], to = path[i];
    let n = 0;
    while (!inside(C.s, to)) {
      if (++n > 200) { check(false, `${what}: stuck walking ${from} -> ${to} at ${C.s.px},${C.s.py}`); return false; }
      const s = C.s;
      let mask;
      if (to[0] !== from[0]) {
        mask = towards(s.py, from[1] * 12 + 1, from[1] * 12 + 3, U, D) || (to[0] > from[0] ? R : L);
      } else {
        mask = towards(s.px, from[0] * 12 + 1, from[0] * 12 + 3, L, R) || (to[1] > from[1] ? D : U);
      }
      C.tick(mask);
    }
  }
  return true;
}

function holdUntil(C, mask, done, what, limit = 240) {
  for (let n = 0; n < limit; n++) { if (done(C.s)) return true; C.tick(mask); }
  check(done(C.s), what);
  return done(C.s);
}

function tilesNow(C) { return C.tick(0, 0, 0, 0, true).tiles.map((v) => v & 255); }
function tileAt(tiles, x, y) { return tiles[y * 24 + x]; }

function pick(s) { return { keys: s.keys, score: s.score, maxHp: s.maxHp, lance: s.lance, ward: s.ward, rm: { ...s.rm }, litHash: s.litHash }; }
function sameState(got, want, what) {
  for (const k of ['keys', 'score', 'maxHp', 'lance', 'ward', 'litHash']) check(got[k] === want[k], `${what}: ${k} is ${got[k]}, want ${want[k]}`);
  for (const k of RM) check(got.rm[k] === want.rm[k], `${what}: room flag ${k} is ${got.rm[k]}, want ${want.rm[k]}`);
}

// ---- the Flooded Cloister, step by step ----
function enterChamber(C, room) {
  C.start();
  C.tick(0, OP_START);
  C.tick(0, OP_INVULN, 1);
  C.tick(0, OP_ENTER, room, 0);
  check(C.s.room === room && C.s.mode === M_PLAY, 'enter chamber index ' + room);
}
const enterCloister = (C) => enterChamber(C, 1);

function solvePlates(C) {
  if (walkTo(C, [5, 3], 'plates: reach the west block')) holdUntil(C, L, (s) => s.blocks[0].tx === 2, 'plates: push the west block onto (2,3)');
  C.tick(0);
  if (walkTo(C, [6, 3], 'plates: reach the east block')) holdUntil(C, R, (s) => s.blocks[1].tx === 9, 'plates: push the east block onto (9,3)');
  for (let n = 0; n < 30 && !C.s.rm.plate; n++) C.tick(0);
  check(C.s.rm.plate === 1, 'plates: both blocks on their plates open the plate gate');
  check(tileAt(tilesNow(C), 11, 8) === T_GATE_OP, 'plates: the gate at (11,8) is open');
}

function takeLance(C) {
  if (walkTo(C, [15, 14], 'lance: reach the Solar Lance')) {
    for (let n = 0; n < 10 && !C.s.lance; n++) C.tick(0);
  }
  check(C.s.lance === 1 && C.s.rm.upg === 1, 'lance: the Solar Lance is taken');
}

function lightBrazier(C) {
  if (!walkTo(C, [19, 6], 'brazier: reach the lava edge below the brazier')) return;
  check(tileAt(tilesNow(C), 19, 3) === T_UBRAZ, 'brazier: (19,3) starts unlit');
  C.tick(U); C.tick(0);                       // face up
  for (let n = 0; n < 25; n++) C.tick(0);    // let the dash cooldown run out
  C.tick(A);                                 // a standing A with the lance fires a bolt the way the player faces
  for (let n = 0; n < 60 && !C.s.rm.brazDone; n++) C.tick(0);
  check(C.s.rm.brazDone === 1, 'brazier: a lance bolt across the lava lights it');
  const t = tilesNow(C);
  check(tileAt(t, 14, 5) === T_GATE_OP, 'brazier: the gate to the key at (14,5) is open');
}

function takeKey(C) {
  if (walkTo(C, [14, 2], 'key: walk through the brazier gate to the key')) {
    for (let n = 0; n < 10 && !C.s.rm.key; n++) C.tick(0);
  }
  check(C.s.rm.key === 1 && C.s.keys >= 1, 'key: the key is taken');
}

function leaveEast(C) {
  if (!walkTo(C, [20, 8], 'exit: reach the door')) return;
  holdUntil(C, R, (s) => s.rm.door === 1, 'exit: the key opens the door');
  holdUntil(C, R, (s) => s.room === 2, 'exit: the east portal leads to the third chamber', 300);
}

function dieAndRetry(C) {
  C.tick(0, OP_DIE);
  holdUntil(C, 0, (s) => s.mode === M_OVER, 'retry: dying shows the game-over screen', 400);
  for (let n = 0; n < 40; n++) C.tick(0);
  C.tick(A); C.tick(0);
  check(C.s.mode === M_PLAY && C.s.room === 1 && !C.s.dead, 'retry: RETRY CHAMBER puts the player back in the Cloister');
  check(C.s.hp === C.s.maxHp, 'retry: full health');
  C.tick(0, OP_INVULN, 1);   // dying turned the bot's invulnerability off
}

(async () => {
  const t0 = Date.now();
  const C = await openConsole();

  console.log('1. clear the Flooded Cloister from a fresh entry');
  enterCloister(C);
  solvePlates(C);
  takeLance(C);
  lightBrazier(C);
  takeKey(C);
  leaveEast(C);

  console.log('2. retry undoes everything done in the chamber');
  enterCloister(C);
  const entry = pick(C.s);
  check(entry.lance === 0 && entry.rm.upg === 0 && entry.rm.key === 0, 'retry: the chamber starts untouched');
  solvePlates(C);
  takeLance(C);
  lightBrazier(C);
  takeKey(C);
  check(C.s.score > entry.score, 'retry: progress scored points');
  dieAndRetry(C);
  sameState(pick(C.s), entry, 'retry');
  check(C.s.litDirty === 0, 'retry: the chamber lighting is back to its bake');
  {
    const t = tilesNow(C);
    check(tileAt(t, 11, 8) === T_GATE_CL, 'retry: the plate gate is closed again');
    check(tileAt(t, 14, 5) === T_GATE_CL, 'retry: the brazier gate is closed again');
    check(tileAt(t, 19, 3) === T_UBRAZ, 'retry: the brazier is unlit again');
    check(C.s.blocks[0].tx === 4 && C.s.blocks[1].tx === 7, 'retry: the blocks are back on their starts');
    const at = tileOf(C.s);
    check(at[0] === 2 && at[1] === 8, 'retry: the player is back at the west entrance (got ' + at + ')');
  }
  console.log('   ... and the chamber can be cleared again after the retry');
  solvePlates(C);
  takeLance(C);
  lightBrazier(C);
  takeKey(C);
  leaveEast(C);

  console.log('3. retry keeps progress from an earlier visit, and restores the lighting exactly');
  enterCloister(C);
  solvePlates(C);
  takeLance(C);
  lightBrazier(C);
  C.tick(0, OP_ENTER, 2, 0);
  C.tick(0, OP_ENTER, 1, 1);
  const reentry = pick(C.s);
  check(reentry.lance === 1 && reentry.rm.plate === 1 && reentry.rm.brazDone === 1, 're-entry: the earlier visit\'s progress is kept');
  takeKey(C);
  dieAndRetry(C);
  sameState(pick(C.s), reentry, 'retry after re-entry');
  {
    const t = tilesNow(C);
    check(tileAt(t, 14, 5) === T_GATE_OP && tileAt(t, 11, 8) === T_GATE_OP, 'retry after re-entry: gates opened before the entry stay open');
    const at = tileOf(C.s);
    check(at[0] === 20 && at[1] === 8, 'retry after re-entry: the player is back at the east entrance (got ' + at + ')');
  }
  takeKey(C);
  leaveEast(C);

  console.log('4. the Ember Aqueduct\'s switch gate leads into the south vault');
  enterChamber(C, 2);
  if (walkTo(C, [2, 15], 'aqueduct: reach the floor switch')) {
    for (let n = 0; n < 10 && !C.s.rm.sw; n++) C.tick(0);
  }
  check(C.s.rm.sw === 1, 'aqueduct: the floor switch is pressed');
  check(tileAt(tilesNow(C), 11, 11) === T_GATE_OP, 'aqueduct: the switch gate at (11,11) is open');
  if (walkTo(C, [13, 15], 'aqueduct: walk through the switch gate to the vault shard')) {
    for (let n = 0; n < 10 && !(C.s.rm.rel & 1); n++) C.tick(0);
  }
  check((C.s.rm.rel & 1) !== 0, 'aqueduct: the vault shard is collected');
  walkTo(C, [11, 15], 'aqueduct: reach the vault heal tile');

  console.log(`(${((Date.now() - t0) / 1000).toFixed(1)} s)`);
  if (failures.length) {
    console.log(`mosskeep_test: FAIL (${failures.length})`);
    process.exit(1);
  }
  console.log('mosskeep_test: PASS');
})().catch((e) => { console.log('mosskeep_test: FAIL ' + (e && e.stack || e)); process.exit(1); });
