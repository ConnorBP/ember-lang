// cairnlight_lib.cjs - shared by cairnlight_test.cjs and cairnlight_render.cjs: a session on an Ember Pocket module (wasm or wasm2js in
// node), the CAIRNLIGHT cart with a small driver appended (so a test can put the player somewhere, give blocks and read the state
// without the cart having any test code in it), and a PNG writer. ASCII only. Nothing here writes a file except png().
'use strict';
const fs = require('fs');
const path = require('path');
const zlib = require('zlib');

const enc = new TextEncoder();

// the tick of the cart is renamed and a driver runs it; save slots 50.. carry the driver's commands (the cart never uses them)
const HEAD = '@on_tick\nfn tick() {';
const DRIVER = `
// the cart's "no place" is NONE (1 << 40); the tests were written when it was -1
fn cl_n(v: i64) -> i64 { return is_none(v) ? 0 - 1 : v; }
fn cl_set_player() {
    g_px = load(51); g_py = load(52); g_pz = load(53); g_yaw16 = load(54); g_pitch16 = load(55);
    g_vy = 0; g_lag = 0; g_ground = 0;
}
global g_cl_viol: i64 = 0;
// an independent check of the body (it does not use the console's body natives): never inside a solid cube (touching one is allowed: the
// body stops flush against it), never outside the world. A block with a shape (stairs, half blocks, doors, shutters, ladders: ids 33 to 37 and 67 to 97) may share its cell with the body; where the body
// stands inside such a cell against its boxes is proven by vox_shapes_test (bodies, 100,000 ticks).
fn is_shaped(v: i64) -> bool { return (v >= 33 && v <= 37) || (v >= 67 && v <= 97); }
fn cl_check() {
    if (g_mode == M_LOAD || g_mode == M_TITLE) { return; }
    if (g_world == 3) {      // the Long Land: no edge, places below zero (floor by shifting), never inside a solid cube
        let mut bad3: i64 = 0;
        let x0: i64 = (g_px - 77) >> 8; let x1: i64 = (g_px + 76) >> 8; let y0: i64 = g_py >> 8; let y1: i64 = (g_py + 433) >> 8; let z0: i64 = (g_pz - 77) >> 8; let z1: i64 = (g_pz + 76) >> 8;
        for (let mut a3: i64 = x0; a3 <= x1; a3 += 1) { for (let mut b3: i64 = y0; b3 <= y1; b3 += 1) { for (let mut c3: i64 = z0; c3 <= z1; c3 += 1) {
            let v3: i64 = vox_get(a3, b3, c3);
            if (v3 < 0 || (v3 > 0 && v3 != 5 && v3 != 125 && v3 != 126 && !is_shaped(v3))) { bad3 = 1; }
        } } }
        g_cl_viol += bad3;
        return;
    }
    let mut bad: i64 = 0;
    if (g_px - 77 < 0 || g_px + 77 >= g_wx * 256 || g_pz - 77 < 0 || g_pz + 77 >= g_wz * 256 || g_py < 256 || g_py + 434 >= (g_wy - 2) * 256) { bad = 1; }
    let x0: i64 = (g_px - 77 + 4096) / 256 - 16;
    let x1: i64 = (g_px + 76 + 4096) / 256 - 16;
    let y0: i64 = (g_py + 4096) / 256 - 16;
    let y1: i64 = (g_py + 433 + 4096) / 256 - 16;
    let z0: i64 = (g_pz - 77 + 4096) / 256 - 16;
    let z1: i64 = (g_pz + 76 + 4096) / 256 - 16;
    for (let mut a: i64 = x0; a <= x1; a += 1) {
        for (let mut b: i64 = y0; b <= y1; b += 1) {
            for (let mut c: i64 = z0; c <= z1; c += 1) {
                let v: i64 = vox_get(a, b, c);
                if (v < 0 || (v > 0 && v != 5 && !is_shaped(v))) { bad = 1; }
            }
        }
    }
    g_cl_viol += bad;
}
fn cl_row(z: i64) {
    for (let mut x: i64 = 0; x < 128; x += 1) {
        let mut s_lo: i64 = 0; let mut s_hi: i64 = 0; let mut w_lo: i64 = 0; let mut w_hi: i64 = 0;
        for (let mut y: i64 = 1; y < 46; y += 1) {
            let b: i64 = vox_get(x, y, z);
            let up: i64 = vox_get(x, y + 1, z);
            let dn: i64 = vox_get(x, y - 1, z);
            let bit: i64 = 1 << (y % 24);
            if (b == 5) { if (y < 24) { w_lo = w_lo | bit; } else { w_hi = w_hi | bit; } }
            // a standing place: this cell and the one above are free (air or water), the one below is solid
            if ((b == 0 || b == 5) && (up == 0 || up == 5) && ((dn > 0 && dn != 5) || (b == 5 && up == 0))) { if (y < 24) { s_lo = s_lo | bit; } else { s_hi = s_hi | bit; } }
        }
        tracen(s_lo); tracen(s_hi); tracen(w_lo); tracen(w_hi);
    }
}
fn cl_top(z: i64) { for (let mut x: i64 = 0; x < g_wx; x += 1) { let y: i64 = top_cell(x, z, g_wy - 3); tracen(y); tracen(vox_get(x, y, z)); } }
fn cl_dump() {
    tracen(g_cl_viol);
    tracen(g_mode); tracen(g_px); tracen(g_py); tracen(g_pz); tracen(g_vy); tracen(g_ground);
    tracen(g_yaw16); tracen(g_pitch16); tracen(g_done); tracen(g_lit); tracen(g_loam_taken);
    tracen(g_n_mined); tracen(g_n_placed); tracen(g_n_picked); tracen(items_flying()); tracen(inv_total());
    tracen(g_sel); tracen(g_wet); tracen(g_gen); tracen(goal_step()); tracen(g_dist_walked); tracen(g_jumps);
    tracen(g_banner_t); tracen(g_mine_acts); tracen(g_place_acts); tracen(g_mprog); tracen(g_time - g_t0);
    tracen(g_sv_state); tracen(g_have_save); tracen(g_sv_ok); tracen(g_fl_n); tracen(g_lag); tracen(g_fall); tracen(g_vx); tracen(g_vz); tracen(g_sprint);
    tracen(g_warm); tracen(g_bank); tracen(g_where); tracen(g_rate); tracen(c_count(true)); tracen(c_count(false)); tracen(g_deaths); tracen(bundle_count());
    tracen(crates_total()); tracen(g_sp_bad); tracen(g_light_viol); tracen(g_blows); tracen(g_blow_min); tracen(g_sow); tracen(g_kills);
    tracen(g_stat_made); tracen(g_stat_found); tracen(g_stat_used); tracen(bundle_total()); tracen(day_index()); tracen(g_hint_seen); tracen(g_diff);
    tracen(g_stn); tracen(g_aimc); tracen(g_sp_n); tracen(heaps()); tracen(g_wood_taken); tracen(g_mprog);
}
@on_tick
fn tick() {
    let op: i64 = load(50);
    if (op != 0) { save(50, 0); }
    if (op == 1) { cl_set_player(); }
    if (op == 2) { start_play(); g_sow = g_wx * g_wz; }
    if (op == 44) { start_play(); }
    if (op == 3) { g_time = load(51) + g_t0; g_wnext = g_time + 60; }      // (the hour of the calendar: the Long Land's first day begins earlier)
    if (op == 4) { let s: i64 = load(51); g_inv_id[s] = load(52); g_inv_n[s] = load(53); }
    if (op == 5) { g_mode = load(51); }
    if (op == 6) { g_sel = load(51); }
    if (op == 7) { g_done = load(51); g_lit = load(52); }
    if (op == 9) { g_yaw16 = load(51); g_pitch16 = load(52); }
    if (op == 10) { for (let mut st: i64 = 0; st < 10; st += 1) { tracen(goal_line1(0 - 30, st) - 3); } }
    if (op == 20) { let keep: i64 = g_stk; for (let mut k: i64 = 0; k < 2; k += 1) { g_stk = k; for (let mut st: i64 = 0; st < 10; st += 1) { tracen(goal_line2(0 - 30, st) - 3); } } g_stk = keep; }
    if (op == 11) { let st: i64 = load(51); tracen(marker_sx(st)); tracen(cl_n(goal_tx(st))); tracen(cl_n(goal_tz(st))); }
    if (op == 12) { cl_row(load(51)); }
    if (op == 15) { tracen(cl_n(g_hit)); tracen(cl_n(place_target())); tracen(g_sel); tracen(g_yaw16); tracen(g_pitch16); }
    if (op == 13) { g_cl_viol = 0; }
    if (op == 16) { vox_set(load(51), load(52), load(53), load(54)); }
    if (op == 120) { g_px = load(51) * 256 + 128; g_py = load(52) * 256; g_pz = load(53) * 256 + 128; g_yaw16 = load(54); g_pitch16 = load(55); g_vy = 0; g_lag = 0; g_ground = 0; g_vx = 0; g_vz = 0; player_place(); }   // the Long Land: a place in whole blocks (a 1/256 place does not fit a slot at 100 million blocks)
    if (op == 121) { tracen(vox_ready()); tracen(g_ll_seed); tracen(top_cell(load(51), load(52), 62)); tracen(g_px >> 8); tracen(g_py); tracen(g_pz >> 8); tracen(g_px & 255); tracen(g_pz & 255); tracen(vox_saved()); tracen(g_death_why); tracen(g_warm); }
    if (op == 122) { tracen(own_crates()); tracen(crate_has_room() ? 1 : 0); }
    if (op == 124) { cursor(0 - 400, 0); tracen(item_name(load(51))); cursor(0 - 400, 0); tracen(item_use(load(51))); cursor(0 - 400, 0); tracen(text("?")); }   // the widths of a thing's name, of its use line and of "?"
    if (op == 123) { let r123: i64 = ll_crate_use(load(51), load(52), load(53)); tracen(r123); tracen(g_stat_found); tracen(own_crates()); tracen(crate_has_room() ? 1 : 0); }
    if (op == 99) { let nx: i64 = load(54); let mut ny: i64 = load(56); let mut nz: i64 = load(57); if (ny < 1) { ny = 1; } if (nz < 1) { nz = nx; } for (let mut i: i64 = 0; i < nx; i += 1) { for (let mut j: i64 = 0; j < ny; j += 1) { for (let mut k: i64 = 0; k < nz; k += 1) { vox_set(load(51) + i, load(52) + j, load(53) + k, load(55)); } } } }   // a box of blocks nx x ny x nz (slots 56, 57 hold ny and nz; ny 0 is 1, nz 0 is nx): a raft, a wall
    if (op == 17) { save_world(); }
    if (op == 18) { fall_check(load(51), load(52), load(53)); }
    if (op == 19) { g_fall = 0; }
    if (op == 14) { tracen(vox_get(load(51), load(52), load(53))); tracen(inv_count(load(54))); tracen(items_flying()); }
    if (op == 21) { g_warm = load(51); g_bank = load(52); }
    if (op == 22) { tracen(c_add(load(51), load(52) * 256 + 128, load(53) * 256, load(54) * 256 + 128)); }
    if (op == 23) { for (let mut i: i64 = 0; i < NC; i += 1) { if (c_k[i] != 0) { tracen(c_k[i]); tracen(c_x(i)); tracen(c_y(i)); tracen(c_z(i)); tracen(c_st[i]); tracen(c_hp[i]); tracen(c_wind[i]); } } }
    if (op == 24) { g_tool[load(51)] = load(52); g_edge[load(51)] = load(53); }
    if (op == 26) { g_diff = load(51); }
    if (op == 27) { die(load(51)); }
    if (op == 28) { stations_scan(); tracen(make_one(load(51)) ? 1 : 0); }
    if (op == 29) { on_placed(load(54), load(51), load(52), load(53)); }
    if (op == 30) { for (let mut i: i64 = 0; i < NF; i += 1) { if (g_f_k[i] != 0) { tracen(g_f_k[i]); tracen(g_f_x[i]); tracen(g_f_y[i]); tracen(g_f_z[i]); tracen(g_f_t[i]); tracen(g_f_a[i]); } } }
    if (op == 31) { g_sow = g_wx * g_wz; }
    if (op == 32) { tracen(hearth_near(load(51), load(52), load(53), load(54)) ? 1 : 0); }
    if (op == 33) { creatures_clear(false); }
    if (op == 34) { try_sleep(load(51), load(52), load(53)); }
    if (op == 35) { g_face = 3; g_hit = cell(load(51), load(52), load(53)) | (g_world == 3 ? 0 : 3 << 24); tracen(do_use_target() ? 1 : 0); }
    if (op == 36) { tracen(rec_missing(load(51))); tracen(NREC); }
    if (op == 37) { g_inv_id[load(51)] = load(52); g_inv_n[load(51)] = load(53); }
    if (op == 38) { g_wnext = 0; g_time = g_time; }
    if (op == 39) { tracen(g_time); tracen(g_home); tracen(g_home_x); tracen(g_home_y); tracen(g_home_z); }
    if (op == 40) { own_bundles(); }
    if (op == 41) { g_wet_until = 0; g_breath = 600; g_rate = 0; }
    if (op == 42) { g_done = load(51); g_hit = NONE; }
    if (op == 45) { tracen(f_add(load(51), load(52), load(53), load(54), load(55))); }
    if (op == 46) { g_set_hints = load(51); }
    if (op == 47) { g_set_view = load(51); }
    if (op == 72) {
        // one tick of mining with a forced pick (cell or -1) and the button; reports: broken?, mcell, mprog, mkind, crack stage, left-behind progress x2, need of the pick, no-dig cell
        let pc: i64 = load(51);
        g_face = 3; g_hit = pc < 0 ? NONE : (pc | (3 << 24));
        let m0: i64 = g_n_mined;
        mine_tick(load(52) != 0);
        tracen(g_n_mined - m0); tracen(cl_n(g_mcell)); tracen(g_mprog); tracen(g_mkind); tracen(crack_stage()); tracen(g_mo_p[0]); tracen(g_mo_p[1]); tracen(mine_need(mine_cell_id(pc < 0 ? NONE : pc))); tracen(cl_n(g_mno)); tracen(cl_n(mark_cell()));
        cl_dump(); return;
    }
    if (op == 74) { g_set_hand = load(51); }
    if (op == 75) { tracen(g_hd_ox); tracen(g_hd_oy); tracen(g_lab_t); tracen(g_hd_show); tracen(g_hd_dip); tracen(g_hd_sw); tracen(g_hd_k); tracen(g_hd_st); tracen(g_hd_lv); tracen(g_hd_tool); tracen(g_hd_push); tracen(g_hd_amp); tracen(g_mprog); }
    if (op == 76) { say(load(51)); }
    if (op == 77) { g_set_row = load(51); }
    if (op == 78) { load_settings(); tracen(g_set_hand); tracen(g_set_view); }
    if (op == 80) { g_lab_t = load(51); }
    if (op == 79) { g_msg_t = 0; }
    if (op == 73) { g_mcell = NONE; mine_forget(); g_hit = NONE; }
    if (op == 69) { gl_force = load(51); }
    if (op == 70) { g_set_light = load(51); }
    if (op == 62) { tracen(g_cairns); tracen(g_last); tracen(g_flame); tracen(g_won); tracen(g_drain); tracen(g_world); tracen(g_msg); tracen(g_last_hit); tracen(g_last_fails); tracen(g_banner_t); tracen(g_wet); tracen(g_wet_until); tracen(g_warm); tracen(g_sp_bad); tracen(g_light_viol); }
    if (op == 63) { g_cairns = load(51); if ((g_cairns & 1) != 0) { g_lit = 1; g_done = GOAL_ALL; } }
    if (op == 64) { g_world = load(51); }
    if (op == 65) { tracen(season()); tracen(g_sleet); tracen(g_ashfall); tracen(g_lake); tracen(g_crops_ripe); tracen(g_cp_k[0]); tracen(g_cp_t[0]); tracen(night_level()); tracen(g_msg); tracen(g_sow); }
    if (op == 67) { g_won = 1; g_won_t = 1; g_cairns = 31; }
    if (op == 68) { g_led_page = load(51); }
    if (op == 66) { g_face = 3; g_hit = cell(load(51), load(52), load(53)) | (g_world == 3 ? 0 : 3 << 24); tracen(sow_selected() ? 1 : 0); }
    if (op == 43) { open_bag(load(51)); }
    if (op == 83) { tracen(g_think_n); tracen(g_think_max); tracen(g_gap_max); tracen(c_count(false) + c_count(true)); g_think_max = 0; g_gap_max = 0; }
    if (op == 84) { g_think_all = load(51); }
    if (op == 88) { g_cr_next = g_time + 1000000; g_cr_next2 = g_time + 1000000; }
    if (op == 89) { for (let mut i: i64 = 0; i < NC; i += 1) { tracen(c_k[i] == 0 ? 0 - 1 : c_since[i]); tracen(d2p(i)); } tracen(g_think_max); tracen(g_gap_max); }
    if (op == 85) { for (let mut i: i64 = 0; i < NC; i += 1) { tracen(c_k[i]); tracen(c_x(i)); tracen(c_z(i)); tracen(c_st[i]); tracen(d2p(i)); } }
    if (op == 86) { tracen(g_lab_long); tracen(g_lab_t); tracen(g_sel); }
    if (op == 87) { for (let mut i: i64 = 0; i < NC; i += 1) { if (c_k[i] == load(51)) { c_flash[i] = 6; } } }
    if (op == 82) { g_mk_grp = load(51); g_bag = 1; g_bag_cur = 0; stations_scan(); build_order(); }
    if (op == 81) { tracen(g_mk_grp); tracen(g_norder); tracen(g_bag); tracen(g_bag_cur); tracen(goal_recipe()); for (let mut i: i64 = 0; i < g_norder; i += 1) { tracen(g_order[i]); } }
    if (op == 8) { tracen(vox_get(load(51), load(52), load(53))); tracen(top_cell(load(51), load(53), 46)); }
    if (op == 12 || op == 60) { if (op == 60) { cl_top(load(51)); } cl_dump(); return; }
    cl_inner();
    cl_check();
    cl_dump();
}
`;
// counts that only the tests ask for (they were functions of the game that nobody in it called: each one is compiled at every start). helpers(src): those a cart does not have itself
const HELPERS = `
fn marker_sx(step: i64) -> i64 { return marker_sx_to(goal_tx(step), goal_tz(step)); }
fn bundle_count() -> i64 {
    let mut n: i64 = 0;
    for (let mut b: i64 = 0; b < NBD; b += 1) { if (g_bd_on[b] != 0) { n += 1; } }
    return n;
}
fn bundle_total() -> i64 { let bd_n: i64[] = g_bd_n[..];
    let mut n: i64 = 0;
    for (let mut i: i64 = 0; i < NBD * 48; i += 1) { n += bd_n[i]; }
    return n;
}
fn items_flying() -> i64 {
    let mut n: i64 = 0;
    for (let mut i: i64 = 0; i < NITEM; i += 1) { if (g_it_id[i] != 0) { n += g_it_n[i]; } }
    return n;
}
fn heaps() -> i64 {
    let mut n: i64 = 0;
    for (let mut i: i64 = 0; i < NITEM; i += 1) { if (g_it_id[i] != 0) { n += 1; } }
    return n;
}
fn crates_total() -> i64 { let cr_n: i64[] = g_cr_n[..];
    let mut n: i64 = 0;
    for (let mut i: i64 = 0; i < NCR; i += 1) {
        if (g_cr_on[i] != 0) { for (let mut s: i64 = 0; s < 16; s += 1) { n += cr_n[i * 16 + s]; } }
    }
    return n;
}
fn ll_seen(x: i64, y: i64, z: i64, fx: i64, fy: i64, fz: i64) -> i64 {
    let mut n: i64 = 0;
    for (let mut k: i64 = 0; k < 9; k += 1) { if (ll_clear(x * 256 + 128, y * 256 + EYE, z * 256 + 128, (fx + (k % 3 - 1) * 2) * 256 + 128, (fy + (k / 3) * 5 + 1) * 256 + 128, (fz - 3) * 256 + 128)) { n += 1; } }
    return n;
}
`;
// the crates of one's own: those of the list, and, where the cart has them (package ll-stores), those that are things of the land
const OWN_CRATES = (src) => 'fn own_crates() -> i64 {\n    let mut n: i64 = 0;\n    for (let mut i: i64 = 0; i < NCR; i += 1) { if (g_cr_on[i] != 0) { n += 1; } }\n' + (src.includes('fn st_own(')
  ? '    if (g_world == 3) { let m: i64 = thing_near(g_px >> 8, g_pz >> 8, 300, K_CRATE); for (let mut i: i64 = 0; i < m; i += 1) { st_where(thing_nth(i)); if (st_find(0, ST_BD, st_hx, st_hy, st_hz) < 0) { n += 1; } } }\n' : '') + '    return n;\n}\n'
  // ... and where one's bundles lie: the places the game remembers (those of the land), then those of the list
  + (src.includes('fn st_own(') ? 'fn own_bundles() {\n    if (g_world == 3) { for (let mut i: i64 = 0; i < st_pn; i += 1) { tracen(st_px[i]); tracen(st_py[i]); tracen(st_pz[i]); } }\n    for (let mut i: i64 = 0; i < NBD; i += 1) {\n        let mut k: i64 = 0;\n        while (k < st_pn && (st_px[k] != g_bd_x[i] || st_py[k] != g_bd_y[i] || st_pz[k] != g_bd_z[i])) { k += 1; }\n        if (g_bd_on[i] == 1 && (g_world != 3 || k == st_pn)) { tracen(g_bd_x[i]); tracen(g_bd_y[i]); tracen(g_bd_z[i]); }\n    }\n}\n'
    : 'fn own_bundles() { for (let mut i: i64 = 0; i < NBD; i += 1) { if (g_bd_on[i] != 0) { tracen(g_bd_x[i]); tracen(g_bd_y[i]); tracen(g_bd_z[i]); } } }\n');
