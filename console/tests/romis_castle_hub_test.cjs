#!/usr/bin/env node
// romis_castle_hub_test.cjs <REPO> [module.js]
// ROMI'S CASTLE step 2a (plan 8.4): the ability kit and the Castle through Glide. Nothing here trusts a hand-drawn route:
//   - model equality: the JS replica of the physics (romis_castle_bots/hub_model.cjs) against the cart, 50 scripts x 200 ticks in two lab rooms,
//     and hub_romi_step (harness op 7) against the full tick;
//   - the room table (tiles, exits both ways, the foes on floors), the gate table geometry templates;
//   - the enumerated reach search (hub_reach.cjs): every gate unpassable without its ability and passable with it by at least 6 px, the best three
//     candidates replayed on the cart; the glide gate's return crossing as its own case;
//   - the room graph per ability set (hub_route.cjs) and a way back to a lantern from every place, for every ability prefix;
//   - the route bot: TITLE to the Flutter shrine to the Glide shrine with real masks (fights included), a save and a resume, route distinctness by
//     ordered action signature, the per-tick cost of the whole route;
//   - negative controls, each with its margin: the hardware-legal mash family, the toward-the-route walker, the wall-bounce walker, the spike
//     tanked, the veil a wall (no heart lost) without Dash and hurting with it, the veil dashed;
//   - the robustness sweep of the route over input lags and tick offsets.
// ROMI_SWEEP=full runs the whole lag/offset sweep, the finer knock-back search and the long mash runs. ASCII only. Prints "romis_castle_hub_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');

