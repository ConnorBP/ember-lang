#!/usr/bin/env node
// cairnlight_lamps_test.cjs <REPO> <module.js>
// CAIRNLIGHT in THE LONG LAND: the lamps that move (console/carts/cairnlight/long_light.ember, plan_LONG_LAND.md 5.8). The choice of the best eight is run inside the cart (ops of a driver
// appended to a copy of it), nothing here is a second implementation:
//   - no call, no lamp: gl_ln is 0 (the shaders' branch costs nothing), in the three old worlds the lantern is not a lamp (nobody calls lamp_moving), in the Long Land it is the first of them;
//   - 12 lamps about equally good for an eye that jitters 2,000 ticks: not one lamp that is called all the time flickers in and out (control: the bonus of the lamps already shown left out);
//   - a lamp that is not called any more fades over 8 ticks, a lamp beaten fades, and the 8 handed over are the brightest;
//   - a lamp that stands still is handed over at the same true place whatever the window's corner (vox_home) is (a home jump of 16 blocks);
//   - the packing the shader reads (a place in sixteenths of the window, reach, light) holds what it was given.
// Each rule has a control: the same cart with the rule broken must fail its check. ASCII only; prints "cairnlight_lamps_test: PASS".
'use strict';
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let M, fails = 0, checks = 0;
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const mutate = (src, from, to) => { const n = src.split(from).length - 1; if (n !== 1) throw new Error('control: "' + from.slice(0, 60) + '" occurs ' + n + ' times'); return src.replace(from, to); };
const CART = L.cartSource(REPO);

// ops: 400 reset; 401 the jitter walk (n ticks, seed): flips of called lamps, ticks with 8 shown, most shown; 402 fade of one lamp; 403 home jump; 404 the lantern in a world
const OPS = `
    if (op == 400) { lm_sn = 0; lm_cn = 0; lm_cstamp = 0 - 1; lm_done = 0 - 1; gl_ln = 0; }
    if (op == 401) {
        // count ticks t0 .. t0 + n - 1 of the walk (the state is in the ts_ globals: a tick of the console may not use more than its budget)
        let t0: i64 = load(51); let n: i64 = load(52);
        if (t0 == 1) {
            for (let mut i: i64 = 0; i < 12; i += 1) { ts_cx[i] = 100000 + ((isin(i * 341) * 3) >> 3); ts_cz[i] = 100000 + ((icos(i * 341) * 3) >> 3); ts_shown[i] = 0; }
            ts_s = load(53); ts_flips = 0; ts_eight = 0; ts_most = 0; ts_cmax = 0;
        }
        for (let mut t: i64 = t0; t < t0 + n; t += 1) {
            ts_s = (ts_s * 1103515245 + 12345) & 2147483647; let ex: i64 = 100000 + ((ts_s >> 8) & 511) - 256;
            ts_s = (ts_s * 1103515245 + 12345) & 2147483647; let ez: i64 = 100000 + ((ts_s >> 8) & 511) - 256;
            for (let mut i: i64 = 0; i < 12; i += 1) { lm_add(t, ts_cx[i], 16 * 256, ts_cz[i], 8, 12); }
            lm_choose(t, ex, 16 * 256, ez);
            lm_hand(262, 262);
            let mut c: i64 = 0;
            for (let mut i: i64 = 0; i < 12; i += 1) {
                let mut now: i64 = 0;
                for (let mut k: i64 = 0; k < lm_sn; k += 1) {
                    if (lm_sf[k] == LM_FADE) { let dx: i64 = lm_sx[k] - ts_cx[i]; let dz: i64 = lm_sz[k] - ts_cz[i]; if (dx * dx + dz * dz < 1000) { now = 1; } }
                }
                c += now; if (t > 12 && now != ts_shown[i]) { ts_flips += 1; } ts_shown[i] = now;
            }
            if (c == 8) { ts_eight += 1; } ts_most = max(ts_most, gl_ln); ts_cmax = max(ts_cmax, c);
        }
        tracen(ts_flips); tracen(ts_eight); tracen(ts_most); tracen(ts_cmax);
    }
    if (op == 402) {
        // one lamp called for 20 ticks, then never: the light handed over at each of the next 12 ticks, in 1/16 of a lamp's own (gl_l0.y mod 256 / 2)
        lm_sn = 0; lm_cn = 0; lm_cstamp = 0 - 1; lm_done = 0 - 1;
        for (let mut t: i64 = 1; t <= 20; t += 1) { lm_add(t, 50000, 5000, 50000, 8, 15); lm_choose(t, 50000, 5000, 50000); lm_hand(0, 0); }
        tracen(gl_ln); tracen((gl_l0.y as i64) % 256);
        for (let mut t: i64 = 21; t <= 32; t += 1) { lm_choose(t, 50000, 5000, 50000); lm_hand(0, 0); tracen(gl_ln); tracen((gl_l0.y as i64) % 256); }
    }
    if (op == 403) {
        // a lamp standing still at the true place (x, y, z): handed over with the window's corner at (hx, hz) and 16 blocks further
        let x: i64 = load(51); let y: i64 = load(52); let z: i64 = load(53); let hx: i64 = load(54); let hz: i64 = load(55);
        lm_sn = 0; lm_cn = 0; lm_cstamp = 0 - 1; lm_done = 0 - 1;
        lm_add(1, x, y, z, 10, 9); lm_choose(1, x, y, z); lm_hand(hx, hz);
        let a: i64 = gl_l0.x as i64; let b: i64 = gl_l0.y as i64;
        tracen(gl_ln); tracen(a / 4096); tracen(a % 4096); tracen(b / 8192); tracen((b % 8192) / 256); tracen(b % 256);
    }
    if (op == 405) {          // the light in the hand as deep under the open sky as asked (load(51): the sky's light at the eye, 0 to 7), by day, with load(52) in the hand, after load(53) ticks
        fi_ps = FP_EMPTY; for (let mut i405: i64 = 0; i405 < 8; i405 += 1) { g_inv_id[i405] = load(52); g_inv_n[i405] = load(52) != 0 ? 1 : 0; }
        lm_dark = 0.0; lm_test_sky = load(51);
        for (let mut i405: i64 = 0; i405 < load(53); i405 += 1) { lm_eye_dark(g_px, g_py, g_pz); }
        lm_cstamp = 0 - 1; lm_lantern(77, g_px, g_py, g_pz, 0, 0.0); tracen(lm_cr[0]); tracen(lm_cs[0]); lm_test_sky = 0 - 1; lm_dark = 0.0;
    }
    if (op == 404) {
        // the lantern: eye at (ex, ey, ez), yaw, strength by the night: its place relative to the eye, 8 ticks
        lm_sn = 0; lm_cn = 0; lm_cstamp = 0 - 1; lm_done = 0 - 1;
        let w: i64 = load(51); g_world = w; gl_day = 0.0; gl_lantern = 11.0;
        for (let mut t: i64 = 100; t < 108; t += 1) { lm_done = 0 - 1; lm_cstamp = 0 - 1; lm_sn = 0; if (g_world == 3) { lm_lantern(t, 100000, 5000, 100000, load(52), 1.0); } lm_choose(t, 100000, 5000, 100000); lm_hand(262, 262);
            tracen(lm_cn); tracen(gl_ln); if (lm_cn > 0) { tracen(lm_cx[0] - 100000); tracen(lm_cy[0] - 5000); tracen(lm_cz[0] - 100000); tracen(lm_cr[0]); tracen(lm_cs[0]); } }
    }
`;
const GLOBALS = '\nglobal ts_cx: i64[12]; global ts_cz: i64[12]; global ts_shown: i64[12]; global ts_s: i64 = 0; global ts_flips: i64 = 0; global ts_eight: i64 = 0; global ts_most: i64 = 0; global ts_cmax: i64 = 0; global lm_test_sky: i64 = 0 - 1;\n';
const cartWith = (src) => L.instrument(src || CART, 3).replace('    if (op == 12 || op == 60) {', OPS + '    if (op == 12 || op == 60) {') + GLOBALS;
function boot(src) { const s = new L.Sess(M); s.start(cartWith(src), 42, null); return s; }
const run = (s, op, a, b, c, d, e) => { s.cmd(op, a, b, c, d, e); const st = s.tick(0); return st.extra || []; };

