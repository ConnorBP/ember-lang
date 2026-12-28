#!/usr/bin/env node
// cairnlight_track_test.cjs <REPO> <module.js>
// CAIRNLIGHT in THE LONG LAND: track and the cart (console/carts/cairnlight/long_track.ember and long_cart.ember, plan_LONG_LAND.md 5.4). The game is started in the Long Land and driven with real input where a
// player's hands matter (laying with USE held and walking, getting in, the pole and the brake); the rules of the track and of the cart's number are driven inside the cart by small ops of the driver (a platform of stone
// high over the land is the field of the checks): every pair of neighbours gives the right piece; a ramp joins; a point goes both ways; a cart rolls a hundred blocks on the flat, never faster than 10 blocks a second,
// never climbs higher than it began plus what it was given; three wagons stay coupled round a bend; 10,000 random edits near a line lose no cart and put none inside a block; a cart that is saved in the middle of a
// bend goes on exactly as the one that was not. Each rule has a control: the same cart with the rule broken must fail its check. ASCII only; prints "cairnlight_track_test: PASS".
'use strict';
const path = require('path');
const fs = require('fs');
const L = require('./cairnlight_lib.cjs');
const RS = require(path.join(__dirname, '..', '..', 'web', 'console', 'region_store.js'));
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const QUICK = process.argv.includes('--quick');
const ONLY = process.env.TRACK_ONLY || '';
const SHOTS = process.env.TRACK_SHOTS || '';
let M, fails = 0, checks = 0;
const t0 = Date.now();
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const tick = () => new Promise((r) => setImmediate(r));
const CART = L.cartSource(REPO);
const K = {};
for (const m of CART.matchAll(/^const ([A-Z][A-Z0-9_]*): i64 = (-?\d+);/gm)) K[m[1]] = +m[2];
const mutate = (src, from, to) => { const n = src.split(from).length - 1; if (n !== 1) throw new Error('control: "' + from.slice(0, 60) + '" occurs ' + n + ' times'); return src.replace(from, to); };
const BTN = { A: 4, B: 5, START: 6, SELECT: 7, X: 8, Y: 9, L1: 10, R1: 11, L2: 12, R2: 13, LEFT: 0, RIGHT: 1, UP: 2, DOWN: 3 };
const bit = (b) => 1 << b;
const VMAX = 10923;         // 10 blocks a second, in 1/65,536 block a tick (683 of 1/4,096)
const PY = 44;              // the field: a platform of stone at this height, in the air over the meadow of home