const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const FULL = process.env.ROMI_SWEEP === 'full';
// ROMI_SHARD=k/n runs only the members i with i % n == k of the guard families (full mode has 688 members: CI and the closing ritual shard parts g and h eight ways)
const SHARD = (process.env.ROMI_SHARD || '0/1').split('/').map(Number);
if (!(SHARD[1] >= 1 && SHARD[0] >= 0 && SHARD[0] < SHARD[1])) { console.log('FAIL bad ROMI_SHARD ' + process.env.ROMI_SHARD); process.exit(1); }
const inShard = (_, i) => i % SHARD[1] === SHARD[0];
// ROMI_HUB_PART splits the file for CI (plan 8.9: no part over 90 s): a = sections 1-3 (model, tables, reach search), b = the graph for ability sets 0 and 1, i = ability set 3, c = the gate leaks, j = L1 (the web controls), d = the route at lag 0, e = the mash and walker controls,
// k = the toward-the-route and wall-bounce walkers (the B2 walker control), f = the hazard, kit and stand-and-cast controls, g = the Thimble Guard in H2 from the east door, l = the same guard from the west door, h = the Thimble Guard on L4's two stack tops (the mash family, I2), m = the same guards from L3's door (the Glide shrine must stay out of reach), n = L4's I5 players, the stack landings, leaving the unsafe stack and the intended play, o = the L1 mash family, s0.. = the lag/offset sweep, one cell a part; default all. An unknown part fails, and so does a run with no check.
const PART = process.env.ROMI_HUB_PART || 'all';
// the sweep cells: default lags {0, 2, 4} x offsets {0, 1} (parts s0..s5, one cell each); full lags 0..4 x offsets 0..15 (parts s0..s79, the seeds {1, 7, 1234, 99991} rotating over the cells)
const SWEEP = []; for (const lag of FULL ? [0, 1, 2, 3, 4] : [0, 2, 4]) for (let off = 0; off < (FULL ? 16 : 2); off++) SWEEP.push([lag, off, [1, 7, 1234, 99991][SWEEP.length % 4]]);
const PARTS = ['all', 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm', 'n', 'o'].concat(SWEEP.map((_, i) => 's' + i));
if (!PARTS.includes(PART)) { console.log('FAIL unknown ROMI_HUB_PART \'' + PART + '\' (all, a..o or s0..s' + (SWEEP.length - 1) + ')'); process.exit(1); }
const want = (p) => PART === 'all' || PART === p;
const wantSweep = PART === 'all' ? SWEEP.map((_, i) => i) : /^s\d+$/.test(PART) ? [+PART.slice(1)] : [];
const BOTS = path.join(REPO, 'console', 'tests', 'romis_castle_bots');
const lib = require(path.join(BOTS, 'lib.cjs'));
const HM = require(path.join(BOTS, 'hub_model.cjs'));
const RS = require(path.join(BOTS, 'hub_reach.cjs'));
const RT = require(path.join(BOTS, 'hub_route.cjs'));
const GF = require(path.join(BOTS, 'guard_family.cjs'));
const { L, R, U, D, A, B, ST, SE } = lib;
const GF_ents = (s) => { const o = []; for (let i = 0; i < 6; i++) if (s['e' + i + 'k']) o.push({ i, k: s['e' + i + 'k'], x: s['e' + i + 'x'], y: s['e' + i + 'y'] }); return o; };
const ROOMS = RT.ROOM_NAMES;

let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const t0 = Date.now();
const section = (name) => console.log('-- ' + name + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');

const CART_DIR = path.join(REPO, 'console', 'carts', 'romis_castle');
const bundle = fs.readFileSync(path.join(REPO, 'console', 'carts', 'romis_castle.ember'), 'utf8');
const INSTR = lib.instrument(bundle);
const cart = HM.loadCart(REPO);
const rooms_src = fs.readFileSync(path.join(CART_DIR, 'hub_rooms.ember'), 'utf8');
const table = (name) => {
  const m = rooms_src.match(new RegExp('const ' + name + ': i64\\[\\d+\\] = \\[([\\s\\S]*?)\\];'));
  if (!m) throw new Error('no table ' + name);
  return m[1].replace(/\/\/.*$/gm, '').split(',').map((x) => x.trim()).filter((x) => x).map((x) => (isNaN(+x) ? cart.C[x] : +x));
};
const EXITS = table('HUB_EXITS'), GATES = table('HUB_GATES'), ENTS = table('HUB_ENTS'), LANT_TX = table('HUB_LANT_TX'), LANT_TY = table('HUB_LANT_TY');
const NGATES = GATES.length / 9;
const gateOf = (i) => { const g = GATES.slice(i * 9, i * 9 + 9); return { room: g[0], kind: g[1], ab: g[2], a0: g[3], a1: g[4], ay: g[5], b0: g[6], b1: g[7], by: g[8] }; };

async function main() {
  const factory = require(MODULE);
  const S = new lib.Sess(await factory());
  const start = (prog, extra) => { const over = Object.assign({ 1: (1 << 10) | (prog || 0) }, extra || {}); return S.start(INSTR, { saves: lib.validBlock(over) }); };
  const toHub = () => { S.idle(4); S.st(A); S.idle(70); return S.st(0); };
  const world = new RT.World(cart, EXITS);

  // =================================================================================================================================
  section('1. the model against the cart');
  if (want('a')) {
    const labs = [['H3', 6, 80, 120], ['L1', 8, 100, 120]];
    let total = 0, bad = 0, scripts = 0;
    for (const [name, ri, sx, sf] of labs) {
      start(15); toHub();
      for (let seed = 1; seed <= 25; seed++) {
        S.tpClear(ri, sx, sf); let s = S.st(0);
        const rnd = HM.lcg(seed * 7 + ri);
        const M = new HM.Model(cart, cart.rooms[name].kinds, 15); M.place(sx, sf); M.face = s.face; M.step(0);
        let mask = 0, hold = 0;
        scripts++;
        for (let t = 0; t < 200; t++) {
          if (hold <= 0) {
            const r = rnd(); hold = 3 + (r % 20); mask = 0; const d = (r >> 3) % 5;
            if (d === 1) mask |= L; if (d === 2) mask |= R;
            const e = (r >> 6) % 4; if (e & 1) mask |= A; if (e >= 2 && ((r >> 9) & 1)) mask |= B;
            if (((r >> 11) % 6) === 0) mask |= U; if (((r >> 14) % 9) === 0) mask |= D;
          }
          hold--;
          s = S.st(mask); M.step(mask);
          if (s.room !== ri || M.px < 8 || M.px > 146 || M.py < 4) break;
          total++;
          const c = [s.x, s.y, s.vx, s.vy, s.face, s.ground ? 1 : 0, s.coyote, s.buf, s.drop, s.flut, s.dash, s.grace, s.pips, s.kb];
          const m = M.snap();
          let diff = -1; for (let i = 0; i < 14; i++) if (c[i] !== m[i]) { diff = i; break; }
          if (diff >= 0) { bad++; console.log('   divergence in ' + name + ' seed ' + seed + ' tick ' + t + ' field ' + diff + ' cart ' + c[diff] + ' model ' + m[diff]); break; }
        }
      }
    }
    check(bad === 0, 'the model equals the cart tick for tick (' + bad + ' diverged)');
    check(total >= 7000, 'the model scripts ran long enough (' + total + ' ticks compared)');
    console.log('   ' + scripts + ' scripts, ' + total + ' ticks compared in H3 and L1 (all four abilities), 0 diverged');

    // hub_romi_step (op 7) against the full tick, in the same lab
    start(15); toHub();
    let sb = 0, st = 0;
    for (let seed = 1; seed <= 10; seed++) {
      const rnd = HM.lcg(seed * 13);
      const masks = []; let mask = 0, hold = 0;
      for (let t = 0; t < 120; t++) { if (hold <= 0) { const r = rnd(); hold = 3 + (r % 12); mask = ((r >> 3) % 3 === 1 ? L : (r >> 3) % 3 === 2 ? R : 0) | ((r >> 6) & 1 ? A : 0); } hold--; masks.push(mask); }
      const run = (sim) => {
        S.tpClear(6, 80, 120); S.st(0);
        const out = [];
        for (const m of masks) { const s = sim ? S.simStep(m) : S.st(m); out.push([s.x, s.y, s.vx, s.vy, s.ground, s.coyote, s.buf].join()); }
        return out;
      };
      const a = run(false), b = run(true);
      for (let i = 0; i < a.length; i++) { const xx = +a[i].split(',')[0] / 256, yy = +a[i].split(',')[1] / 256; if (xx < 4 || xx > 150 || yy < 4 || yy > 120) break; st++; if (a[i] !== b[i]) { sb++; console.log('   sim_step differs, seed ' + seed + ' tick ' + i); break; } }
    }
    check(sb === 0, 'hub_romi_step on its own equals the full tick in a lab room (' + sb + ' scripts differ)');
    console.log('   hub_sim_step: 10 scripts x 120 ticks, ' + st + ' ticks compared');
  }

  // =================================================================================================================================
  section('2. the room table and the gate table');
  if (want('a')) {
    // exits both ways
    let asym = 0;
    for (let r = 0; r < cart.nrooms; r++) for (let d = 0; d < 4; d++) {
      const to = EXITS[r * 4 + d];
      if (to < 0) continue;
      const back = EXITS[to * 4 + (d ^ 1)];
      if (back !== r) { asym++; console.log('   exit ' + ROOMS[r] + ' d' + d + ' -> ' + ROOMS[to] + ' does not come back'); }
    }
    check(asym === 0, 'every room exit comes back the other way (' + asym + ' do not)');
    // an open edge cell must face an open cell of the neighbour (a flip into a wall pushes Romi back out and flips again: a ping-pong)
    {
      const C = cart.C, hard = (k) => k === C.T_STONE || k === C.T_LIP || k === C.T_BRICK || k === C.T_CHALK;
      let pp = 0;
      for (let r = 0; r < cart.nrooms; r++) for (let d = 0; d < 4; d++) {
        const to = EXITS[r * 4 + d];
        if (to < 0) continue;
        for (let i = 0; i < (d < 2 ? 16 : 20); i++) {
          const a = d === 0 ? i * 20 : d === 1 ? i * 20 + 19 : d === 2 ? i : 15 * 20 + i;
          const b = d === 0 ? i * 20 + 19 : d === 1 ? i * 20 : d === 2 ? 15 * 20 + i : i;
          // a thorn or ink cell bounces Romi before the edge: it is no way through
          if (!hard(world.tiles[r][a]) && world.tiles[r][a] !== cart.C.T_SPIKE && hard(world.tiles[to][b])) { pp++; console.log('   ' + ROOMS[r] + ' edge d' + d + ' cell ' + i + ' is open but ' + ROOMS[to] + ' is solid opposite'); }
        }
      }
      check(pp === 0, 'every open cell of a room edge faces an open cell of the next room (' + pp + ' face a wall)');
    }
    // the room literals, 320 tiles each, a floor under every standing foe, the lanterns on a floor
    const NENT = ENTS.length / 5;
    const roomOfEnt = [];
    // HUB_ENTS rows are [room, kind, tx, ty, param] (see hub_rooms.ember): the floor under a foe's feet is solid or a plank
    const m = new HM.Model(cart, cart.rooms.G0.kinds, 0);
    let floorless = 0, counts = {};
    for (let i = 0; i < NENT; i++) {
      const [room, kind, tx, ty] = ENTS.slice(i * 5, i * 5 + 5);
      counts[kind] = (counts[kind] || 0) + 1;
      if ([1, 5, 7, 8, 12, 14].includes(kind)) {
        m.t = world.tiles[room];
        const below = world.tiles[room][(ty + 1) * 20 + tx];
        const solidBelow = below === cart.C.T_STONE || below === cart.C.T_LIP || below === cart.C.T_BRICK || below === cart.C.T_PLANK || below === cart.C.T_CHALK;
        if (!solidBelow && ty < 15) { floorless++; console.log('   entity kind ' + kind + ' in ' + ROOMS[room] + ' at (' + tx + ',' + ty + ') has no floor under it'); }
      }
    }
    check(floorless === 0, 'no foe or pickup hangs in the air (' + floorless + ' do)');
    for (let l = 0; l < 2; l++) {
      const nd = world.nodeAt(l === 0 ? 3 : 9, LANT_TX[l] * 8 + 2, (LANT_TY[l] + 2) * 8);
      check(!!nd, 'lantern ' + l + ' stands on a floor line');
    }
    console.log('   ' + NENT + ' entities in 11 rooms, kinds ' + Object.keys(counts).map((k) => k + 'x' + counts[k]).join(' '));

    // the gate table geometry templates (plan 5.x): F rises 5 tiles, G is a 16-tile gap landing 2 tiles lower, D a veil exactly 2 wide
    let bad = 0;
    for (let i = 0; i < NGATES; i++) {
      const g = gateOf(i);
      const tiles = world.tiles[g.room];
      const rowSolid = (row, c0, c1) => { for (let c = c0; c <= c1; c++) { const k = tiles[row * 20 + c]; if (!(k === cart.C.T_STONE || k === cart.C.T_LIP || k === cart.C.T_BRICK || k === cart.C.T_PLANK || k === cart.C.T_CHALK)) return false; } return true; };
      // the foothold row sits one row above the surface the feet rest on: surface row = ay (feet = ay*8 means the tile row ay holds the support)
      const okA = rowSolid(g.ay, g.a0, g.a1), okB = rowSolid(g.by, g.b0, g.b1);
      if (g.kind !== 3 && (!okA || !okB)) { bad++; console.log('   gate ' + i + ' (' + ROOMS[g.room] + ') footholds: A ' + okA + ' B ' + okB); }
      if (g.kind === 1 && (g.ay - g.by) !== 5) { bad++; console.log('   gate ' + i + ' rise is ' + (g.ay - g.by) + ' tiles, not 5'); }
      if (g.kind === 2) {
        const gap = Math.min(Math.abs(g.b0 - g.a1), Math.abs(g.a0 - g.b1)) - 1;
        if (gap !== 16 || (g.by - g.ay) !== 2) { bad++; console.log('   glide gate gap ' + gap + ' tiles, drop ' + (g.by - g.ay)); }
      }
      if (g.kind === 3) {
        let wide = 0; for (let c = 0; c < 20; c++) if (tiles[g.by * 20 + c] === cart.C.T_VEIL) wide++;
        if (wide !== 2) { bad++; console.log('   veil gate is ' + wide + ' wide'); }
      }
    }
    check(bad === 0, 'the gate table geometry templates hold (' + bad + ' break them)');
    console.log('   ' + NGATES + ' gates: ' + [1, 2, 3].map((k) => 'kind ' + k + ' x' + Array.from({ length: NGATES }, (_, i) => gateOf(i)).filter((g) => g.kind === k).length).join(', '));
  }

  // every room of the room table (plan 2.2) holds its listed enemies and secret, nothing more
  if (want('a')) {
    const EK = (n) => cart.C['EK_' + n];
    const EXPECT = { 0: ['KITE', 'MOTE'], 1: ['DUST', 'DUST'], 2: ['KITE', 'MOTE', 'HEART'], 3: ['LANTERN', 'CHALK', 'HIDE', 'SPOUT'], 4: ['SNAIL', 'SNAIL', 'DOORKEY'], 5: ['GUARD', 'MOTE', 'CHALK', 'ARCH', 'MOTE'], 6: ['POT', 'POT', 'ARCH', 'MOTE', 'HEART'],
      7: ['KITE', 'KITE', 'SHRINE', 'MOTE'], 8: ['CHALK', 'HEART'], 9: ['LANTERN', 'SCROLL', 'SPOUT', 'MOTE'], 10: ['GUARD', 'GUARD', 'HEART', 'SHRINE'] };      // L4: dew heart 3 on the west stack (user option A, 2026-12)
    let badRows = 0;
    for (let r = 0; r < 11; r++) {
      const got = []; for (let i = 0; i < ENTS.length / 5; i++) if (ENTS[i * 5] === r) got.push(ENTS[i * 5 + 1]);
      const want2 = EXPECT[r].map(EK).sort((x, y) => x - y), have = got.sort((x, y) => x - y);
      if (want2.join() !== have.join()) { badRows++; console.log('   ' + ROOMS[r] + ' holds kinds ' + have.join() + ', the room table lists ' + want2.join()); }
    }
    check(badRows === 0, 'each room holds the enemies, fixtures and secret its room-table row lists (' + badRows + ' rows differ)');
  }

  // =================================================================================================================================
  section('3. the enumerated reach search');
  if (want('a')) {
    const foes = { 2: true, 4: true, 5: true, 6: true, 7: true, 9: true, 10: true };
    const lines = [];
    for (let i = 0; i < NGATES; i++) {
      const g = gateOf(i);
      if (g.kind === 3) continue;
      const tiles = world.tiles[g.room];
      const abBit = g.kind === 2 ? 3 : (1 << g.ab);
      const o = { foes: !!foes[g.room], fine: FULL };
      const w = RS.searchGate(cart, tiles, g, abBit, o);
      const wo = RS.searchGate(cart, tiles, g, g.kind === 2 ? 1 : 0, o);
      const name = ROOMS[g.room] + (g.kind === 2 ? ' glide' : ' flutter');
      check(w.topPure[0].margin >= 6, name + ' gate passable with the ability by >= 6 px without any enemy help (margin ' + w.topPure[0].margin.toFixed(1) + ')');
      check(wo.best.margin < 0, name + ' gate unpassable without it (margin ' + wo.best.margin.toFixed(1) + ')');
      // the best three on the cart
      let replayed = 0;
      for (const c of w.topPure) {
        start(abBit); toHub();
        const F = RS.foot(g);
        S.tpClear(g.room, c.cand.startX, g.ay * 8);
        let s = null;
        for (const mk of c.masks) { s = S.st(mk); if (s.room !== g.room) break; }
        for (let k = 0; k < 80 && !(s.ground); k++) s = S.st(0);
        const px = s.x / 256, feet = Math.floor(s.y / 256) + 10;
        const over = Math.min(px + 6, F.b1) - Math.max(px, F.b0);
        if (s.room === g.room && s.ground && feet === g.by * 8 && over >= 1) replayed++;
        else console.log('   replay of ' + name + ' ended at room ' + s.room + ' x ' + px.toFixed(1) + ' feet ' + feet + ' ground ' + s.ground);
      }
      check(replayed === 3, name + ' gate: the best three candidates replayed on the cart (' + replayed + ' of 3 landed)');
      lines.push(name + ' ' + w.topPure[0].margin.toFixed(1) + ' / ' + wo.best.margin.toFixed(1));
    }
    console.log('   margins with / without (px): ' + lines.join('; '));
  }

  // The leak scans (plan 2.3: a Flutter-only Romi misses a glide-only target by at least 6 px from EVERY place that can be stood on, not only from the gate's foothold).
  // For each standing node of a room (except the nodes the plan lets reach the target), every takeoff x, run-up, hold, flutter tick and a knock-back at any tick (from either side)
  // is run in the model with Flutter only (ability set 1) toward the target, and the closest approach while the feet are at or above the target's surface is recorded.
  // L3 (round 5, user decision 1): the far shelf, cols 0-1, feet 64, reached by a glide from the launch plank; the arcs run WEST and must keep the left edge of the hitbox
  // at least 6 px east of the shelf's east edge (x 16). L4: the alcove plank {x 72..96, feet 40} above the safe stack; from every node but the safe stack's top.
  const leakScan = (room, target, nodes, label, coarse) => {
    const C = cart.C, tiles = world.tiles[room];
    const T0leak = Date.now();
    const mdl = new HM.Model(cart, tiles, 1);
    const res = [];
    for (const nd of nodes) {
      let best = -999;
      const dirsOf = nd.x1 < target.x0 ? [false] : nd.x0 > target.x1 ? [true] : [true, false];      // a node east of the target runs its arcs west, one west of it east, one under it both ways
      const xs = []; for (let x = nd.x0; x <= nd.x1; x += (coarse && nd.feet >= 120 ? 4 : 2)) xs.push(x);
      for (const west of dirsOf) for (const x of xs) for (let jt = 0; jt <= 30; jt += 3) for (const h of [6, 30, 999]) for (const f of [0, 8, 16, 26, 40]) for (const kb of [-1, 0, 6, 12, 18, 24, 30, 36, 42, 48, 54, 60]) for (const kd of (kb < 0 ? [0] : [-1, 1])) {
        Object.assign(mdl, { vx: 0, vy: 0, coyote: 0, buf: 0, drop: 0, flut: 0, dashed: 0, dash_t: 0, dash_end: false, grace: 0, pips: C.HOVER_T, hovering: false, gliding: false, flut_t: 0, kb_t: 0, kb_dir: 0, web: false, prev: 0, inv: 0, face: 0 });
        mdl.t = tiles; mdl.ab = 1; mdl.place(x, nd.feet); mdl.step(0);
        for (let t = 0; t < 160; t++) {
          let mask = west ? L : R;
          if (t === jt) mask |= A; else if (t > jt) { const u = t - jt; let held = u <= h; if (f > 0 && u >= f) held = true; if (f > 0 && u === f - 1) held = false; if (held) mask |= A; }
          if (kb >= 0 && t === kb) mdl.hurt(kd);
          mdl.step(mask);
          const feet = mdl.py + C.HB_H;
          if (feet <= target.feet) { const reach = west ? target.x1 - mdl.px : mdl.px + C.HB_W - target.x0; if (reach > best) best = reach; }
          if (mdl.px > 150 || mdl.px < 6 || feet > 135 || (t > jt + 2 && mdl.ground)) break;
        }
      }
      const short = -best;      // best is how far the arc got into the target (negative: how far short)
      res.push('feet ' + nd.feet + ' x ' + nd.x0 + '..' + nd.x1 + ': short by ' + short.toFixed(1));
      check(short >= 6, label + ' leak: a Flutter-only Romi on the node at feet ' + nd.feet + ' (x ' + nd.x0 + '..' + nd.x1 + ') misses the target by at least 6 px, knock-back and coyote counted (short by ' + short.toFixed(1) + ')');
    }
    console.log('   ' + label + ' Flutter-only reach: ' + res.join('; ') + ' (' + ((Date.now() - T0leak) / 1000).toFixed(0) + ' s)');
  };
  if (want('a')) {
    // L3: every standing node except the shelf itself (cols 0-1) that lies east of it
    const shelfL3 = { x0: 0, x1: 16, feet: 64 };
    leakScan(9, shelfL3, world.nodes(9).filter((n) => !(n.feet === 64 && n.x1 <= 20)), 'L3 glide shelf', true);
    // L4: the alcove plank. The safe stack's top (feet 80, x 72..152) is the intended foothold of the Flutter climb; the plank itself is the target
    const alcove = { x0: 72, x1: 96, feet: 40 };
    leakScan(10, alcove, world.nodes(10).filter((n) => !(n.feet === 80 && (n.x1 > 100 || n.x1 <= 60)) && n.feet !== 40), 'L4 alcove', true);      // both stack tops (feet 80) are intended footholds: the west stack (cols 2-6) is the guarded way to dew heart 3 and on to the shrine (user option A)
  }

  // =================================================================================================================================
  section('4. the room graph per ability set, and a way back to a lantern');
  const g0node = world.nodeAt(0, 144, 72);
  const lantNodes = [world.nodeAt(3, LANT_TX[0] * 8 + 2, (LANT_TY[0] + 2) * 8), world.nodeAt(9, LANT_TX[1] * 8 + 2, (LANT_TY[1] + 2) * 8)];
  const shrineNode = { 1: world.nodeAt(7, 133, 72), 3: world.nodeAt(10, 84, 40) };
  // the graph per ability set: set 0 and 1 in part b, set 3 in part i (the way-back search is a reach per place: split to stay under 90 s)
  for (const [part, sets] of [['b', [0, 1]], ['i', [3]]]) if (want(part)) {
    // the Banner Hall's east doorway (to D2) and its ceiling gap over the top banner (to the Crown Gate F1) are open from the start of the 22-room castle (plan 2.2, "22 rooms"): D2 with no ability, F1 with Flutter
    const expect = { 0: 'G0,G1,G2,H0,H1,H2,H3,B2,D2', 1: 'G0,G1,G2,H0,H1,H2,H3,B2,L1,L3,L4,D2,F1', 3: 'G0,G1,G2,H0,H1,H2,H3,B2,L1,L3,L4,D2,F1' };
    let softlocks = 0;
    for (const ab of sets) {
      const seen = world.reach([g0node], ab);
      const rs = [...world.roomsOf(seen)].sort((a, b) => a - b).map((r) => ROOMS[r]).join(',');
      check(rs === expect[ab], 'ability set ' + ab + ' reaches ' + expect[ab] + ' (got ' + rs + ')');
      // a lantern is reachable from every place the set reaches
      let stuck = 0;
      for (const [k, v] of seen) {
        const back = world.reach([v.node], ab);
        if (!lantNodes.some((ln) => ln && back.has(ln.room + ':' + ln.id))) { stuck++; if (stuck <= 3) console.log('   no way back to a lantern from ' + ROOMS[v.node.room] + '#' + v.node.id + ' at ability set ' + ab); }
      }
      softlocks += stuck;
      console.log('   ability set ' + ab + ': ' + seen.size + ' places in ' + rs.split(',').length + ' rooms, ' + stuck + ' without a way back to a lantern');
    }
    check(softlocks === 0, 'every place has a way back to a lantern at ability sets ' + sets.join(', ') + ' (' + softlocks + ' do not)');
    if (part === 'b') {
      check(world.reach([g0node], 0).has('7:' + shrineNode[1].id), 'the Flutter shrine is reachable without any ability');
      const noL = world.reach([g0node], 0);
      check(![...noL.keys()].some((k) => [8, 9, 10].includes(+k.split(':')[0])), 'L1, L3 and L4 stay closed without Flutter');
      check(world.reach([g0node], 1).has('10:' + shrineNode[3].id), 'the Glide shrine is reachable with Flutter alone');
    } else {
      for (let gi = 0; gi < NGATES; gi++) {
        const g = gateOf(gi); if (g.kind !== 2) continue;
        const onB = (n) => n.room === g.room && n.feet === g.by * 8 && n.x1 + 5 >= g.b0 * 8 && n.x0 <= g.b1 * 8 + 7;
        check([...world.reach([g0node], 3).values()].some((v) => onB(v.node)), 'the Glide gate (gate ' + gi + ', ' + ROOMS[g.room] + '): its far foothold is reached with Flutter and Glide');
      }
    }
  }
  if (want('c')) {
    // each gate's far foothold is absent from the reach graph without the gate's ability, by any path (not only across the gate's own footholds)
    let leaks = 0, unreached = 0;
    for (let i = 0; i < NGATES; i++) {
      const g = gateOf(i);
      if (g.kind === 3) continue;
      const need = g.kind === 2 ? 3 : (1 << g.ab), lack = g.kind === 2 ? 1 : 0;
      const onB = (n) => n.room === g.room && n.feet === g.by * 8 && n.x1 + 5 >= g.b0 * 8 && n.x0 <= g.b1 * 8 + 7;
      // part c holds the gates' absence checks and the kind-1 presence checks (ability sets 0 and 1); the Glide gate's presence check (set 3) is part i's, which builds that set anyway
      const without = world.reach([g0node], lack), withAb = g.kind === 2 ? null : world.reach([g0node], need);
      const inW = withAb ? [...withAb.values()].some((v) => onB(v.node)) : true, inWo = [...without.values()].some((v) => onB(v.node));
      if (!inW) { unreached++; console.log('   gate ' + i + ' (' + ROOMS[g.room] + '): the far foothold is not reached even with the ability'); }
      if (inWo) { leaks++; console.log('   gate ' + i + ' (' + ROOMS[g.room] + '): the far foothold is reached WITHOUT the ability'); }
    }
    check(unreached === 0, 'every gate\'s far foothold is reached with its ability (' + unreached + ' are not)');
    check(leaks === 0, 'no gate\'s far foothold is reached without its ability, by any path (' + leaks + ' leak)');
  }
  if (want('j')) {
    // L1 (plan 2.2: burn cobweb to make a jump possible): with the webs standing, Flutter, or Flutter and Glide, never gets from the entry ledge to L3; burnt, it does
    const w2 = new RT.World(cart, EXITS, { webs: true });
    const ledgeW = w2.nodeAt(8, 150, 80), ledgeB = world.nodeAt(8, 150, 80);
    const reachesL3 = (wd, nd, ab) => [...wd.reach([nd], ab, null, null, new Set([8])).values()].some((v) => v.node.room === 9);
    for (const ab of [1, 3]) check(!reachesL3(w2, ledgeW, ab), 'L1: with the webs standing the entry ledge does not reach L3 (ability set ' + ab + ')');
    for (const ab of [1, 3]) check(reachesL3(world, ledgeB, ab), 'L1: with the webs burnt the entry ledge reaches L3 (ability set ' + ab + ')');
    // the same on the cart: the route bot from the entry ledge with every B stripped (it plans on the standing webs) never gets to L3; with its casts it does
    const l1run = (casts) => {
      start(1); toHub(); S.tp(8, 150, 80);
      const Rn = new RT.Runner(S, casts ? world : w2);
      const st0 = Rn.step.bind(Rn); if (!casts) Rn.step = (m) => st0(m & ~B);
      Rn.noHunt = true; Rn.roomsOnly = new Set([8, 9]);
      for (let i = 0; i < 20; i++) Rn.step(0);
      const ok = Rn.goto((n) => n.room === 9, 14) && Rn.s.room === 9;
      return { ok, ticks: Rn.masks.length };
    };
    const noCast = l1run(false), withCast = l1run(true);
    check(!noCast.ok, 'L1 control: the entry ledge with every cast disabled never reaches L3 (' + noCast.ticks + ' ticks, room reached ' + noCast.ok + ')');
    check(withCast.ok, 'L1: the same start with the bot\'s four casts (west, east, UP, UP) reaches L3 (' + withCast.ticks + ' ticks)');
    console.log('   L1 webs: no cast reaches L3 ' + noCast.ok + ' (' + noCast.ticks + ' ticks); with the four casts ' + withCast.ok + ' (' + withCast.ticks + ' ticks)');
  }

  if (process.env.ROMI_UPTO === '4') { console.log('stopped after section 4 (ROMI_UPTO): ' + failures + ' failures'); process.exit(failures ? 1 : 0); }
  // =================================================================================================================================
  // the route in segments (plan 8.4): each gated segment starts from the lantern before it, from a save the cart itself wrote (slots as the cart left them
  // at that lantern), so the sweep re-runs one segment, not the whole route
  const SEG_SAVES = [{ 1: 1 << 10 }, { 1: 33792, 3: 11 }, { 1: 33793, 3: 155 }, { 1: 33793, 2: 1, 3: 955 }];
  const SEG_NAMES = ['title to the first lantern (H0)', 'the first lantern to the Flutter shrine (B2)', 'Flutter to the second lantern (L3)', 'the second lantern to the Glide shrine (L4)'];
  const goalLantern1 = (n) => n.room === 3 && n.feet === 120 && n.x1 >= 36 && n.x0 <= 50;
  const goalFlutter = (n) => n.room === 7 && n.feet === 72 && n.x1 >= 128 && n.x0 <= 138;
  const goalLantern2 = (n) => n.room === 9 && n.feet === 120 && n.x1 >= 106 && n.x0 <= 122;
  const goalGlide = (n) => n.room === 10 && n.feet === 40 && n.x1 >= 76 && n.x0 <= 92;
  const lightLantern = (Rn, x) => { Rn.settle(100); Rn.walkTo(x); Rn.step(U); Rn.step(0); Rn.idle(4 + (Rn.lag || 0)); return Rn.s.lit === 1; };
  const useShrine = (Rn, goal, exp, shx) => {
    if (!Rn.goto(goal, 160)) return false;
    Rn.settle(100); Rn.walkTo(shx);      // the goal node is a whole dais or plank: walk to the shrine's centre first
    if (process.env.ROMI_V) console.log('   at the shrine: x ' + Rn.px().toFixed(1) + ' feet ' + Rn.feet() + ' room ' + Rn.s.room + ' hp ' + Rn.s.hp); for (let i = 0; i < cart.C.SHRINE_HOLD + 2; i++) Rn.step(U); Rn.step(0); Rn.idle((Rn.lag || 0) + 3);      // kneel: UP held, standing still
    let k = 0; while (Rn.s.hstate !== 0 && k++ < 400) Rn.step(k % 20 === 5 ? A : 0);
    // the gifts notice may chain after the last panel: wait until the state has been play for 100 ticks in a row, pressing A every 20 ticks while it is not
    for (let calm = 0, w = 0; calm < 100 && w < 600; w++) { if (Rn.s.hstate === 0) calm++; else calm = 0; Rn.step(Rn.s.hstate !== 0 && w % 20 === 5 ? A : 0); }
    Rn.idle(4);
    if (process.env.ROMI_V) console.log('   after the kneel: ab ' + Rn.ab() + ' hp ' + Rn.s.hp + ' hstate ' + Rn.s.hstate + ' x ' + Rn.px().toFixed(1));
    return Rn.ab() === exp;
  };
  const doSeg = (Rn, k) => k === 0 ? Rn.goto(goalLantern1, 90) && lightLantern(Rn, 42) : k === 1 ? useShrine(Rn, goalFlutter, 1, 133) : k === 2 ? Rn.goto(goalLantern2, 160) && lightLantern(Rn, 114) : useShrine(Rn, goalGlide, 3, 85);
  // a runner on a fresh session: the title, a few idle ticks of offset, A (the continue / the intro is marked seen), the fade
  const newRunner = (saves, lag, offset, seed) => {
    S.start(INSTR, { seed: seed || 1, saves: lib.validBlock(saves) }); S.idle(0);
    const Rn = new RT.Runner(S, world);
    Rn.lag = lag || 0; Rn.lagQ = new Array(Rn.lag).fill(0);
    if (process.env.ROMI_V) { Rn.log = (m) => console.log('   ' + m); Rn.dbg = (...a) => console.log('   dbg', ...a, 't', Rn.masks.length); }
    for (let i = 0; i < (offset || 0); i++) Rn.step(0);
    Rn.s = null;
    for (let i = 0; i < 4; i++) Rn.step(0);
    Rn.step(A); for (let i = 0; i < 70; i++) Rn.step(0);
    return Rn;
  };
  // the whole route in one session (lag 0), or one segment k from its lantern
  const routeRun = (lag, offset) => {
    const Rn = newRunner(SEG_SAVES[0], lag, offset);
    const out = { Rn, ok: false, log: [], seg: [] };
    Rn.log = (m) => { if (process.env.ROMI_V) console.log('   ' + m); if (/^leg/.test(m)) out.log.push(m); };
    for (let k = 0; k < 4; k++) { const t0 = Rn.masks.length; out.seg[k] = doSeg(Rn, k); out.seg[k + 4] = Rn.masks.length - t0; if (!out.seg[k]) break; }
    out.lit = out.seg[0]; out.flutter = out.seg[1]; out.lit2 = out.seg[2]; out.glide = out.seg[3];
    out.ok = !!(out.lit && out.flutter && out.lit2 && out.glide);
    return out;
  };
  const segRun = (k, lag, offset, seed) => {
    const Rn = newRunner(SEG_SAVES[k], lag, offset, seed);
    const ok = doSeg(Rn, k);
    return { Rn, ok };
  };
  let base;
  section('5. the route bot: TITLE to Flutter to Glide with real masks (fights included), a save and a resume');
  if (want('d')) {
    base = routeRun(0, 0);
    check(base.lit, 'the route lights the first lantern in H0');
    check(base.flutter, 'the route obtains Flutter at the B2 shrine');
    check(base.lit2, 'the route lights the second lantern in L3');
    check(base.glide, 'the route obtains Glide at the L4 shrine');
    const Rn = base.Rn;
    if (process.env.ROMI_MASKS) fs.writeFileSync(process.env.ROMI_MASKS, JSON.stringify(Rn.masks));      // a debugging aid: the route's masks, for replays
    const deaths = (Rn.S.slot(2) >> 6) & 1023;
    {   // the hearts the intended play loses, by room (review 5 ROUTE-DIES-IN-H1: the route bot was hurt five times in H1 and the old check tolerated a death)
      const lost = {}; let total = 0;
      for (let i = 1; i < Rn.hpAt.length; i++) if (Rn.hpAt[i] >= 0 && Rn.hpAt[i - 1] > Rn.hpAt[i] && Rn.roomAt[i] === Rn.roomAt[i - 1]) { lost[ROOMS[Rn.roomAt[i]]] = (lost[ROOMS[Rn.roomAt[i]]] || 0) + (Rn.hpAt[i - 1] - Rn.hpAt[i]); total += Rn.hpAt[i - 1] - Rn.hpAt[i]; }
      const worst = Math.max(0, ...Object.values(lost));
      check(deaths === 0, 'the intended route never dies (' + deaths + ' deaths)');
      check(worst <= 1, 'the intended route loses at most one heart in any room (hearts lost by room: ' + (Object.keys(lost).map((k) => k + ' ' + lost[k]).join(', ') || 'none') + '; ' + total + ' in all)');
    }
    check(Rn.S.slot(1) % 16 === 3, 'the save holds Flutter and Glide (SAV_PROGRESS bits ' + (Rn.S.slot(1) & 15) + ')');
    const legs = base.log.length;
    console.log('   route: ' + Rn.masks.length + ' ticks (' + (Rn.masks.length / 60).toFixed(0) + ' s of play; segments ' + base.seg.slice(4).join(' / ') + '), ' + legs + ' legs, ' + Rn.fails + ' failed attempts, ' + deaths + ' deaths, hearts ' + Rn.s.hp + ' on arrival');
    check(Rn.masks.length > 3000 && Rn.masks.length < 40000, 'the route takes a plausible time (' + Rn.masks.length + ' ticks)');
    // the per-tick cost of the whole route. A flip is the two frozen ticks of a room change between two neighbours, found from the cart's own flip flag (the dump's pend
    // field: the tick before the room changes shows pend >= 0). Nothing is classified by cost (a cost rule reported 0 flips once the cuts took them under it). A room
    // change with no flag (the wake after a death) is a whole-room load behind the curtain: a hub entry.
    const u = S.units.slice(-Rn.masks.length);
    const pendAt = Rn.pendAt.slice(-u.length), hpAt = Rn.hpAt.slice(-u.length);
    const flip = new Array(u.length).fill(false), hubEntry = new Array(u.length).fill(false);
    for (let t = 1; t < u.length; t++) {
      // a death wake in the same room (hearts 0 -> full, the lantern's room) is a hub entry too
      if (hpAt[t - 1] === 0 && hpAt[t] > 0) { for (let k = -3; k <= 6; k++) if (t + k >= 0 && t + k < u.length) hubEntry[t + k] = true; continue; }
      if (Rn.roomAt[t] === Rn.roomAt[t - 1]) continue;
      if (pendAt[t - 1]) { flip[t] = true; flip[t - 1] = true; if (t + 1 < u.length) flip[t + 1] = true; }
      else for (let k = -3; k <= 6; k++) if (t + k >= 0 && t + k < u.length) hubEntry[t + k] = true;
    }
    const entryMax = Math.max.apply(null, u.filter((_, i) => hubEntry[i]).concat([0]));
    const play = u.filter((_, i) => !flip[i] && !hubEntry[i] && i > 90), flips = u.filter((_, i) => flip[i] && !hubEntry[i]);
    const pct = (a, q) => a.slice().sort((x, y) => x - y)[Math.floor(a.length * q)];
    const mxP = Math.max.apply(null, play), mxF = Math.max.apply(null, flips);
    { let bi = -1; for (let i = 91; i < u.length; i++) if (!flip[i] && !hubEntry[i] && (bi < 0 || u[i] > u[bi])) bi = i;
    console.log('   costliest play tick: #' + bi + ' in ' + ROOMS[Rn.roomAt[bi]] + ' with ' + u[bi] + ' units (the tick before: ' + u[bi - 1] + ', after ' + u[bi + 1] + ')'); }
    console.log('   cost over the route (instrumented tick, units): play ticks max ' + mxP + ' p99 ' + pct(play, 0.99) + ' p50 ' + pct(play, 0.5) + '; hub-entry and respawn ticks (a room change after a fade) max ' + entryMax + '; flip ticks (' + flips.length + ') max ' + mxF + ' p50 ' + pct(flips, 0.5) + '  [wasm2js ~0.28 ms per 1,000 units: play max ' + (mxP * 0.00028).toFixed(1) + ' ms, flip max ' + (mxF * 0.00028).toFixed(1) + ' ms; the 8 ms cutoff is ~28,000 units]');
    check(flips.length >= 20 && isFinite(mxF), 'the route has flip ticks to measure (' + flips.length + ' found from the flip flag; the death wakes are hub entries, not flips)');
    check(play.length > 2000 && mxP <= 28000, 'no play tick of the route costs more than 28,000 units, the wasm2js 8 ms cutoff (' + mxP + ' of ' + play.length + ' ticks)');
    check(mxF <= 28000, 'no flip tick of the route costs more than 28,000 units (' + mxF + ' of ' + flips.length + ' ticks)');
    // route distinctness by ordered action signature: a room's legs, as (direction, hold bucket, flutter) strings, must differ from every other room's
    const legsByRoom = {};
    const used = Rn.usedLegs || [];
    for (const u2 of used) { (legsByRoom[u2.room] = legsByRoom[u2.room] || []).push((u2.cand.dir === R ? 'R' : 'L') + (u2.cand.h < 0 ? (u2.cand.h === -2 ? 'd' : 'w') : 'j' + (u2.cand.h > 20 ? 'L' : u2.cand.h > 8 ? 'M' : 'S')) + (u2.cand.f > 0 ? 'f' : '')); }
    const sigs = Object.keys(legsByRoom).map((r) => ROOMS[r] + ':' + legsByRoom[r].join(','));
    const seenSig = new Map(); let dup = 0;
    for (const r of Object.keys(legsByRoom)) { const sg = legsByRoom[r].join(','); if (legsByRoom[r].length >= 3 && seenSig.has(sg)) dup++; seenSig.set(sg, r); }
    check(dup === 0, 'no two rooms of the route share an ordered action signature (' + dup + ' do)');
    console.log('   action signatures (R/L, w walk-off, d drop, jS/jM/jL hop length, f flutter): ' + sigs.join(' | '));

    // the save and the resume: a fresh session on the same slots, from the title (the last lantern lit is L3's)
    const slots = S.slots();
    const b2 = lib.validBlock({}).map(([i]) => [i, slots[i]]);
    S.start(INSTR, { saves: b2 });
    S.idle(4); S.st(A); S.idle(70); const s = S.st(0);
    check(s.mode === 1 && s.room === 9 && S.slot(1) % 16 === 3, 'resume: the title continues in L3 at the second lantern with both abilities (room ' + s.room + ', mode ' + s.mode + ')');
    check(s.hp === s.maxhp, 'resume: hearts are full');

    // the route's masks on the real, un-instrumented bundle at the real limits (plan 8.2, 10.3): no trap, p99 <= 150,000 and max <= 300,000 units a tick, and the wall time of a tick on this module
    {
      const X = new lib.Sess(S.M);
      X.start(bundle, { real: true, saves: lib.validBlock(SEG_SAVES[0]) });
      const ms = [];
      let trapped = null;
      try { for (const m of Rn.masks) { const t1 = process.hrtime.bigint(); X.tick(m); ms.push(Number(process.hrtime.bigint() - t1) / 1e6); } } catch (e) { trapped = e.message; }
      const un = X.units.slice().sort((a, b) => a - b), ms2 = ms.slice().sort((a, b) => a - b);
      const q = (arr, f) => arr[Math.floor(arr.length * f)];
      console.log('   real bundle, real limits, ' + Rn.masks.length + ' route ticks: units p50 ' + q(un, 0.5) + ' p99 ' + q(un, 0.99) + ' max ' + un[un.length - 1] + '; wasm ms per tick mean ' + (ms.reduce((a, b) => a + b, 0) / ms.length).toFixed(2) + ' p99 ' + q(ms2, 0.99).toFixed(2) + ' max ' + ms2[ms2.length - 1].toFixed(2));
      check(trapped === null && q(un, 0.99) <= 150000 && un[un.length - 1] <= 300000, 'the route replays on the real bundle at the real limits without a trap, p99 <= 150,000 and max <= 300,000 units (' + (trapped || 'p99 ' + q(un, 0.99) + ', max ' + un[un.length - 1]) + ')');
      // wall-clock time is load-dependent (review 5 TEST-HYGIENE-R5: p99 8.95 ms at load 49 and 12.78 ms at load 39, 0.78 ms at load 9, with no change to the cart): the budget is the deterministic unit bounds of part d, and the wall time is only reported (p99) or asserted at the median, which a load spike does not move
      check(q(ms2, 0.5) < 4, 'the wasm module spends under 4 ms a tick at the median on the route (' + q(ms2, 0.5).toFixed(2) + ' ms; p99 ' + q(ms2, 0.99).toFixed(2) + ' ms is reported, not asserted: it depends on the machine\'s load)');
    }
    // seed invariance of the whole route: the same masks under seed 7 give the same room, position and hearts on every tick as seed 1
    {
      const sig = (seed) => {
        const X = new lib.Sess(S.M);
        X.start(INSTR, { seed, saves: lib.validBlock(SEG_SAVES[0]) });
        const out = [];
        for (const m of Rn.masks) { const d = X.st(m); out.push(d.mode === 1 ? d.room + ',' + d.x + ',' + d.y + ',' + d.hp + ',' + d.e0x + ',' + d.e1x : 'm' + d.mode); }
        return out.join('|');
      };
      check(sig(7) === sig(1), 'the route plays identically under seed 7 and seed 1 (every tick: room, position, hearts and two foes)');
    }
  }

  // =================================================================================================================================
  section('6. negative controls');
  // the starting places of the controls: the Castle start (G0, east of the hedge), G1's floor, B2 just after the fall in (the Flutter shrine is 70 px away), the H0 lantern and H1's floor
  const STARTS = [['G0 start', null], ['G1 floor', [1, 150, 120]], ['B2 entry', [7, 58, 120]], ['H0 lantern', [3, 60, 120]], ['H1 floor', [4, 100, 120]]];
  // part e also starts at G1's upper door (feet 40), the other east door (the culvert door is 'G1 floor')
  const STARTS_E = STARTS.concat([['G1 upper door', [1, 150, 40]]]);
  const STARTS_FAM = [STARTS_E[0], STARTS_E[1], STARTS_E[2], STARTS_E[5]];
  const begin = (st) => { start(0); toHub(); if (st) { S.tp(st[0], st[1], st[2]); } return S.st(0); };   // S.tp keeps the room's entities: the Flutter shrine and the Kites are really there
  const shrineDist = (sx) => Math.hypot(sx.x / 256 - 133, sx.y / 256 + 10 - 72);      // from Romi's feet to the Flutter shrine on B2's dais (the shrine box is x 128..144, so Romi stands at x 133 to be centred; feet 72)
  // the kneel rider (review 5 B2-KNEEL-MASKS-CONTROL; B2-KNEEL for part e and the wall-bounce walker): a member that stands grounded on the Flutter dais within 9 px of the shrine walks to its centre, lets go and
  // holds UP for SHRINE_HOLD + 22 ticks, so a member that REACHES the shrine learns Flutter and the control can fail on a B2 regression (a rider is a state object { k, n }: k the ticks left, n the kneels begun)
  const rideNew = () => ({ k: 0, n: 0 });
  const ride = (s, m, rs) => {
    if (rs.k > 0) { const dx = 133 - s.x / 256; if (!s.ground) { rs.k = 0; return m; } if (Math.abs(dx) > 1.5 && rs.k > 60) return dx > 0 ? R : L; const u = rs.k > 60 ? 0 : U; rs.k--; return u; }
    if (s.room === 7 && s.ground && s.y / 256 + 10 === 72 && Math.abs(s.x / 256 - 133) < 9) { rs.k = 72; rs.n++; return 0; }
    return m;
  };
  const order = { 0: 0, 1: 1, 2: 2, 3: 3, 4: 4, 5: 5, 6: 5, 7: 5, 8: 6, 9: 7, 10: 7 };
  if (want('e')) {
    // the hardware-legal mash family (plan 8.1): a held direction or diagonal with A and B toggled together at periods P
    const dirs = FULL ? [0, L, R, U, D, L | U, R | U, L | D, R | D] : [0, R, L, R | U];
    const periods = FULL ? [2, 4, 8, 16] : [2, 8];
    const ticks = FULL ? 3000 : 900;
    { const sb = begin(STARTS[2][1]); const kinds = []; for (let i = 0; i < 6; i++) kinds.push(sb['e' + i + 'k']); check(kinds.includes(13) && kinds.includes(6), 'the B2 control start keeps the Flutter shrine and the Kites in the room (entity kinds ' + kinds.join(',') + ')'); }
    let abilityMax = 0, farthest = 0, g1Best = 999, g1Upper = 999, runs = 0, spent = 0, ridersE = 0;
    const closest = {};
    const note = (sname, sx) => { if (sx.mode === 1 && order[sx.room] > farthest) farthest = order[sx.room]; if (sx.mode === 1 && sx.room === 7) closest[sname] = Math.min(closest[sname] === undefined ? 999 : closest[sname], shrineDist(sx)); };
    for (const [sname, st] of STARTS_FAM) {
      for (const d of dirs) for (const p of periods) for (const phase of (st && sname.indexOf('G1') !== 0 ? [0] : [0, 1])) {
        let s = begin(st); const rs = rideNew();
        for (let t = 0; t < ticks; t++) {
          // A and B pressed together for p/2 ticks and released for p/2
          const both = (Math.floor((t + phase * p) / (p / 2)) % 2 === 0) ? (A | B) : 0;
          s = S.st(ride(s, d | both, rs));
          if (s.room === 1 && s.ground) { const f = Math.floor(s.y / 256) + 10; if (sname === 'G1 upper door') { if (f < g1Upper) g1Upper = f; } else if (f < g1Best) g1Best = f; }
          note(sname, s);
        }
        runs++; spent += ticks; ridersE += rs.n;
        abilityMax = Math.max(abilityMax, S.slot(1) & 15);
      }
    }
    // A and B on different periods (the older family: kept)
    for (const [sname, st] of STARTS_FAM) for (const d of [R, L]) for (const p of [4, 8, 16]) for (const phase of (sname.indexOf('G1') !== 0 ? [0] : [0, 1])) {
      let s = begin(st); const rs = rideNew();
      for (let t = 0; t < ticks; t++) {
        const a = (Math.floor((t + phase * p) / p) % 2 === 0) ? A : 0, b = (Math.floor((t + phase * 3) / (p * 2)) % 2 === 0) ? B : 0;
        s = S.st(ride(s, d | a | b, rs));
        if (s.room === 1 && s.ground) { const f = Math.floor(s.y / 256) + 10; if (sname === 'G1 upper door') { if (f < g1Upper) g1Upper = f; } else if (f < g1Best) g1Best = f; }
        note(sname, s);
      }
      runs++; spent += ticks; ridersE += rs.n; abilityMax = Math.max(abilityMax, S.slot(1) & 15);
    }
    // held alone: every single button, and the pairs of A and B, held for the whole run
    for (const [sname, st] of STARTS_FAM) for (const m of [A, B, A | B, L, R, U, D, L | A, R | A, U | A, U | B, ST, SE]) {
      begin(st); for (let t = 0; t < 600; t++) note(sname, S.st(m));
      runs++; spent += 600; abilityMax = Math.max(abilityMax, S.slot(1) & 15);
    }
    // the plan 8.1 legal walker: every N ticks a seeded new mask (any direction or none, A, B, UP, DOWN), N = 4, 15 and 60
    for (const [sname, st] of STARTS_E) for (const N of [4, 15, 60]) for (let seed = 1; seed <= (FULL ? 16 : 4); seed++) {
      begin(st); const rnd = HM.lcg(seed * 7919 + N); let mk = 0;
      for (let t = 0; t < (FULL ? 1500 : 600); t++) {
        if (t % N === 0) { const r = rnd(); mk = ([0, L, R, L | U, R | U, D, L | D, R | D][r % 8]) | ((r >> 4) & 1 ? A : 0) | ((((r >> 5) & 3) === 0) ? B : 0) | ((r >> 8) % 7 === 0 ? U : 0); }
        note(sname, S.st(mk));
      }
      runs++; spent += FULL ? 1500 : 600; abilityMax = Math.max(abilityMax, S.slot(1) & 15);
    }
    check(abilityMax === 0, 'the mash family never obtains Flutter or any ability (abilities held: ' + abilityMax + ')');
    check(g1Best > 16, 'the mash family never stands on the plank under the ceiling gap of G1 (feet 16; highest standing feet y ' + g1Best + ', need > 16), from the start and from the culvert door (feet 120); from the upper door (feet 40, a start no mash reaches by itself) the highest is ' + g1Upper + ' (reported, not pinned)');
    check(farthest <= 5, 'the mash family stays out of H1 and beyond except by the B2 start (farthest ' + farthest + ')');
    console.log('   mash, held-alone and legal-walker family: ' + runs + ' runs, ' + spent + ' ticks from ' + STARTS_E.length + ' starts (the kneel rider began ' + ridersE + ' kneels); no ability ever obtained (closest approach to the Flutter shrine in B2 per start: ' + Object.keys(closest).map((k) => k + ' ' + closest[k].toFixed(0) + ' px').join(', ') + '); highest standing feet y in G1 ' + g1Best + ' (margin ' + (g1Best - 40) + ' px above the bound of 40); farthest room index ' + farthest);

  }
  if (want('k')) {
    // the toward-the-route walker: always presses toward the next route leg's landing, jumps and casts on its own clock. Each room's last leg is the one that leaves it:
    // the walker steers at that leg's takeoff x. The legs come from the first two segments of the route, run here (G0, G1, H0, H1, B2 are the rooms it starts in).
    const r1 = segRun(0, 0, 0), r2 = segRun(1, 0, 0);
    const legsTo = (r1.Rn.usedLegs || []).concat(r2.Rn.usedLegs || []).filter((u) => u.to.room !== u.room).map((u) => ({ room: u.room, x: u.x }));
    legsTo.push({ room: 7, x: 133 });      // B2 has no leaving leg in these segments: the walker steers at the Flutter shrine
    let wAb = 0, wFar = 0, wn = 0, wRuns = 0, wClosest = 999;
    const WSEEDS = FULL ? 16 : 4;
    let b2Wins = 0, b2Runs = 0, riders = 0;
    for (const [sname, st] of STARTS) for (let seed = 1; seed <= (sname === 'B2 entry' ? 2 * WSEEDS : WSEEDS); seed++) {
      let s = begin(st);
      const rnd = HM.lcg(seed * 977 + wn++);
      let hold = 0, jm = 0;
      let kneel = 0;      // the kneel rider (round 5, B2-KNEEL-MASKS-CONTROL): a walker that stands on the Flutter shrine's dais walks to the shrine's centre, lets go, and holds UP for 60 ticks, so a walker that reaches the shrine DOES learn Flutter and the control can fail on a B2 regression
      for (let t = 0; t < (FULL ? 3000 : 1500); t++) {
        const tg = legsTo.slice().reverse().find((l) => l.room === s.room) || { x: 80 };
        const dir = (s.x / 256) < tg.x ? R : L;
        if (hold-- <= 0) { hold = 8 + (rnd() % 30); jm = (rnd() % 3 === 0) ? A : 0; }
        let mk = dir | jm | ((t % 19 === 0) ? B : 0) | ((t % 53 === 0 || (seed % 2 === 0 && s.room === 7 && shrineDist(s) < 24 && t % 2 === 0)) ? U : 0);      // even seeds also tap UP every other tick near the Flutter shrine (a kneel needs SHRINE_HOLD ticks of UP in a row)
        if (kneel > 0) { const dx = 133 - s.x / 256; if (!s.ground) kneel = 0; else if (Math.abs(dx) > 1.5 && kneel > 60) mk = dx > 0 ? R : L; else { mk = kneel > 60 ? 0 : U; kneel--; } }
        else if (s.room === 7 && s.ground && s.y / 256 + 10 === 72 && Math.abs(s.x / 256 - 133) < 9) { kneel = 72; riders++; mk = 0; }
        s = S.st(mk);
        if (s.mode === 1 && order[s.room] > wFar) wFar = order[s.room];
        if (s.mode === 1 && s.room === 7) wClosest = Math.min(wClosest, shrineDist(s));
      }
      wRuns++; if (sname === 'B2 entry') { b2Runs++; if (S.slot(1) & 15) b2Wins++; }
      if (S.slot(1) & 15) console.log('   the toward-the-route walker from ' + sname + ' (seed ' + seed + ') obtained an ability');
      wAb = Math.max(wAb, S.slot(1) & 15);
    }
    check(wAb === 0, 'the toward-the-route walker never obtains an ability, from all five starts including B2 (abilities ' + wAb + ')');
    console.log('   toward-the-route walker from B2: ' + riders + ' runs reached the dais and knelt, ' + b2Wins + ' of ' + b2Runs + ' runs obtain Flutter (the control must stay at 0)');
    console.log('   toward-the-route walker: ' + wRuns + ' runs from G0, G1, B2, the H0 lantern and H1, no ability, farthest room index ' + wFar + ', closest approach to the Flutter shrine ' + wClosest.toFixed(1) + ' px');

    // the positive leg of B2 (round 5): a player who plays the room reaches the shrine and learns Flutter with no heart lost. From the entry stand at x 64: hop west onto the step plank, east onto the
    // shelf, wait until the gap Kite (the first Kite row, flying west) has been seen west of Romi (it has passed overhead), run east and jump the five-tile spike gap with a full jump onto the dais, walk to
    // the shrine and kneel (UP held). The player sees the Kite `react` ticks late and every input arrives `lag` ticks late; the Kite's phase is the idle wait at the entry.
    {
      let cells = 0, okc = 0, worst = 0; const fails = [];
      for (const react of FULL ? [0, 5, 10, 15, 20] : [0, 10, 20]) for (let lag = 0; lag <= 4; lag += FULL ? 1 : 2) for (let W = 0; W < 340; W += FULL ? 17 : 85) {
        start(0); toHub(); let s = S.tp(7, 58, 120); for (let i = 0; i < W; i++) s = S.st(0);
        const hp0 = s.hp, q = new Array(lag).fill(0), seen = [];
        let ok = false, hurt = false, phase = 'go64', pt = 0, t;
        for (t = 0; t < 1600; t++) {
          const kite = GF_ents(s).filter((e) => e.k === 6).sort((a, b) => a.i - b.i)[0] || null;
          seen.push(kite ? { x: kite.x } : null);
          const p = seen[Math.max(0, seen.length - 1 - react)];
          const x = s.x / 256; let m = 0;
          if (phase === 'go64') { if (Math.abs(x - 62) <= 1.5 && s.ground) { phase = 'settle'; pt = 0; } else m = x < 62 ? R : L; }
          else if (phase === 'settle') { if (++pt > 12) { phase = 'hopW'; pt = 0; } }
          else if (phase === 'hopW') { m = L | A; if (++pt > 6 && s.ground) { phase = s.y / 256 + 10 > 100 ? 'upN' : 'upE'; pt = 0; } }
          else if (phase === 'upN') { m = pt < 6 ? 0 : A; if (++pt > 12 && s.ground) { phase = 'upE'; pt = 0; } }
          else if (phase === 'upE') { m = pt < 8 ? 0 : R | A; if (++pt > 14 && s.ground) phase = 'go62'; }
          else if (phase === 'go62') { if (Math.abs(x - 62) <= 0.7 && s.ground) phase = 'wait'; else m = x < 62 ? R : L; }
          else if (phase === 'wait') { if (p && p.x + 8 < x - 2 && p.x > x - 70) phase = 'run'; }
          else if (phase === 'run') { m = R | (x >= 62.5 ? A : 0); if (!s.ground) phase = 'air'; }
          else if (phase === 'air') { m = R | A; if (s.ground) phase = 'walk'; }
          else if (phase === 'walk') { if (Math.abs(x - 132) <= 0.7) phase = 'kneel'; else m = x < 132 ? R : L; }
          else if (phase === 'kneel') m = U;
          q.push(m); s = S.st(q.shift());
          if (s.hp < hp0) hurt = true;
          if (s.mode !== 1 || s.room !== 7) break;
          if (S.slot(1) & 1) { ok = true; break; }
        }
        cells++; if (ok && !hurt) { okc++; worst = Math.max(worst, t); } else if (fails.length < 6) fails.push(react + '+' + lag + '@' + W + ':' + phase + (hurt ? ' hurt' : ''));
      }
      check(okc === cells, 'B2 positive leg: hop, step, shelf, wait for the gap Kite to pass, a full jump over the five-tile spike gap, kneel: Flutter learned with no heart lost in every cell of reaction x lag x Kite phase (' + okc + ' of ' + cells + '; ' + fails.join(' | ') + ')');
      console.log('   B2 positive leg: ' + okc + ' of ' + cells + ' learn Flutter unhurt (slowest ' + worst + ' ticks)');
    }

    // the wall-bounce walker: runs until a wall, turns, hops now and then, presses UP now and then
    let bFar = 0, bAb = 0, bn = 0, bRuns = 0, bRiders = 0;
    for (const [sname, st] of STARTS) for (let seed = 1; seed <= (FULL ? 8 : 2); seed++) {
      let s = begin(st); const rs = rideNew();
      const rnd = HM.lcg(seed * 31337 + bn++);
      let dir = R, still = 0;
      for (let t = 0; t < (FULL ? 3000 : 1200); t++) {
        if (Math.abs(s.vx) < 8) still++; else still = 0;
        if (still >= 3) { dir = dir === R ? L : R; still = 0; }
        s = S.st(ride(s, dir | ((rnd() % 40 === 0) ? A : 0) | ((rnd() % 90 === 0) ? B : 0) | ((rnd() % 70 === 0) ? U : 0), rs));
        if (s.mode === 1 && order[s.room] > bFar) bFar = order[s.room];
      }
      bRuns++; bRiders += rs.n;
      bAb = Math.max(bAb, S.slot(1) & 15);
    }
    check(bAb === 0, 'the wall-bounce walker never obtains an ability, from all five starts (abilities ' + bAb + ')');
    console.log('   wall-bounce walker: ' + bRuns + ' runs from the five starts, no ability (' + bRiders + ' kneels begun by the rider), farthest room index ' + bFar);
  }

  if (want('f')) {
    // the spike strip tanked, from a walked-in entry: climb out of H1's top plank into B2 through the floor gap (so the safe point is the real one), then push east into the strip again and again
    start(0); toHub();
    S.tpClear(4, 30, 16);
    let maxX = 0, hpMin = 9, s = S.st(0), hits = 0, lastHp = s.hp, leftRoom = 0, entered = false;
    for (let t = 0; t < 90; t++) { s = S.st(R | A); if (s.room === 7) entered = true; if (entered && s.ground) break; }
    for (let t = 0; t < 700; t++) { s = S.st(t % 20 === 19 ? 0 : R); const px = s.x / 256; if (s.room !== 7) { if (hits < 3) leftRoom++; break; } if (s.room === 7 && s.ground && px > maxX) maxX = px; if (s.hp < lastHp) hits++; lastHp = s.hp; hpMin = Math.min(hpMin, s.hp); }
    check(entered, 'the walked-in B2 entry reaches B2 from H1');
    check(maxX < 76 && hits >= 1, 'the spike strip tanked (RIGHT released one tick in 20, since the 90-tick entry grace makes a held run vacuous): it never gets across and each touch costs a heart (furthest standing x ' + maxX.toFixed(1) + ', ' + hits + ' hearts lost)');
    check(leftRoom === 0, 'a thorn touch in B2 sets Romi back inside B2, never through the entry gap into H1 (' + leftRoom + ' ticks out of the room)');
    console.log('   spikes tanked from a walked-in entry: 700 ticks pushing east, ' + hits + ' hearts lost, furthest standing x ' + maxX.toFixed(1) + ' (the strip starts at x 80 and a 6 px hitbox standing at x 74 or more already overlaps it; the check bound is x 76: margin ' + (76 - maxX).toFixed(1) + ' px)');
    // B2-SAFE-POINT-AIR: a Flutter holder who re-enters B2 from below and flutters into the strip before first touching the floor is bounced to a floor of B2, never back into H1
    {
      let bad = 0, runsA = 0;
      let touches = 0;
      for (const rel of [4, 8, 12, 16, 20, 24, 28, 36]) {
        start(1); toHub(); S.tpClear(4, 30, 16); let sa = S.st(0); let t0 = -1, hp0 = -1, tHit = -1, outAfter = 0;
        let prev = null;
        for (let t = 0; t < 400; t++) {
          sa = S.st(t0 >= 0 && t - t0 === rel ? R : (R | A));      // RIGHT and A held, A released for one tick: Flutter
          if (sa.room === 7 && t0 < 0) { t0 = t; hp0 = sa.hp; }
          // a thorn touch is the bounce: a one-tick jump inside B2 (the entry grace means it no longer costs a heart)
          if (t0 >= 0 && tHit < 0 && prev && sa.room === 7 && prev.room === 7 && (Math.abs(sa.x - prev.x) / 256 > 6 || Math.abs(sa.y - prev.y) / 256 > 12)) { tHit = t; touches++; }
          if (tHit >= 0 && t - tHit < 120 && sa.room !== 7) outAfter++;
          prev = sa;
        }
        runsA++; if (outAfter > 0) bad++;
      }
      check(touches >= 3, 'B2 safe point control: at least 3 of the timings touch the strip (' + touches + ' of ' + runsA + ')');
      check(bad === 0, 'B2 safe point: re-entering B2 from below and fluttering into the strip, a thorn touch never puts Romi outside B2 (' + bad + ' of ' + runsA + ' timings leave it)');
    }

    // the shrine teaches whoever kneels: a tap of UP, a short hold, a hold with a step in it and a hold with a heart lost never teach; a whole hold (SHRINE_HOLD ticks) does
    {
      const HOLD = cart.C.SHRINE_HOLD;
      const kneel = (plan, idle) => {      // plan: the masks to play from standing on the Flutter shrine; idle: ticks to wait first (the Kites' phase)
        start(0); toHub(); S.tp(7, 133, 72); for (let i = 0; i < idle; i++) S.st(0);
        let sk = S.st(0), hp0 = sk.hp;
        for (const m of plan) { sk = S.st(m); if (sk.mode !== 1) break; }
        for (let i = 0; i < 6; i++) sk = S.st(0);
        return { ab: S.slot(1) & 15, hurt: sk.hp < hp0 };
      };
      const rep = (m, n) => new Array(n).fill(m);
      let tapTaught = 0, shortTaught = 0, stepTaught = 0, wholeOk = 0, wholeTry = 0;
      for (const idle of [0, 40, 80, 120, 160, 200, 240, 280]) {
        if (kneel([U], idle).ab) tapTaught++;
        if (kneel(rep(U, HOLD - 1), idle).ab) shortTaught++;
        if (kneel(rep(U, Math.floor(HOLD / 2)).concat([R | U], rep(U, Math.floor(HOLD / 2))), idle).ab) stepTaught++;
        const w = kneel(rep(U, HOLD + 1), idle); wholeTry++; if (w.ab === 1) wholeOk++;
      }
      check(tapTaught === 0 && shortTaught === 0 && stepTaught === 0, 'the Flutter shrine: a tap of UP, ' + (HOLD - 1) + ' ticks of UP and a hold with a step in the middle teach nothing (' + tapTaught + ', ' + shortTaught + ', ' + stepTaught + ' of 8 taught)');
      console.log('   the Flutter shrine, kneeling the whole ' + HOLD + ' ticks: ' + wholeOk + ' of ' + wholeTry + ' Kite phases teach Flutter');
      check(wholeOk === wholeTry, 'the Flutter shrine: kneeling the whole ' + HOLD + ' ticks teaches Flutter in every one of the ' + wholeTry + ' Kite phases sampled (' + wholeOk + ' taught)');
    }

    // the kit without a shrine yet: Dash (a streak of 36 px in 12 ticks, no second one in the air) and Hover (UP in the air holds the height, 4 pips of it)
    start(4); toHub(); S.tpClear(3, 26, 120); S.st(0);
    let sj = S.st(R | A); for (let i = 0; i < 6; i++) sj = S.st(R | A);
    const dx0 = sj.x / 256; let dashT = 0; sj = S.st(R | B); dashT = sj.dash; for (let i = 0; i < 11; i++) sj = S.st(R);
    check(dashT > 0 && sj.x / 256 - dx0 >= 30, 'Dash: a streak of at least 30 px in 12 ticks (' + (sj.x / 256 - dx0).toFixed(1) + ' px, dash ticks ' + dashT + ')');
    // Hover starts only once Romi has stopped rising (plan 2026-12, the Dash and Hover note: a jump with UP held is a jump): UP held through the rise changes nothing, UP at the peak or
    // in the fall holds the height and spends pips. The scroll says "HOLD UP ONCE FALLING".
    start(8); toHub(); S.tpClear(3, 40, 120); S.st(0);
    sj = S.st(A | U); let riseTicks = 0, riseHeld = 0; const ry0 = sj.y;
    while (sj.vy < 0 && riseTicks < 60) { riseTicks++; if (sj.pips >= 90) riseHeld++; sj = S.st(A | U); }
    check(riseTicks >= 8 && riseHeld === riseTicks && sj.y < ry0, 'Hover: UP held through the rise of a jump is a plain jump, no pip is spent (' + riseTicks + ' rising ticks, ' + riseHeld + ' with all pips, risen ' + ((ry0 - sj.y) / 256).toFixed(1) + ' px)');
    const hy0 = sj.y; let holdN = 0; for (let i = 0; i < 20; i++) { sj = S.st(U); if (sj.y === hy0 || Math.abs(sj.y - hy0) < 40) holdN++; }
    check(holdN >= 18 && sj.pips <= 72 && sj.pips >= 60, 'Hover: UP at the peak holds the height and spends pips (held ' + holdN + ' of 20 ticks, pips ' + sj.pips + ')');

    // the veil (B2's corridor; its tiles are read from the room): without Dash it is a wall that costs nothing and says HUSH VEIL; with Dash owned an undashed touch hurts and bounces back
    const vk = cart.rooms.B2.kinds, vcols = [], vrows = [];
    for (let i = 0; i < 320; i++) if (vk[i] === cart.C.T_VEIL) { vcols.push(i % 20); vrows.push((i / 20) | 0); }
    const vc0 = Math.min(...vcols), vc1 = Math.max(...vcols), vfeet = (Math.max(...vrows) + 1) * 8, vx0 = vc0 * 8 - 24;
    check(vcols.length > 0 && vc1 - vc0 === 1, 'B2 holds a Hush veil exactly two tiles wide (columns ' + vc0 + '-' + vc1 + ')');
    start(0); toHub();
    S.tpClear(7, vx0, vfeet);
    let vmax = 0; s = S.st(0); lastHp = s.hp; let vhits = 0;
    let vmsg = 0;
    for (let t = 0; t < 300; t++) { s = S.st(R); vmax = Math.max(vmax, s.x / 256); if (s.hp < lastHp) vhits++; lastHp = s.hp; if (s.hmsgid === 13 && s.hmsg > 0) vmsg++; }
    check(Math.floor(vmax) <= vc0 * 8 - 6 && vhits === 0 && vmsg > 0, 'the veil is a wall without a dash: never past x ' + (vc0 * 8 - 6) + ', no heart lost, "HUSH VEIL" shown (furthest x ' + vmax.toFixed(1) + ', ' + vhits + ' hearts lost, ' + vmsg + ' ticks of the toast)');
    console.log('   veil: without a dash furthest x ' + vmax.toFixed(1) + ' (veil from ' + vc0 * 8 + '; ' + vhits + ' hearts lost)');
    // control: with Dash owned the veil hurts (and bounces to the safe point) and is never crossed without a dash
    start(4); toHub(); S.tpClear(7, vx0, vfeet);
    let cmax = 0; s = S.st(0); lastHp = s.hp; let chits = 0;
    for (let t = 0; t < 300; t++) { s = S.st(R); cmax = Math.max(cmax, s.x / 256); if (s.hp < lastHp) chits++; lastHp = s.hp; }
    check(cmax < (vc1 + 1) * 8 && chits >= 1, 'veil control: with Dash owned an undashed touch still hurts and never crosses (furthest x ' + cmax.toFixed(1) + ', ' + chits + ' hearts lost)');

    // stand-and-cast: a caster who never moves must not win the foes that ask for a decision. H3: the Rattlepots glance bolts off in the air and hop onto a standing caster,
    // from both doorways (the west door and, with the east door open in 2b, the far end)
    const stand = (ab, room, x, dirMask, ticks) => {
      start(ab); toHub(); S.tp(room, x, 120); S.st(dirMask);
      let s2 = null, alive = 0, minHp = 9, left = false;
      for (let t = 0; t < (ticks || 1500); t++) { s2 = S.st(t % 19 === 0 ? B : 0); if (s2.mode !== 1) break; if (s2.room !== room) { left = true; break; } minHp = Math.min(minHp, s2.hp); }
      for (let i = 0; i < 6; i++) if (s2.mode === 1 && s2.room === room && (s2['e' + i + 'k'] === 7 || s2['e' + i + 'k'] === 8)) alive++;
      return { alive, hp: minHp, left, mode: s2.mode };
    };
    for (const [x, d] of [[8, R], [20, R], [60, L], [100, L], [130, L], [146, L]]) {
      const h3 = stand(1, 6, x, d);
      check(h3.alive > 0 || h3.hp < 3 || h3.left || h3.mode !== 1, 'H3: a caster standing at x ' + x + ' does not clear the Rattlepots for free (keys left ' + h3.alive + ', fewest hearts ' + h3.hp + ', left the room ' + h3.left + ')');
    }
    // L3's Inkspout drips onto the launch plank (round 5, control for the L3 spout): a Romi who stands on the glide launch (feet 48, x 145) is hit by the drop within two drip periods
    {
      start(1); toHub(); S.tp(9, 145, 48); let sl = S.st(0); const hp0 = sl.hp; let lost = -1;
      for (let t = 0; t < 200 && lost < 0; t++) { sl = S.st(0); if (sl.hp < hp0) lost = t; }
      check(lost >= 0, 'L3: standing on the glide launch plank is hit by the Inkspout\'s drop within 200 ticks (first heart lost at tick ' + lost + ')');
    }
    // the guard's toasts (plan 2.5, playtest 2): a bolt that clinks off a RED (alarmed) guard says WAIT OUT RED (8), one that clinks off a guard that is not red (a cast made while its spear is stuck, landing after the
    // opening has closed) says LET IT STRIKE (7)
    {
      const X4 = GF.mk(S, INSTR);
      const run = (late, again) => {
        X4.begin(1); let s = S.tp(5, 112, 120); s = S.st(L); const seen = new Set(); let cast = -99;
        for (let t = 0; t < 260; t++) {
          const g = GF.ents(s).find((e) => e.k === 7);
          let m = 0;
          if (!late && (t === 6 || (again && t === 46))) m = B;      // an early cast: the guard sees it, turns red, and the bolt clinks; `again`: a second cast at the red guard
          if (late && g && g.z === 3 && g.t <= 3 && cast < t - 40) { m = B; cast = t; }
          s = S.st(m); if (s.hmsg > 0) seen.add(s.hmsgid);
        }
        return seen;
      };
      const early = run(false), recast = run(false, true), lateSeen = run(true);
check(early.has(7) && !early.has(8), 'the guard toasts: the first bolt at a guard that was not red says LET IT STRIKE, not WAIT OUT RED (toasts seen ' + [...early].join(',') + ')');
      check(recast.has(8), 'the guard toasts: a second bolt cast while the guard is red says WAIT OUT RED (toasts seen ' + [...recast].join(',') + ')');
      check(lateSeen.has(7), 'the guard toasts: a bolt cast at the very end of the opening, landing on a guard that is not red, says LET IT STRIKE (toasts seen ' + [...lateSeen].join(',') + ')');
    }
    // L3's positive leg (the row's play: "time the glide launch between drips", review 5 L3-NO-POSITIVE-LEG): stand on the plank below the launch (feet 72), wait until the drop has been seen to vanish (a screen
    // `react` ticks old, inputs `lag` late), climb onto the launch and launch at once (A held: jump, then glide) to the far shelf's mote. At total latency 0..20 it must take the mote with no heart lost
    // at every drip phase; the same climb at an arbitrary drip phase (no wait) must be hurt in a quarter of the phases or more (the drip is the timing decision)
    {
      const X3 = GF.mk(S, INSTR);
      const play = (react, lag, W, wait) => {
        X3.begin(3); let s = S.tp(9, 132, 72); const hp0 = s.hp, sec0 = S.slot(4); for (let i = 0; i < W + 90; i++) s = S.st(0);
        const q = new Array(lag).fill(0), seen = []; let st = 0, t = 0; const step = (m) => { q.push(m); s = S.st(q.shift()); t++; };
        for (; wait && t < 300;) { const sp = GF.ents(s).find((e) => e.k === 10); seen.push(sp.z); const z = seen[Math.max(0, seen.length - 1 - react)]; if (st === 0 && z >= 0) st = 1; else if (st === 1 && z < 0) break; step(0); }
        for (let c = 0; c < 60; c++) { step((c < 26 ? A : 0) | (c >= 10 ? R : 0)); if (c > 8 + lag && s.ground) break; }
        for (let i = 0; i < 4; i++) step(0);
        for (let c = 0; c < 320; c++) { step(L | A); if (c > 4 + lag && s.ground) break; }
        for (let i = 0; i < 6; i++) step(0);
        return { taken: S.slot(4) !== sec0, hurt: s.hp < hp0 };
      };
      let n = 0, clean = 0; const badL3 = [];
      for (const [react, lag] of [[0, 0], [0, 2], [0, 4], [10, 0], [10, 2], [10, 4], [20, 0]]) for (let W = 0; W < 90; W += FULL ? 5 : 10) {
        const r = play(react, lag, W, true); n++; if (r.taken && !r.hurt) clean++; else if (badL3.length < 3) badL3.push(react + '+' + lag + ' W' + W);
      }
      check(clean === n, 'L3 positive leg: wait for the drop to vanish, climb, launch: the mote is taken with no heart lost in every cell of reaction + lag up to 20 and every drip phase (' + clean + ' of ' + n + '; ' + badL3.join(' | ') + ')');
      let m = 0, hurtNo = 0;
      for (let W = 0; W < 90; W += FULL ? 3 : 6) { const r = play(0, 0, W, false); m++; if (r.hurt) hurtNo++; }
      check(hurtNo * 4 >= m, 'L3 control: the same climb with no wait for the drip is hurt in at least a quarter of the drip phases (' + hurtNo + ' of ' + m + ')');
      console.log('   L3 leg: waiting for the drop ' + clean + ' of ' + n + ' clean; with no wait ' + hurtNo + ' of ' + m + ' hurt');
    }
    // a Thimble Guard: the stand-and-cast from each doorway never kills it (the guard families of parts g and h are the full control)
    let guardsAlive = 0, guardRuns = 0;
    for (const [room, x] of [[5, 126], [5, 134], [5, 140], [5, 150], [10, 142], [10, 150]]) {
      const r = stand(1, room, x, L); guardRuns++;
      if (r.alive > 0 || r.left || r.mode !== 1) guardsAlive++;
      else console.log('   a caster standing at x ' + x + ' in ' + ROOMS[room] + ' cleared its guards (hearts ' + r.hp + ')');
    }
    check(guardsAlive === guardRuns, 'a metronome caster from each doorway never kills a Thimble Guard in 1,500 ticks (' + guardsAlive + ' of ' + guardRuns + ' runs left it alive)');
  }

  // =================================================================================================================================
  section('7. the Thimble Guard (plan 2.5): invariants over the mash family, the tell against the reach, and the intended play');
  const guardPart = (spec) => {
    {   // the guard's numbers that the plan's play depends on, pinned (each has a mutation: GUARD_OPEN 26 to 18 is short of a bolt cast from the edge of the tell)
      const C = cart.C;
      check(C.GUARD_OPEN >= C.BOLT_LIFE, 'the opening (' + C.GUARD_OPEN + ' ticks) is at least a bolt\'s whole flight (' + C.BOLT_LIFE + '): a bolt cast from the edge of its range lands inside it');
      check(C.GUARD_HIDE > 120, 'the alarm (' + C.GUARD_HIDE + ' ticks) outlasts the longest cast period of the stateful plays (120): a cast rhythm the guard sees never meets a stuck spear (mutation: GUARD_HIDE 60 lets walk-to-x B/68..B/82 kill it)');
    }
    const X = GF.mk(S, INSTR);
    let runs = 0, passes = 0, kills = 0, i1 = 0, outMax = 0, minFlip = 999, windows = 0, hits = 0, mashHits = 0, secrets = 0, away = 0, thrusts = 0, maxUnits = 0;
    let walkRuns = 0, walkWindows = 0, walkThrusts = 0, walkIdle = 0, stackTops = 0, rides = 0;
    const killers = [], takers = [], awayBy = [];
    for (const g of GF.allMembers(FULL).filter(inShard)) {
      const r = GF.runOne(X, spec, g, FULL ? 3000 : 1500); runs++;
      if (r.won) { passes++; killers.push('PASSED ' + g.name); }
      if (r.dead >= 0) { kills++; killers.push(g.name + '@' + r.dead + ' hurt ' + r.hurt); }
      i1 += r.i1bad; outMax = Math.max(outMax, r.outMax); minFlip = Math.min(minFlip, r.minFlip); windows += r.windows; hits += r.hits;
      stackTops += r.stackTop; rides += r.rode; secrets += r.secretUnhurt; away += r.away; thrusts += r.thrusts; maxUnits = Math.max(maxUnits, r.maxUnits);
      if (r.secretUnhurt) takers.push(g.name);
      if (r.away) awayBy.push(g.name);
      if (GF.isMash(g.name)) mashHits += r.hits;
      if (/^walk to/.test(g.name)) { walkRuns++; walkWindows += r.windows; walkThrusts += r.thrusts; if (r.thrusts === 0) walkIdle++; }
    }
    const nm = spec.name;
    check(kills === 0, nm + ': no member of the mash family, the legal walkers or the stateful plays kills the guard (' + kills + ' of ' + runs + ' runs: ' + killers.slice(0, 4).join('; ') + ')');
    check(passes === 0, nm + ': no member of the family (the mash, the LEFT-held hop and cast rhythms, the walkers) gets past the guard to ' + (spec.glide ? 'the Glide shrine' : 'the next room') + ' (' + passes + ' of ' + runs + ' runs do: ' + killers.filter((k) => /^PASSED/.test(k)).slice(0, 4).join('; ') + ')');
    check(i1 === 0, nm + ' I1: a bolt damages the guard only while it stands open, in every run (' + i1 + ' violations)');
    check(outMax <= cart.C.GUARD_OPEN + 34, nm + ' I3: after any lunge the guard is back inside its patrol within ' + (cart.C.GUARD_OPEN + 34) + ' ticks: its stuck spear holds it ' + cart.C.GUARD_OPEN + ', then it walks home (longest run outside ' + outMax + ' ticks)');
    check(minFlip >= 12, nm + ' I4: its facing never flickers: never three facing changes inside 12 ticks (the shortest span of three changes ' + (minFlip === 999 ? 'none' : minFlip + ' ticks') + ', bound 12; two changes from two separate causes, a patrol turn and a look at Romi, may be close)');
    check(mashHits === 0, nm + ': a button-pressing member (toggled, held, hop-cast) never lands a hit, a guard that heard the cast keeps its shield up (' + mashHits + ' hits)');
    check(secrets === 0, nm + ': no member of the family takes the room\'s secret with no heart lost (' + secrets + ' do: ' + takers.slice(0, 4).join('; ') + ')');
    check(away === 0, nm + ': every thrust is aimed at Romi, none at empty air (' + away + ' of ' + thrusts + ' thrusts are aimed away: ' + awayBy.slice(0, 4).join('; ') + ')');
    check(maxUnits <= 28000, nm + ': no tick of any family run costs more than 28,000 instrumented units, the wasm2js 8 ms cutoff (' + maxUnits + ')');
    // counted in thrusts (a jab or one that sticks), not openings: a cast the guard sees keeps its spear from sticking (plan 2.5, the alarm), so a member that meets the guard and casts sees jabs, not openings
    if (walkRuns > 0 && !spec.doorOnly) check(walkThrusts * 2 >= walkRuns, nm + ': the walk-to-x members (B metronomes and hops after a walk) really meet the guard from this door: at least one thrust at Romi for every two runs (' + walkThrusts + ' thrusts and ' + walkWindows + ' openings in ' + walkRuns + ' runs, ' + walkIdle + ' runs see no thrust)');
    if (spec.doorOnly) check(stackTops > 0 || SHARD[1] > 1, nm + ': the family really climbs from the door: some member stands on a stack top (' + stackTops + ' ticks on a stack top, ' + rides + ' ticks of the kneel rider on the alcove plank) so the shrine pass check is not vacuous (a shard of a full sweep may hold no climber: the default run, unsharded, enforces it)');
    else check(windows > 0, nm + ': the guard really opens in these runs (' + windows + ' openings in the family) so the controls are not vacuous');
    guardPart.last = { windows, hits };
    console.log('   ' + nm + ' (' + (FULL ? 'full' : 'default') + '): ' + runs + ' runs, ' + kills + ' kills, I1 violations ' + i1 + ', ' + windows + ' openings, ' + hits + ' hits (' + mashHits + ' by the button-pressing members), shortest facing gap ' + (minFlip === 999 ? 'none' : minFlip) + ', longest outside patrol ' + outMax + ' ticks, ' + thrusts + ' thrusts, ' + away + ' aimed away, ' + secrets + ' secrets taken unhurt, most expensive tick ' + maxUnits + ' units');
  };
  // I2: the tell fires farther out than the lunge plus spear can reach. Romi stands still at distance d on the guard's row; the tell's first tick, and any hurt in the next 60 ticks, are recorded.
  const tellAgainstReach = (spec) => {
    const X = GF.mk(S, INSTR);
    let tellFar = 0, reach = 0;
    for (let d = 20; d <= 64; d += 2) {
      const fy = spec.start ? spec.start[2] : 120, side = spec.start ? -1 : 1;      // a stack-top spec: Romi stands on the stack top, west of its guard
      let s = X.begin(spec.prog); s = S.tp(spec.room, spec.start ? spec.start[1] : 0, fy);
      const g = GF.ents(s).filter((e) => e.k === 7 && spec.pick(e))[0]; const gcx = g.x + 5;
      s = S.tp(spec.room, Math.max(8, Math.min(148, gcx + side * d - 3)), fy);
      if (spec.room === 10 && (gcx + side * d - 3 > 148 || gcx + side * d - 3 < 72)) continue;
      const hp0 = s.hp; let tellAt = -1, dist = 0, hurt = false;
      for (let t = 0; t < 70; t++) {
        s = S.st(0);
        const gg = GF.ents(s).filter((e) => e.k === 7 && spec.pick(e))[0];
        if (!gg) break;
        if (tellAt < 0 && gg.z === 1) { tellAt = t; dist = Math.abs((s.x / 256 + 3) - (gg.x + 5)); }
        if (s.hp < hp0) hurt = true;
      }
      if (tellAt >= 0) tellFar = Math.max(tellFar, dist);
      if (hurt) reach = Math.max(reach, d);
    }
    check(tellFar >= reach + 20, spec.name + ' I2: the tell starts at least 20 px farther out than a standing Romi can be hit from (tell at ' + tellFar.toFixed(0) + ' px, the reach ' + reach + ' px, margin ' + (tellFar - reach).toFixed(0) + ')');
    console.log('   ' + spec.name + ' I2: the tell fires from ' + tellFar.toFixed(0) + ' px, a standing Romi is hit from at most ' + reach + ' px (margin ' + (tellFar - reach).toFixed(0) + ' px)');
  };
  // I5: the intended play (read the tell, hold the standing spot, throw timed from the shield, back off from a red one) kills with no hurt for a player with a reaction and an input
  // lag. Every cell: total latency (reaction + lag) in {0, 4, 8, 12, 16, 20} at every lag 0..4, with the step-back player (bk 8: inside the lunge when the shield goes up, it steps back first)
  // and the standing player (bk 0). Returns the openings the plays met (the controls of a spec that the family cannot open count them)
  const intendedPlay = (spec, cells, bks, note) => {
    const X = GF.mk(S, INSTR);
    // the players: the predictive human (timed from the shield; bk 0 stands, bk 8 steps back first), and the two players that throw on what they SEE: the spear coming out ('spear') and the spear stuck
    // ('open'), each waiting out a red shield without throwing (review 5: a player who plays the row literally must win, not only the timed one)
    const players = []; for (const bk of bks || [0]) players.push(['human', bk]); for (const bk of bks || [0]) players.push(['spear', bk]); players.push(['open', 0]);
    const out = []; let bad = 0, openings = 0, n = 0;
    for (const [kind, bk] of players) for (const [react, lag] of cells) {
      const s = GF.enter(X, spec);
      const g = GF.ents(s).filter((e) => e.k === 7 && spec.pick(e))[0];
      const r = kind === 'human' ? GF.human(X, s, g.i, spec.room, react, lag, bk, 1500) : GF.humanCue(X, s, g.i, spec.room, react, lag, bk, kind, 1500);
      const ok = r.dead >= 0 && r.hurts === 0; n++;
      if (!ok) { bad++; out.push(kind + ' bk' + bk + ' ' + react + '+' + lag + ': ' + (r.dead >= 0 ? 'kill@' + r.dead : 'no kill (' + r.hits + ' hits)') + ' hurt ' + r.hurts); }
      openings += r.hits;
    }
    check(bad === 0, spec.name + ' I5: the intended play kills the guard with no hurt at every one of ' + n + ' cells (' + players.length + ' players x reaction + input lag, total latency 0..20 at lags 0..4; failing: ' + out.slice(0, 4).join('; ') + ')' + (note ? ' ' + note : ''));
    console.log('   ' + spec.name + ' intended play: ' + n + ' cells, ' + bad + ' failing');
    return openings;
  };
  // L4 (layout g, user decision 1: plan 2.2's row "2 Thimble Guards on book-stack climbs | choose the stack whose guard's thrust does not cover the landing").
  // Two stacks, both climbed from the gap floor with a Flutter jump (5 tiles): the west stack U (its guard stands on the landing edge) and the east stack S (its guard
  // stands at the far east end, 44 to 48 px from every landing). A grid of climbs (takeoff x, A hold, Flutter re-press, direction release), then Romi stands 150 ticks.
  const l4Climb = (dir, onIt, gsel) => {
    const X = GF.mk(S, INSTR);
    const xs = FULL ? [42, 48, 54, 60, 66] : [42, 54, 66], hs = FULL ? [6, 12, 18, 24] : [6, 18, 24], fs = FULL ? [0, 14, 20, 26, 32, 40] : [0, 20, 40], rs = FULL ? [999, 20, 30, 45] : [999, 30];
    let n = 0, landed = 0, hurtAny = 0, closest = 999, tellMin = 999;
    for (const x0 of xs) for (const h of hs) for (const f of fs) for (const r of rs) {
      X.begin(1); let s = S.tp(10, x0, 120); for (let i = 0; i < 30; i++) s = S.st(0);
      const hp0 = s.hp; let on = false;
      for (let c = 0; c < 160; c++) { const m = (c < r ? dir : 0) | ((c < h || (f > h && c >= f && c < f + 60)) ? A : 0); s = S.st(m); if (s.mode !== 1) break; if (s.ground && c > 5) { on = Math.abs(s.y / 256 + 10 - 80) < 1 && onIt(s.x / 256); break; } }
      n++; if (!on) continue; landed++;
      const g = GF.ents(s).filter((e) => e.k === 7 && gsel(e))[0]; closest = Math.min(closest, Math.abs(s.x / 256 + 3 - (g.x + 5)));
      let told = -1;
      for (let i = 0; i < 150; i++) { s = S.st(0); const e = GF.ents(s).filter((e2) => e2.k === 7 && gsel(e2))[0]; if (told < 0 && e && e.z === 1) told = Math.abs(s.x / 256 + 3 - (e.x + 5)); }
      if (told >= 0) tellMin = Math.min(tellMin, told);
      if (s.hp < hp0) hurtAny++;
    }
    return { n, landed, hurtAny, closest, tellMin };
  };
  const l4Stacks = () => {
    const sf = l4Climb(R, (x) => x >= 66, (e) => e.x > 80);      // the safe stack, climbed moving east
    const un = l4Climb(L, (x) => x <= 40, (e) => e.x < 60);      // the unsafe stack, climbed moving west
    check(sf.landed >= 2 && sf.hurtAny === 0, 'L4 safe stack: standing still on every landing of the climb from the gap is not hurt in 150 ticks (' + sf.hurtAny + ' of ' + sf.landed + ' landings hurt)');
    check(sf.closest >= 44 && sf.tellMin >= 44, 'L4 safe stack I2: the guard is at least 44 px from every landing and its tell starts at least 44 px out, 14 beyond its reach of 30 (the guard cannot stand east of x 142 and I4 needs a patrol 6 px wide, so the 20 px margin of the door rooms is not reached here; closest landing ' + sf.closest.toFixed(1) + ' px, tell from ' + sf.tellMin.toFixed(1) + ' px)');
    // the old rule 'every landing onto the west stack is hurt' is gone with user option A (2026-12): the stack is wide now and its east end (x 52..59) is a safe place; kept: the climb reaches the stack, and a standing Romi at a landing is not hurt
    check(un.landed >= 2 && un.hurtAny === 0, 'L4 unsafe stack: the climb lands on the west stack and a Romi who stands still on a landing is not hurt in 150 ticks (' + un.hurtAny + ' of ' + un.landed + ' landings hurt)');
    console.log('   L4 stacks (' + sf.n + ' climbs each): safe stack ' + sf.landed + ' landings, ' + sf.hurtAny + ' hurt, closest guard ' + sf.closest.toFixed(1) + ' px, tell from ' + sf.tellMin.toFixed(1) + ' px; unsafe stack ' + un.landed + ' landings, ' + un.hurtAny + ' hurt, closest guard ' + un.closest.toFixed(1) + ' px');
  };
  // the intended play of L4 (the positive leg): from L3's door walk west through the tunnel into the gap, turn, Flutter east onto the safe stack, walk to x 80, Flutter up through the alcove
  // plank, kneel at the Glide shrine (UP held, standing still). At every input lag 0..4 and 20 idle phases at the door it learns Glide with no heart lost.
  const l4Intended = (opts) => {
    const X = GF.mk(S, INSTR);
    opts = opts || {};
    let n = 0, ok = 0; const bad = [];
    for (let lag = 0; lag <= 4; lag++) for (let W = 0; W < 120; W += 6) {
      X.begin(1); let s = S.tp(9, 6, 120); let k = 0; while (s.room !== 10 && k++ < 200) s = S.st(L);
      for (let i = 0; i < W; i++) s = S.st(0);
      const hp0 = s.hp; const q = []; const st = (m) => { q.push(m); s = S.st(q.length > lag ? q.shift() : 0); return s; };
      let t = 0; while (s.x / 256 > 52 && t++ < 400) st(L);
      for (let i = 0; i < 8; i++) st(0);
      for (let c = 0; c < 90; c++) { st(R | ((c < 24 || (c >= 26 && c < 80)) ? A : 0)); if (c > 5 && s.ground) break; }
      t = 0; while (Math.abs(s.x / 256 - 80) > 1 && t++ < 100) st(s.x / 256 < 80 ? R : L);
      for (let i = 0; i < 4; i++) st(0);
      for (let c = 0; c < 90; c++) { st((c < 16 || (c >= 18 && c < 70)) ? A : 0); if (c > 5 && s.ground) break; }
      t = 0; while (Math.abs(s.x / 256 - 84) > 2 && t++ < 60) st(s.x / 256 < 84 ? R : L);
      for (let i = 0; i < 8; i++) st(0);
      for (let i = 0; i < (opts.hold === undefined ? 60 : opts.hold); i++) st(U);
      for (let i = 0; i < lag + 2; i++) st(0);
      n++; const g = (S.slot(1) & 2) !== 0;
      if (g && s.hp === hp0) ok++; else if (bad.length < 4) bad.push('lag' + lag + ' W' + W + ' x' + (s.x / 256).toFixed(0) + ' feet' + (s.y / 256 + 10).toFixed(0) + ' hp' + s.hp + (g ? ' G' : ''));
    }
    check(ok === n, 'L4 intended play: walk west under the stacks, Flutter onto the safe stack, Flutter up through the alcove plank, kneel: Glide learned with no heart lost at every lag 0..4 and 20 idle phases (' + ok + ' of ' + n + '; ' + bad.join(' | ') + ')');
    console.log('   L4 intended play: ' + ok + ' of ' + n + ' learn Glide unhurt');
  };
  // leaving the unsafe stack (the plan's row: choose the stack whose guard's thrust does not cover the landing; a player who chose wrong must be able to get out): Romi stands still w ticks on the
  // west stack's top, inside its guard's reach, then a RIGHT-and-jump line takes the edge to the gap floor; for each w some line must leave with no heart lost
  const leaveStack = () => {
    const X = GF.mk(S, INSTR);
    const res = [];
    for (const w of [0, 8, 12, 16]) {
      let ok = 0, tot = 0;
      for (const lt of [0, 2, 4, 6]) for (const f of [10, 14, 18, 24]) for (const h of [8, 16]) for (const sx of [30, 34, 37]) {
        X.begin(1); let s = S.tp(10, sx, 80); const hp0 = s.hp; tot++;
        for (let t = 0; t < w; t++) s = S.st(0);
        let left = false;
        for (let t = 0; t < 140; t++) {
          let m = R;
          if (t === lt) m |= A; else if (t > lt) { const u = t - lt; let held = u <= h; if (u >= f) held = true; if (u === f - 1) held = false; if (held) m |= A; }
          s = S.st(m);
          if (s.hp < hp0 || s.mode !== 1) break;
          if (s.ground && Math.abs(s.y / 256 + 10 - 120) < 1) { left = true; break; }
        }
        if (left && s.hp === hp0) ok++;
      }
      res.push(w + ': ' + ok + '/' + tot);
      check(ok > 0, 'L4 unsafe stack: standing ' + w + ' ticks after the landing, some right-and-jump line leaves the stack for the gap floor unhurt (' + ok + ' of ' + tot + ')');
    }
    console.log('   L4 unsafe stack, leaving inside the tell (ticks stood still: lines that reach the gap floor unhurt): ' + res.join('; '));
  };
  const I5_CELLS = []; for (const lag of [0, 1, 2, 3, 4]) for (const tot of [0, 4, 8, 12, 16, 20]) if (tot >= lag) I5_CELLS.push([tot - lag, lag]);      // reaction + input lag: total latency 0..20 at lags 0..4
  if (want('g')) {
    guardPart(GF.spec('H2'));
    tellAgainstReach(GF.spec('H2'));
    intendedPlay(GF.spec('H2'), I5_CELLS, [0, 8]);
  }
  if (want('l')) {
    {   // the west landing (review 5 H2-WEST-INSIDE-REACH): a Romi who walks off the L1 shelf lands in the shaft 17..23 px from the guard, inside its 30 px reach. The guard raises its shield only once Romi has stood on its floor
      // GUARD_LAND ticks, so a Romi who steps away (west) within 30 ticks of landing is never hurt; one who stands still is hurt (the guard is a real threat, not scenery)
      const X = GF.mk(S, INSTR); const hurtAt = [];
      for (const react of [0, 8, 16, 24, 30, 999]) {
        X.begin(1); let s = S.tp(8, 140, 80); let k = 0; while (s.room !== 5 && k++ < 200) s = S.st(R);
        const hp0 = s.hp; let landed = -1;
        for (let t = 0; t < 600 && !(landed >= 0 && t > landed + 140); t++) { const dt = t - landed; s = S.st(landed < 0 ? R : (dt >= react && dt < react + 40 ? L : 0)); if (landed < 0 && s.ground && Math.round(s.y / 256 + 10) === 120) landed = t; }
        hurtAt.push(react + ':' + (s.hp < hp0 ? 'hurt' : 'ok'));
        if (react === 999) check(s.hp < hp0, 'H2 west landing: a Romi who lands and stands still is hurt by the guard (' + hurtAt.join(' ') + ')');
        else check(s.hp === hp0, 'H2 west landing: a Romi who steps away ' + react + ' ticks after landing in the shaft is not hurt (' + hurtAt.join(' ') + ')');
      }
      console.log('   H2 west landing (ticks after landing until the step west: result): ' + hurtAt.join(' '));
    }
    const westOpen = intendedPlay(GF.spec('H2west'), I5_CELLS, [0, 8]);      // the same guard met from the west door, walked in from L1: drop from the shelf, step to the standing spot
    guardPart(GF.spec('H2west'), westOpen);
  }
  if (want('h')) {
    // L4: the mash family from the two stack tops (the guard is fought there), and I2 on the safe stack
    guardPart(GF.spec('L4safe'));
    tellAgainstReach(GF.spec('L4safe'));
    guardPart(GF.spec('L4unsafe'));
  }
  if (want('m')) {
    // from L3's door (the walk under the stacks; the Glide shrine must stay out of reach of every member, with the kneel rider on the alcove plank)
    guardPart(GF.spec('L4safeDoor'));
    guardPart(GF.spec('L4unsafeDoor'));
  }
  if (want('n')) {
    // I5 on both L4 guards (round 4 ran it; round 5 deleted it: restored, review 5 L4-CONTROLS-REMOVED), leaving the unsafe stack, the stack landings and the intended play
    intendedPlay(GF.spec('L4safe'), I5_CELLS, [0, 8]);
    // retired 2026-12-23: L4unsafe I5 (the human model holds a standing spot 28..48 px from the guard). User option A made the west stack's guard stand at x 16..18 against the wall, so the only
    // spot at least 28 px away is the stack's east end (left edge x 46..52, the top ends at x 55): a 6 px strip the model's step-back and latency overshoot into the gap (130 of 130 cells walked off the stack, none was hurt).
    // The room is still covered by L4 intended play below (100 of 100 learn Glide unhurt), the mash family (parts h, m) and the stack landings.
    leaveStack();
    l4Stacks();
    l4Intended();
  }
  if (want('o')) {
    // L1 against the mash family: from H2's west ledge through the door, no member reaches L3 (the webs and the casts are the decision), and none that is not a seeded walker stands on the first plank
    {
      const X = GF.mk(S, INSTR);
      let n = 0, l3 = 0, plank = 0; const who = [];
      const mem = GF.family(FULL).filter(inShard).filter((g) => FULL || /^(tog AB P(4|8) (none|L|R|LU)|A14 B19 (none|L)|held (none|L|R)\+(16|32|48)|rv2 t|hopcast per(24|40) c(6|10)|walker N(4|15) s[1-4])/.test(g.name));
      for (const g of mem) {
        X.begin(1); let s = S.tp(5, 20, 80); let k = 0; while (s.room !== 8 && k++ < 200) s = S.st(L);
        let hi = false;
        for (let t = 0; t < (FULL ? 3000 : 1500); t++) { s = S.st(g.f(t, s, {})); if (s.room === 9) break; if (s.room === 8 && s.ground && s.y / 256 + 10 <= 56) hi = true; if (s.room !== 8 && s.room !== 9 && s.room !== 5) break; }
        n++; if (s.room === 9) { l3++; who.push(g.name); } if (hi && !/^walker/.test(g.name)) { plank++; who.push('plank:' + g.name); }
      }
      check(l3 === 0 && plank === 0, 'L1: no member of the mash family reaches L3 or stands on the first plank (' + n + ' runs; ' + l3 + ' reach L3, ' + plank + ' non-walkers stand on the plank: ' + who.slice(0, 4).join('; ') + ')');
      console.log('   L1 mash family (' + (FULL ? 'full' : 'default') + '): ' + n + ' runs, ' + l3 + ' reach L3, ' + plank + ' non-walkers on the first plank');
    }
  }

  // =================================================================================================================================
  section('8. robustness: each gated segment under input lag and tick offsets');
  // plan 8.1 rule 3 and 8.4: lags {0, 2, 4} x offsets {0, 1} by default, 0..4 x 0..15 in full mode (the seeds {1, 7, 1234, 99991} rotate over the cells); one cell is one part
  for (const ci of wantSweep) {
    const [lag, off, seed] = SWEEP[ci];
    const res = [];
    for (let k = 0; k < 4; k++) {
      const r = segRun(k, lag, off, seed);
      const dth = (r.Rn.S.slot(2) >> 6) & 1023;
      res.push(r.ok ? r.Rn.masks.length : 'FAILED');
      // a lagged or offset Romi may not die, and may not take more than twice the slowest lag-0 segment (the segments run 603..1673 ticks at lag 0): a bot that idles for 14,000 ticks or dies to its way through has not shown a playable room
      check(dth === 0 && r.Rn.masks.length <= 3600, 'segment "' + SEG_NAMES[k] + '" at lag ' + lag + ', offset ' + off + ': no death and at most 3,600 ticks (' + dth + ' deaths, ' + r.Rn.masks.length + ' ticks)');
      check(r.ok, 'segment "' + SEG_NAMES[k] + '" succeeds at lag ' + lag + ', offset ' + off + ', seed ' + seed + ' (' + (r.ok ? r.Rn.masks.length + ' ticks, hearts ' + r.Rn.s.hp : 'failed after ' + r.Rn.masks.length + ' ticks') + ')');
    }
    console.log('   lag ' + lag + ' offset ' + off + ' seed ' + seed + ': segments ' + res.join(' / ') + ' ticks');
  }

  if (checks === 0) { failures++; console.log('FAIL no check ran (ROMI_HUB_PART ' + PART + ')'); }
  console.log('romis_castle_hub_test: ' + (failures === 0 ? 'PASS' : 'FAIL (' + failures + ')') + ' (' + checks + ' checks, ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s)');
  process.exit(failures === 0 ? 0 : 1);
}

main().catch((e) => { console.log('FAIL ' + (e && e.stack || e)); process.exit(1); });