function helpers(src) { return HELPERS.split(/\n(?=fn )/).filter((f) => { const m = /^fn (\w+)\(/.exec(f); return m && !new RegExp('^fn ' + m[1] + '\\(', 'm').test(src); }).join('\n') + '\n'; }
function instrument(src, world) {
  const i = src.indexOf(HEAD);
  if (i < 0 || i !== src.lastIndexOf(HEAD)) throw new Error('cannot find a single "@on_tick fn tick() {" in the cart');
  if (!src.includes('global g_t0:')) return instrument(src + '\nglobal g_t0: i64 = 0;\n', world);      // (a cart from before the calendar)
  const w = world === undefined ? 0 : world;
  const GW = /global g_world: i64 = \d;/;
  if (!GW.test(src)) throw new Error('cannot find g_world');
  // GPU_PATH=1: every tick takes the code path of the shader renderer (gpu.ember: vox_view, the sun, the shades); a module with no graphics chip works the pixels out only when a picture is asked for
  let out = src.replace(GW, 'global g_world: i64 = ' + w + ';').replace(HEAD, 'fn cl_inner() {') + DRIVER + helpers(src) + OWN_CRATES(src);
  // (a hearth or a kiln that is lit: the game says at once that the entry was changed, use.ember light_fire; the older carts have no such word)
  if (src.includes('fn f_changed(')) out = out.replace('tracen(f_add(load(51), load(52), load(53), load(54), load(55)));', 'let i45: i64 = f_add(load(51), load(52), load(53), load(54), load(55)); if (i45 >= 0 && (load(51) == FK_HEARTH || load(51) == FK_KILN)) { f_changed(i45); } tracen(i45);');
  if (process.env.GPU_PATH && process.env.GPU_PATH !== '0') {
    if (!out.includes('global gl_force: i64 = 0;')) throw new Error('cannot find gl_force');
    out = out.replace('global gl_force: i64 = 0;', 'global gl_force: i64 = 1;');
  }
  return out;
}
const NDUMP = 37 + 28;
const DUMP_KEYS = ['viol', 'mode', 'px', 'py', 'pz', 'vy', 'ground', 'yaw16', 'pitch16', 'done', 'lit', 'loam', 'mined', 'placed', 'picked', 'flying', 'inv', 'sel', 'wet', 'gen', 'step', 'walked', 'jumps', 'banner', 'macts', 'pacts', 'mprog', 'time', 'svstate', 'havesave', 'svok', 'fln', 'lag', 'fall', 'vx', 'vz', 'sprint', 'warm', 'bank', 'where', 'rate', 'hostile', 'peace', 'deaths', 'bundles', 'crated', 'spbad', 'lightviol', 'blows', 'blowmin', 'sow', 'kills', 'made', 'found', 'used', 'bundled', 'day', 'hintseen', 'diff', 'stn', 'aimc', 'spn', 'heaps', 'wood', 'mprog2'];

// What the host keeps between runs of a cart: the two copies of each big-save slot (the files of the native host, the records of the
// web one). `torn` marks a copy that a kill left half written: it fails its check, as the host's CRC would show.
class BlobStore {
  constructor() { this.slots = Array.from({ length: 16 }, () => ({ a: null, b: null })); this.damaged = Array(16).fill(false); }
  best(slot) {
    const { a, b } = this.slots[slot];
    const ok = (c) => c && !c.torn;
    if (ok(a) && (!ok(b) || a.counter >= b.counter)) return a;
    if (ok(b)) return b;
    return null;
  }
  // the host's write: the older copy (a torn or missing one first)
  write(slot, counter, bytes, torn) {
    const sl = this.slots[slot];
    const ok = (c) => c && !c.torn;
    const target = !ok(sl.a) ? 'a' : (!ok(sl.b) ? 'b' : (sl.a.counter < sl.b.counter ? 'a' : 'b'));
    sl[target] = { counter, bytes: Uint8Array.from(bytes), torn: !!torn };
  }
}

class Sess {
  constructor(M) { this.M = M; this.other = []; this.units = 0; this.store = null; this.queue = []; this.delay = 1; this.rejected = false; }
  // the host's side of the big saves: hand the stored world over (after the cart is loaded), and after each tick take what the cart saved
  attach(store, delay) {
    this.store = store; this.delay = delay === undefined ? 1 : delay;
    for (let slot = 0; slot < 16; slot++) {
      const best = store.damaged[slot] ? null : store.best(slot);
      if (best) { this.M.HEAPU8.set(best.bytes, this.M._ec_blob_buffer(slot)); this.M._ec_blob_provide(slot, best.bytes.length, 2, best.counter); }
      else this.M._ec_blob_provide(slot, 0, store.damaged[slot] ? 4 : 0, 0);
    }
  }
  blobPoll() {
    const M = this.M;
    for (let slot = 0; slot < 16; slot++) {
      if (!M._ec_blob_pending(slot)) continue;
      const n = M._ec_blob_len(slot), ctr = M._ec_blob_counter(slot), p = M._ec_blob_data(slot);
      this.queue.push({ slot, ctr, bytes: M.HEAPU8.slice(p, p + n), left: this.slotDelay ? this.slotDelay(slot) : this.delay });
      M._ec_blob_taken(slot);
    }
    for (const q of this.queue.slice()) {
      if (--q.left > 0) continue;
      this.queue.splice(this.queue.indexOf(q), 1);
      if (this.store.damaged[q.slot] && q.bytes.length > 0) { M._ec_blob_done(q.slot, q.ctr, 0); continue; }   // a damaged world is never written over
      if (this.store.damaged[q.slot]) { this.store.damaged[q.slot] = false; this.store.slots[q.slot] = { a: null, b: null }; }   // the cart's own delete (length 0): both copies are replaced, as the hosts do
      if (this.store.refuse && this.store.refuse(q.slot)) { M._ec_blob_done(q.slot, q.ctr, 0); continue; }   // (a store that takes no block for a while: a test sets it)
      this.store.write(q.slot, q.ctr, q.bytes, false);
      if (this.store.landed) this.store.landed(q.slot);
      M._ec_blob_done(q.slot, q.ctr, 1);
    }
  }
  // the process is killed: writes that had begun are torn (a copy half written), the rest never happened
  kill(tearOne) {
    if (!this.store) return;
    for (const q of this.queue) if (tearOne) this.store.write(q.slot, q.ctr, q.bytes.slice(0, q.bytes.length >> 1), true);
    this.queue = [];
  }
  load(src, cold) {
    const b = enc.encode(require('./cart_text.cjs').fit(src)), p = this.M._ec_src_buffer(b.length);   // (with the driver the indented text may be over the limit)
    this.M.HEAPU8.set(b, p);
    const rc = this.M._ec_load(b.length, cold === undefined ? 1 : cold);
    return { rc, diag: this.M.UTF8ToString(this.M._ec_diag_ptr(), this.M._ec_diag_len()) };
  }
  start(src, seed, store) {
    this.M._ec_set_limits(1000000, 10000000, 256);
    this.M._ec_set_seed(seed === undefined ? 42 : seed);
    this.M._ec_log_clear();
    const r = this.load(src, 1);
    if (r.rc !== 0) throw new Error('load rc ' + r.rc + ' ' + r.diag);
    const errs = r.diag.split('\n').filter((x) => x && !x.startsWith('warn'));
    if (errs.length) throw new Error('diag records: ' + errs.join(' | '));
    if (store) this.attach(store);
    this.M._ec_log_clear();
  }
  setSlot(i, v) { this.M.HEAP32[(this.M._ec_saves() >> 2) + i] = v; }
  cmd(op, a, b, c, d, e) { this.setSlot(50, op); [a, b, c, d, e].forEach((v, i) => { if (v !== undefined) this.setSlot(51 + i, v); }); }
  // one tick; returns the state the driver dumped (an object) and keeps other log lines in this.other
  tick(mask, lx, ly, rx, ry) {
    const rc = this.M._ec_tick_ex(mask | 0, lx | 0, ly | 0, rx | 0, ry | 0);
    if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + this.M.UTF8ToString(this.M._ec_diag_ptr(), this.M._ec_diag_len()));
    this.units = this.M._ec_stat(1);
    if (this.store) this.blobPoll();
    const text = this.M.UTF8ToString(this.M._ec_log_ptr(), this.M._ec_log_len());
    this.M._ec_log_clear();
    const nums = [];
    for (const l of text.split('\n')) { if (!l) continue; if (/^-?\d+$/.test(l)) nums.push(+l); else this.other.push(l); }
    const o = {};
    if (nums.length >= NDUMP) { DUMP_KEYS.forEach((k, i) => { o[k] = nums[nums.length - NDUMP + i]; }); o.extra = nums.slice(0, nums.length - NDUMP); }
    return o;
  }
  fb() { const p = this.M._ec_framebuffer(); return this.M.HEAPU8.slice(p, p + 160 * 144); }
  palette() { const p = this.M._ec_palette_rgba(); return this.M.HEAPU8.slice(p, p + 64); }
  worldHash() { return this.M._ec_stat(17) >>> 0; }
}