// what the tests ask of the cart: a field of stone, single pieces, the matrix of neighbours, carts and their states, runs of the cart's own life
const OPS = `
    if (op == 400) { let x400: i64 = load(51); let z400: i64 = load(52); let n400: i64 = load(53); let y400: i64 = load(54);
        for (let mut i: i64 = 0; i < n400; i += 1) { vox_set(x400 + i, y400, z400, B_STONE); for (let mut k: i64 = 1; k < 10; k += 1) { vox_set(x400 + i, y400 + k, z400, 0); } } tracen(vox_get(x400, y400, z400)); tracen(vox_get(x400, y400 + 1, z400)); }
    if (op == 302) { tracen(march_x(0, 0)); tracen(march_z(0, 0)); tracen(LL_SEA); }
    if (op == 401) { vox_set(load(51), load(52), load(53), load(54)); tk_settle(load(51), load(52), load(53)); tracen(vox_get(load(51), load(52), load(53))); }
    if (op == 402) { tracen(vox_get(load(51), load(52), load(53))); }
    if (op == 403) { let cx: i64 = load(51); let cy: i64 = load(52); let cz: i64 = load(53); let mut bad: i64 = 0; let mut first: i64 = 0 - 1; let mut got: i64 = 0; let mut want: i64 = 0;
        for (let mut s: i64 = 0; s < 16; s += 1) {
            for (let mut dx: i64 = 0 - 2; dx <= 2; dx += 1) { for (let mut dz: i64 = 0 - 2; dz <= 2; dz += 1) { for (let mut dy: i64 = 0 - 1; dy <= 1; dy += 1) { vox_set(cx + dx, cy + dy, cz + dz, 0); } } }
            for (let mut d: i64 = 0; d < 4; d += 1) { if (((s >> d) & 1) != 0) { vox_set(cx + TK_DX[d], cy, cz + TK_DZ[d], (d & 1) == 0 ? B_TRACK : B_TRACK + 1); } }
            vox_set(cx, cy, cz, B_TRACK); tk_settle(cx, cy, cz);
            let mut n: i64 = 0; for (let mut d: i64 = 0; d < 4; d += 1) { n += (s >> d) & 1; }
            let mut w: i64 = B_TRACK;
            if (n == 1) { w = (s & 5) != 0 ? B_TRACK : B_TRACK + 1; }
            else if (n == 2) { w = s == 5 ? 116 : (s == 10 ? 117 : (s == 3 ? 118 : (s == 6 ? 119 : (s == 12 ? 120 : 121)))); }
            else if (n >= 3) { w = 122; }
            let g: i64 = vox_get(cx, cy, cz);
            if (g != w) { bad += 1; if (first < 0) { first = s; got = g; want = w; } }
        }
        tracen(bad); tracen(first); tracen(got); tracen(want); }
    if (op == 404) { let cx: i64 = load(51); let cy: i64 = load(52); let cz: i64 = load(53); let mut bad: i64 = 0; let mut r: i64 = 0;
        // a ramp: neighbours one above and one below, on opposite sides (a straight), and one up and one beside (a bend)
        for (let mut k: i64 = 0; k < 4; k += 1) {
            for (let mut dx: i64 = 0 - 2; dx <= 2; dx += 1) { for (let mut dz: i64 = 0 - 2; dz <= 2; dz += 1) { for (let mut dy: i64 = 0 - 2; dy <= 2; dy += 1) { vox_set(cx + dx, cy + dy, cz + dz, 0); } } }
            let up: i64 = k; let dn: i64 = (k + 2) & 3; let sd: i64 = (k + 1) & 3;
            vox_set(cx + TK_DX[up], cy + 1, cz + TK_DZ[up], (up & 1) == 0 ? B_TRACK : B_TRACK + 1);
            vox_set(cx + TK_DX[dn], cy - 1, cz + TK_DZ[dn], (dn & 1) == 0 ? B_TRACK : B_TRACK + 1);
            vox_set(cx, cy, cz, B_TRACK); tk_settle(cx, cy, cz);
            if (vox_get(cx, cy, cz) != ((k & 1) == 0 ? B_TRACK : B_TRACK + 1)) { bad += 1; }
            vox_set(cx + TK_DX[dn], cy - 1, cz + TK_DZ[dn], 0);
            vox_set(cx + TK_DX[sd], cy, cz + TK_DZ[sd], (sd & 1) == 0 ? B_TRACK : B_TRACK + 1); tk_settle(cx, cy, cz);
            let m: i64 = (1 << up) | (1 << sd); let w: i64 = m == 3 ? 118 : (m == 6 ? 119 : (m == 12 ? 120 : 121));
            if (vox_get(cx, cy, cz) != w) { bad += 1; }
            r += 1;
        }
        tracen(bad); tracen(r); }
    if (op == 405) { tracen(ct_put(load(51), load(52), load(53), load(54))); }
    if (op == 406) { let id: i64 = load(51); for (let mut f: i64 = 0; f < 9; f += 1) { tracen(thing_get(id, f)); }
        let a: i64 = thing_get(id, 4); ct_world(thing_get(id, 1), thing_get(id, 2), thing_get(id, 3), (a >> 18) & 3, (a >> 16) & 3, a & 65535); tracen(ct_ox); tracen(ct_oy); tracen(ct_oz); tracen(ct_oh); }
    if (op == 407) { thing_set(load(51), load(52), load(53)); }
    if (op == 408) { let id: i64 = load(51); let n: i64 = load(52); let mut sum: i64 = 0; let mut maxy: i64 = 0; let mut miny: i64 = 1 << 30; let mut maxv: i64 = 0; let mut moved: i64 = 0;
        let a0: i64 = thing_get(id, 4); ct_world(thing_get(id, 1), thing_get(id, 2), thing_get(id, 3), (a0 >> 18) & 3, (a0 >> 16) & 3, a0 & 65535); let y0: i64 = ct_oy;
        for (let mut i: i64 = 0; i < n; i += 1) {
            ct_step(id);
            let a: i64 = thing_get(id, 4); let v: i64 = thing_get(id, 5);
            ct_world(thing_get(id, 1), thing_get(id, 2), thing_get(id, 3), (a >> 18) & 3, (a >> 16) & 3, a & 65535);
            sum += v; if (ct_oy > maxy) { maxy = ct_oy; } if (ct_oy < miny) { miny = ct_oy; } if (v > maxv) { maxv = v; } if (v > 0) { moved += 1; }
        }
        let a: i64 = thing_get(id, 4);
        tracen(sum >> 8); tracen(maxy - y0); tracen(maxv); tracen(y0 - miny); tracen(thing_get(id, 5)); tracen(thing_get(id, 1)); tracen(thing_get(id, 2)); tracen(thing_get(id, 3)); tracen(a & 65535); tracen(moved); }
    if (op == 409) { // a hilly line along +x: one step of height at most in three pieces; the pieces are placed first and settled after
        let x0: i64 = load(51); let y0: i64 = load(52); let z0: i64 = load(53); let n: i64 = load(54); let sd: i64 = load(55);
        let mut y: i64 = y0; let mut d1: i64 = 0; let mut d2: i64 = 0; let mut hi: i64 = y0; let mut lo: i64 = y0;
        for (let mut i: i64 = 0; i < n; i += 1) {
            let mut st: i64 = 0;
            if (i > 0 && d1 == 0 && d2 == 0) { let r: i64 = hash(sd, i) % 5; if (r == 0) { st = 1; } if (r == 1) { st = 0 - 1; } if (sd == 0 - 1) { st = 0 - 1; } }
            y += st; d2 = d1; d1 = st; if (y > hi) { hi = y; } if (y < lo) { lo = y; }
            vox_set(x0 + i, y, z0, B_TRACK); ty409[i] = y;
        }
        for (let mut i: i64 = 0; i < n; i += 1) { tk_settle(x0 + i, ty409[i], z0); }
        tracen(hi); tracen(lo); }
    if (op == 410) { let id: i64 = load(51); let mut x: i64 = thing_get(id, 1); let y: i64 = thing_get(id, 2); let z: i64 = thing_get(id, 3); let a: i64 = thing_get(id, 4); let c: i64 = thing_get(id, 6);
        let ei: i64 = (a >> 18) & 3; let eo: i64 = (a >> 16) & 3; let al: i64 = a & 65535; ct_world(x, y, z, ei, eo, al); let hx: i64 = ct_ox; let hz: i64 = ct_oz;
        let mut prevx: i64 = hx; let mut prevz: i64 = hz; let mut bad: i64 = 0; let mut mn: i64 = 1 << 30; let mut mx: i64 = 0;
        for (let mut w: i64 = 1; w <= (c & 3); w += 1) { ct_back(x, y, z, ei, eo, al, w * 90000); ct_world(ct_bx, ct_by, ct_bz, ct_bei, ct_beo, ct_bal);
            let d: i64 = isqrt((ct_ox - prevx) * (ct_ox - prevx) + (ct_oz - prevz) * (ct_oz - prevz)); if (d < mn) { mn = d; } if (d > mx) { mx = d; } prevx = ct_ox; prevz = ct_oz; }
        tracen(c & 3); tracen(mn == (1 << 30) ? 0 : mn); tracen(mx); }
    if (op == 411) { // the line for the edit fuzz: 40 along +x then 20 along +z, three carts with 1 to 3 wagons
        let x0: i64 = load(51); let y0: i64 = load(52); let z0: i64 = load(53); t_x0 = x0; t_y0 = y0; t_z0 = z0;
        t411_line();
        t_ca = ct_put(x0 + 5, y0, z0, 1); t_cb = ct_put(x0 + 20, y0, z0, 1); t_cc = ct_put(x0 + 39, y0, z0 + 8, 0);
        thing_set(t_ca, 6, 1); thing_set(t_cb, 6, 2); thing_set(t_cc, 6, 3); thing_set(t_ca, 5, 8000); thing_set(t_cb, 5, 5000); thing_set(t_cc, 5, 3000);
        tracen(t_ca); tracen(t_cb); tracen(t_cc); }
    if (op == 412) { // n random edits from number i0, the carts stepping; counts of what went wrong
        let i0: i64 = load(51); let n: i64 = load(52); let sd: i64 = load(53); let x0: i64 = t_x0; let y0: i64 = t_y0; let z0: i64 = t_z0;
        let mut lost: i64 = 0; let mut inside: i64 = 0; let mut wag: i64 = 0; let mut stray: i64 = 0; let mut off: i64 = 0; let mut moved: i64 = 0;
        for (let mut i: i64 = i0; i < i0 + n; i += 1) {
            if (i % 500 == 0) { t411_line(); }
            let h: i64 = hash(sd, i);
            let ex: i64 = x0 - 1 + (h & 63) % 42; let ez: i64 = z0 - 2 + ((h >> 8) & 63) % 25; let ey: i64 = y0 + ((h >> 16) & 3) % 3; let act: i64 = (h >> 20) % 6;
            if (act == 0) { vox_set(ex, ey, ez, 0); }
            else if (act == 1) { vox_set(ex, ey, ez, B_STONE); }
            else if (act == 2) { vox_set(ex, ey, ez, B_TRACK); tk_settle(ex, ey, ez); }
            else if (act == 3) { vox_set(ex, ey, ez, 0); tk_settle(ex, ey, ez); }
            else if (act == 4) { vox_set(ex, ey, ez, B_BOARDS); }
            else { vox_set(ex, ey, ez, TK_STOP); tk_settle(ex, ey, ez); }
            for (let mut r: i64 = 0; r < 3; r += 1) { ct_step(t_ca); ct_step(t_cb); ct_step(t_cc); }
            for (let mut k: i64 = 0; k < 3; k += 1) {
                let id: i64 = (k == 0) ? t_ca : (k == 1 ? t_cb : t_cc);
                if (thing_get(id, 0) != CT_KIND) { lost += 1; continue; }
                if ((thing_get(id, 6) & 3) != k + 1) { wag += 1; }
                let a: i64 = thing_get(id, 4); let v: i64 = vox_get(thing_get(id, 1), thing_get(id, 2), thing_get(id, 3));
                if (((a >> 21) & 1) != 0) { stray += 1; if (!(v == 0 || v == B_WATER || v == B_REEDS || v == B_CURTAIN)) { inside += 1; } }
                else { if (!tk_is(v)) { off += 1; } else if (!ct_free(thing_get(id, 1), thing_get(id, 2), thing_get(id, 3))) { inside += 1; } }
                if (thing_get(id, 5) > 0) { moved += 1; }
            }
        }
        tracen(lost); tracen(inside); tracen(wag); tracen(off); tracen(stray); tracen(moved); }
    if (op == 413) { tracen(ct_throw(load(51), load(52), load(53), load(54), load(55)) ? 1 : 0); tracen(vox_get(load(51), load(52), load(53))); }
`;

