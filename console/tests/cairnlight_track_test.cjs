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
let ONLY = process.env.TRACK_ONLY || '';
let QUIET = false, qfails = 0;
const SHOTS = process.env.TRACK_SHOTS || '';
let M, fails = 0, checks = 0;
const t0 = Date.now();
const check = (ok, name) => { if (QUIET) { if (!ok) qfails++; return !!ok; } checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => QUIET || console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const tick = () => new Promise((r) => setImmediate(r));
const CART = L.cartSource(REPO);
const K = {};
for (const m of CART.matchAll(/^const ([A-Z][A-Z0-9_]*): i64 = (-?\d+);/gm)) K[m[1]] = +m[2];
const mutate = (src, from, to) => { const n = src.split(from).length - 1; if (n !== 1) throw new Error('control: "' + from.slice(0, 60) + '" occurs ' + n + ' times'); return src.replace(from, to); };
const BTN = { A: 4, B: 5, START: 6, SELECT: 7, X: 8, Y: 9, L1: 10, R1: 11, L2: 12, R2: 13, LEFT: 0, RIGHT: 1, UP: 2, DOWN: 3 };
const bit = (b) => 1 << b;
const VMAX = 10923;         // 10 blocks a second, in 1/65,536 block a tick
const V7 = 7648;            // 7 blocks a second
const PY = 44;              // the field: a platform of stone at this height, in the air over the meadow of home


// what the tests ask of the cart: a field of stone, single pieces, the matrix of neighbours, carts and their states, runs of the cart's own life
const OPS = `
    if (op == 400) { let x400: i64 = load(51); let z400: i64 = load(52); let n400: i64 = load(53); let y400: i64 = load(54);
        for (let mut i: i64 = 0; i < n400; i += 1) { vox_set(x400 + i, y400, z400, B_STONE); for (let mut k: i64 = 1; k < 10; k += 1) { vox_set(x400 + i, y400 + k, z400, 0); } } tracen(vox_get(x400, y400, z400)); tracen(vox_get(x400, y400 + 1, z400)); }
    if (op == 302) { tracen(march_x(0, 0)); tracen(march_z(0, 0)); tracen(LL_SEA); }
    if (op == 420) { tracen(tk_have ? 1 : 0); tracen(tk_ex); tracen(tk_ey); tracen(tk_ez); tracen(tk_laid); tracen(tk_msg_t > 0 ? tk_msg : 0); tracen(g_px); tracen(g_py); tracen(g_pz); tracen(g_yaw16); tracen(inv_count(B_TRACK)); tracen(inv_count(B_BOARDS)); tracen(vox_ready()); tracen(g_vx); tracen(g_vz); tracen(g_mode); tracen(ct_on ? 1 : 0); tracen(tg_why != 0 && tg_n <= 6 ? tg_why : 0); }
    if (op == 421) { tracen(march_x(load(51), load(52))); tracen(march_z(load(51), load(52))); }
    if (op == 414) { let n: i64 = thing_near(load(51), load(52), 200, CT_KIND); tracen(n); for (let mut i: i64 = 0; i < n && i < 6; i += 1) { let id: i64 = thing_nth(i); tracen(id); tracen(thing_get(id, 1)); tracen(thing_get(id, 2)); tracen(thing_get(id, 3)); tracen(thing_get(id, 4)); tracen(thing_get(id, 5)); tracen(thing_get(id, 6)); tracen(thing_get(id, 7)); } }
    if (op == 415) { let x0: i64 = load(51); let z0: i64 = load(52); let y0: i64 = load(53); let a: i64 = load(54); let n: i64 = load(55);      // a staircase line of n pieces from (x0, z0) at height y0 going +x +z in turn (a = 0), or a straight along +x (a = 1)
        let mut x: i64 = x0; let mut z: i64 = z0; for (let mut i: i64 = 0; i < n; i += 1) { vox_set(x, y0, z, B_TRACK); if (a == 1 || (i & 1) == 0) { x += 1; } else { z += 1; } }
        tracen(x); tracen(z); }
    if (op == 416) { let x: i64 = load(51); let z: i64 = load(52); let y0: i64 = load(53); let n: i64 = load(54); for (let mut i: i64 = 0; i < n; i += 1) { tk_settle(x + i, y0, z); } }
    if (op == 417) { tracen(ct_on ? 1 : 0); tracen(ct_id); tracen(thing_get(ct_id, 5)); tracen(g_px); tracen(g_py); tracen(g_pz); tracen(vox_ready()); tracen(g_blind ? 1 : 0); tracen(g_yaw16); tracen(ct_near); tracen(g_mode); tracen(thing_get(ct_id, 1)); tracen(thing_get(ct_id, 2)); tracen(thing_get(ct_id, 3)); tracen(thing_get(ct_id, 4)); }
    if (op == 418) { let x: i64 = load(51); let y: i64 = load(52); let z: i64 = load(53); let mut c: i64 = 0; for (let mut i: i64 = 0; i < 80; i += 1) { if (tk_is(vox_get(x + i, y, z))) { c += 1; } } tracen(c); tracen(vox_get(x, y, z)); tracen(vox_get(x + 1, y, z)); tracen(vox_get(x + 2, y, z)); }
    if (op == 419) { let x: i64 = load(51); let y: i64 = load(52); let z: i64 = load(53); let d: i64 = load(54); let nx: i64 = x + TK_DX[d]; let nz: i64 = z + TK_DZ[d]; let dy: i64 = tk_at(x, y, z, d); let nv: i64 = vox_get(nx, y + dy, nz);
        tracen(ct_can_go(x, y, z, d) ? 1 : 0); tracen(dy); tracen(nv); tracen(tk_mask(nx, y + dy, nz, nv)); tracen(ct_exit(nx, y + dy, nz, nv, (d + 2) & 3)); tracen(ct_free(nx, y + dy, nz) ? 1 : 0); tracen(tk_cm(nx, y + dy, nz)); }
    if (op == 422) { thing_del(load(51)); }
    if (op == 423) { tk_station(load(51), load(52), load(53), load(54)); }
    if (op == 424) { ck_start(load(51), load(52), load(53)); }
    if (op == 425) { tracen(ck_on ? 1 : 0); }
    if (op == 426) { for (let mut i: i64 = 0; i < 40; i += 1) { ck_tick(); } tracen(ck_on ? 1 : 0); }
    if (op == 427) { ct_board(load(51)); }
    if (op == 449) { fi_sync(); fi_catch(fi_ti(0, 0), false); }
    if (op == 428) { tracen(ck_intro_done); tracen(fw_hn); tracen(fw_mx); tracen(fw_mz); tracen(fw_work_x[0]); tracen(fw_work_z[0]); tracen(fw_on); let mut hi: i64 = 0; for (let mut i: i64 = 0; i < 25; i += 1) { if (ft_mx[i] == 0 && ft_mz[i] == 0) { hi = i; } } tracen(ft_x[hi]); tracen(ft_z[hi]); tracen(g_px >> 8); tracen(g_pz >> 8); tracen(vox_ready()); }
    if (op == 429) { let x: i64 = load(51); let z: i64 = load(52); let dx0: i64 = load(53); let mut c: i64 = 0; let mut b: i64 = 0; for (let mut dx: i64 = dx0; dx < dx0 + 6; dx += 1) { for (let mut dz: i64 = 0 - 30; dz <= 30; dz += 1) { for (let mut dy: i64 = 0 - 12; dy <= 12; dy += 1) { let v: i64 = vox_get(x + dx, g_py / 256 + dy, z + dz); if (v == TK_STOP) { b += 1; } if (v >= B_TRACK && v < TK_STOP) { c += 1; } } } } tracen(c); tracen(b); tracen(thing_near(x, z, 40, CT_KIND)); }
    if (op == 430) { let x: i64 = load(51); let z: i64 = load(52); let n: i64 = load(53); let y: i64 = load(54); let id: i64 = load(55); for (let mut i: i64 = 0; i < n; i += 1) { vox_set(x + i, y, z, id); } }
    if (op == 431) { let i: i64 = c_add(load(51), load(52) * 256 + 128, load(53) * 256, load(54) * 256 + 128); tracen(i); }
    if (op == 432) { let i: i64 = load(51); tracen(c_k[i]); tracen(c_hp[i]); tracen(c_x(i)); tracen(c_z(i)); tracen(c_hp0(c_k[i])); tracen(c_y(i)); tracen(c_flash[i]); }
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
        tracen(sum >> 8); tracen(maxy); tracen(maxv); tracen(miny); tracen(thing_get(id, 5)); tracen(thing_get(id, 1)); tracen(thing_get(id, 2)); tracen(thing_get(id, 3)); tracen(a & 65535); tracen(moved); }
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
        for (let mut w: i64 = 1; w <= (c & 3); w += 1) { ct_back(x, y, z, ei, eo, al, w * CT_GAP); ct_world(ct_bx, ct_by, ct_bz, ct_bei, ct_beo, ct_bal);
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
    if (op == 460) { ck_intro_done = 2; }
    if (op == 433) { fi_ps = load(51); g_pot = load(51) == 0 ? 0 : 5000; tracen(fi_ps); }
    if (op == 434) { tracen(fi_ps); tracen(g_pot); }
    if (op == 435) { tracen(ct_on ? 1 : 0); tracen(ct_seen); tracen(ct_help_t); tracen(ct_pt); tracen((thing_get(ct_id, 4) >> 23) & 1); tracen(thing_get(ct_id, 1)); tracen(thing_get(ct_id, 3)); tracen(thing_get(ct_id, 5)); tracen(g_yaw16); tracen(ct_yaw); tracen(g_hint_now); tracen(g_hint_t); tracen(eye_y()); tracen(g_sprint); tracen(ct_ox); tracen(ct_oz); }
    if (op == 436) { g_yaw16 = load(51); g_pitch16 = load(52); }
    if (op == 437) { // a cart of three wagons sent up a hill: it stands, rolls back; the farthest any tub jumps in one tick, and how often it turned
        let id: i64 = load(51); let n: i64 = load(52); let mut worst: i64 = 0; let mut turns: i64 = 0; let mut was: i64 = 0 - 1;
        for (let mut i: i64 = 0; i < n; i += 1) {
            if (i > 0) { ct_step(id); }
            let a: i64 = thing_get(id, 4); let x: i64 = thing_get(id, 1); let y: i64 = thing_get(id, 2); let z: i64 = thing_get(id, 3); let ei: i64 = (a >> 18) & 3; let eo: i64 = (a >> 16) & 3; let al: i64 = a & 65535; let bk: i64 = (a >> 23) & 1;
            for (let mut w: i64 = 0; w <= (thing_get(id, 6) & 3); w += 1) {
                if (bk != 0) { ct_back(x, y, z, eo, ei, CT_LEN - al, w * CT_GAP); } else { ct_back(x, y, z, ei, eo, al, w * CT_GAP); }
                ct_world(ct_bx, ct_by, ct_bz, ct_bei, ct_beo, ct_bal);
                if (i > 0) { let d: i64 = abs(ct_ox - t437x[w]) + abs(ct_oz - t437z[w]); if (d > worst) { worst = d; } }
                t437x[w] = ct_ox; t437z[w] = ct_oz;
            }
            if (was >= 0 && bk != was) { turns += 1; } was = bk;
        }
        tracen(worst); tracen(turns); }
    if (op == 438) { // four lines meet: where a cart that comes in by each side goes out, for both settings
        let x: i64 = load(51); let y: i64 = load(52); let z: i64 = load(53);
        for (let mut d: i64 = 0; d < 4; d += 1) { vox_set(x + TK_DX[d], y, z + TK_DZ[d], (d & 1) == 0 ? B_TRACK : B_TRACK + 1); }
        vox_set(x, y, z, B_TRACK); tk_settle(x, y, z); tracen(vox_get(x, y, z)); tracen(tk_mask(x, y, z, vox_get(x, y, z)));
        for (let mut st: i64 = 0; st < 2; st += 1) { for (let mut d: i64 = 0; d < 4; d += 1) { tracen(ct_exit(x, y, z, TK_P0 + st, d)); } } }
    if (op == 439) { // a number for all blocks of a box of 40 x 12 x 5
        let x: i64 = load(51); let y: i64 = load(52); let z: i64 = load(53); let mut h: i64 = 7; let mut wat: i64 = 0;
        for (let mut i: i64 = 0; i < 40; i += 1) { for (let mut j: i64 = 0; j < 12; j += 1) { for (let mut k: i64 = 0 - 2; k <= 2; k += 1) { let v: i64 = vox_get(x + i, y + j, z + k); h = (h * 1000003 + v) & 281474976710655; if (v == B_BOARDS) { wat += 1; } } } }
        tracen(h & 1048575); tracen(h >> 20); tracen(wat); tracen(inv_count(B_TRACK)); tracen(inv_count(B_BOARDS)); }
    if (op == 440) { // what the line ahead shows, then what laying does: cells that differ; from a fresh start at (51, 52, 53) in direction 54
        tk_have = true; tk_ghost = false; tk_ex = load(51); tk_ey = load(52); tk_ez = load(53); tk_dy1 = 0; tk_dy2 = 0; tk_hn = 0; tk_span = 0;
        let d: i64 = load(54); let mut x: i64 = tk_ex; let mut y: i64 = tk_ey; let mut z: i64 = tk_ez; let mut d1: i64 = 0; let mut d2: i64 = 0; let mut n: i64 = 0; let mut why: i64 = 0; let mut bo: i64 = 0;
        while (n < 40) { why = tk_plan(x, y, z, d, d1 == 0 && d2 == 0); if (why != 0) { break; } if (tp_bridge) { bo += 1; } t437x[n] = tp_x * 1000 + tp_y; d2 = d1; d1 = tp_y - y; x = tp_x; y = tp_y; z = tp_z; n += 1; }
        let mut laid: i64 = 0; let mut bad: i64 = 0; let b0: i64 = tk_laid;
        for (let mut i: i64 = 0; i < 40; i += 1) { if (!tk_lay_one(d)) { break; } if (i >= n || t437x[i] != tk_ex * 1000 + tk_ey) { bad += 1; } laid += 1; }
        tracen(n); tracen(laid); tracen(bad); tracen(why); tracen(tk_msg); tracen(bo); }
    if (op == 441) { let x: i64 = load(51); let y: i64 = LL_SEA + 8; let z: i64 = load(53); for (let mut i: i64 = 0; i < 14; i += 1) { vox_set(x + i, y, z, load(54)); for (let mut k: i64 = 1; k < 9; k += 1) { vox_set(x + i, y + k, z, 0); } } vox_set(x + 6, y, z, load(55)); tracen(ck_intro_try(x, z, 1, 0) ? 1 : 0); tracen(vox_get(x + 6, y, z)); tracen(vox_get(x, y, z)); }
    if (op == 447) { // a station offered on a meadow of turf at the height of the sea + 8, then where a crate stands under its platform
        let x: i64 = load(51); let y: i64 = LL_SEA + 8; let z: i64 = load(53);
        for (let mut i: i64 = 0 - 6; i <= 6; i += 1) { for (let mut k: i64 = 0 - 6; k <= 6; k += 1) { vox_set(x + i, y, z + k, B_TURF); for (let mut u: i64 = 1; u < 5; u += 1) { vox_set(x + i, y + u, z + k, 0); } } }
        vox_set(x + 2, y, z - 2, B_CRATE); tracen(station_offer(x, y, z, 1) ? 1 : 0); tracen(vox_get(x, y, z)); tracen(vox_get(x + 2, y, z - 2));
        vox_set(x + 2, y, z - 2, B_TURF); tracen(station_offer(x, y, z, 1) ? 1 : 0); tracen(vox_get(x, y, z)); tracen(vox_get(x + 3, y + 1, z - 3)); tracen(vox_get(x + 2, y, z - 2));
        let c: i64 = ct_put(x, y, z, 1); tracen(cart_load(c, 4) ? 1 : 0); tracen(cart_load(c, 1) ? 1 : 0); tracen(cart_load(c, 0 - 5) ? 1 : 0); tracen(cart_load(c, 0 - 1) ? 1 : 0); tracen(ct_mass(thing_get(c, 6))); thing_del(c); }
    if (op == 442) { hint_show(load(51)); tracen(g_hint_now); tracen(g_hint_t); }
    if (op == 443) { let id: i64 = load(51); for (let mut i: i64 = 0; i < load(52); i += 1) { ct_step(id); } }
    if (op == 445) { let id: i64 = load(51); let k: i64 = load(53); let x: i64 = thing_get(id, 1); let y: i64 = thing_get(id, 2); let z: i64 = thing_get(id, 3); let a: i64 = thing_get(id, 4); let mut q: i64 = 0; for (let mut i: i64 = 0; i < load(52); i += 1) { if (k == 0) { q += vox_get(x, y, z); } if (k == 1) { q += tk_at(x, y, z, 1); } if (k == 2) { q += ct_can_go(x, y, z, (a >> 16) & 3) ? 1 : 0; } if (k == 3) { q += thing_get(id, 4); } if (k == 4) { q += thing_near(x, z, 0, CT_KIND); } if (k == 5) { q += ct_go(id, x, y, z, (a >> 16) & 3, 60000) ? 1 : 0; } if (k == 6) { q += tk_mask(x, y, z, TK_P0); } if (k == 7) { ct_step(id); } if (k == 8) { q += ct_room(x, y, z, (a >> 16) & 3, 5); } } tracen(q); }
    if (op == 446) { // edits round the cart one rides (the line, over it, beside it), from a number
        let h: i64 = load(51); let x: i64 = thing_get(ct_id, 1); let y: i64 = thing_get(ct_id, 2); let z: i64 = thing_get(ct_id, 3); let ex: i64 = x - 3 + (h & 7); let ez: i64 = z - 1 + ((h >> 4) & 15) % 3; let ey: i64 = y + ((h >> 8) & 1); let act: i64 = (h >> 12) % 7;
        if (act == 0) { vox_set(ex, ey, ez, 0); } else if (act == 1) { vox_set(ex, ey, ez, B_STONE); } else if (act == 6) { tk_cycle(x + 1, y, z); } else { for (let mut i: i64 = 0 - 4; i < 9; i += 1) { vox_set(t_x0 + (h >> 16) % 34 + i, t_y0, t_z0, B_TRACK); vox_set(x + i, y + 1, z, 0); } vox_set(ex, t_y0, ez, B_TRACK); }
        tk_settle(ex, ey, ez); tracen(ct_on ? 1 : 0); tracen(thing_get(ct_id, 0)); tracen(thing_get(ct_id, 5)); tracen((thing_get(ct_id, 4) >> 21) & 1); }
    if (op == 444) { tracen(thing_near(load(51), load(52), 200, CT_KIND)); }
    // ---- together with what the game got since: water, slag, kegs; and the cart taken along ----
    if (op == 450) { let x: i64 = load(51); let y: i64 = load(52); let z: i64 = load(53); let n: i64 = load(54);      // a row of n cells along +x: pieces of track, those with water over them, a number for their ids, cells of water in the row above, the highest water over a piece, pieces with slag over them
        let mut c: i64 = 0; let mut w: i64 = 0; let mut h: i64 = 7; let mut a: i64 = 0; let mut hi: i64 = 0; let mut sl: i64 = 0;
        for (let mut i: i64 = 0; i < n; i += 1) { let v: i64 = vox_get(x + i, y, z); let o: i64 = vox_get(x + i, y + 1, z); h = (h * 1000003 + v) & 281474976710655; if (is_water(o)) { a += 1; } if (tk_is(v)) { c += 1; if (is_water(o)) { w += 1; hi = max(hi, ct_water(x + i, y, z)); } if (is_slag(o)) { sl += 1; } } }
        tracen(c); tracen(w); tracen(h & 1048575); tracen(h >> 20); tracen(a); tracen(hi); tracen(sl); }
    if (op == 451) { let x: i64 = load(51); let y: i64 = load(52); let z: i64 = load(53); tracen(vox_level(x, y, z) & 15); tracen(vox_get(x, y, z)); }
    if (op == 452) { tracen(keg_light(load(51), load(52), load(53)) ? 1 : 0); }
    if (op == 453) { // the pieces within r of a place whose number is not what their neighbours ask for (a hole was made beside them and nobody told them)
        let x: i64 = load(51); let y: i64 = load(52); let z: i64 = load(53); let r: i64 = load(54); let mut bad: i64 = 0; let mut n: i64 = 0;
        for (let mut dx: i64 = 0 - r; dx <= r; dx += 1) { for (let mut dz: i64 = 0 - r; dz <= r; dz += 1) { for (let mut dy: i64 = 0 - r; dy <= r; dy += 1) { let v: i64 = vox_get(x + dx, y + dy, z + dz); if (tk_is(v)) { n += 1; if (tk_pick(tk_cm(x + dx, y + dy, z + dz), v) != v) { bad += 1; } } } } }
        tracen(n); tracen(bad); }
    if (op == 454) { tracen(g_wet); tracen(g_breath); tracen(g_vx); tracen(g_vz); tracen(g_kn_x); tracen(g_kn_z); tracen(g_warm); tracen(ct_hit_n); tracen(ct_aim()); tracen(ct_seen); tracen(ct_help); tracen(ct_help_t); tracen(g_blows); }
    if (op == 455) { for (let mut i: i64 = 0; i < NSLOT; i += 1) { g_inv_id[i] = load(51) == 0 ? 0 : B_STONE + i; g_inv_n[i] = load(51) == 0 ? 0 : 1; } }
    if (op == 456) { fl_bucket = load(51); tracen(fl_bucket); }
    if (op == 458) { vox_box(cell(load(51), load(52), load(53)), cell(load(51) + load(54) - 1, load(52) + load(56) - 1, load(53) + load(57) - 1), load(55), 0 - 1); }
    if (op == 457) { tracen(cart_load(load(51), load(52)) ? 1 : 0); }
    if (op == 413) { tracen(ct_throw(load(51), load(52), load(53), load(54), load(55)) ? 1 : 0); tracen(vox_get(load(51), load(52), load(53))); }
`;

const EXTRA = `
global ty409: i64[600]; global t437x: i64[64]; global t437z: i64[64];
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
async function field(src, host, noStick) {
  host = host || new Host();
  const s = await boot(host, src);
  await toTitle(s);
  s.cmd(2); await tk(s, 0);
  s.cmd(460); await tk(s, 0);          // (no old line in these scenes: it is built when a fire burns and one looks away, and its cart would be counted)
  s.cmd(302); const e = (await tk(s, 0)).extra;
  const R = { s, host, fx: e[0], fz: e[1], sea: e[2] };
  if (!noStick) await run(s, 3, 0, 0, 0, 90, 0);          // the stick is touched: the sticks' layout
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
    r.dist += e[0]; r.maxy = Math.max(r.maxy === undefined ? -1e9 : r.maxy, e[1]); r.vmax = Math.max(r.vmax, e[2]); r.miny = Math.min(r.miny === undefined ? 1e9 : r.miny, e[3]);
    r.v = e[4]; r.x = e[5]; r.y = e[6]; r.z = e[7]; r.al = e[8]; r.moved += e[9];
  }
  r.rise = r.maxy - oy0; r.fall = oy0 - (await E(s, 406, id))[10]; r.deep = oy0 - r.miny;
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
  const want = (n) => !ONLY || ONLY.split(',').includes(n);
  if (want('hills')) {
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
    const ys = heights(-1, 90, PY + 18);       // a descent of seventeen blocks to the field, in fifty pieces
    await buildLine(s, R.x0 + 4, z, ys);
    const id = (await E(s, 405, R.x0 + 5, ys[1], z, 1))[0];
    const r = await runCart(s, id, 3000);
    if (process.env.TRACK_DEBUG) console.log('  descent', JSON.stringify(r), JSON.stringify(ys.slice(0, 12)), JSON.stringify(await E(s, 406, id)));
    check(r.vmax > VMAX - 200 && r.vmax <= VMAX, 'down a long hill it reaches 10 blocks a second and no more (' + r.vmax + ' of ' + VMAX + ' in 1/65,536 block a tick)');
    check(r.fall > 15 * 256, 'the descent was long (' + (r.fall / 256).toFixed(1) + ' blocks)');
  }

  }
  if (want('points')) {
  section('points, both ways');
  {
    const PX = R.x0 + 130, z = R.z0 + 8;
    for (let i = 0; i < 12; i++) await E(s, 401, PX + i, Y1, z, K.B_TRACK);
    for (let j = 1; j <= 5; j++) await E(s, 401, PX + 5, Y1, z + j, K.B_TRACK);
    await E(s, 401, PX + 5, Y1, z, 122);
    const go = async (x, zz, d, v) => { const id = (await E(s, 405, x, Y1, zz, d))[0]; await E(s, 407, id, 5, v); const r = await runCart(s, id, 700); await E(s, 401, x, Y1, zz, 0 + (await rd(s, x, Y1, zz))); return r; };
    const rm = async (x, zz) => { };
    let r = await go(PX + 2, z, 1, 3000);
    if (process.env.TRACK_DEBUG) console.log('  can', JSON.stringify(await E(s, 419, PX + 4, Y1, z, 1)));
    if (process.env.TRACK_DEBUG) console.log('  point', JSON.stringify(r), await rd(s, PX + 5, Y1, z), await rd(s, PX + 4, Y1, z), await rd(s, PX + 6, Y1, z), await rd(s, PX + 5, Y1, z + 1));
    check(r.x === PX + 11 && r.z === z, 'a point set straight lets a cart from the west go on along the line (it ends at ' + r.x + ',' + r.z + ')');
    await E(s, 401, PX + 5, Y1, z, 123);
    r = await go(PX + 2, z, 1, 3000);
    check(r.x === PX + 5 && r.z === z + 5, 'the same point thrown sends it onto the branch (it ends at ' + r.x + ',' + r.z + ')');
    r = await go(PX + 5, z + 3, 2, 3000);
    check(r.x < PX + 5 && r.z === z, 'coming up the branch, a thrown point turns it to the right of its way, the west (' + r.x + ',' + r.z + ')');
    await E(s, 401, PX + 5, Y1, z, 122);
    r = await go(PX + 5, z + 3, 2, 3000);
    check(r.x > PX + 5 && r.z === z, 'and set straight, to the left, the east (' + r.x + ',' + r.z + ')');
    let t = await E(s, 413, PX + 5, Y1, z, 3, 0);      // a cart from the west wants the branch
    check(t[0] === 1 && t[1] === 123, 'throwing a point for the branch: it was thrown (' + t[1] + ')');
    t = await E(s, 413, PX + 5, Y1, z, 3, 1);
    check(t[0] === 1 && t[1] === 122, 'throwing it back: straight again (' + t[1] + ')');
    t = await E(s, 413, PX + 5, Y1, z, 3, 3);
    check(t[0] === 0, 'a way that is no exit of the point cannot be thrown');
    t = await E(s, 413, PX + 3, Y1, z, 3, 1);
    check(t[0] === 0, 'a piece that is no point cannot be thrown');
  }
  }
  if (want('stop')) {
  section('a stop holds, a wagon follows');
  {
    const SX = R.x0 + 130, z = R.z0 + 18;
    for (let i = 0; i < 16; i++) await E(s, 401, SX + i, Y1, z, K.B_TRACK);
    await E(s, 401, SX + 8, Y1, z, 124);
    check((await rd(s, SX + 8, Y1, z)) === 124 && (await rd(s, SX + 7, Y1, z)) === 117, 'a stop in a line is a stop, its neighbours stay straight');
    const id = (await E(s, 405, SX + 2, Y1, z, 1))[0];
    await E(s, 407, id, 5, 5000);
    const r = await runCart(s, id, 500);
    const st = await E(s, 406, id);
    check(r.x === SX + 8 && st[5] === 0 && ((st[4] >> 22) & 1) === 1, 'a cart that rolls into a stop stands in it, held (at ' + r.x + ', speed ' + st[5] + ', held ' + ((st[4] >> 22) & 1) + ')');
    await E(s, 407, id, 5, 6000);     // pushed on, nobody in it: the stop holds it still
    await runCart(s, id, 60);
    check((await E(s, 406, id))[1] === SX + 8, 'and a push does not take it on while nobody sits in it');
  }
  }
  if (want('wagons')) {
  section('three wagons stay coupled');
  {
    const ids = await E(s, 411, R.x0 + 80, PY + 1, R.z0 + 14, 0, 0);
    const cc = ids[2];
    await E(s, 407, cc, 5, 0); await E(s, 407, cc, 1, R.x0 + 80 + 39); await E(s, 407, cc, 3, R.z0 + 14); await E(s, 407, cc, 4, 40000 + (3 << 18));
    const w = await E(s, 410, cc);
    check(w[0] === 3 && w[1] >= 230 && w[2] <= 400, 'round the bend three wagons ride one behind the other, 0.9 to 1.6 blocks apart (' + w[1] + ' to ' + w[2] + ' of 256)');
  }
  }
  if (want('fuzz')) {
  section('edits near a line');
  {
    const N = QUICK ? 1500 : 10000;
    const X0 = R.x0 + 60, Z0 = R.z0 + 36;
    const ids = await E(s, 411, X0, PY + 1, Z0, 0, 0);
    let lost = 0, inside = 0, wag = 0, off = 0, stray = 0, moved = 0;
    for (let i = 0; i < N; i += 8) {
      const e = await E(s, 412, i, 8, 7);
      lost += e[0]; inside += e[1]; wag += e[2]; off += e[3]; stray += e[4]; moved += e[5];
    }
    check(lost === 0 && wag === 0, N + ' random edits near a line, three carts running: no cart is lost, none loses a wagon (lost ' + lost + ', wagons ' + wag + ')');
    check(inside === 0 && off === 0, 'none is ever put inside a block or off the track without being strayed (inside ' + inside + ', off ' + off + '; strayed carts counted ' + stray + ', carts moving ' + moved + ')');
  }
  }
}

// what a player does: lays track with USE held, rides, gets out; the cart across a restart and while its land sleeps
const st420 = async (s) => { const e = (await E(s, 420)); return { have: e[0], ex: e[1], ey: e[2], ez: e[3], laid: e[4], msg: e[5], px: e[6], py: e[7], pz: e[8], yaw: e[9], track: e[10], boards: e[11], ready: e[12], vx: e[13], vz: e[14], mode: e[15], ride: e[16] }; };
const rowPieces = async (s, x, y, z) => { const e = await E(s, 418, x, y, z); return { n: e[0], a: e[1], b: e[2], c: e[3] }; };
async function layScene(src, dpad) {
  if (dpad) CAPS = 512;
  const R = await field(src, undefined, dpad), s = R.s, out = { ok: R.ok };
  await give(s, 0, K.B_TRACK, 60); await cmd(s, 6, 0);
  await E(s, 433, 0);         // the ember pot is not in the hands
  const z = R.z0 + 5, x = R.x0 + 10, hold = dpad ? bit(BTN.B) : bit(BTN.X);
  await tele(s, x, PY + 1, z, 90, 0);
  const o0 = await st420(s);
  out.stock0 = o0.track;
  // walking east with the button held
  for (let i = 0; i < 8; i++) { await run(s, 30, hold | (dpad ? bit(BTN.UP) : 0), 0, dpad ? 0 : -127, 0, 0); }
  const o1 = await st420(s); out.mode1 = o1.mode;
  const row = await rowPieces(s, x - 2, PY, z);
  out.laid = o1.laid - o0.laid; out.used = o0.track - o1.track; out.row = row.n; out.px = o1.px / 256; out.exx = o1.ex;
  const above = await rowPieces(s, x - 2, PY + 1, z);
  out.above = above.n;        // pieces that were set on top of the ground (as a block is placed) and not laid into it
  out.first = await rd(s, x + 1, PY, z);
  // let go: nothing more is laid while the button is up
  await run(s, 90, 0, 0, dpad ? 0 : -127, 0, 0);
  const o2 = await st420(s); out.afterLet = o2.laid - o1.laid;
  if (dpad) { CAPS = -1; M._ec_set_pad_caps(0); }
  else {
    // a wall five blocks high across the way: TOO STEEP is said, and nothing is laid into it
    const wx = o2.ex + 4; if (process.env.TRACK_DEBUG) console.log('   mode before wall', o2.mode);
    for (let k = 1; k <= 5; k++) for (let dz = -1; dz <= 1; dz++) await E(s, 401, wx, PY + k, z + dz, K.B_STONE);
    if (process.env.TRACK_DEBUG) console.log('   mode after wall build', (await st420(s)).mode);
    await hop(s, o2.ex - 1, PY + 1, z, 90, 0, 6);
    if (process.env.TRACK_DEBUG) console.log('   mode after hop', (await st420(s)).mode);
    let msg = 0, laid0 = (await st420(s)).laid;
    for (let i = 0; i < 16; i++) { await run(s, 12, hold, 0, -127, 0, 0); const o = await st420(s); if (o.msg) msg = o.msg; if (process.env.TRACK_DEBUG) console.log('   wall', i, JSON.stringify(o), 'wx', wx); }
    out.wallMsg = msg; out.wallLaid = (await st420(s)).laid - laid0; out.wallIn = (await rd(s, wx, PY, z)) + (await rd(s, wx, PY + 1, z));
    // B takes the last pieces back (a pad with sticks)
    const b0 = await st420(s);
    await tk(s, bit(BTN.B)); await run(s, 2, 0);
    const b1 = await st420(s);
    out.back = b1.track - b0.track;
  }
  return out;
}
// a cart in the middle of a bend, the game saved and started again from the same files; and the land asleep far away
async function restartScene(src) {
  const R = await field(src), s = R.s, out = { ok: R.ok };
  const X0 = R.x0 + 60, Z0 = R.z0 + 8;
  const ids = await E(s, 411, X0, PY + 1, Z0, 0, 0);
  const cb = ids[1];
  await E(s, 422, ids[0]); await E(s, 422, ids[2]);
  await E(s, 407, cb, 6, 0);
  let st, n = 0;
  for (; n < 60; n++) { await E(s, 408, cb, 10); st = await E(s, 406, cb); if (st[1] === X0 + 39 && st[3] === Z0) break; }
  out.inBend = st[1] === X0 + 39 && st[3] === Z0; out.at = [st[1], st[3], st[4] >> 16 & 15];
  const before = await E(s, 406, cb);
  await E(s, 407, cb, 5, 4000);
  const rb = await runCart(s, cb, 600);
  for (const f of [1, 2, 3, 4]) await E(s, 407, cb, f, before[f]);
  await E(s, 407, cb, 5, 0);
  await flush(s);
  // the twin goes on in this run; the restarted run must do the same
  const s2 = await boot(R.host, src);
  await toTitle(s2);
  s2.cmd(2); await tk(s2, 0);
  await hop(s2, X0 + 30, PY + 1, Z0 + 4, 0, 0, 30);
  for (let i = 0; i < 6; i++) await run(s2, 20, 0);
  const near = await E(s2, 414, X0 + 39, Z0); out.nearN = near[0];
  const cb2 = near[1];
  const after = await E(s2, 406, cb2);
  out.same = near[0] >= 1 && JSON.stringify(before.slice(0, 4)) === JSON.stringify(after.slice(0, 4)) && after[5] === 0 && (after[4] >> 16) === (before[4] >> 16);
  out.before = before.slice(0, 7); out.after = after.slice(0, 7);
  await E(s2, 407, cb2, 4, before[4]); await E(s2, 407, cb2, 5, 4000);
  const ra = await runCart(s2, cb2, 600);
  out.twin = ra.x === rb.x && ra.z === rb.z && Math.abs(ra.al - rb.al) < 2000 && Math.abs(ra.dist - rb.dist) < 1500;
  out.ends = [ra.x, ra.z, rb.x, rb.z];
  out.on = await rd(s2, ra.x, ra.y, ra.z);
  return out;
}

async function stationScene(src) {
  const R = await field(src), s = R.s, out = { ok: R.ok };
  const X0 = R.x0 + 20, Z0 = R.z0 + 8, y = PY + 1;
  // a station at the west end of a long line, east of it three carts: one ridden (flagged), one near, one far
  await E(s, 423, X0, y, Z0, 1);
  for (let i = 6; i < 140; i++) await E(s, 401, X0 + i, y, Z0, K.B_TRACK);
  await E(s, 401, X0 + 5, y, Z0, K.B_TRACK);
  const far = (await E(s, 405, X0 + 120, y, Z0, 1))[0];
  const near = (await E(s, 405, X0 + 60, y, Z0, 1))[0];
  const ridden = (await E(s, 405, X0 + 20, y, Z0, 1))[0];
  await E(s, 427, ridden);
  out.stop = await rd(s, X0, y, Z0); out.bell = await rd(s, X0 + 3, y + 1, Z0 - 3);
  await E(s, 424, X0, y, Z0);
  let n = 0; for (; n < 30; n++) { const r = await E(s, 426); if (!r[0]) break; }
  const here = await E(s, 414, X0, Z0);
  const ids = []; for (let i = 0; i < here[0]; i++) ids.push(here[1 + i * 8]);
  const atStop = []; for (const id of ids) { const st = await E(s, 406, id); if (st[1] === X0 && st[3] === Z0) atStop.push(id); }
  out.calledNear = atStop.length === 1 && (await E(s, 406, near))[1] === 0;
  out.far = (await E(s, 406, far))[1]; out.ridden = (await E(s, 406, ridden))[1]; out.nearX = (await E(s, 406, near))[1];
  out.ticks = n; out.x0 = X0; out.ids = [far, near, ridden];
  // a second ring: a cart waits at the stop already
  await E(s, 424, X0, y, Z0); out.second = (await E(s, 425))[0];
  // nothing on the line: both left cars are taken, one is ridden
  return out;
}

// real input in the cart: getting in, the pole, a bend with a point behind it, the look that throws it, the end of the line and the way home, backwards, the lines of help, the hints that wait
const ride435 = async (s) => { const r = await E(s, 435); return { on: r[0], seen: r[1], help: r[2], pt: r[3], back: r[4], x: r[5], z: r[6], v: r[7], yaw: r[8], cyaw: r[9], hint: r[10], hintT: r[11], eye: r[12], sprint: r[13], ox: r[14], oz: r[15] }; };
async function rideScene(src) {
  const R = await field(src), s = R.s, out = { ok: R.ok }, Y1 = PY + 1;
  await E(s, 433, 0);
  // 8 pieces east, a bend to the south, a point two pieces behind it (its line goes on south, its branch east)
  const X0 = R.x0 + 30, Z0 = R.z0 + 4, PX = X0 + 8, PZ = Z0 + 3;
  for (let i = 0; i <= 8; i++) await E(s, 401, X0 + i, Y1, Z0, K.B_TRACK);
  for (let j = 1; j <= 16; j++) await E(s, 401, PX, Y1, Z0 + j, K.B_TRACK);
  for (let i = 1; i <= 14; i++) await E(s, 401, PX + i, Y1, PZ, K.B_TRACK);
  await E(s, 401, PX, Y1, PZ, 122);
  const start = async () => { const id = (await E(s, 405, X0 + 1, Y1, Z0, 1))[0]; await tele(s, X0 + 1, Y1, Z0 - 2, 90, -10); await E(s, 436, 16384, -2000); await run(s, 2, 0); await tk(s, bit(BTN.X)); await run(s, 2, 0); return id; };
  const id = await start();
  let r = await ride435(s);
  out.boarded = r.on; out.help1 = r.help > 150 && r.seen === 1; out.eye = r.eye - (Y1 + 1) * 256;
  // a hint that is on the screen waits while one rides
  const h0 = await E(s, 442, 3); const h1 = async () => { const q = await ride435(s); return q.hintT; };
  // the pole forward, no hand on the look: round the bend and over the point, which stays as it is
  let maxLag = 0, ptSeen = 0;
  for (let i = 0; i < 40; i++) { await run(s, 8, 0, 0, -127, 0, 0); r = await ride435(s); if (r.pt) ptSeen = r.pt; if (r.z > PZ + 6) break; }
  out.pointKept = await rd(s, PX, Y1, PZ); out.straight = r.x === PX && r.z > PZ; out.arrow = ptSeen;
  out.hintWaits = h0[1] > 0 && (await h1()) >= h0[1] - 3;
  await tk(s, bit(BTN.X), 0, -127, 0, 0); const us = await run(s, 3, 0, 0, -127, 0, 0); out.useKeeps = us.mode === 2 && (await ride435(s)).on === 1;
  // to the end of the line; then the look back and the pole: home again
  await run(s, 260, 0, 0, -127, 0, 0); r = await ride435(s); out.end = r.z - Z0; out.endV = r.v;
  await E(s, 436, (r.cyaw + 32768) & 65535, -1500);
  await run(s, 90, 0, 0, -127, 0, 0); r = await ride435(s); out.home = 16 - (r.z - Z0); out.homeBack = r.back;
  await run(s, 420, 0, 0, -127, 0, 0); r = await ride435(s); out.homeX = r.x - X0;
  // out, and in again looking east; the line of help is not shown a second time
  await tk(s, bit(BTN.B)); await run(s, 2, 0); out.left = (await ride435(s)).on;
  await tele(s, X0, Y1, Z0 - 1, 90, -10); await E(s, 436, 16384, -2000); await run(s, 2, 0); await tk(s, bit(BTN.X)); await run(s, 2, 0);
  r = await ride435(s); out.again = r.on; out.helpAgain = r.help > 150 && r.seen === 1;
  // DOWN from a standstill rolls it backwards, the look stays where it was
  await run(s, 200, 0, 0, -127, 0, 0); await run(s, 60, 0, 0, 127, 0, 0); await run(s, 1, 0);
  for (let i = 0; i < 40; i++) { r = await ride435(s); if (r.back && r.v > 1000) break; await run(s, 5, 0, 0, 127, 0, 0); }
  out.backwards = r.back === 1 && r.v > 1000; out.backYaw = Math.abs((((r.yaw - r.cyaw) + 98304) & 65535) - 32768) < 9000;
  // and now by the look: a cart from the west, the right stick to the right as it comes to the point (it goes south there: right is east)
  await tk(s, bit(BTN.B)); await run(s, 3, 0); await E(s, 422, id);
  const id2 = await start(); r = await ride435(s); out.on2 = r.on;
  for (let i = 0; i < 60; i++) { await run(s, 4, 0, 0, -127, 0, 0); r = await ride435(s); if (r.z > Z0) break; }
  await run(s, 6, 0, 0, -127, 127, 0);
  out.thrown = await rd(s, PX, Y1, PZ); await run(s, 240, 0, 0, -127, 0, 0); r = await ride435(s); out.branch = r.x > PX && r.z === PZ;
  return out;
}
// the game is saved and closed while one rides: started again one sits in the same cart, which stands on the line; and words of a cart that no game wrote do not stop it
async function againScene(src) {
  const R = await field(src), s = R.s, out = { ok: R.ok }, Y1 = PY + 1, X0 = R.x0 + 60, Z0 = R.z0 + 6;
  await E(s, 433, 0);
  for (let i = 0; i < 40; i++) await E(s, 401, X0 + i, Y1, Z0, K.B_TRACK);
  const id = (await E(s, 405, X0 + 3, Y1, Z0, 1))[0]; await E(s, 407, id, 6, 2);
  await tele(s, X0 + 3, Y1, Z0 - 2, 90, -10); await E(s, 436, 16384, -2000); await run(s, 2, 0); await tk(s, bit(BTN.X)); await run(s, 60, 0, 0, -127, 0, 0);
  const a = await ride435(s); out.on = a.on; out.moved = a.x - X0 - 3;
  await cmd(s, 17); await run(s, 60, 0); await flush(s);
  const s2 = await boot(R.host, src); await toTitle(s2); s2.cmd(2); await tk(s2, 0); await settle(s2);
  let b; for (let i = 0; i < 40; i++) { await run(s2, 10, 0); b = await ride435(s2); if (b.on) break; }
  out.on2 = b.on; out.near = Math.abs(b.x - a.x) <= 4 && b.z === a.z; out.seen = b.seen; out.st = [a, b].map((q) => [q.x - X0, q.z - Z0, q.v]);
  await run(s2, 60, 0, 0, -127, 0, 0); const c = await ride435(s2); out.goes = c.x > b.x;
  const cid = (await E(s2, 414, X0 + 10, Z0))[1];
  for (const w of [-1, -2147483648, 2147483647, -32, -40]) { await E(s2, 407, cid, 6, w); await run(s2, 6, 0, 0, -127, 0, 0); }
  for (const w of [-1, 2147483647, 15 << 20, 3 << 18 | 3 << 16]) { await E(s2, 407, cid, 4, w); await run(s2, 6, 0, 0, -127, 0, 0); }
  await E(s2, 407, cid, 5, 2147483647); await run(s2, 6, 0, 0, -127, 0, 0); await E(s2, 407, cid, 5, -2147483648); await run(s2, 6, 0, 0, -127, 0, 0);
  out.lives = (await tk(s2, 0)).mode;
  // the line is torn up and mended under the cart one sits in, with the stick and the buttons going: it is never lost, the game goes on
  const ids = await E(s2, 411, X0, Y1, Z0, 0, 0); for (const i of ids) await E(s2, 422, i);
  await E(s2, 407, cid, 1, X0 + 6); await E(s2, 407, cid, 2, Y1); await E(s2, 407, cid, 3, Z0); await E(s2, 407, cid, 4, 32768 | 1 << 16 | 3 << 18); await E(s2, 407, cid, 5, 0); await E(s2, 407, cid, 6, 2);
  let q = 1234567, lost = 0, off = 0, rolled = 0; await E(s2, 427, cid);
  for (let i = 0; i < (QUICK ? 300 : 1500); i++) {
    q = (Math.imul(q, 1103515245) + 12345) >>> 0; const h = Math.imul(q, 2654435761) >>> 0;
    const e = await E(s2, 446, h & 0x7fffffff); if (e[1] !== 11) lost++; if (!e[0]) { off++; await E(s2, 427, cid); } if (e[2] > 0) rolled++;
    await run(s2, 1 + (q >> 5) % 4, 0, ((q >> 8) % 3 - 1) * 127, ((q >> 10) % 3 - 1) * 127, ((q >> 12) % 5 - 2) * 60, 0);
  }
  out.fuzz = [lost, off, rolled]; out.lives2 = (await tk(s2, 0)).mode; return out;
}
// what one hears of a ride at full speed on the flat and of braking: the notes the game asks for (wave, from, to, ms, volume), those of the tune left out
async function soundScene(src) {
  src = mutate(src, ' vo_tick(); }', ' }');          // (without the sounds of the land, long_voices.ember: only the cart is heard here)
  const R = await field(src), s = R.s, Y1 = PY + 1, X0 = R.x0 + 4, Z0 = R.z0 + 6; await E(s, 433, 0);
  for (let i = 0; i < 140; i++) await E(s, 401, X0 + i, Y1, Z0, K.B_TRACK);
  const id = (await E(s, 405, X0 + 2, Y1, Z0, 1))[0]; await tele(s, X0 + 2, Y1, Z0 - 2, 90, -10); await E(s, 436, 16384, -2000); await E(s, 427, id); await run(s, 4, 0); await E(s, 407, id, 5, VMAX);
  const hear = async (n, ly) => { const l = []; for (let i = 0; i < n; i++) { await tk(s, 0, 0, ly, 0, 0); const c = Math.min(M._ec_audio_count(), M._ec_audio_music()), q = M._ec_audio_ptr() >> 2; for (let k = 0; k < c; k++) l.push([...M.HEAP32.slice(q + k * 5, q + k * 5 + 5)]); } return l; };
  const go = await hear(600, 0), stop = await hear(60, 127), top = (l, w) => Math.max(0, ...l.filter((q) => w < 0 || (q[0] & 7) === w).map((q) => Math.max(q[1], q[2])));
  return { rate: go.length / 10, noise: top(go, 4), high: Math.max(top(go, -1), top(stop, -1)), loud: Math.max(...go.concat(stop).map((q) => q[4])), brake: stop.length };
}
// what the rider's own view of the cart costs: units a tick with it and without it (the same ride of a cart with three wagons on the flat)
async function viewCost(src) {
  const cost = async (cart) => {
    const R = await field(cart), s = R.s, Y1 = PY + 1, X0 = R.x0 + 30, Z0 = R.z0 + 6;
    await E(s, 433, 0); for (let i = 0; i < 60; i++) await E(s, 401, X0 + i, Y1, Z0, K.B_TRACK);
    const id = (await E(s, 405, X0 + 6, Y1, Z0, 1))[0]; await E(s, 407, id, 6, 3); await tele(s, X0 + 6, Y1, Z0 - 2, 90, -10); await E(s, 436, 16384, -2000); await run(s, 2, 0); await tk(s, bit(BTN.X)); await run(s, 80, 0, 0, -127, 0, 0);
    if (!(await ride435(s)).on) return -1;
    let sum = 0; for (let i = 0; i < 120; i++) { await tk(s, 0, 0, -127, 0, 0); sum += s.units; } return Math.round(sum / 120);
  };
  const a = await cost(src), b = await cost(mutate(src, 'if (ct_on) { ct_train(ct_id, true);', 'if (ct_on) { '));
  return { with: a, without: b };
}
// what a player could lose, and what a rule must not do
async function keepScene(src) {
  const R = await field(src), s = R.s, out = { ok: R.ok }, Y1 = PY + 1;
  await E(s, 433, 0);
  // a train that rolls back
  const HX = R.x0 + 4, HZ = R.z0 + 20, ys = []; for (let i = 0; i < 40; i++) ys.push(Y1 + (i < 22 ? 0 : Math.floor((i - 22) / 3) + 1));
  await buildLine(s, HX, HZ, ys);
  const tr = (await E(s, 405, HX + 14, Y1, HZ, 1))[0]; await E(s, 407, tr, 6, 3); await E(s, 407, tr, 5, 4500);
  let worst = 0, turns = 0; for (let k = 0; k < 24; k++) { const e = await E(s, 437, tr, 15); worst = Math.max(worst, e[0]); turns += e[1]; }
  out.jump = worst; out.turns = turns;
  if (process.env.TRACK_DEBUG) { const c1 = (await E(s, 405, HX + 2, Y1, HZ, 1))[0]; for (let i = 0; i < 6; i++) { await E(s, 405, HX + 4, Y1, HZ, 1); } await E(s, 445, c1, 0, 0); const b0 = s.units; for (const [nm, id, v] of [['single still', c1, 0], ['single rolling', c1, 5000], ['train', tr, 5000]]) for (let k = 0; k < 9; k++) { await E(s, 407, id, 5, v); await E(s, 445, id, 20, k); console.log('  units', nm, ['vox_get', 'tk_at', 'can_go', 'thing_get', 'thing_near', 'go', 'mask', 'step', 'room'][k], Math.round((s.units - b0) / 20)); } }
  // four lines that meet
  out.cross = await E(s, 438, R.x0 + 60, Y1, R.z0 + 20);
  // the bell, a stop with a block over it: no room for the cart that comes
  const SX = R.x0 + 80, SZ = R.z0 + 12;
  await E(s, 423, SX, Y1, SZ, 1); for (let i = 5; i < 30; i++) await E(s, 401, SX + i, Y1, SZ, K.B_TRACK);
  const c = (await E(s, 405, SX + 20, Y1, SZ, 1))[0]; await E(s, 401, SX, Y1 + 1, SZ, K.B_STONE);
  const n0 = (await E(s, 444, SX, SZ))[0]; await E(s, 424, SX, Y1, SZ); for (let i = 0; i < 6; i++) await E(s, 426);
  out.bell = [n0, (await E(s, 444, SX, SZ))[0], (await E(s, 406, c))[1] - SX];
  await E(s, 401, SX, Y1 + 1, SZ, 0); await E(s, 424, SX, Y1, SZ); for (let i = 0; i < 6; i++) await E(s, 426);
  out.bell2 = [(await E(s, 444, SX, SZ))[0], (await E(s, 414, SX, SZ))[2] - SX];
  out.offer = await E(s, 447, R.x0 + 96, 0, R.z0 + 8);
  // the old line of the first village: on turf it is built, over a crate or boards never
  const crate = await E(s, 441, R.x0 + 110, Y1, R.z0 + 2, K.B_TURF, K.B_CRATE), boards = await E(s, 441, R.x0 + 110, Y1, R.z0 + 2, K.B_TURF, K.B_BOARDS), turf = await E(s, 441, R.x0 + 110, Y1, R.z0 + 2, K.B_TURF, K.B_TURF);
  out.intro = [crate[0], crate[1] === K.B_CRATE, boards[0], boards[1] === K.B_BOARDS, turf[0]];
  return out;
}
// laying over uneven ground: the line ahead shows what laying does; B gives back everything a piece took; with the pot in both hands USE is the pot's
const rowOver = async (s, x, z) => { let h = ''; for (let i = 0; i < 22; i++) for (let k = 1; k < 5; k++) h += (await rd(s, x + i, PY + k, z)) + ' '; return h; };
async function giveScene(src) {
  const R = await field(src), s = R.s, out = { ok: R.ok }, X = R.x0 + 20, Z = R.z0 + 10;
  await E(s, 433, 0);
  await give(s, 0, K.B_TRACK, 60); await give(s, 1, K.B_BOARDS, 60); await cmd(s, 6, 0);
  // the ground from X on: 4 level, a cleft of 6 blocks five deep, a rise of 3 blocks in steps of one, a wall
  for (let i = 5; i < 11; i++) for (let k = 0; k < 1; k++) await E(s, 401, X + i, PY - k, Z, 0);
  for (let i = 13; i < 24; i++) await E(s, 401, X + i, PY + 1, Z, K.B_LOAM);
  for (let i = 16; i < 24; i++) await E(s, 401, X + i, PY + 2, Z, K.B_LOAM);
  for (let k = 3; k < 8; k++) await E(s, 401, X + 24, PY + k, Z, K.B_STONE);
  const h0 = await E(s, 439, X - 2, PY - 6, Z);
  const g = await E(s, 440, X, PY, Z, 1); out.ghost = g;
  const h1 = await E(s, 439, X - 2, PY - 6, Z);
  out.took = [h0[3] - h1[3], h0[4] - h1[4]];
  // the last sixteen pieces come back with B: lay nine of them anew on a fresh piece of ground first, so that B can give back a whole line
  await run(s, 8, 0);
  const X2 = R.x0 + 70, Z2 = R.z0 + 10;
  for (let i = 4; i < 7; i++) for (let k = 0; k < 9; k++) await E(s, 401, X2 + i, PY - k, Z2, 0);
  for (let k = 0; k < 9; k++) await E(s, 401, X2 + 2, PY - k, Z2, k === 2 ? K.B_LOAM : 0);        // (and a dip of two, which is filled)
  for (let i = 9; i < 16; i++) await E(s, 401, X2 + i, PY + 1, Z2, K.B_LOAM);
  for (let k = 1; k < 7; k++) await E(s, 401, X2 + 13, PY + k, Z2, K.B_STONE);
  const h2 = await E(s, 439, X2 - 2, PY - 6, Z2);
  const g2 = await E(s, 440, X2, PY, Z2, 1);
  await tele(s, X2 + 8, PY + 1, Z2 + 2, 90, 0); await run(s, 3, 0);
  const h3 = await E(s, 439, X2 - 2, PY - 6, Z2);
  for (let i = 0; i < 16; i++) { await tk(s, bit(BTN.B)); await run(s, 2, 0); }
  const h4 = await E(s, 439, X2 - 2, PY - 6, Z2);
  out.laid2 = g2[1]; out.gone2 = h2[3] - h3[3]; out.same = h2.join() === h4.join() && h3.join() !== h2.join(); out.h = [h2, h3, h4];
  // a line that climbs under the ground: one walks up it (a step in a cutting of two blocks was a wall for whoever stood before it)
  const X3 = R.x0 + 100, Z3 = R.z0 + 14;
  for (let i = 3; i < 16; i++) for (let k = 1; k <= 4 + Math.floor((i - 3) / 3); k++) for (let dz = -1; dz <= 1; dz++) await E(s, 401, X3 + i, PY + k, Z3 + dz, K.B_LOAM);
  for (let k = 1; k < 12; k++) await E(s, 401, X3 + 22, PY + k, Z3, K.B_STONE);
  await give(s, 0, K.B_TRACK, 60);
  const g3 = await E(s, 440, X3, PY, Z3, 1); out.climb = g3[1]; out.climbTo = [await rowPieces(s, X3, PY, Z3), await E(s, 420)].map((q) => JSON.stringify(q)).join(' ');
  await give(s, 0, 0, 0); await tele(s, X3 + 1, PY + 1, Z3, 90, 0); await run(s, 3, 0);
  const w0 = await st420(s); await run(s, 260, 0, 0, -127, 0, 0); const w1 = await st420(s); out.walked = [(w1.px - w0.px) >> 8, (w1.py - w0.py) >> 8];
  await give(s, 0, K.B_TRACK, 60);
  // track in the hand beside a cart: USE goes on with the line, and gets you in only when you look at the cart
  const X4 = R.x0 + 20, Z4 = R.z0 + 18; for (let i = 0; i < 4; i++) await E(s, 401, X4 + i, PY, Z4, K.B_TRACK);
  await E(s, 405, X4 + 2, PY, Z4, 1); await tele(s, X4 + 2, PY + 1, Z4 - 1, 90, -30); await run(s, 6, 0); await tk(s, bit(BTN.X)); await run(s, 3, 0); out.away = (await ride435(s)).on;
  await tele(s, X4 + 2, PY + 1, Z4 - 1, 0, -30); await run(s, 6, 0); await tk(s, bit(BTN.X)); await run(s, 3, 0); out.at = (await ride435(s)).on; await tk(s, bit(BTN.B)); await run(s, 3, 0);
  // a cart in the hand, close to a cart: USE on its piece couples a wagon, on a free piece it sets the cart down
  await give(s, 0, K.B_CART, 3);
  await tele(s, X4 + 2, PY + 1, Z4 - 2, 0, -36); await run(s, 4, 0); await tk(s, bit(BTN.X)); await run(s, 3, 0);
  const wl = await E(s, 414, X4 + 2, Z4); out.wagon = (await E(s, 406, wl[1]))[6] & 3; out.in = (await ride435(s)).on;
  await tele(s, X4, PY + 1, Z4 - 2, 0, -36); await run(s, 4, 0); await tk(s, bit(BTN.X)); await run(s, 3, 0); out.set = (await E(s, 444, X4, Z4))[0] - wl[0];
  await give(s, 0, K.B_TRACK, 60);
  // under a roof of glass between walls of glass, and through a hill in a tunnel two blocks high: the line goes in and nothing is cut
  const X5 = R.x0 + 60, Z5 = R.z0 + 20; await tele(s, X5 - 3, PY + 1, Z5, 90, 0);
  for (const dz of [-1, 1]) for (let i = 2; i < 10; i++) for (let k = 1; k < 4; k++) await E(s, 401, X5 + i, PY + k, Z5 + dz, K.B_GLASS);
  for (let i = 2; i < 10; i++) await E(s, 401, X5 + i, PY + 4, Z5, K.B_GLASS);
  for (let i = 12; i < 20; i++) for (let k = 3; k < 8; k++) await E(s, 401, X5 + i, PY + k, Z5, K.B_LOAM);
  for (let k = 1; k < 7; k++) await E(s, 401, X5 + 24, PY + k, Z5, K.B_STONE);
  await give(s, 0, K.B_TRACK, 60); const ha = await rowOver(s, X5, Z5); const g5 = await E(s, 440, X5, PY, Z5, 1); out.roof = [g5[1], g5[2], ha === await rowOver(s, X5, Z5)];
  // with the pot in both hands and track in the satchel's slot USE sets the pot down
  await tele(s, X + 2, PY + 1, Z + 5, 90, -40); await E(s, 433, 1); await run(s, 2, 0);
  await tk(s, bit(BTN.X)); await run(s, 3, 0); out.pot = (await E(s, 434))[0];
  return out;
}

// blocks of one kind in a box of nx x ny x nz cells
const boxOf = async (s, x, y, z, nx, ny, nz, id) => { s.setSlot(56, ny); s.setSlot(57, nz); await cmd(s, 458, x, y, z, nx, id); s.setSlot(56, 0); s.setSlot(57, 0); };
const row450 = async (s, x, y, z, n) => { const e = await E(s, 450, x, y, z, n); return { n: e[0], wet: e[1], ids: e[2] + ':' + e[3], above: e[4], high: e[5], slag: e[6] }; };
const me454 = async (s) => { const e = await E(s, 454); return { wet: e[0], breath: e[1], vx: e[2], vz: e[3], knx: e[4], knz: e[5], warm: e[6], hit: e[7], aim: e[8], seen: e[9], help: e[10], helpT: e[11], blows: e[12] }; };
const thing = async (s, id) => { const e = await E(s, 406, id); return { k: e[0], x: e[1], y: e[2], z: e[3], a: e[4], v: e[5], c: e[6], stray: (e[4] >> 21) & 1, back: (e[4] >> 23) & 1, ox: e[9] }; };
// n ticks in which the player keeps his warmth
// how many carts there are beside the old line's one (it stands near home, within the 200 blocks op 444 looks at)
const cartsOf = async (s, x, z, base) => (await E(s, 444, x, z))[0] - base;
const warm = async (s, n, mask, lx, ly, rx, ry) => { for (let i = 0; i < n; i++) { if (i % 60 === 0) s.cmd(21, 600, 0); await tk(s, mask, lx, ly, rx, ry); } };

// water that runs: over a line in a cutting (nothing is washed away; a cart stops in it, goes on when it is dry, is waded through with the pole), over a field one lays through, in a ditch one bridges
async function waterScene(src) {
  const R = await field(src), s = R.s, out = { ok: R.ok }, X = R.x0 + 40, Z = R.z0 + 8;
  await E(s, 433, 0);
  // a trough in stone: six pieces high up, down three steps, twelve at the bottom, up again
  const ys = []; for (let i = 0; i < 36; i++) ys.push(PY + 1 + Math.min(3, i < 6 ? 3 : i < 15 ? 2 - Math.floor((i - 6) / 3) : i < 21 ? 0 : i < 30 ? 1 + Math.floor((i - 21) / 3) : 3));
  await boxOf(s, X - 1, PY + 1, Z - 1, 38, 4, 3, K.B_STONE);
  for (let i = 0; i < 36; i++) for (let y = ys[i] + 1; y < PY + 5; y++) await E(s, 401, X + i, y, Z, 0);
  await buildLine(s, X, Z, ys);
  const n0 = await cartsOf(s, X, Z, 0), bottom = async () => row450(s, X + 12, PY + 1, Z, 8), drain = async () => { await E(s, 401, mid, PY + 3, Z, 0); let n = 0; for (; n < 40 && (await bottom()).wet; n++) await warm(s, 60, 0); await warm(s, 200, 0); return n; };
  const dry = await bottom(), mid = X + 17;
  await tele(s, X + 1, PY + 5, Z - 1, 90, -20);
  const vRoll = async (id, n) => { const r = { vmax: 0, jolt: 0, end: null, wetAt: 0, inWet: 0 }; let was = (await thing(s, id)).v; for (let i = 0; i < n; i++) { const t = await thing(s, id); r.jolt = Math.max(r.jolt, was - t.v); was = t.v; r.vmax = Math.max(r.vmax, t.v); r.end = t; } return r; };
  await E(s, 401, mid, PY + 3, Z, K.B_WATER); await warm(s, 400, 0);
  const wet = await bottom(); out.flood = [wet.wet, wet.high, dry.n, wet.n, dry.ids === wet.ids];
  const id = (await E(s, 405, X + 1, ys[1], Z, 1))[0]; await E(s, 407, id, 5, 4500);
  const a = await vRoll(id, 420); out.stopped = { v: a.end.v, x: a.end.x - X, y: a.end.y - PY, stray: a.end.stray, jolt: a.jolt, vmax: a.vmax, n: await cartsOf(s, X, Z, n0) };
  out.under = (await E(s, 451, a.end.x, a.end.y + 1, Z))[0];
  const sec = await drain(); const b = await thing(s, id); out.dryOn = { sec, x: b.x - X, wet: (await bottom()).wet, stray: b.stray }; await E(s, 422, id);
  // the same with a rider: hands off it stops, with the pole it wades through at a walk; his head is under water at the bottom, and dry again on the other side
  await E(s, 401, mid, PY + 3, Z, K.B_WATER); await warm(s, 400, 0);
  const id2 = (await E(s, 405, X + 1, ys[1], Z, 1))[0]; await E(s, 436, 16384, -2000); await E(s, 427, id2); await warm(s, 60, 0, 0, -127, 0, 0); await warm(s, 200, 0);
  const c = await thing(s, id2); out.rider = { x: c.x - X, v: c.v, on: (await ride435(s)).on };
  let vw = 0, wets = 0, low = 600; for (let i = 0; i < 2600; i++) { await warm(s, 1, 0, 0, -127, 0, 0); if (i % 8 === 0) { const t = await thing(s, id2), m = await me454(s); if (t.x > X + 11 && t.x < X + 24) vw = Math.max(vw, t.v); if (m.wet === 2) wets++; low = Math.min(low, m.breath); if (t.x >= X + 33) break; } if (i % 30 === 0) await cmd(s, 21, 600, 0); }
  const e2 = await thing(s, id2), m2 = await me454(s); out.waded = { x: e2.x - X, vw, under: wets, breath: low, wet: m2.wet, on: (await ride435(s)).on };
  await tk(s, bit(BTN.B)); await run(s, 3, 0); await E(s, 422, id2); await E(s, 401, mid, PY + 3, Z, 0);
  // a field under water that runs: the line goes up onto it and stays dry
  const FX = R.x0 + 8, FZ = R.z0 + 16; await tele(s, FX, PY + 1, FZ - 6, 90, 0);
  await E(s, 401, FX + 9, PY + 1, FZ, K.B_WATER); await warm(s, 260, 0);
  await give(s, 0, K.B_TRACK, 60); await give(s, 1, K.B_BOARDS, 50); await cmd(s, 6, 0);
  await boxOf(s, FX + 20, PY + 1, FZ + 1, 1, 6, 3, K.B_STONE);
  const g = await E(s, 440, FX - 4, PY, FZ + 2, 1); await warm(s, 200, 0);
  const lo = await row450(s, FX - 4, PY, FZ + 2, 30), hi = await row450(s, FX - 4, PY + 1, FZ + 2, 30); out.causeway = { laid: g[1], ghost: g[2], low: lo.n, up: hi.n, wet: lo.wet + hi.wet, high: Math.max(lo.high, hi.high), wetUp: hi.wet };
  await E(s, 401, FX + 9, PY + 1, FZ, 0);
  // a ditch three wide with a brook in it, over the platform's edge: the bridge has no board in the water and one post; below it the brook runs on; B gives everything back
  const BX = R.x0 + 90, BZ = R.z0 + 14; await tele(s, BX - 2, PY + 1, BZ - 4, 90, 0);
  await boxOf(s, BX - 4, PY - 3, R.z0, 24, 3, 24, K.B_STONE); for (let k = 0; k < 2; k++) await boxOf(s, BX + 5, PY - k, R.z0 + 8, 3, 1, 16, 0);
  for (let i = 0; i < 3; i++) await E(s, 401, BX + 5 + i, PY - 1, R.z0 + 10, K.B_WATER);
  await warm(s, 300, 0); await give(s, 0, K.B_TRACK, 60); await give(s, 1, K.B_BOARDS, 50); await cmd(s, 6, 0);
  const down = async () => { let n = 0; for (let i = 0; i < 3; i++) for (let j = 2; j < 5; j++) if ((await E(s, 451, BX + 5 + i, PY - 1, BZ + j))[0] > 0) n++; return n; };
  const d0 = await down(), h0 = await E(s, 439, BX - 2, PY - 6, BZ);
  await boxOf(s, BX + 15, PY + 1, BZ - 1, 1, 6, 3, K.B_STONE); const g2 = await E(s, 440, BX, PY, BZ, 1); await warm(s, 300, 0); const d1 = await down();
  let post = 0; for (let i = 0; i < 3; i++) if ((await rd(s, BX + 5 + i, PY - 1, BZ)) === K.B_BOARDS) post++;
  out.brook = { laid: g2[1], before: d0, after: d1, post };
  await tele(s, BX + 6, PY + 1, BZ + 1, 90, 0); await run(s, 2, 0); for (let i = 0; i < 16; i++) { await tele(s, BX + 6, PY + 1, BZ + 1, 90, 0); await tk(s, bit(BTN.B)); await run(s, 2, 0); }
  await warm(s, 300, 0); const h1 = await E(s, 439, BX - 2, PY - 6, BZ); out.brookBack = [h0.slice(0, 2).join() !== '0,0', g2[1] - 16, await down()];
  out.h = [h0, h1]; return out;
}
// slag over a line, and over a cart on it
async function slagScene(src) {
  const R = await field(src), s = R.s, out = { ok: R.ok }, X = R.x0 + 40, Z = R.z0 + 8; await E(s, 433, 0); const n0 = await cartsOf(s, X, Z, 0);
  for (let i = 0; i < 30; i++) await E(s, 401, X + i, PY, Z, K.B_TRACK);
  const r0 = await row450(s, X, PY, Z, 30); await tele(s, X + 2, PY + 1, Z - 5, 0, 0);
  const st = (await E(s, 405, X + 15, PY, Z, 1))[0];       // stands where the slag will run
  await E(s, 401, X + 15, PY + 1, Z + 1, K.B_SLAG); await warm(s, 500, 0);
  const r1 = await row450(s, X, PY, Z, 30); out.line = [r1.slag, r0.n, r1.n, r0.ids === r1.ids];
  const t = await thing(s, st), over = (await E(s, 451, t.x, t.y + (t.stray ? 0 : 1), t.z))[1]; out.stood = { k: t.k, over, stray: t.stray, x: t.x - X };
  await E(s, 422, st);
  const id = (await E(s, 405, X + 2, PY, Z, 1))[0]; await E(s, 407, id, 5, 5000); await warm(s, 300, 0);
  const u = await thing(s, id); out.rolled = { x: u.x - X, v: u.v, stray: u.stray };
  // the slag comes to the cart one sits in
  await E(s, 401, X + 15, PY + 1, Z + 1, 0); await warm(s, 700, 0); out.cooled = (await row450(s, X, PY, Z, 30)).slag;
  await E(s, 407, id, 1, X + 15); await E(s, 436, 16384, -2000); await E(s, 427, id); await run(s, 3, 0); await E(s, 401, X + 15, PY + 1, Z + 1, K.B_SLAG);
  const b0 = (await me454(s)).blows; await warm(s, 400, 0); const v = await thing(s, id), m = await me454(s), end = await tk(s, 0);
  out.ridden = { k: v.k, blows: m.blows - b0, mode: end.mode, over: (await E(s, 451, v.x, v.y + (v.stray ? 0 : 1), v.z))[1], n: await cartsOf(s, X, Z, n0) };
  return out;
}
// kegs: beside a line with a train on it, and in the ground under a cart
async function kegScene(src) {
  const R = await field(src), s = R.s, out = { ok: R.ok }; await E(s, 433, 0);
  for (let k = 2; k <= 8; k += 2) await boxOf(s, R.x0 + 34, PY - k, R.z0, 60, 2, 24, K.B_STONE);
  const n0 = await cartsOf(s, R.x0 + 46, R.z0, 0);
  const blast = async (X, Z, kx, ky, kz) => {
    for (let i = 0; i < 14; i++) await E(s, 401, X + i, PY, Z, K.B_TRACK);
    for (let j = 1; j < 9; j++) await E(s, 401, X + 13, PY, Z + j, K.B_TRACK);       // (a bend beside the hole: it becomes a straight)
    await tele(s, X + 2, PY + 1, Z - 2, 90, 0); const id = (await E(s, 405, X + 10, PY, Z, 1))[0]; await E(s, 407, id, 6, 2);
    await E(s, 401, X + kx, PY + ky, Z + kz, K.B_KEG); const lit = (await E(s, 452, X + kx, PY + ky, Z + kz))[0]; await warm(s, 420, 0);
    const p = await E(s, 453, X + 10, PY, Z, 7), t = await thing(s, id); return { lit, left: p[0], bad: p[1], k: t.k, wag: t.c & 3, stray: t.stray, dy: t.y - PY, x: t.x - X, over: (await E(s, 451, t.x, t.y + (t.stray ? 0 : 1), t.z))[1], below: (await E(s, 451, t.x, t.y - (t.stray ? 1 : 0), t.z))[1], n: await cartsOf(s, R.x0 + 46, R.z0, n0), id };
  };
  out.beside = await blast(R.x0 + 36, R.z0 + 6, 10, 1, 1); await E(s, 422, out.beside.id);
  out.under = await blast(R.x0 + 64, R.z0 + 6, 10, -1, 0);
  // far from any track it stands at the bottom of the hole; whoever finds it there takes it along, wagons and all
  const X = R.x0 + 64, Z = R.z0 + 6; for (let i = 0; i < 24; i++) await E(s, 401, X + i, PY, Z, K.B_STONE); for (let j = 1; j < 9; j++) await E(s, 401, X + 13, PY, Z + j, K.B_STONE);
  await boxOf(s, X + 16, PY - 3, Z - 2, 5, 4, 5, 0); await E(s, 407, out.under.id, 1, X + 18); await E(s, 407, out.under.id, 2, PY); await warm(s, 60, 0);
  const t = await thing(s, out.under.id); out.fell = { stray: t.stray, dy: t.y - PY, k: t.k };
  await E(s, 433, 0);          // (the keg took him: whoever wakes before a fire has a flame in both hands)
  await E(s, 455, 0); await tele(s, X + 18, PY - 3, Z - 2, 0, -20); await run(s, 6, 0); await run(s, 120, bit(BTN.R2)); out.saved = [await cartsOf(s, R.x0 + 46, R.z0, n0), await invCount(s, K.B_CART)];
  // a keg beside the cart one sits in: it costs embers, and nobody is thrown out of the tub, nor later when he gets out
  const X2 = R.x0 + 10, Z2 = R.z0 + 18; for (let i = 0; i < 20; i++) await E(s, 401, X2 + i, PY, Z2, K.B_TRACK);
  const id = (await E(s, 405, X2 + 5, PY, Z2, 1))[0]; await E(s, 436, 16384, -2000); await E(s, 427, id); await run(s, 3, 0);
  await E(s, 401, X2 + 5, PY + 1, Z2 + 4, K.B_KEG); await E(s, 452, X2 + 5, PY + 1, Z2 + 4); const w0 = await me454(s); await run(s, 300, 0); const w1 = await me454(s), on = (await ride435(s)).on;
  await tk(s, bit(BTN.B)); await run(s, 1, 0); const p0 = await st420(s); await run(s, 30, 0); const p1 = await st420(s);
  out.rider = { hurt: w1.blows - w0.blows, on, k: (await thing(s, id)).k, slid: Math.abs(p1.px - p0.px) + Math.abs(p1.pz - p0.pz) };
  return out;
}
// a cart that was set down is taken along again: the button that digs, held on it
async function takeScene(src) {
  const R = await field(src), s = R.s, out = { ok: R.ok }, X = R.x0 + 40, Z = R.z0 + 8, r2 = bit(BTN.R2); await E(s, 433, 0); const n0 = await cartsOf(s, X, Z, 0);
  for (let i = 0; i < 24; i++) await E(s, 401, X + i, PY, Z, K.B_TRACK);
  const id = (await E(s, 405, X + 6, PY, Z, 1))[0], other = (await E(s, 405, X + 10, PY, Z, 1))[0]; await E(s, 407, id, 6, 2);
  await E(s, 455, 0); const at = async (x) => { await tele(s, x, PY + 1, Z - 2, 0, -30); await run(s, 4, 0); };
  const have = () => invCount(s, K.B_CART), mined = async () => (await tk(s, 0)).mined;
  await at(X + 6); out.aim = (await me454(s)).aim === id; const m0 = await mined();
  await run(s, 6, r2); await run(s, 2, 0); out.touch = [await have(), (await thing(s, id)).c & 3];          // a short touch does nothing
  await run(s, 70, 0); let seen = [], prog = 0; for (let i = 0; i < 150; i++) { prog = Math.max(prog, (await tk(s, r2)).mprog); if (i % 6 === 5) { s.setSlot(50, 0); const n = (await E2(s, 444, r2, X, Z))[0] - n0, h = (await E2(s, 14, r2, X, PY, Z, K.B_CART))[1]; seen.push(n * 10 + h); } }
  out.steps = [...new Set(seen)]; out.prog = prog; out.gone = (await thing(s, id)).k; out.have = await have(); out.mined = (await mined()) - m0; out.under = await rd(s, X + 6, PY, Z);
  await run(s, 4, 0); await run(s, 12, r2); out.digs = (await tk(s, r2)).mprog > 0;          // let go and pressed again: the button digs as ever
  out.other = (await thing(s, other)).k;
  // three short blows do it, too; a full satchel takes none
  await E(s, 455, 1); await at(X + 10); await run(s, 60, r2); out.full = [(await thing(s, other)).k, await have()];
  await E(s, 455, 0); await run(s, 70, 0); for (let i = 0; i < 3; i++) { await run(s, 2, r2); await run(s, 6, 0); } out.blows = [await cartsOf(s, X, Z, n0), await have()];
  // the one you sit in never; not with the pot in both hands; a load the rest has no room for holds its tub back
  const c = (await E(s, 405, X + 14, PY, Z, 1))[0]; await E(s, 407, c, 6, 1); await E(s, 436, 16384, -2000); await E(s, 427, c); await run(s, 90, r2); await run(s, 2, 0); out.sit = [(await thing(s, c)).c & 3, (await ride435(s)).on]; await tk(s, bit(BTN.B)); await run(s, 3, 0);
  await E(s, 407, c, 5, 0); out.loaded = [(await E(s, 457, c, 5))[0]]; await at((await thing(s, c)).x); await run(s, 60, r2); out.loaded.push((await thing(s, c)).c & 3); await run(s, 70, 0); await E(s, 457, c, -1); await run(s, 40, r2); out.loaded.push((await thing(s, c)).c & 3); await run(s, 60, r2); out.loaded.push((await thing(s, c)).k);
  // USE does not get one into a cart behind glass, nor into one with a block where the head would be; the pane gone, it does
  const g = X + 20; await E(s, 405, g, PY, Z, 1); await E(s, 401, g, PY + 1, Z - 1, K.B_GLASS); await E(s, 401, g, PY + 2, Z - 1, K.B_GLASS); await cmd(s, 6, 5); await run(s, 30, 0);        // (an empty slot: with a cart in the hand USE couples it)
  const use = async () => { await tele(s, g, PY + 1, Z - 2, 0, -20); await run(s, 6, 0); await tk(s, bit(BTN.X)); await run(s, 4, 0); const o = (await ride435(s)).on; if (o) { await tk(s, bit(BTN.B)); await run(s, 3, 0); } if ((await tk(s, 0)).mode !== 2) { await tk(s, bit(BTN.B)); await run(s, 6, 0); } return o; };
  out.pane = [await use()]; await E(s, 401, g, PY + 1, Z - 1, 0); await E(s, 401, g, PY + 2, Z - 1, 0); await E(s, 401, g, PY + 2, Z, K.B_GLASS); out.pane.push(await use()); await E(s, 401, g, PY + 2, Z, 0); out.pane.push(await use());
  return out;
}
// one op of the driver in a tick in which buttons are held
const E2 = async (s, op, mask, ...a) => { s.cmd(op, ...a); return (await tk(s, mask)).extra; };
// a store of regions whose writes take some ticks, and a page that is closed: what had not arrived then never does
class SlowMem extends Mem {
  constructor(from, wait) { super(); if (from) for (const [k, v] of from.m) this.m.set(k, v); this.wait = wait; this.dead = false; }
  async put(k, v) { for (let i = 0; i < this.wait; i++) await tick(); if (this.dead) return new Promise(() => {}); this.m.set(k, v); return 0; }
}
const copyBlobs = (bs) => { const n = new L.BlobStore(); n.slots = bs.slots.map((q) => ({ a: q.a, b: q.b })); return n; };
// the line of a sleeping land: a cart in the middle of a bend, one walks away until its regions are written and gone, and comes back; and pages closed at any moment while one sets a cart down, rides, takes it along
async function leaveScene(src) {
  const R = await field(src), s = R.s, out = { ok: R.ok }, X0 = R.x0 + 30, Z0 = R.z0 + 4; await E(s, 433, 0); const n0 = await cartsOf(s, X0, Z0, 0);
  const ids = await E(s, 411, X0, PY + 1, Z0, 0, 0), id = ids[1]; await E(s, 422, ids[0]); await E(s, 422, ids[2]);
  await E(s, 407, id, 1, X0 + 39); await E(s, 407, id, 3, Z0); await E(s, 407, id, 4, 41000 | 0 << 16 | 3 << 18); await E(s, 407, id, 5, 0); await run(s, 3, 0);
  const a = await thing(s, id), v = await rd(s, a.x, a.y, a.z); out.bend = v === 121 || v === 118 || v === 119 || v === 120; out.at = [a.x - X0, a.z - Z0, a.a & 65535, v];
  await cmd(s, 17); await run(s, 40, 0);
  for (let k = 1; k <= 6; k++) { await hop(s, X0 + 30 + k * 160, PY + 6, Z0, 0, 0, 40); }
  out.away = await rd(s, a.x, a.y, a.z); await flush(s);
  for (let k = 5; k >= 0; k--) await hop(s, X0 + 30 + k * 160, PY + 6, Z0, 0, 0, 30);
  await hop(s, X0 + 34, PY + 2, Z0 + 2, 0, 0, 40); const near = await E(s, 414, X0 + 39, Z0);
  out.back = near[0] === n0 + 1 && [near[2], near[3], near[4], near[7] & 3].join() === [a.x, a.y, a.z, a.c & 3].join() && (near[5] & 0xffff) === (a.a & 0xffff) && (near[5] >> 16 & 15) === (a.a >> 16 & 15); out.words = [near.slice(0, 8), a];
  // goes on round the bend
  await E(s, 407, near[1], 5, 3000); await run(s, 60, 0); const b = await thing(s, near[1]); out.on = b.z > Z0 && b.x === X0 + 39;
  return out;
}
async function closedScene(src, trials) {
  const R = await field(src), s = R.s, out = { ok: R.ok, lost: 0, twice: 0, runs: 0, sat: 0, taken: 0, bad: [] }, X0 = R.x0 + 60, Z0 = R.z0 + 6, Y1 = PY; await E(s, 433, 0); const n0 = await cartsOf(s, X0, Z0, 0);
  for (let i = 0; i < 30; i++) await E(s, 401, X0 + i, Y1, Z0, K.B_TRACK); for (let j = 1; j < 14; j++) await E(s, 401, X0 + 29, Y1, Z0 + j, K.B_TRACK);
  await E(s, 455, 0); await give(s, 0, K.B_CART, 2); await cmd(s, 6, 0); await tele(s, X0 + 3, PY + 1, Z0 - 2, 0, -36); await run(s, 3, 0); await cmd(s, 17); await run(s, 80, 0); await flush(s);
  let q = 20261228; const rnd = (n) => { q = (Math.imul(q, 1103515245) + 12345) >>> 0; return (q >>> 8) % n; };
  for (let t = 0; t < trials; t++) {
    const host = new Host(); host.be = new SlowMem(R.host.be, rnd(6)); host.bs = copyBlobs(R.host.bs);
    const p = await boot(host, src); await toTitle(p); p.cmd(2); await tk(p, 0); await settle(p); for (let i = 0; i < 60 && ready() < 32; i++) await run(p, 10, 0);
    // set it down, get in, ride toward the bend, get out, take it along: closed somewhere on the way
    await run(p, 3, 0, 0, 0, 90, 0); await E(p, 433, 0); await cmd(p, 33); await cmd(p, 88); await tele(p, X0 + 3, PY + 1, Z0 - 2, 0, -36); await run(p, 4, 0);
    let left = 5 + rnd(560); const saveAt = rnd(left); const go = async (n, mask, ly) => { for (let i = 0; i < n && left > 0; i++, left--) { if (left === saveAt) p.cmd(17); else if (i % 50 === 0) p.cmd(21, 600, 0); await tk(p, mask, 0, ly || 0, 0, 0); } };
    await go(1, bit(BTN.X)); await go(30, 0); if (left > 0) { await cmd(p, 6, 3); } await go(1, bit(BTN.X)); await go(150, 0, -127); await go(32, 0, 127); await go(1, bit(BTN.B)); await go(12, 0);
    if (left > 0) { const l = await E(p, 414, X0 + 20, Z0); if (l[0] > 0) { await tele(p, l[2], PY + 1, l[4] - 2, 0, -30); await go(4, 0); await go(40, bit(BTN.R2)); await go(200, 0); } }
    p.kill(rnd(2) === 0); host.be.dead = true; host.drv.unbind(); host.drv = null;
    const h2 = new Host(); h2.be.m = new Map(host.be.m); h2.bs = host.bs; const p2 = await boot(h2, src); await toTitle(p2); p2.cmd(2); await tk(p2, 0); await settle(p2); await run(p2, 60, 0);
    const o = await ride435(p2); await hop(p2, X0 + 20, PY + 1, Z0 - 2, 0, 0, 20); const n = await cartsOf(p2, X0, Z0, n0), h = await invCount(p2, K.B_CART); out.runs++; if (o.on) out.sat++; if (h === 2) out.taken++;
    if (n + h < 2) { out.lost++; out.bad.push([t, n, h]); } if (n + h > 2) { out.twice++; out.bad.push([t, n, h]); } h2.drv.unbind();
  }
  return out;
}

async function introScene(src) {
  const host = new Host();
  const s = await boot(host, src);
  await toTitle(s);
  s.cmd(2); await tk(s, 0);
  await cmd(s, 88); await cmd(s, 33);
  let st = await E(s, 428);
  await hop(s, st[7] + 4, PY + 1, st[8] + 4, 0, 0, 6);
  // (north of the tower, looking south at it) before home's fire burns there is no line; then not before one's eyes: looking at its place, and turned away
  for (let i = 0; i < 10; i++) await run(s, 30, 0);
  const before = (await E(s, 428))[0]; await E(s, 449); await E(s, 436, 0, 0); for (let i = 0; i < 10; i++) await run(s, 30, 0);
  const seen = (await E(s, 428))[0]; await E(s, 436, 32768, 0);
  for (let i = 0; i < 40; i++) { await run(s, 30, 0); st = await E(s, 428); if (st[0] !== 0) break; }
  const out = { state: st, before, seen, ticks: 0 };
  out.pieces = 0; out.stops = 0; out.carts = 0;
  for (let dx = -30; dx < 30; dx += 6) { const w = await E(s, 429, st[7], st[8], dx); out.pieces += w[0]; out.stops += w[1]; out.carts = w[2]; }
  return out;
}
// the land keeps up with 10 blocks a second along the diagonal: 7.07 each way (the far map's part of it, and the real near view of 96: console/tests/vox_ride_test.cpp)
async function diagScene(src, ticks) {
  const host = new Host();
  const s = await boot(host, src);
  await toTitle(s);
  s.cmd(2); await tk(s, 0);
  await cmd(s, 88); await cmd(s, 33);
  s.cmd(302); const e0 = (await tk(s, 0)).extra;
  let x = e0[0] + 40, z = e0[1] + 40;
  await hop(s, x, 60, z, 45, 0, 30);
  let wait = 0; while (wait < 1500 && ready() < 113) { await hop(s, x, 60, z, 45, 0, 30); wait += 30; }          // (the whole window stands before one rides: 113 blocks or more)
  let min = 1000, sum = 0, n = 0, units = 0, umax = 0, at = 0;
  for (let t = 0; t < ticks; t++) {
    const on = Math.floor((t + 1) * 10 / Math.SQRT2 / 60) - Math.floor(t * 10 / Math.SQRT2 / 60);
    if (on) { x += on; z += on; await tele(s, x, 60, z, 45, 0); } else { s.cmd(21, 600, 0); await tk(s, 0); }
    if (t > 120) { const r = ready(); if (r < min) { min = r; at = t; } sum += r; n++; units += s.units; umax = Math.max(umax, s.units); }
  }
  return { min, at, wait, avg: Math.round(sum / n), blocks: x - e0[0] - 40, units: Math.round(units / n), umax };
}
// what six awake carts cost a tick, against the same field with none IN THE SAME TICKS (a run of its own). Against the ticks before them the carts got what else had ended meanwhile as a gift:
// a hint that went away made them 311 units a cart cheaper than they are
async function unitsScene(src) {
  const six = await unitsRun(src, 6), none = await unitsRun(src, 0);
  return { none, six, per: Math.round((six.avg - none.avg) / 6) };
}
async function unitsRun(src, carts) {
  const R = await field(src), s = R.s, Y1 = PY + 1;
  const X0 = R.x0 + 10, Z0 = R.z0 + 10;
  for (let i = 0; i < 130; i += 10) { for (let j = 0; j < 10; j++) { s.cmd(401, X0 + i + j, Y1, Z0, K.B_TRACK + 1); await tk(s, 0); } }
  const meas = async (n) => { let sum = 0, mx = 0; for (let t = 0; t < n; t++) { s.cmd(21, 600, 0); await tk(s, 0); sum += s.units; mx = Math.max(mx, s.units); } return { avg: Math.round(sum / n), max: mx }; };
  await hop(s, X0 + 60, Y1 + 2, Z0 + 3, 0, 0, 10);
  await meas(240);
  for (let k = 0; k < carts; k++) { const id = (await E(s, 405, X0 + 20 + k * 3, Y1, Z0, 1))[0]; await E(s, 407, id, 5, 4000 + k * 600); await E(s, 407, id, 6, k % 4); }
  return meas(240);
}
// the pictures: TRACK_SHOTS=folder TRACK_ONLY=views
const shot = (s, name) => { fs.writeFileSync(path.join(SHOTS, name + '.png'), L.png(s.fb(), s.palette(), 3)); };
async function viewsScene(src) {
  const R = await field(src), s = R.s, Y1 = PY + 1;
  // turf over the field
  for (let z = 0; z < R.D; z++) for (let i = 0; i < 150; i += 50) await E(s, 430, R.x0 + i, R.z0 + z, 50, PY, K.B_TURF);
  const X0 = R.x0 + 8, Z0 = R.z0 + 10;
  // a line: 60 along +x, a bend to +z for 14, a bend back to +x for 30 (an S)
  const put = async (x, z, id) => { await E(s, 401, x, Y1, z, id || K.B_TRACK); };
  for (let i = 0; i < 60; i++) await put(X0 + i, Z0);
  for (let j = 1; j <= 8; j++) await put(X0 + 59, Z0 + j);
  for (let i = 60; i < 100; i++) await put(X0 + i, Z0 + 8);
  // a branch with a point and a stop, and a station
  for (let j = 1; j <= 6; j++) await put(X0 + 30, Z0 - j);
  await put(X0 + 30, Z0, 122);
  await E(s, 423, X0 + 110, Y1, Z0 + 8, 1);
  for (let i = 100; i < 105; i++) await put(X0 + i, Z0 + 8);
  const c = (await E(s, 405, X0 + 20, Y1, Z0, 1))[0]; await E(s, 407, c, 6, 2);
  const c2 = (await E(s, 405, X0 + 80, Y1, Z0 + 8, 1))[0];
  const out = [];
  const view = async (name, x, y, z, yaw, pitch, n) => { await hop(s, x, y, z, yaw, pitch, n || 8); await run(s, 12, 0); shot(s, name); out.push(name); };
  // 1 from 30 blocks: rails read as two lines
  await view('01_from_30', X0 + 5, Y1 + 1, Z0 + 1, 90, -4);
  await view('02_from_15', X0 + 42, Y1 + 1, Z0 + 1, 90, -8);
  await view('03_bend_above', X0 + 59, Y1 + 12, Z0 + 4, 0, -80);
  await view('04_point_close', X0 + 27, Y1 + 1, Z0 + 1, 90, -15);
  await view('05_straight_up', X0 + 40, Y1 + 10, Z0, 90, -85);
  await view('06_station', X0 + 98, Y1 + 3, Z0 + 14, 60, -14);
  await view('07_cart_outside', X0 + 18, Y1 + 1, Z0 + 4, 150, -12);
  await view('08_wide', X0 + 2, Y1 + 14, Z0 + 20, 70, -28);
  return out;
}

// a creature on the line: shoved below 4 blocks a second, hurt above
async function creatureScene(src, speed) {
  const R = await field(src), s = R.s, Y1 = PY + 1;
  const X0 = R.x0 + 62, Z0 = R.z0 + 8;
  for (let i = 0; i < 40; i++) await E(s, 401, X0 + i, Y1, Z0, K.B_TRACK);
  const id = (await E(s, 405, X0 + 6, Y1, Z0, 1))[0];
  const c = (await E(s, 431, K.K_TUFT, X0 + 7, Y1, Z0))[0];
  const before = await E(s, 432, c);
  await E(s, 407, id, 5, speed);
  let moved = 0;
  for (let t = 0; t < 120; t++) { s.cmd(407, id, 5, speed); await tk(s, 0); }
  const after = await E(s, 432, c);
  const st = await E(s, 406, id);
  return { c, before, after, cart: [st[1], st[3], st[5]], x0: X0, z0: Z0 };
}

// THE TRIAL (not a check): a bot with a reaction time and clumsy thumbs lays a line over one march on real land with real input, and says how long it took and what it had to decide
const rnd = (() => { let x = 12345; return () => { x = (Math.imul(x, 1103515245) + 12345) >>> 0; return (x >>> 8) / 16777216; }; })();
async function trial(dirx, dirz, tag) {
  const host = new Host();
  const s = await boot(host, CART);
  await toTitle(s);
  s.cmd(2); await tk(s, 0);
  s.cmd(302); const h = (await tk(s, 0)).extra;
  s.cmd(421, dirx, dirz); const tg = (await tk(s, 0)).extra;
  await run(s, 3, 0, 0, 0, 90, 0);
  await cmd(s, 88); await cmd(s, 33);
  await E(s, 433, 0); await give(s, 0, K.B_TRACK, 400); await give(s, 1, K.B_BOARDS, 60); await cmd(s, 6, 0);
  // from the fire of home toward the fire of the next march: a start 8 blocks from the tower, looking at the target
  const sx = h[0] + 8, sz = h[1] + 8, gx = tg[0], gz = tg[1];
  const bearing = Math.atan2(gx - sx, gz - sz);                 // 0 = +z, as the cart's yaw
  const yawOf = (a) => ((Math.round((a / (2 * Math.PI)) * 65536) % 65536) + 65536) % 65536;
  for (let i = 0; i < 40; i++) await tele(s, sx, 40, sz, (bearing * 180) / Math.PI, 0);
  await settle(s);
  const hist = [];
  const st = async (mask, lx, ly, rx, ry) => { s.cmd(420); const r = await tk(s, mask, lx, ly, rx, ry); const e = r.extra; return { have: e[0], ex: e[1], ey: e[2], ez: e[3], laid: e[4], msg: e[5], px: e[6], py: e[7], pz: e[8], yaw: e[9], track: e[10], boards: e[11], ready: e[12], mode: e[15], ahead: e[17] }; };
  let o = await st(0, 0, 0, 0, 0);
  const t0p = { x: o.px / 256, z: o.pz / 256 };
  const R = { ticks: 0, decisions: 0, steep: 0, boards: 0, blocked: 0, laid0: o.laid, detour: 0, minready: 999, log: [] };
  let lastDecT = 0; let stuckN = 0, outLeft = 0; let returning = false; let lastDecision = null, side = 0, grow = 0; let off = 0, offLeft = 0, pause = 0, lastLaid = o.laid, lastLaidT = 0, thumb = 0, thumbT = 0, seenMsg = 0;
  const startBoards = o.boards;
  for (let t = 0; t < 36000; t++) {
    hist.push(o); if (hist.length > 40) hist.shift();
    const seen = hist[Math.max(0, hist.length - 13)];          // what he saw 13 ticks ago (a fifth of a second)
    const dx = gx - seen.px / 256, dz = gz - seen.pz / 256;
    if (Math.hypot(dx, dz) < 12) { R.arrived = true; break; }
    if (!o.msg && o.ahead) o.msg = o.ahead;          // the line that shows ahead ends within six blocks: he sees that, too
    // a message on the screen: he stops, looks, decides after 18 ticks: round it (a quarter turn left or right) for 30 to 60 blocks
    if (o.msg && (o.msg !== seenMsg || t - lastDecT > 90) && pause === 0 && offLeft === 0) {
      lastDecT = t;
      seenMsg = o.msg; R.decisions++; if (o.msg === 1) R.steep++; if (o.msg === 2) R.boards++; if (o.msg === 3) R.blocked++;
      const here = [o.px / 256, o.pz / 256];
      if (lastDecision && Math.hypot(here[0] - lastDecision[0], here[1] - lastDecision[1]) < 30) { side = side || (rnd() < 0.5 ? 1 : -1); grow++; } else { side = rnd() < 0.5 ? 1 : -1; grow = 0; }      // the same hill again: the same side, further
      lastDecision = here;
      pause = 18; off = side * (Math.PI / 3 + rnd() * 0.3); offLeft = (40 + 40 * grow) * 10 + Math.floor(rnd() * 200);       // 40 blocks at six a second is 400 ticks
      R.log.push({ t, msg: o.msg, at: [Math.round(o.px / 256), Math.round(o.pz / 256)], off: Math.round((off * 180) / Math.PI) });
    }
    if (!o.msg) seenMsg = 0;
    if (offLeft > 0) { offLeft--; if (offLeft === 0) off = 0; }
    thumbT--; if (thumbT <= 0) { thumb = (rnd() - 0.5) * 0.5; thumbT = 6 + Math.floor(rnd() * 10); }       // clumsy thumbs: the aim wanders up to a seventh of a turn
    // no new piece for two seconds and the end of the line is behind him: he goes back to it (a player sees where the rails stop)
    const toEnd = Math.hypot(o.ex + 0.5 - o.px / 256, o.ez + 0.5 - o.pz / 256);
    if (!returning && t - lastLaidT > 120 && o.have && toEnd > 2.3 && toEnd < 14 && offLeft === 0) { returning = true; R.returns = (R.returns || 0) + 1; }
    if (returning && toEnd < 1.6) { returning = false; lastLaidT = t; side = side || 1; side = -side; off = side * (Math.PI / 3); offLeft = 300; R.decisions++; }
    const want = returning ? Math.atan2(o.ex + 0.5 - o.px / 256, o.ez + 0.5 - o.pz / 256) : Math.atan2(dx, dz) + off + thumb;
    const yaw = (seen.yaw / 65536) * 2 * Math.PI;
    let err = want - yaw; while (err > Math.PI) err -= 2 * Math.PI; while (err < -Math.PI) err += 2 * Math.PI;
    const rx = Math.max(-127, Math.min(127, Math.round(err * 180)));
    let ly = -127;
    if (pause > 0) { pause--; ly = 0; }
    // stuck against a step of the line or the ground for half a second: he jumps (A), as a player does
    const back = hist[Math.max(0, hist.length - 30)];
    const stuckNow = hist.length >= 30 && Math.hypot(o.px - back.px, o.pz - back.pz) < 40 && ly !== 0;
    let m = bit(BTN.X); if (stuckNow) { if (t % 40 < 20) m |= bit(BTN.A); R.jumps = (R.jumps || 0) + 1; stuckN++; } else if (stuckN > 0 && t % 4 === 0) stuckN--;
    // stuck for three seconds (the end of a tunnel he dug, a thicket of reeds): he lets go, turns round and walks out, then tries it to a side
    if (stuckN > 180) { stuckN = 0; outLeft = 150; returning = false; R.turned = (R.turned || 0) + 1; side = rnd() < 0.5 ? 1 : -1; off = Math.PI + side * 0.4; offLeft = 150; }
    if (outLeft > 0) { outLeft--; m &= ~bit(BTN.X); if (outLeft === 0) { off = side * (Math.PI / 3); offLeft = 420; } }
    if (t % 20 === 7) { s.cmd(21, 600, 0); await tk(s, m, 0, ly, rx, 0); } else o = await st(m, 0, ly, rx, 0);       // (the warmth is kept: this is a trial of the track, not of the night)
    R.ticks = t + 1;
    if (process.env.TRACK_TRACE && t < +process.env.TRACK_TRACE) console.log(t, 'end', o.ex, o.ey, o.ez, 'laid', o.laid, 'msg', o.msg, 'at', (o.px / 256).toFixed(1), (o.py / 256).toFixed(1), (o.pz / 256).toFixed(1), 'yaw', o.yaw);
    if (process.env.TRACK_DUMP && t === +process.env.TRACK_DUMP) {
      const px = Math.floor(o.px / 256), pz = Math.floor(o.pz / 256), py = Math.floor(o.py / 256);
      for (const [qx, qz] of [[0, 0], [1, 0], [-1, 0], [0, 1], [0, -1]]) { const c = []; for (let y = py - 1; y <= py + 4; y++) c.push(await getBlock(s, px + qx, y, pz + qz)); console.log('  cells at', qx, qz, 'from the floor up', c.join(' ')); }
      console.log('DUMP player', px, py, pz, 'end', o.ex, o.ey, o.ez, 'msg', o.msg, 'yaw', o.yaw);
      for (let z = pz + 6; z >= pz - 6; z--) { let row = ('z' + z + ' ').padStart(6); for (let x = px - 8; x <= px + 8; x++) { let top = -1, id = 0; for (let y = py + 5; y >= py - 6; y--) { const v = await getBlock(s, x, y, z); if (v > 0 && v !== 5) { top = y; id = v; break; } } row += (top < 0 ? ' ..' : ' ' + (top - py + 10) + (id >= 116 && id <= 124 ? 'T' : (id === 5 ? 'w' : '.'))); } console.log(row); }
    }
    if (o.laid !== lastLaid) { lastLaid = o.laid; lastLaidT = t; }
    R.minready = Math.min(R.minready, o.ready);
    if (o.mode === 7 || o.mode === 3) { /* waiting for the land: he stands */ }
    if (t % 600 === 0 && process.env.TRACK_DEBUG) console.log('  t', t, 'laid', o.laid - R.laid0, 'at', Math.round(o.px / 256), Math.round(o.pz / 256), 'ready', o.ready, 'to go', Math.round(Math.hypot(gx - o.px / 256, gz - o.pz / 256)), 'mode', o.mode);
  }
  R.laid = o.laid - R.laid0; R.boardsUsed = startBoards - o.boards; R.track = o.track;
  R.dist = Math.hypot(o.px / 256 - t0p.x, o.pz / 256 - t0p.z);
  R.seconds = R.ticks / 60;
  console.log('TRIAL ' + (tag || '') + ' ' + JSON.stringify({ arrived: !!R.arrived, seconds: +R.seconds.toFixed(1), laid: R.laid, boardsUsed: R.boardsUsed, decisions: R.decisions, steep: R.steep, boards: R.boards, blocked: R.blocked, jumps: R.jumps || 0, returns: R.returns || 0, dist: Math.round(R.dist), minready: R.minready }));
  for (const l of R.log.slice(0, 12)) console.log('   ', JSON.stringify(l));
  return R;
}

async function main() {
  M = await L.openModule(MODULE);
  if (process.env.TRACK_TRIAL) { const d = process.env.TRACK_TRIAL.split(','); await trial(+d[0], +d[1], process.env.TRACK_TRIAL); return; }
  section('the field');
  const R = await field(CART);
  check(R.ok, 'a field of stone is made high over the land (' + R.x0 + ',' + R.z0 + ')');
  const s = R.s;
  await piecesScene(R);
  const Y1 = PY + 1;
  section('a cart on the flat');
  for (let i = 0; i < 150; i += 15) { for (let j = 0; j < 15; j++) { s.cmd(401, R.x0 + i + j, Y1, R.z0 + 2, K.B_TRACK + 1); await tk(s, 0); } }
  const c1 = (await E(s, 405, R.x0 + 2, Y1, R.z0 + 2, 1))[0];
  check(c1 > 0, 'a cart is set on a piece of track (thing ' + c1 + ')');
  await E(s, 407, c1, 5, V7);
  const e = await runCart(s, c1, 6000);
  const flat = e.dist / 256;
  check(flat > 85 && flat < 115 && e.vmax > V7 - 50 && e.vmax <= V7, 'on the flat it rolls a hundred blocks from 7 blocks a second (' + flat.toFixed(1) + ' blocks, fastest ' + e.vmax + ')');
  const t1 = await E(s, 406, c1);
  check(t1[5] === 0, 'and it stands still then (speed ' + t1[5] + ')');
  await scenes(R);
  await realScenes();
  if (!process.env.TRACK_ONLY && !QUICK || process.env.TRACK_ONLY === 'controls') await controls();
}
async function piecesScene(R) {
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
}
// controls: the same game with one rule broken must fail the check of that rule
async function controls() {
  const sets = [
    ['neighbours not told', mutate(CART, 'while (i < n && i < 96) {', 'while (i < 1) {'), 'pieces'],
    ['speed limit left out', mutate(CART, 'if (v > CT_VMAX) { v = CT_VMAX; }', 'if (v > CT_VMAX * 100) { v = CT_VMAX; }'), 'hills'],
    ['a climb that costs nothing', mutate(CART, 'v -= CT_G * slope;', 'v -= CT_G * min(slope, 0);'), 'hills'],
    ['a point that is not looked at', mutate(CART, 'return st == 0 ? (inn + 2) & 3 : side;', 'return (inn + 2) & 3;'), 'points'],
    ['a point thrown by the look that lags in a bend', mutate(CART, 'ct_look_points(id, side);', 'ct_look_points(id, abs(ct_turn(g_yaw16 - ct_oh * 16)) > 1800 ? ct_turn(g_yaw16 - ct_oh * 16) : 0);'), 'ride'],
    ['a train that turns over when it rolls back', mutate(CART, 'v = 0 - v; back = !back; }', 'v = 0 - v; }'), 'keep'],
    ['a bell that takes the cart before it knows of room', mutate(CART, 'if (t <= 0) { tk_say(TK_MSG_NONE); return; }', 'if (t <= 0) { thing_del(o); return; }'), 'keep'],
    ['an old line that goes over anything', mutate(CART, '|| !ck_wild(vox_get(x, y, z))', ''), 'keep'],
    ['B that gives back the piece only', mutate(CART, 'if (c1 > 0 && tk_clear(x, y + 1, z)) { vox_set(x, y + 1, z, c1); }', ''), 'give'],
    ['a step without room for the head', mutate(CART, 'if (c3 > 0) { if (yn > py)', 'if (c3 > 999) { if (yn > py)'), 'give'],
    ['a cart to which running water is a wall', mutate(CART, 'v == B_REEDS || v == B_CURTAIN || is_water(v); }', 'v == B_REEDS || v == B_CURTAIN || v == B_WATER; }'), 'water'],
    ['a bridge with its boards in the brook', mutate(CART, 'tp_run = u == B_RUN; tp_bridge', 'tp_run = false; tp_bridge'), 'water'],
    ['a hole of a keg that the pieces round it do not hear of', mutate(CART, '{ tk_blown(cx0, cy0, cz0); }', '{ }'), 'keg'],
    ['a blow that goes on into the track', mutate(CART, 'return ct_hit_done; }', 'return false; }'), 'take'],
    ['a roof that is taken for the ground', mutate(CART, 'tk_open(vox_get(nx, py + 2, nz)) ? tk_scan(nx, nz, py + 2, py - 5) : tk_surface(nx, nz, py)', 'tk_surface(nx, nz, py)'), 'give'],
    ['a wind that hisses', mutate(CART, 'tone(250 + gust,', 'tone(1500 + gust,'), 'sound'],
    ['a stop that does not hold', mutate(CART, 'if (held) { v = 0; }', 'if (held) { v = v; }'), 'stop'],
  ];
  section('controls');
  for (const [name, src, sect] of sets) {
    QUIET = true; qfails = 0; const keep = ONLY; ONLY = sect;
    try {
      const R = ['ride', 'keep', 'give', 'water', 'keg', 'take', 'sound'].includes(sect) ? null : await field(src);
      if (sect === 'pieces') await piecesScene(R); else if (['ride', 'keep', 'give', 'water', 'keg', 'take', 'sound'].includes(sect)) await realScenes(src); else await scenes(R);
    } catch (e) { qfails++; }
    QUIET = false; ONLY = keep;
    control(qfails > 0, name + ' (' + qfails + ' checks failed)');
  }
}
async function realScenes(src = CART) {
  const want = (n) => !ONLY || ONLY.split(',').includes(n);
  if (want('ride')) {
    section('in the cart, with a pad');
    const r = await rideScene(src);
    if (!QUIET) console.log('  ' + JSON.stringify(r));
    check(r.boarded === 1 && r.eye > 200 && r.eye < 360, 'USE beside a cart gets you in; the eye is over the rim (' + r.eye + ' of 256 over the rail)');
    check(r.pointKept === 122 && r.straight, 'round a bend and over the point behind it with no hand on the look: the point stays as it was (' + r.pointKept + ')');
    check(r.arrow === 2, 'the arrow says straight on for it (' + r.arrow + ')');
    check(r.end >= 15 && r.endV === 0, 'the cart stops at the end of the line (piece ' + r.end + ')');
    check(r.home > 1 && r.homeBack === 0 && r.homeX <= 1, 'looking back and pushing off rides it home, its front to the way it goes (' + r.home + ' pieces after a second and a half, then at piece ' + r.homeX + ')');
    check(r.left === 0 && r.again === 1, 'B gets you out, USE in again');
    check(r.help1 && !r.helpAgain, 'the line that says how to ride is shown the first time only');
    check(r.hintWaits, 'a hint waits while one rides');
    check(r.useKeeps, 'USE while one rides opens nothing and lets nobody out');
    check(r.backwards && r.backYaw, 'the stick back from a standstill rolls it backwards, and the look stays with its front');
    check(r.thrown === 123 && r.branch, 'the right stick to the side throws the point ahead, and the cart takes the branch (' + r.thrown + ')');
  }
  if (want('again')) {
    section('saved and closed in the cart');
    const r = await againScene(src);
    if (!QUIET) console.log('  ' + JSON.stringify(r));
    check(r.on === 1 && r.moved > 0 && r.on2 === 1 && r.near, 'the game closed while one rides: one sits in the cart again, where it was (' + JSON.stringify(r.st) + ')');
    check(r.goes, 'and it goes on');
    check(r.lives === 2, 'words of a cart that no game wrote do not stop the game (mode ' + r.lives + ')');
    check(r.fuzz[0] === 0 && r.fuzz[2] > 50 && r.lives2 === 2, 'the line torn up and mended under the cart one rides: it is never lost (' + r.fuzz + ')');
  }
  if (want('sound')) {
    section('what one hears of it');
    const r = await soundScene(src);
    if (!QUIET) console.log('  ' + JSON.stringify(r));
    check(r.rate > 8 && r.rate <= 20, 'at full speed the cart asks for ' + r.rate + ' notes a second (a tune has about 16)');
    check(r.noise > 0 && r.noise <= 420 && r.high <= 1100, 'none of them is shrill: the wind and the joints up to ' + r.noise + ' Hz of noise, the brake up to ' + r.high + ' Hz');
    check(r.loud <= 6 && r.brake > 5, 'and none is louder than a door (volume ' + r.loud + ' of 15)');
  }
  if (want('cost')) {
    section('what the ride costs a tick');
    const r = await viewCost(src);
    if (!QUIET) console.log('  ' + JSON.stringify(r));
    check(r.with > 0 && r.without > 0 && r.with - r.without < 30000 && r.with - r.without > 2000, 'the tub and the hands before one cost ' + (r.with - r.without) + ' units a tick (all of the tub and the wagons behind it were 47,000: 4 ms a tick on the handheld)');
  }
  if (want('keep')) {
    section('what must not be lost');
    const r = await keepScene(src);
    if (!QUIET) console.log('  ' + JSON.stringify(r));
    check(r.turns > 0 && r.jump < 80, 'a train that rolls back down a hill: no tub jumps (the farthest in a tick ' + r.jump + ' of 256, it turned ' + r.turns + ' times)');
    check(r.cross[0] === 122 && r.cross.slice(2, 6).join() === '2,3,0,1', 'where four lines meet a cart from each side goes straight on (' + r.cross.slice(2, 6) + ')');
    check(r.cross.slice(6, 10).join() === '1,0,3,2', 'and thrown, each side turns into another (' + r.cross.slice(6, 10) + ')');
    check(r.bell[0] === r.bell[1] && r.bell[2] === 20, 'the bell with a block over the stop: no cart is lost, it stays where it was (' + r.bell + ')');
    check(r.bell2[0] === r.bell[0], 'with the block gone the bell brings it (' + r.bell2 + ')');
    check(r.offer.slice(0, 3).join() === [0, K.B_TURF, K.B_CRATE].join() && r.offer.slice(3, 7).join() === [1, 124, K.B_BELL, K.B_BOARDS].join(), 'a station is built where there is room for it, not over a crate (' + r.offer.slice(0, 7) + ')');
    check(r.offer.slice(7).join() === '1,0,0,1,7', 'a tub takes two loads, no more, and gives back what it holds (' + r.offer.slice(7) + ')');
    check(r.intro[0] === 0 && r.intro[1] && r.intro[2] === 0 && r.intro[3] && r.intro[4] === 1, 'the old line is built on turf, never over a crate or a floor of boards (' + r.intro + ')');
  }
  if (want('give')) {
    section('the line ahead, and all that B gives back');
    const r = await giveScene(src);
    if (!QUIET) console.log('  ' + JSON.stringify(r));
    check(r.ghost[0] === r.ghost[1] && r.ghost[2] === 0 && r.ghost[1] >= 20 && r.ghost[3] === r.ghost[4], 'the line that shows ahead is the line that is laid, and it ends for the same reason (' + r.ghost + ')');
    check(r.took[1] >= 6, 'the bridge over the cleft took boards (' + r.took[1] + ')');
    check(r.laid2 >= 9 && r.gone2 === r.laid2 && r.same, 'B gives back all that ' + r.laid2 + ' pieces took: the track, the boards of the bridge, the ground that was cut (' + r.h.map((x) => x.join(' ')).join(' | ') + ')');
    check(r.climb >= 9 && r.walked[0] >= 9 && r.walked[1] >= 2, 'a line that climbs under the ground can be walked (' + r.climb + ' pieces, ' + r.walked + ' blocks on and up)');
    check(r.away === 0 && r.at === 1, 'track in the hand beside a cart: USE lays on, and gets you in when you look at the cart (' + r.away + ', ' + r.at + ')');
    check(r.wagon === 1 && r.in === 0 && r.set === 1, 'a cart in the hand beside a cart: USE couples it as a wagon, on a free piece it sets it down (' + [r.wagon, r.in, r.set] + ')');
    check(r.roof[0] === 23 && r.roof[1] === 0 && r.roof[2], 'under a roof of glass and through a tunnel two blocks high the line goes in, and nothing over it is cut (' + r.roof + ')');
    check(r.pot === 2 || r.pot === 0, 'with the pot in both hands USE sets it down, whatever lies in the slot (' + r.pot + ')');
  }
  if (want('water')) {
    section('water that runs, and the line');
    const r = await waterScene(src);
    if (!QUIET) console.log('  ' + JSON.stringify(r));
    check(r.flood[0] === 8 && r.flood[1] === 8 && r.flood[2] === 8 && r.flood[3] === 8 && r.flood[4], 'a flooded cutting: water stands over the pieces and washes none away (' + r.flood + ')');
    check(r.stopped.v === 0 && r.stopped.stray === 0 && r.stopped.n === 1 && r.stopped.x >= 8 && r.stopped.x < 26 && r.under >= 3, 'a cart that rolls into it stops in the water and stays on its rails (piece ' + r.stopped.x + ', water ' + r.under + ' eighths over them)');
    check(r.stopped.jolt < 700 && r.stopped.vmax > 4000, 'softly: it loses at most ' + r.stopped.jolt + ' of its ' + r.stopped.vmax + ' in a tick');
    check(r.dryOn.wet === 0 && r.dryOn.x > r.stopped.x && r.dryOn.stray === 0, 'the water gone it rolls on (from piece ' + r.stopped.x + ' to ' + r.dryOn.x + ')');
    check(r.rider.on === 1 && r.rider.v === 0, 'with somebody in it and no hand on the pole it stands in the water, too');
    check(r.waded.on === 1 && r.waded.x >= 30 && r.waded.vw > 500 && r.waded.vw <= 1750, 'with the pole one wades through at a walk (fastest in the water ' + r.waded.vw + ' of 1/65,536 block a tick) and comes out (piece ' + r.waded.x + ')');
    check(r.waded.under > 5 && r.waded.breath < 600 && r.waded.wet === 0, 'at the bottom the head is under water and the breath goes (' + r.waded.breath + ' left of 600); on the other side one is out of it');
    check(r.causeway.laid >= 20 && r.causeway.ghost === 0 && r.causeway.up >= 5 && r.causeway.wetUp === 0, 'over a field that is under water the line goes up onto it and lies dry there (' + r.causeway.low + ' pieces in the ground, ' + r.causeway.up + ' one higher)');
    check(r.brook.laid >= 12 && r.brook.before >= 6 && r.brook.after >= r.brook.before - 1 && r.brook.post === 1, 'a bridge over a brook, its post in it: the brook runs on below (' + r.brook.before + ' wet cells before, ' + r.brook.after + ' after)');
    check(r.brookBack[0] && r.brookBack[2] === r.brook.before, 'B takes it away again and the brook runs as before');
  }
  if (want('slag')) {
    section('slag over a line');
    const r = await slagScene(src);
    if (!QUIET) console.log('  ' + JSON.stringify(r));
    check(r.line[0] >= 3 && r.line[1] === r.line[2] && r.line[3], 'slag runs over the line and takes no piece of it (' + r.line + ')');
    check(r.stood.k === 11 && r.stood.over !== 126 && r.stood.over !== 101, 'the cart that stood there is not lost and not inside it (' + JSON.stringify(r.stood) + ')');
    check(r.rolled.v === 0 && r.rolled.stray === 0 && r.rolled.x >= 8 && r.rolled.x < 15, 'a cart that rolls toward it stops before it (piece ' + r.rolled.x + ')');
    check(r.cooled === 0 && r.ridden.k === 11 && r.ridden.n === 1 && r.ridden.mode === 2 && r.ridden.over !== 126, 'it comes to the cart one sits in: the cart is there after it, and so is the player (' + JSON.stringify(r.ridden) + ')');
  }
  if (want('keg')) {
    section('kegs and the line');
    const r = await kegScene(src);
    if (!QUIET) console.log('  ' + JSON.stringify(r));
    for (const [n, q] of [['beside a line', r.beside], ['under a cart', r.under]]) {
      check(q.lit === 1 && q.k === 11 && q.wag === 2 && q.n === 1 && q.over === 0, 'a keg ' + n + ': the cart is there with both its wagons, and in no block (' + JSON.stringify(q) + ')');
      check(q.left > 0 && q.bad === 0, 'the pieces round the hole have settled (' + q.left + ' left, ' + q.bad + ' of them wrong)');
    }
    check(r.fell.stray === 1 && r.fell.dy === -3 && r.fell.k === 11, 'over a hole and far from any track it stands on the floor of it (' + JSON.stringify(r.fell) + ')');
    check(r.saved.join() === '0,3', 'and one takes it along from there, the wagons with it (' + r.saved + ')');
    check(r.rider.hurt > 0 && r.rider.on === 1 && r.rider.k === 11 && r.rider.slid < 40, 'a keg beside the cart one sits in costs embers and throws nobody out, nor later (' + JSON.stringify(r.rider) + ')');
  }
  if (want('take')) {
    section('taking a cart along');
    const r = await takeScene(src);
    if (!QUIET) console.log('  ' + JSON.stringify(r));
    check(r.aim && r.touch.join() === '0,2', 'a short touch of the button takes nothing (' + r.touch + ')');
    check(r.steps.join() === '20,21,22,13', 'the button held takes the last wagon, the next, then the cart (carts on the line and in the satchel: ' + r.steps + ')');
    check(r.gone !== 11 && r.have === 3 && r.mined === 0 && r.prog === 0 && r.under === 117, 'three things in the satchel, and the track under the cart is not dug up by the same blow (' + [r.gone, r.have, r.mined, r.under] + ')');
    check(r.digs, 'let go and pressed again, the button digs as ever');
    check(r.other === 11, 'the cart beside it that nobody struck stays');
    check(r.full.join() === '11,0', 'a full satchel takes none and loses none (' + r.full + ')');
    check(r.blows.join() === '0,1', 'three short blows do it, too (' + r.blows + ')');
    check(r.pane.join() === '0,0,1', 'USE gets nobody into a cart behind glass or under a block at the head, and does when it is gone (' + r.pane + ')');
    check(r.sit.join() === '1,1', 'the cart one sits in cannot be taken (' + r.sit + ')');
    check(r.loaded.slice(0, 3).join() === '1,1,0' && r.loaded[3] === 11, 'a tub whose load the rest has no room for stays until the load is out (' + r.loaded + ')');
  }
  if (want('leave')) {
    section('the line asleep, and back');
    const r = await leaveScene(src);
    if (!QUIET) console.log('  ' + JSON.stringify(r));
    check(r.bend && r.away === -1, 'a cart in the middle of a bend, and one goes so far away that its land is gone (' + r.at + ')');
    check(r.back, 'back again: the same cart at the same place in the same bend');
    check(r.on, 'and it goes on round it');
  }
  if (want('closed')) {
    section('the page closed at any moment');
    const r = await closedScene(src, QUICK ? 4 : 32);
    if (!QUIET) console.log('  ' + JSON.stringify(r));
    check(r.lost === 0, r.runs + ' times closed while a cart was set down, ridden or taken along: it is on the line or in the satchel (' + r.lost + ' lost; ' + r.sat + ' times one sat in it again; ' + r.taken + ' times it was in the satchel; ' + r.twice + ' times both)');
  }
  if (want('intro')) {
    section('the old line at the first village');
    const r = await introScene(CART);
    console.log('  ' + JSON.stringify(r));
    check(r.before === 0 && r.seen === 0, 'before home\'s fire burns there is no old line, and it is never built before one\'s eyes (' + [r.before, r.seen] + ')');
    check(r.state[0] === 1, 'one looks the other way: the old line is built near home\'s fire (state ' + r.state[0] + ')');
    check(r.pieces >= 10 && r.stops === 1 && r.carts === 1, 'with its pieces, its stop and one cart (' + r.pieces + ' pieces, ' + r.stops + ' stop, ' + r.carts + ' cart)');
  }
  if (want('diag')) {
    section('the land at 10 blocks a second on the diagonal');
    const r = await diagScene(CART, QUICK ? 900 : 2400);
    console.log('  ' + JSON.stringify(r));
    check(r.min >= 96, 'vox_ready stays at 96 or more, the whole near view, along the diagonal at 10 blocks a second (lowest ' + r.min + ', mean ' + r.avg + ', ' + r.blocks + ' blocks)');
  }
  if (want('units')) {
    section('what the carts cost a tick');
    const r = await unitsScene(CART);
    console.log('  ' + JSON.stringify(r));
    // (the limit was 8,000 while the measure was 311 too low; the carts themselves cost what they did: 8,238 then, 8,258 now)
    check(r.six.max < 1500000 && r.per < 8500, 'six awake carts, three with wagons, cost ' + r.per + ' units a cart a tick (the tick has about 2,000,000; the busiest tick ' + r.six.max + ')');
  }
  if (want('views') && SHOTS) {
    section('pictures');
    console.log('  ' + (await viewsScene(CART)).join(' '));
  }
  if (want('creature')) {
    section('creatures on the line');
    const a = await creatureScene(CART, 2500), b = await creatureScene(CART, 6500);
    console.log('  ' + JSON.stringify([a, b]));
    check(a.after[0] !== 0 && a.after[1] === a.before[1], 'a slow cart (2.3 blocks a second) shoves a creature aside and does not hurt it (hp ' + a.before[1] + ' to ' + a.after[1] + ')');
    check(b.after[0] === 0 || b.after[1] < b.before[1], 'a fast cart (6 blocks a second) hurts it (hp ' + b.before[1] + ' to ' + (b.after[0] === 0 ? 'gone' : b.after[1]) + ')');
  }
  if (want('station')) {
    section('the station and its bell');
    const r = await stationScene(CART);
    console.log('  ' + JSON.stringify(r));
    check(r.stop === 124, 'the station has its stop');
    check(r.calledNear, 'the bell brought the nearest empty cart (not the far one, not the ridden one)');
    check(r.far === r.x0 + 120 && r.ridden !== r.x0 && r.ridden > 0, 'the far cart and the ridden one stay where they were');
    check(r.second === 0, 'a cart that waits at the stop already: ringing again brings none');
  }
  if (want('restart')) {
    section('a restart in the middle of a bend');
    const r = await restartScene(CART);
    console.log('  ' + JSON.stringify(r));
    check(r.inBend, 'a cart is in the bend piece (' + r.at + ')');
    check(r.same, 'the game saved and started again: the cart is in the same piece with the same exits; its land slept, so it stands still');
    check(r.twin && r.ends[0] !== 0, 'and the restarted cart goes on exactly as the one that never stopped (' + r.ends + ')');
  }
  if (want('lay')) {
    section('laying: track in the hand, USE held, walk');
    const l = await layScene(CART, false);
    console.log('  ' + JSON.stringify(l));
    check(l.laid >= 18 && l.laid <= 40 && l.used === l.laid, 'eight seconds of holding USE and walking lay about a block a step ahead of you (' + l.laid + ' pieces, ' + l.used + ' taken from the hand)');
    check(l.row === l.laid && l.above === 0, 'every piece is in the ground, none on top of it (' + l.row + ' in the row at ground level, ' + l.above + ' above)');
    check(l.first === 117, 'a line east is made of straights across the way (' + l.first + ')');
    check(l.afterLet === 0, 'with USE let go, nothing more is laid');
    check(l.wallMsg === 1 && l.wallIn === 2 * K.B_STONE, 'a wall five blocks high across the way: TOO STEEP is said and no piece is laid into it (message ' + l.wallMsg + ', the wall column holds ' + l.wallIn + ')');
    check(l.back > 0, 'B takes pieces back into the hand (' + l.back + ')');
    const d = await layScene(CART, true);
    console.log('  dpad ' + JSON.stringify(d));
    check(d.laid >= 4 && d.above === 0, 'on the D-pad alone B laid with UP held: pieces in the ground, none set on top (' + d.laid + ' laid, ' + d.above + ' on top)');
  }
}
main().then(() => {
  console.log('cairnlight_track_test: ' + (fails ? 'FAIL (' + fails + ' failures)' : 'PASS') + ' ' + checks + ' checks');
  process.exit(fails ? 1 : 0);
}).catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_track_test: FAIL (exception)'); process.exit(1); });