function crc32(buf) {
  let c, crc = 0xffffffff;
  for (let n = 0; n < buf.length; n++) {
    c = (crc ^ buf[n]) & 0xff;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    crc = (crc >>> 8) ^ c;
  }
  return (crc ^ 0xffffffff) >>> 0;
}
// a PNG of an indexed 160 x 144 framebuffer, scaled by an integer factor (nearest neighbour)
function png(fb, pal, scale) {
  const w = 160 * scale, h = 144 * scale;
  const raw = Buffer.alloc((w * 3 + 1) * h);
  let o = 0;
  for (let y = 0; y < h; y++) {
    raw[o++] = 0;
    for (let x = 0; x < w; x++) {
      const c = fb[((y / scale) | 0) * 160 + ((x / scale) | 0)] & 15;
      raw[o++] = pal[c * 4]; raw[o++] = pal[c * 4 + 1]; raw[o++] = pal[c * 4 + 2];
    }
  }
  const chunk = (type, data) => {
    const len = Buffer.alloc(4); len.writeUInt32BE(data.length);
    const td = Buffer.concat([Buffer.from(type), data]);
    const crc = Buffer.alloc(4); crc.writeUInt32BE(crc32(td));
    return Buffer.concat([len, td, crc]);
  };
  const ihdr = Buffer.alloc(13); ihdr.writeUInt32BE(w, 0); ihdr.writeUInt32BE(h, 4); ihdr[8] = 8; ihdr[9] = 2;
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr), chunk('IDAT', zlib.deflateSync(raw, { level: 9 })), chunk('IEND', Buffer.alloc(0))]);
}