const EXTRA = `
global ty409: i64[600];
global t_x0: i64 = 0; global t_y0: i64 = 0; global t_z0: i64 = 0; global t_ca: i64 = 0; global t_cb: i64 = 0; global t_cc: i64 = 0;
fn t411_line() {
    for (let mut i: i64 = 0; i < 40; i += 1) { vox_set(t_x0 + i, t_y0, t_z0, B_TRACK + 1); }
    for (let mut j: i64 = 0; j < 20; j += 1) { vox_set(t_x0 + 39, t_y0, t_z0 + j, B_TRACK); }
    for (let mut i: i64 = 0; i < 40; i += 1) { tk_settle(t_x0 + i, t_y0, t_z0); }
    for (let mut j: i64 = 0; j < 20; j += 1) { tk_settle(t_x0 + 39, t_y0, t_z0 + j); }
}
`;

let CAPS = -1;
class Mem {
  constructor() { this.m = new Map(); }
  async get(k) { await tick(); return { ok: true, v: this.m.has(k) ? this.m.get(k) : undefined }; }
  async put(k, v) { await tick(); this.m.set(k, v); return 0; }
  async keys(p) { await tick(); return [...this.m.keys()].filter((k) => k.startsWith(p)); }
  async del(k) { await tick(); this.m.delete(k); return true; }
}
class Host { constructor() { this.be = new Mem(); this.bs = new L.BlobStore(); this.drv = null; } }
async function boot(host, src) {
  if (host.drv) host.drv.unbind();
  const s = new L.Sess(M);
  s.host = host;
  s.start(cartWith(src), 42, host.bs);
  host.drv = new RS.RegionDriver(M, new RS.RegionStore(host.be, 'h:')); host.drv.bind();
  return s;
}

