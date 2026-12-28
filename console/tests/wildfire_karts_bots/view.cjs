// view.cjs - WILDFIRE KARTS seen from outside: the game's own drawing of one place of a track, and one thing of it alone.
//   instrument(src)   the bundle of lib.cjs with ops 30 to 33: the player's kart, one rival, a ball or a briar put at a place of the road (save slots 45
//                     to 53, which the game does not use), then the game's draw_race(). Op 30 leaves the whole picture on the screen, 31 only the sky and
//                     the road, 32 and 33 one thing alone (slots 55 to 57: its kind, lane and distance) on two plain colours, so every pixel of it counts.
//   View              scene(o) and box(o): the thing's box on the screen {n, x0, y0, x1, y1} (n = its pixels, 0 when it is not drawn), road(): the
//                     ends of the road, kerbs included, on a row.
//   things(src, t)    what stands on track t, out of the game's own tables: {kind, name, z (units along the lap), lane}
// It works on the game's text before and after the view was repaired: distances in its list are whole units there and 1/256 units here.
'use strict';
const path = require('path');
const wk = require(path.join(__dirname, 'lib.cjs'));
const V = { KART: 0, SCENE: 1, LAMP: 2, BOARD: 3, BRIAR: 4, BALL: 5, BARREL: 6, FIRE: 7, GANTRY: 8 };
const CAMZ = 280, HZ = 54, ZK = 21280, SEG = 200;

const OPS = `
global kv_mode: i64 = 0;
fn kv_tick(op: i64) {
    let p: i64 = g_pk;
    g_k[p].z = load(45); g_k[p].x = load(46); g_t = load(47); g_race_t = load(48); g_look = 0;
    for (let mut i: i64 = 0; i < 8; i += 1) {
        g_k[i].spin = 0; g_k[i].safe = 0; g_k[i].bell = 0; g_k[i].dr = 0; g_k[i].st = 0; g_k[i].boost = 0; g_k[i].wheel = 0;
        if (i != p) { g_k[i].z = wrap(g_k[p].z - 2500 * 256, g_len * 256); g_k[i].x = 0; }
    }
    for (let mut i: i64 = 0; i < 15; i += 1) { g_lamp_t[i] = 0; }
    g_nb = 0; g_nr = 0;
    let what: i64 = load(49);                          // 1 to 8: that rival, 11: a ball, 12: a briar
    if (what >= 1 && what <= 8) {
        let d: i64 = what - 1;
        g_k[d].z = load(50); g_k[d].x = load(51);
        let q: i64 = load(52);                         // pose: 0 straight, 1 and 2 steering, 3 and 4 drifting
        g_k[d].st = q == 1 ? 0 - 16 : (q == 2 ? 16 : 0); g_k[d].dr = q == 3 ? 0 - 1 : (q == 4 ? 1 : 0);
    } else if (what == 11) { g_nb = 1; g_balls[0].z = load(50) / 256; g_balls[0].x = load(51); g_balls[0].own = p; g_balls[0].big = 0; }
    else if (what == 12) { g_nr = 1; g_briars[0].z = load(50) / 256; g_briars[0].x = load(51); g_briars[0].gone = 0; }
    kv_mode = op;
    draw_race();
    kv_mode = 30;
}
fn kv_things(w: i64) {
    if (kv_mode < 31) { draw_things(w); return; }
    if (kv_mode == 31) { return; }
    let kind: i64 = load(55);
    let lane: i64 = load(56);
    let z: i64 = load(57) KV_UNIT;
    let mut hit: i64 = 0 - 1;
    let mut best: i64 = 1000000000;
    for (let mut i: i64 = 0; i < g_nvis; i += 1) {
        if (g_vis[i].kind != kind) { continue; }
        let dz: i64 = abs_i64(g_vis[i].z - z);
        let e: i64 = dz + abs_i64(g_vis[i].lane - lane) * 4096;
        if (dz <= (3 * 256) KV_UNIT + 2 && e < best) { best = e; hit = i; }
    }
    cls(kv_mode == 32 ? 3 : 15);
    tracen(hit);
    if (hit < 0) { return; }
    let a: i64 = g_vis[hit].a;
    let b: i64 = g_vis[hit].b;
    let l: i64 = g_vis[hit].lane;
    let zz: i64 = g_vis[hit].z;
    g_nvis = 0;
    add(kind, a, b, zz, l);
    draw_things(w);
}
fn kv_abs(v: i64) -> i64 { return v < 0 ? 0 - v : v; }
`;
function once(s, a, b) { if (s.split(a).length !== 2) throw new Error('not exactly once in the bundle: ' + a); return s.replace(a, () => b); }
function instrument(src) {
  const fine = src.indexOf('spr_fit(') >= 0;
  let s = wk.instrument(src);
  s = once(s, 'draw_things(g_k[p].wheel);', 'kv_things(g_k[p].wheel);');
  s = once(s, '    let op: i64 = load(54);\n    if (op == 1) {', '    let op: i64 = load(54);\n    if (op >= 30) { kv_tick(op); }\n    else if (op == 1) {');
  return s + OPS.split(' KV_UNIT').join(fine ? '' : ' / 256').split('abs_i64(').join('kv_abs(');
}