async function openModule(modPath) {
  const factory = require(path.resolve(modPath));
  return await factory();
}
// n bytes of the module's memory at the place a function gives: asked first, then read (the function may make the memory grow, and a view taken before it is gone then)
function peekBytes(M, fn, n) { const p = M[fn](); return M.HEAPU8.slice(p, p + n); }
function cartSource(repo) { return require('./cart_text.cjs').readCart('cairnlight', repo); }

// the waves of the water alone (gpu_water.ember, from `struct Wave` to water_waves) for a small cart that draws them, with what the game tells them beside the wind and the swell: no river, and nothing that lives on the water
// (a test that wants a river sets gl_rv and gl_wat; one that wants a ring, sleet or a wake sets gl_live and gl_r0 with gl_box, gl_rain or gl_bw); gl_noise and gl_spot are the game's.
// plain: rings, sleet and wake are taken out, for a shader that asks for the waves many times a pixel
function waterWaves(src, plain) {
  const i = src.indexOf('struct Wave {'), j = src.indexOf('\n}\n', src.indexOf('fn water_waves('));
  let w = src.slice(i, j + 3); if (plain) { const a = w.indexOf('    if (gl_live > 0'), b = w.indexOf('    let row = far'); if (a < 0 || b < a) throw new Error('the rings are not where they were'); w = w.slice(0, a) + w.slice(b); }
  const fn = (n) => { const a = src.indexOf('fn ' + n + '('), e = src.indexOf('\n', a); return a < 0 ? '' : src.slice(a, src[e - 1] === '}' ? e + 1 : src.indexOf('\n}\n', a) + 3); };
  const rings = [0, 1, 2, 3, 4, 5].map((n) => 'global gl_r' + n + ': Ring; ').join('');
  return 'struct Ring { x: f32; z: f32; r: f32; h: f32; } ' + rings + 'global gl_box: Ring;\nglobal gl_light: i64 = 0; global gl_wat: u8[256]; global gl_rv: i64 = 0; global gl_live: i64 = 0; global gl_rain: f32 = 0.0; global gl_bw: f32 = 0.0; global gl_bs: f32 = 0.0; global gl_bc: f32 = 1.0; global gl_bb: f32 = 0.0;\n'
    + fn('gl_noise') + fn('gl_spot') + w;
}

module.exports = { waterWaves, peekBytes, helpers, Sess, BlobStore, instrument, png, openModule, cartSource, DUMP_KEYS, NDUMP };