const tk = async (s, mask, lx, ly, rx, ry) => { if (CAPS >= 0) M._ec_set_pad_caps(CAPS); const st = s.tick(mask || 0, lx, ly, rx, ry); s.host.drv.poll(); await tick(); return st; };
const run = async (s, n, mask, lx, ly, rx, ry) => { let st; for (let i = 0; i < n; i++) st = await tk(s, mask, lx, ly, rx, ry); return st; };
const cmd = async (s, ...a) => { s.cmd(...a); return tk(s, 0); };
async function toTitle(s) { let st = await tk(s, 0), n = 0; while (st.mode !== 1 && n < 4000) { st = await tk(s, 0); n++; } return st; }
async function flush(s) {
  const d = s.host.drv; d.flush(); await tick();
  for (let i = 0; i < 600; i++) { if (d.idle() && !M._ec_reg_busy()) return true; await tk(s, 0); }
  return false;
}
const getBlock = async (s, x, y, z) => { s.cmd(14, x, y, z, 0); const st = await tk(s, 0); return st.extra[0]; };
const invCount = async (s, id) => { s.cmd(14, 0, 0, 0, id); const st = await tk(s, 0); return st.extra[1]; };
const give = (s, slot, id, n) => cmd(s, 37, slot, id, n);
const tele = (s, x, y, z, yawDeg, pitchDeg) => cmd(s, 120, x, y, z, Math.round(((yawDeg || 0) / 360) * 65536) & 65535, Math.round(((pitchDeg || 0) / 88) * 1000) * 16);
const ready = () => M._ec_vox_info(9);