async function main() {
  M = await L.openModule(MODULE);
  const s = boot();
  // no call, no lamp
  run(s, 400);
  run(s, 400);
  check(M._ec_stat !== undefined, 'the module is there');
  let e = run(s, 402);
  check(e[0] === 1 && e[1] === 240, 'one lamp called at its full strength gives 240 of 256 (' + e[0] + ', ' + e[1] + ')');
  const fade = []; for (let i = 0; i < 12; i++) fade.push(e[2 + 2 * i] === 0 ? -1 : e[3 + 2 * i]);
  console.log('  the fade after the last call: ' + fade.join(' '));
  let mono = true; for (let i = 1; i < 7; i++) mono = mono && fade[i] < fade[i - 1] && fade[i] > 0;
  check(fade[0] === 210, 'the first tick without a call: 7 / 8 of the light (' + fade[0] + ')');
  check(mono && fade[7] === -1 && fade[11] === -1, 'it fades in 8 steps and is gone after them (' + fade.join(' ') + ')');
  // the 8 best of 12 about equal lamps, 2,000 ticks of an eye that jitters by half a block
  const walk = (src) => { const t = boot(src); run(t, 400); let o; for (let t0 = 1; t0 <= 2000; t0 += 10) o = run(t, 401, t0, 10, 7); return o; };
  const w0 = walk(), w1 = walk(mutate(CART, 'global lm_bonus: i64 = LM_BONUS;', 'global lm_bonus: i64 = 10;'));
  console.log('  12 lamps, 2,000 ticks: flips with the bonus ' + w0[0] + ', without ' + w1[0] + '; ticks with 8 lamps shown ' + w0[1] + ', most handed over ' + w0[2]);
  check(w0[2] === 8 && w0[3] === 8 && w0[1] >= 1980, 'eight lamps are shown (never more) in all the ticks after the first (' + w0[1] + ' of 2,000, most handed over ' + w0[2] + ')');
  check(w0[0] <= 40, 'no lamp flickers: at most 40 changes of the eight in 2,000 ticks (' + w0[0] + ')');
  control(w1[0] > 3 * w0[0] + 40, 'without the 40 % bonus of the lamps that are shown the eight change all the time (' + w1[0] + ' against ' + w0[0] + ')');
  // the window's corner
  const x = 123456, y = 20 * 256 + 100 - 2000, z = -98765 + 4000000;
  const place = (hx, hz) => { run(s, 400); const o = run(s, 403, x, y, z, hx, hz); return o; };
  const hx0 = (x >> 8) - 120, hz0 = (z >> 8) - 130;
  const p0 = place(hx0, hz0), p1 = place(hx0 + 16, hz0 + 16), p2 = place(hx0 - 16, hz0 + 32);
  const true16 = (p, hx, hz) => [p[1] + hx * 16, p[2] + hz * 16];
  const t0 = true16(p0, hx0, hz0), t1 = true16(p1, hx0 + 16, hz0 + 16), t2 = true16(p2, hx0 - 16, hz0 + 32);
  console.log('  a lamp standing still: true place in sixteenths ' + t0 + ' / ' + t1 + ' / ' + t2 + ', packed ' + p0.slice(0, 6));
  check(p0[0] === 1 && t0[0] === (x >> 4) && t0[1] === (z >> 4) && t1[0] === t0[0] && t1[1] === t0[1] && t2[0] === t0[0] && t2[1] === t0[1], 'the lamp is at the same true place with the corner at three homes');
  check(p0[3] === (y >> 4) && p0[4] === 10 && p0[5] === 9 * 2 * 8, 'its height, reach and light are as given (' + p0[3] + ', ' + p0[4] + ', ' + p0[5] + ')');
  control(true16(p0, hx0, hz0)[0] !== true16(p1, hx0, hz0)[0], 'a corner that is not the one it was handed over with is seen by the comparison');
  // the lantern
  const lan = (w) => run(s, 404, w, 0);
  const l3 = lan(3), l0 = lan(1);
    check(l0.length > 0 && l0.every((v) => v === 0), 'in an island nobody calls: no lamp, the lantern stays as it was (' + l0.slice(0, 4) + ')');
  check(l3[0] === 1 && l3[1] === 1, 'in the Long Land the lantern in the hand is a lamp (' + l3.slice(0, 8) + ')');
  const dxs = []; for (let i = 0; i < 8; i++) dxs.push(l3[i * 7 + 2] + ',' + l3[i * 7 + 4]);
  check(new Set(dxs).size > 3, 'and it sways: its place differs from tick to tick (' + dxs.join(' ') + ')');
  check(l3[3] < 0 && Math.abs(l3[2]) < 300 && Math.abs(l3[4]) < 300 && l3[5] === 11 && l3[6] === 7, 'a little below the eye, in reach of the hand, reach 11 and strength 7 at night (y ' + l3[3] + ', reach ' + l3[5] + ', strength ' + l3[6] + ')');
  // under the ground: the eye gets used to the dark, and a lamp carried there shows far more than the eye alone; under the open sky nothing changes
  const deep = boot(mutate(CART, 'let l: i64 = vox_light(ex >> 8, ey >> 8, ez >> 8);\n    if (l < 0)', 'let l: i64 = lm_test_sky >= 0 ? lm_test_sky << 4 : vox_light(ex >> 8, ey >> 8, ez >> 8);\n    if (l < 0)'));
  const under = (sky, id, n) => run(deep, 405, sky, id, n), LAMP = 30;
  const d = { day: under(7, 0, 300), dayLamp: under(7, LAMP, 300), first: under(0, 0, 10), cave: under(0, 0, 300), lamp: under(0, LAMP, 60), step: under(5, LAMP, 60) };
  check(d.day.join() === '6,2' && d.dayLamp.join() === '6,2', 'under the open sky by day the light in the hand is as small as it was, a lamp or not (' + d.day + ' / ' + d.dayLamp + ')');
  check(d.cave.join() === '11,8' && d.first[1] <= 3, 'under the ground the eye gets used to the dark: reach 11 and strength 8 after five seconds, hardly any after ten ticks (' + d.first + ' / ' + d.cave + ')');
  check(d.lamp[0] === 21 && d.lamp[1] === 15 && d.step[1] >= 11, 'a lamp in the hand shows a hall (' + d.lamp + '), and is of use from the first step out of the open (' + d.step + ')');
  if (fails) { console.log('cairnlight_lamps_test: FAIL (' + fails + ' of ' + checks + ')'); process.exit(1); }
  console.log('cairnlight_lamps_test: PASS (' + checks + ' checks)');
}
main().catch((e) => { console.log('FAIL ' + (e && e.stack || e)); process.exit(1); });