function table(src, name) {
  const m = new RegExp('const ' + name + ': i64\\[\\d+\\] = \\[([^\\]]*)\\]').exec(src);
  if (!m) throw new Error('no table ' + name);
  return m[1].split(',').map((x) => x.trim()).filter(Boolean).map(Number);
}
const barrelX = (t, p) => { const q = (t + p) % 300; return q < 150 ? 12 * q - 900 : 900 - 12 * (q - 150); };
function things(src, t) {
  const N = table(src, 'TRK_N')[t], len = N * SEG, out = [];
  const lamp = table(src, 'TRK_LAMP'), board = table(src, 'TRK_BOARD'), th = table(src, 'TRK_THING');
  const tall = [['cottage', 'apple tree'], ['lantern post', 'reeds'], ['pine', 'bell'], ['burning tree', 'basalt']][t], rare = t === 0 ? 0 : 1;
  for (let n = 0; n < Math.floor(len / 260); n++) {
    const l = n % 5 === 0 ? rare : 1 - rare, r = n % 5 === 3 ? rare : 1 - rare;
    // what would stand right in front of a corner board (0 the left side, 1 the right) is left out by the game
    const bare = (side) => { for (let i = 0; i < 8; i++) { const o = t * 32 + i * 4; if (board[o] < 0 || board[o + 3] === side) continue; let d = (((board[o] * SEG - 500 - (n * 260 - side * 120)) % len) + len) % len; if (d > len / 2) d -= len; if (d > -60 && d < 300) return true; } return false; };
    if (!bare(0)) out.push({ kind: V.SCENE, name: tall[l], z: n * 260, lane: -1560 - ((n * 7) % 4) * 190 });
    if (!bare(1)) out.push({ kind: V.SCENE, name: tall[r], z: (n * 260 - 120 + len) % len, lane: 1560 + ((n * 5) % 4) * 190 });
  }
  for (let i = 0; i < 5; i++) if (lamp[t * 5 + i] >= 0) for (let c = 0; c < 3; c++) out.push({ kind: V.LAMP, name: 'lantern', z: lamp[t * 5 + i] * SEG + 100, lane: (c - 1) * 560 });
  for (let i = 0; i < 8; i++) { const o = t * 32 + i * 4; if (board[o] >= 0) out.push({ kind: V.BOARD, name: 'sign', z: board[o] * SEG - 500, lane: board[o + 3] === 1 ? -1330 : 1330 }); }
  for (let i = 0; i < 9; i++) {
    const o = t * 45 + i * 5;
    if (th[o] === 2) out.push({ kind: V.BARREL, name: 'barrel', z: th[o + 1] * SEG + 100, lane: 0, phase: th[o + 3] });
    if (th[o] === 4) out.push({ kind: V.FIRE, name: 'fire', z: th[o + 1] * SEG + 100, lane: th[o + 2], phase: th[o + 3] });
  }
  out.push({ kind: V.GANTRY, name: 'gantry', z: 40, lane: 0 });
  return { len, curve: curveOf(src, t), things: out };
}
// the bend of every segment, smoothed like load_road()
function curveOf(src, t) {
  const n = table(src, 'TRK_N')[t], run = table(src, 'TRK_RUN'); let c = [];
  for (let i = 0; i < 20; i++) for (let k = 0; k < run[t * 40 + i * 2]; k++) c.push(run[t * 40 + i * 2 + 1]);
  for (let p = 0; p < 2; p++) c = c.map((v, i) => Math.trunc((c[(i + n - 1) % n] + 2 * v + c[(i + 1) % n]) / 4));
  return c;
}

class View extends wk.Sess {
  open(src, track) { this.track = track; this.src = src; this.start(instrument(src), { saves: [] }); this.race(track, 0, 1 | 8); this.info = things(src, track); }
  put(o) {
    const s = (i, v) => this.setSlot(i, Math.round(v));
    s(45, o.pz * 256); s(46, o.px || 0); s(47, o.t || 0); s(48, o.rt || 0); s(49, o.what || 0); s(50, (o.wz || 0) * 256); s(51, o.wx || 0); s(52, o.pose || 0);
    if (o.kind !== undefined) { s(55, o.kind); s(56, o.lane); s(57, o.dist * 256); }
  }
  run(op, o) { this.put(o); this.setSlot(54, op); const n = this.tick(0); for (let i = 45; i < 58; i++) this.setSlot(i, 0); return n; }
  scene(o) { this.run(30, o); return Uint8Array.from(this.fb()); }
  road(o) { this.run(31, o); return Uint8Array.from(this.fb()); }
  box(o) {
    const h = this.run(32, o)[0], a = Uint8Array.from(this.fb());
    if (h < 0) return { n: 0 };
    this.run(33, o); const b = this.fb();
    let n = 0, x0 = 999, y0 = 999, x1 = -1, y1 = -1;
    for (let i = 0; i < a.length; i++) if (a[i] !== 3 || b[i] !== 15) { const x = i % 160, y = (i / 160) | 0; n++; if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
    return n ? { n, x0, y0, x1, y1 } : { n: 0 };
  }
}
// the road's ends on screen row y of a picture of the road alone: everything that is not ground (colours 8 and 9)
function roadEnds(fb, y) {
  let l = -1, r = -1;
  for (let x = 0; x < 160; x++) { const c = fb[y * 160 + x]; if (c !== 8 && c !== 9) { if (l < 0) l = x; r = x; } }
  return [l, r];
}
module.exports = { V, View, instrument, things, table, roadEnds, barrelX, curveOf, CAMZ, HZ, ZK, SEG };