// hold a place until the land under it is made, with no fall counted and the warmth kept
async function settle(s) { let st = await tk(s, 0), n = 0; while (st.mode === 7 && n < 3000) { st = await tk(s, 0); n++; } return st; }
async function hop(s, x, y, z, yawDeg, pitchDeg, n) {
  { const m = await tk(s, 0); if (m.mode === 7) await settle(s); }
  for (let i = 0; i < (n || 50); i++) { await tele(s, x, y, z, yawDeg, pitchDeg); }
  for (let i = 0; i < 12; i++) { s.cmd(19); await tk(s, 0); s.cmd(21, 600, 0); await tk(s, 0); }
  await settle(s);
}

const cartWith = (src) => L.instrument(src || CART, 3).replace('    if (op == 12 || op == 60) {', OPS + '    if (op == 12 || op == 60) {') + EXTRA;

const E = async (s, op, ...a) => { s.cmd(op, ...a); return (await tk(s, 0)).extra; };
// the game from the title into the Long Land, the player on a field of stone high over the land (the field is 64 by 64 blocks, its corner at (FX, FZ))
async function field(src, host) {
  host = host || new Host();
  const s = await boot(host, src);
  await toTitle(s);
  s.cmd(2); await tk(s, 0);
  s.cmd(302); const e = (await tk(s, 0)).extra;
  const R = { s, host, fx: e[0], fz: e[1], sea: e[2] };
  await run(s, 3, 0, 0, 0, 90, 0);          // the stick is touched: the sticks' layout
  await cmd(s, 88); await cmd(s, 33);      // no creatures arrive
  R.x0 = R.fx - 75; R.z0 = R.fz - 12; R.W = 150; R.D = 24;
  await hop(s, R.x0 + 75, PY + 1, R.z0 + 4, 0, 0, 30);
  let ok = false;
  for (let i = 0; i < 6 && !ok; i++) {
    ok = true;
    for (let j = 0; j < R.D * 3; j++) { const r = await E(s, 400, R.x0 + (j % 3) * 50, R.z0 + Math.floor(j / 3), 50, PY); if (r[0] !== K.B_STONE) ok = false; if (process.env.TRACK_DEBUG && j === 0) console.log('  row', JSON.stringify(r.slice(0, 4)), 'ready', ready()); }
    if (!ok) await run(s, 20, 0);
  }
  R.ok = ok;
  await hop(s, R.x0 + 75, PY + 1, R.z0 + 4, 0, 0, 12);
  return R;
}
const rd = async (s, x, y, z) => (await E(s, 402, x, y, z))[0];

// n steps of a cart's own life, in chunks the tick's budget allows; the sums and extremes of all chunks (distance in 1/256 block, highest rise, fastest, deepest fall, then the last state)
async function runCart(s, id, n) {
  const r = { dist: 0, rise: 0, vmax: 0, fall: 0, v: 0, x: 0, y: 0, z: 0, al: 0, moved: 0 };
  const oy0 = (await E(s, 406, id))[10];
  for (let left = n; left > 0; left -= 120) {
    const e = await E(s, 408, id, Math.min(120, left));
    r.dist += e[0]; r.rise = Math.max(r.rise, e[1]); r.vmax = Math.max(r.vmax, e[2]); r.fall = Math.max(r.fall, e[3]);
    r.v = e[4]; r.x = e[5]; r.y = e[6]; r.z = e[7]; r.al = e[8]; r.moved += e[9];
    r.rise = Math.max(r.rise, 0);
  }
  r.fall = oy0 - (await E(s, 406, id))[10];
  return r;
}

// heights of a line of n pieces: a step of one block at most in three pieces (seed < 0: a step down in every three)
function heights(seed, n, y0) {
  const ys = []; let y = y0, d1 = 0, d2 = 0, x = (Math.abs(seed) * 2654435761) >>> 0;
  for (let i = 0; i < n; i++) {
    let st = 0;
    x = (Math.imul(x, 1103515245) + 12345) >>> 0;
    if (i > 0 && d1 === 0 && d2 === 0) { const r = (x >>> 16) % 5; if (r === 0) st = 1; if (r === 1) st = -1; if (seed < 0) st = -1; }
    y += st; d2 = d1; d1 = st; ys.push(y);
  }
  return ys;
}
async function buildLine(s, x0, z, ys) { for (let i = 0; i < ys.length; i++) await E(s, 401, x0 + i, ys[i], z, K.B_TRACK); }
// the rules of the cart's own life on the field (R of field())
async function scenes(R) {
  const s = R.s, Y1 = PY + 1;
  section('a hill gives a swing, and no more than it was given');
  let worst = -1e9, rises = 0, nseed = QUICK ? 3 : 8;
  for (let sd = 1; sd <= nseed; sd++) {
    const z = R.z0 + 4 + sd * 2;
    const ys = heights(sd, 120, PY + 12);
    await buildLine(s, R.x0 + 4, z, ys);
    const id = (await E(s, 405, R.x0 + 24, ys[20], z, 1))[0];
    if (!(id > 0)) { check(false, 'a cart is set on the hilly line ' + sd); continue; }
    const v0 = 1000 + ((sd * 3571) % 9000);
    await E(s, 407, id, 5, v0);
    const r = await runCart(s, id, 9000);
    const allowed = Math.floor((v0 * v0) / 16777216 * 256) + 64;        // the height the speed could climb to, and a quarter block for the steps of the sums
    worst = Math.max(worst, r.rise - allowed); if (r.rise > 0) rises++;
    if (process.env.TRACK_DEBUG) console.log('  hill', sd, 'v0', v0, 'rise', r.rise, 'allowed', allowed, 'fall', r.fall, 'vmax', r.vmax, 'dist', (r.dist / 256).toFixed(1));
  }
  check(worst <= 0, 'on ' + nseed + ' hilly lines a cart never climbs higher than its speed gave it (the worst ' + worst + ' of 1/256 block over)');
  check(rises > 0, 'and the lines are hills: the carts do climb (' + rises + ' of ' + nseed + ')');
  section('the speed limit');
  {
    const z = R.z0 + 22;
    const ys = heights(-1, 90, PY + 18);       // a descent of thirty blocks in ninety pieces
    await buildLine(s, R.x0 + 4, z, ys);
    const id = (await E(s, 405, R.x0 + 5, ys[1], z, 1))[0];
    const r = await runCart(s, id, 3000);
    if (process.env.TRACK_DEBUG) console.log('  descent', JSON.stringify(r), JSON.stringify(ys.slice(0, 12)), JSON.stringify(await E(s, 406, id)));
    check(r.vmax > VMAX - 200 && r.vmax <= VMAX, 'down a long hill it reaches 10 blocks a second and no more (' + r.vmax + ' of ' + VMAX + ' in 1/65,536 block a tick)');
    check(r.fall > 28 * 256, 'the descent was long (' + (r.fall / 256).toFixed(1) + ' blocks)');
  }
}

async function main() {
  M = await L.openModule(MODULE);
  section('the field');
  const R = await field(CART);
  check(R.ok, 'a field of stone is made high over the land (' + R.x0 + ',' + R.z0 + ')');
  const s = R.s;
  section('pieces by their neighbours');
  let e = await E(s, 403, R.x0 + 10, PY + 1, R.z0 + 10);
  check(e[0] === 0, 'every set of neighbours gives the right piece: ' + (e[0] ? e[0] + ' wrong, the first set ' + e[1] + ' gave ' + e[2] + ' not ' + e[3] : 'all 16'));
  e = await E(s, 404, R.x0 + 10, PY + 3, R.z0 + 10);
  check(e[0] === 0 && e[1] === 4, 'a ramp joins: a neighbour one above and one below make a straight, one above and one beside a bend (' + e[0] + ' wrong of ' + e[1] + ' ways)');
  // a line laid piece by piece takes the shape of the way: an L of three pieces
  await E(s, 400, R.x0 + 100, R.z0 + 5, 12, PY);
  const Y1 = PY + 1;
  await E(s, 401, R.x0 + 100, Y1, R.z0 + 5, K.B_TRACK); await E(s, 401, R.x0 + 100, Y1, R.z0 + 6, K.B_TRACK); await E(s, 401, R.x0 + 101, Y1, R.z0 + 6, K.B_TRACK);
  const l0 = await rd(s, R.x0 + 100, Y1, R.z0 + 5), l1 = await rd(s, R.x0 + 100, Y1, R.z0 + 6), l2 = await rd(s, R.x0 + 101, Y1, R.z0 + 6);
  check(l0 === 116 && l1 === 119 && l2 === 117, 'three pieces laid in an L: a straight, the bend between, a straight (' + [l0, l1, l2] + ')');
  await E(s, 401, R.x0 + 101, Y1, R.z0 + 6, 0);
  check((await rd(s, R.x0 + 100, Y1, R.z0 + 6)) === 116, 'the bend lost its neighbour and is a straight again (' + (await rd(s, R.x0 + 100, Y1, R.z0 + 6)) + ')');
  section('a cart on the flat');
  for (let i = 0; i < 150; i += 15) { for (let j = 0; j < 15; j++) { s.cmd(401, R.x0 + i + j, Y1, R.z0 + 2, K.B_TRACK + 1); await tk(s, 0); } }
  const c1 = (await E(s, 405, R.x0 + 2, Y1, R.z0 + 2, 1))[0];
  check(c1 > 0, 'a cart is set on a piece of track (thing ' + c1 + ')');
  await E(s, 407, c1, 5, VMAX);
  e = await runCart(s, c1, 6000);
  const flat = e.dist / 256;
  check(flat > 85 && flat < 115 && e.vmax > VMAX - 50 && e.vmax <= VMAX, 'on the flat it rolls a hundred blocks from full speed (' + flat.toFixed(1) + ' blocks, fastest ' + e.vmax + ')');
  const t1 = await E(s, 406, c1);
  check(t1[5] === 0, 'and it stands still then (speed ' + t1[5] + ')');
  await scenes(R);
}
main().then(() => {
  console.log('cairnlight_track_test: ' + (fails ? 'FAIL (' + fails + ' failures)' : 'PASS') + ' ' + checks + ' checks');
  process.exit(fails ? 1 : 0);
}).catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_track_test: FAIL (exception)'); process.exit(1); });
