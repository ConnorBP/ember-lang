// cairnlight_land_lib.cjs - a session for cairnlight_land_test.cjs: a small cart made of the real files of the Long Land's rule (long_blocks, long_land and the files
// it imports), the block names of looks.ember, mathx.ember and a driver, run in a real Ember Pocket module (wasm or wasm2js in node). The land is made by the console's own
// @land path: the driver only moves the camera and reads blocks (op 1, 6, 7, 10, 12). Op 2 calls the rule directly (its units; a piece it writes outside of itself is not
// clipped there, so nothing but the units is read from that). `mut(text, name)` may return changed text for a file (the controls of the test). ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');

const DRIVER = String.raw`
@entry
fn dr_start() {
    palette(r"""
        10141f:NIGHT 5f9fd0:SKY d3e3ea:HAZE 9fbdd2:FAR
        2a6468:MOSS 63b39a:MEADOW b5654a:CLAY e5cf93:SAND
        525a70:CLIFF a39b8f:ROCK f2f7ff:SNOW 24608f:DEEP
        49aec4:SHALLOW fff0b0:SUN d8453a:POPPY d9a441:OCHRE
    """);
    vox_endless(1);
}
global dr_x: i64 = 0; global dr_z: i64 = 0; global dr_sink: i64 = 0;
fn dr_piece_hash(x0: i64, z0: i64) -> i64 {
    let mut h: i64 = 7;
    for (let mut x: i64 = x0; x < x0 + 16; x += 1) { for (let mut z: i64 = z0; z < z0 + 16; z += 1) { for (let mut y: i64 = 0; y < 64; y += 1) { h = (h * 31 + vox_get(x, y, z) + 1) & 0xFFFFFFF; } } }
    return h;
}
fn dr_count(x0: i64, y0: i64, z0: i64, x1: i64, y1: i64, z1: i64, id: i64) -> i64 {
    let mut n: i64 = 0;
    for (let mut x: i64 = x0; x <= x1; x += 1) { for (let mut z: i64 = z0; z <= z1; z += 1) { for (let mut y: i64 = y0; y <= y1; y += 1) { if (vox_get(x, y, z) == id) { n += 1; } } } }
    return n;
}
fn dr_ball(cx: i64, cy: i64, cz: i64, r: i64, id: i64) -> i64 {
    let mut n: i64 = 0;
    for (let mut x: i64 = cx - r; x <= cx + r; x += 1) { for (let mut z: i64 = cz - r; z <= cz + r; z += 1) { for (let mut y: i64 = max(cy - r, 0); y <= min(cy + r, 63); y += 1) {
        let d: i64 = (x - cx) * (x - cx) + (y - cy) * (y - cy) + (z - cz) * (z - cz);
        if (d <= r * r && vox_get(x, y, z) == id) { n += 1; }
    } } }
    return n;
}
fn dr_road(ax: i64, az: i64, k: i64, t0: i64, t1: i64) {
    tracen(road_at(ax, az, k, 0));
    for (let mut t: i64 = t0; t <= t1; t += 1) { road_at(ax, az, k, t); tracen(g_rd_x); tracen(g_rd_z); tracen(vox_get(g_rd_x, LL_SEA, g_rd_z)); tracen(vox_get(g_rd_x, LL_SEA + 2, g_rd_z)); }
}
fn dr_roadt(ax: i64, az: i64, k: i64, t0: i64, t1: i64) {          // for each t: the middle of the road and the rule's ground there
    for (let mut t: i64 = t0; t <= t1; t += 1) { road_at(ax, az, k, t); tracen(g_rd_x); tracen(g_rd_z); tracen(0); tracen(t); tracen(ll_ground(g_rd_x, g_rd_z)); }
    tracen(ll_bs_g0); tracen(ll_bs_g1);
}
fn dr_cm(x0: i64, z0: i64) {          // the piece's cave mouth, if it has one: 1, the free floor cell and the way in; else 0
    let ok: bool = cave_mouth(x0, z0); ll_q_px = 1 << 40;
    tracen(ok ? 1 : 0); tracen(g_cm_x); tracen(g_cm_y); tracen(g_cm_z); tracen(g_cm_dx); tracen(g_cm_dz);
}
fn dr_smoke(mx: i64, mz: i64) -> i64 {          // how many of the four neighbours' smokes (60 blocks over their bowls) are in sight from this march's bowl: the ground along the line stays under it
    let ax: i64 = march_x(mx, mz); let az: i64 = march_z(mx, mz); let ay: i64 = ll_fire_y(march_kind(mx, mz), ax, az) + LL_BOWL;
    let mut seen: i64 = 0;
    for (let mut k: i64 = 0; k < 4; k += 1) {
        let nx: i64 = mx + (k == 0 ? 1 : (k == 1 ? 0 - 1 : 0)); let nz: i64 = mz + (k == 2 ? 1 : (k == 3 ? 0 - 1 : 0));
        let bx: i64 = march_x(nx, nz); let bz: i64 = march_z(nx, nz); let by: i64 = ll_fire_y(march_kind(nx, nz), bx, bz) + LL_BOWL + 60;
        let n: i64 = 40; let mut clear: bool = true;
        for (let mut i: i64 = 1; i < n; i += 1) { let x: i64 = ax + (bx - ax) * i / n; let z: i64 = az + (bz - az) * i / n; let y: i64 = ay + (by - ay) * i / n; if (ll_ground(x, z) > y) { clear = false; } }
        if (clear) { seen += 1; }
    }
    ll_q_px = 1 << 40;
    return seen;
}
fn dr_surf(x0: i64, z0: i64) {          // columns (every 3rd) of a lot whose block at ll_ground - 1 is not solid or whose block above is not air, as (count, off by one, off by more)
    let mut n: i64 = 0; let mut bad: i64 = 0; let mut far: i64 = 0;
    for (let mut x: i64 = x0; x < x0 + 64; x += 3) { for (let mut z: i64 = z0; z < z0 + 64; z += 3) {
        let h: i64 = ll_ground(x, z); n += 1;
        if (h > LL_SEA + 1) { if (vox_get(x, h - 1, z) == 0 || vox_get(x, h, z) != 0 && vox_get(x, h + 1, z) != 0) { bad += 1; let mut y: i64 = h + 12; while (y > 0 && vox_get(x, y, z) == 0) { y -= 1; } if (abs(y + 1 - h) > 1) { far += 1; } } }
    } }
    ll_q_px = 1 << 40;
    tracen(n); tracen(bad); tracen(far);
}
fn dr_vroad(mx: i64, mz: i64) -> i64 {          // -1: the march has no village; else the places of its road to the east fire (3 wide) that lie in a house of its village
    if (!village_at(mx, mz)) { return 0 - 1; }
    let l: i64 = road_at(mx, mz, 0, 0); let mut n: i64 = 0;
    for (let mut t: i64 = 0; t <= min(l, 160); t += 1) { road_at(mx, mz, 0, t); for (let mut s: i64 = 0 - 1; s <= 1; s += 1) { if (ll_lot(g_vp_x, g_vp_z, g_rd_x + s, g_rd_z) >= 0 || ll_lot(g_vp_x, g_vp_z, g_rd_x, g_rd_z + s) >= 0) { n += 1; } } }
    return n;
}
// water, and the ice of a lake, whose side or bed is open: a cell beside or under it that is free or holds a plant (op 32: how many cells of water, how many open, the first open one)
fn dr_free(v: i64) -> bool { return v == 0 || v == B_REEDS || v == B_ASHROOT || v == B_CELLARCAP || v == B_RIMEKALE || v == B_RUSH; }
fn dr_opens(x: i64, y: i64, z: i64) -> bool { return dr_free(vox_get(x + 1, y, z)) || dr_free(vox_get(x - 1, y, z)) || dr_free(vox_get(x, y, z + 1)) || dr_free(vox_get(x, y, z - 1)) || dr_free(vox_get(x, y - 1, z)); }
fn dr_dry_ice(x: i64, z: i64) -> bool {          // the ice of rule 2 that lies on no lake: a mouth with mist (its rim, its hall) and the frozen ship
    let s: i64 = lq_site(fdiv(x, 64), fdiv(z, 64)); return (lq_k[s] == LQ_MIST || lq_k[s] == 15) && x >= lq_x0[s] && x <= lq_x1[s] && z >= lq_z0[s] && z <= lq_z1[s];
}
fn dr_wet(x0: i64, z0: i64, x1: i64, z1: i64) {
    let mut n: i64 = 0; let mut bad: i64 = 0; let mut bx: i64 = 0; let mut by: i64 = 0; let mut bz: i64 = 0; let mut un: i64 = 0;
    for (let mut x: i64 = x0; x <= x1; x += 1) { for (let mut z: i64 = z0; z <= z1; z += 1) {
        if (vox_get(x, 0, z) <= 0) { un += 1; }
        for (let mut y: i64 = 3; y < 62; y += 1) { let v: i64 = vox_get(x, y, z); if (v == B_WATER || (v == B_ICE && !dr_dry_ice(x, z))) { n += 1; if (dr_opens(x, y, z)) { if (bad == 0) { bx = x; by = y; bz = z; } bad += 1; } } }
    } }
    tracen(n); tracen(bad); tracen(bx); tracen(by); tracen(bz); tracen(un);
}
fn dr_high(x0: i64, z0: i64) {          // what the console takes for its far map where the land is made: the highest block of the cell of 4 x 4, plants left out (op 33: the first free cell over it, the block)
    let mut h: i64 = 0; let mut id: i64 = 0;
    for (let mut x: i64 = x0; x < x0 + 4; x += 1) { for (let mut z: i64 = z0; z < z0 + 4; z += 1) { let mut y: i64 = 63; while (y >= h) { let v: i64 = vox_get(x, y, z); if (!dr_free(v)) { h = y + 1; id = v; } y -= 1; } } }
    tracen(h); tracen(id);
}
fn dr_api(k: i64, a: i64, b: i64) {
    if (k == 0) { g_ll_seed = a; }
    if (k == 1) { march_at(a, b); tracen(g_ma_x); tracen(g_ma_z); }
    if (k == 2) { fire_bowl(a, b); tracen(g_fb_x); tracen(g_fb_y); tracen(g_fb_z); }
    if (k == 3) { tracen(village_at(a, b) ? 1 : 0); tracen(g_vp_x); tracen(g_vp_y); tracen(g_vp_z); }
    if (k == 4) { fire_vent(a, b); tracen(g_fv_x); tracen(g_fv_y); tracen(g_fv_z); }
    if (k == 5) { home_hut(a); tracen(g_hh_x); tracen(g_hh_y); tracen(g_hh_z); }
    if (k == 6) { g_ll_cap = a; }
}
@on_tick
fn tick() {
    let op: i64 = load(50); if (op != 0) { save(50, 0); }
    if (op == 0 || op == 1) {
        if (op == 1) { dr_x = load(51); dr_z = load(52); }
        vox_cam(dr_x * 256, 40 * 256, dr_z * 256); vox_look(0, 0, 20, 0);
        if (op == 1) { tracen(vox_ready()); }
    }
    if (op == 2) { ll_land(load(51), load(52), 2); }
    if (op == 3) { tracen(ll_far(load(51), load(52), 2)); }
    if (op == 4) { let mx: i64 = load(51); let mz: i64 = load(52); tracen(march_kind(mx, mz)); tracen(march_x(mx, mz)); tracen(march_z(mx, mz)); tracen(is_great(mx, mz) ? 1 : 0); tracen(ll_fire_y(march_kind(mx, mz), march_x(mx, mz), march_z(mx, mz))); }
    if (op == 5) { tracen(ll_ground(load(51), load(52))); tracen(ll_o_b); tracen(ll_t_ax[ll_o_i]); tracen(ll_t_az[ll_o_i]); tracen(ll_t_x[ll_o_i]); tracen(ll_t_z[ll_o_i]); }
    if (op == 6) { tracen(dr_piece_hash(load(51), load(52))); }
    if (op == 7) { tracen(vox_get(load(51), load(52), load(53))); }
    if (op == 8) { tracen(dr_count(load(51), load(52), load(53), load(54), load(55), load(56), load(57))); }
    if (op == 9) { dr_api(load(51), load(52), load(53)); }
    if (op == 15) { dr_cm(load(51), load(52)); }
    if (op == 16) { dr_surf(load(51), load(52)); }
    if (op == 17) { let x0: i64 = load(51); let z0: i64 = load(52); ll_gather(x0, z0); let mut s: i64 = 0; for (let mut x: i64 = x0; x < x0 + 16; x += 1) { for (let mut z: i64 = z0; z < z0 + 16; z += 1) { s += ll_ground_plain(x, z); } } tracen(s); }
    if (op == 18) { let x0: i64 = load(51); let z0: i64 = load(52); let mut s: i64 = 0; for (let mut x: i64 = x0; x < x0 + 16; x += 1) { for (let mut z: i64 = z0; z < z0 + 16; z += 1) { s += hills(3, 5, x, z); } } tracen(s); }
    if (op == 19) { let x0: i64 = load(51); let z0: i64 = load(52); let mut s: i64 = 0; for (let mut x: i64 = x0; x < x0 + 16; x += 1) { for (let mut z: i64 = z0; z < z0 + 16; z += 1) { s += x + z; } } tracen(s); }
    if (op == 20) { let x0: i64 = load(51); let z0: i64 = load(52); let mut s: i64 = 0; for (let mut x: i64 = x0; x < x0 + 16; x += 1) { for (let mut z: i64 = z0; z < z0 + 16; z += 1) { s += ll_hills(3, 5, x, z, 9); } } tracen(s); }
    if (op == 21) { let x0: i64 = load(51); let z0: i64 = load(52); let mut s: i64 = 0; for (let mut x: i64 = x0; x < x0 + 16; x += 1) { for (let mut z: i64 = z0; z < z0 + 16; z += 1) { s += ll_h_low(0, x, z); } } tracen(s); }
    if (op == 22) { let x0: i64 = load(51); let z0: i64 = load(52); let mut s: i64 = 0; for (let mut x: i64 = x0; x < x0 + 16; x += 1) { for (let mut z: i64 = z0; z < z0 + 16; z += 1) { s += ll_land_h(0, x, z, 90); } } tracen(s); }
    if (op == 23) { let x0: i64 = load(51); let z0: i64 = load(52); let mut s: i64 = 0; for (let mut x: i64 = x0; x < x0 + 16; x += 1) { for (let mut z: i64 = z0; z < z0 + 16; z += 1) { s += ll_top(0, 20, x, z); } } tracen(s); }
    if (op == 24) { let b: i64 = load(51); let x0: i64 = load(52); let z0: i64 = load(53); let mut s: i64 = 0; for (let mut x: i64 = x0; x < x0 + 16; x += 1) { for (let mut z: i64 = z0; z < z0 + 16; z += 1) { s += ll_land_h(b, x, z, 90); } } tracen(s); }
    if (op == 26) { tracen(ll_q_px); tracen(ll_q_pz); tracen(ll_q_s); tracen(ll_t_mx); tracen(ll_t_mz); tracen(ll_t_s); tracen(ll_q_n); }
    if (op == 27) { let x0: i64 = load(51); let z0: i64 = load(52); let mut s: i64 = 0; for (let mut i: i64 = 0; i < 4; i += 1) { for (let mut j: i64 = 0; j < 4; j += 1) { s += ll_far(x0 + i * 4, z0 + j * 4, 2); } } tracen(s); }
    if (op == 28) { let x0: i64 = load(51); let z0: i64 = load(52); let mut s: i64 = 0; for (let mut i: i64 = 0; i < 4; i += 1) { for (let mut j: i64 = 0; j < 4; j += 1) { s += x0 + i * 4 + z0 + j; } } tracen(s); }
    if (op == 29) { tracen(dr_smoke(load(51), load(52))); }
    if (op == 30) { tracen(river_between(load(51), load(52), load(53), load(54)) ? 1 : 0); }
    if (op == 31) { tracen(dr_vroad(load(51), load(52))); }
    if (op == 32) { dr_wet(load(51), load(52), load(53), load(54)); }
    if (op == 33) { dr_high(load(51), load(52)); }
    if (op == 11) { ll_plot(load(51), load(52)); tracen(ll_l_k); tracen(ll_l_x); tracen(ll_l_y); tracen(ll_l_z); }
    if (op == 12) { tracen(dr_ball(load(51), load(52), load(53), load(54), load(55))); }
    if (op == 13) { dr_road(load(51), load(52), load(53), load(54), load(55)); }
    if (op == 14) { dr_roadt(load(51), load(52), load(53), load(54), load(55)); }
    if (op == 40) { let s: i64 = lq_site(load(51), load(52)); ll_q_px = 1 << 40; tracen(lq_k[s]); tracen(lq_x[s]); tracen(lq_y[s]); tracen(lq_z[s]); tracen(lq_dx[s]); tracen(lq_dz[s]); tracen(lq_b[s]); tracen(lq_h[s]); tracen(lq_a[s]); tracen(lq_c[s]); tracen(lq_e[s]); tracen(lq_x0[s]); tracen(lq_z0[s]); tracen(lq_x1[s]); tracen(lq_z1[s]); }
    if (op == 42) { for (let mut x: i64 = load(51); x <= load(54); x += 1) { for (let mut z: i64 = load(53); z <= load(56); z += 1) { for (let mut y: i64 = load(52); y <= load(55); y += 1) { tracen(vox_get(x, y, z)); } } } }
    if (op == 43) { let x0: i64 = load(51); let z0: i64 = load(52); let mut h: i64 = 7;
        for (let mut x: i64 = x0; x < x0 + 16; x += 1) { for (let mut z: i64 = z0; z < z0 + 16; z += 1) { if (x < load(53) || x > load(55) || z < load(54) || z > load(56)) { for (let mut y: i64 = 0; y < 64; y += 1) { h = (h * 31 + vox_get(x, y, z) + 1) & 0xFFFFFFF; } } } }
        tracen(h); }
    if (op == 44) { tracen(vox_light(load(51), load(52), load(53))); }
    if (op == 10) { for (let mut y: i64 = 0; y < 64; y += 1) { tracen(vox_get(load(51), y, load(52))); } }
}
@shader
fn dr_view(x: f32, y: f32) -> i64 { return 1; }
`;

function loadFiles(repo, mut) {
  const dir = path.join(repo, 'console', 'carts', 'cairnlight');
  const rd = (n) => fs.readFileSync(path.join(dir, n), 'utf8');
  const consts = rd('looks.ember').split('\n').filter((l) => /^const BF?_[A-Z_0-9]+: i64 = \d+;/.test(l)).join('\n') + '\n'
    + 'global g_world: i64 = 3; global g_face: i64 = 0; global g_hit: i64 = 0;\n';          // (what mathx.ember asks of the game's state.ember)
  const files = { 'consts.ember': consts, 'driver.ember': DRIVER + '\n', 'mathx.ember': rd('mathx.ember') };
  for (const n of fs.readdirSync(dir)) if (/^long_(blocks|land|api|places|stands|roads|fill|water|towers|caves|village|far)[a-z0-9_]*\.ember$/.test(n)) files[n] = rd(n);
  if (mut) for (const n of Object.keys(files)) { const m = mut(files[n], n); if (m !== undefined) files[n] = m; }
  files['main.ember'] = 'import "consts.ember";\nimport "mathx.ember";\nimport "long_blocks.ember";\nimport "long_land.ember";\nimport "driver.ember";\n';
  return files;
}
function cartText(repo, mut) {
  const Bundle = require(path.join(repo, 'web', 'console', 'cart_bundle.js'));
  const b = Bundle.bundle({ files: loadFiles(repo, mut), entry: 'main.ember' });
  if (b.rows.length) throw new Error('bundle: ' + JSON.stringify(b.rows));
  return b.text;
}

// a session: s.op(n, a, b, ...) runs one tick of the driver and returns the numbers it traced; s.other are the lines of the log that are not numbers (the cart must make none)
async function session(repo, modPath, mut, seed) {
  const M = await require(path.resolve(modPath))();
  M._ec_set_limits(400000000, 10000000, 256); M._ec_set_seed(1); M._ec_log_clear();
  const b = new TextEncoder().encode(cartText(repo, mut));
  M.HEAPU8.set(b, M._ec_src_buffer(b.length));
  const rc = M._ec_load(b.length, 1);
  const diag = M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len());
  if (rc !== 0) throw new Error('the test cart does not load: ' + diag);
  M._ec_log_clear();
  const s = { M, other: [], units: 0, base: 0, ticks: 0 };
  const setSlot = (i, v) => { M.HEAP32[(M._ec_saves() >> 2) + i] = v; };
  s.op = (op, ...a) => {
    setSlot(50, op); a.forEach((v, i) => setSlot(51 + i, v | 0));
    const r = M._ec_tick_ex(0, 0, 0, 0, 0);
    if (r !== 0) throw new Error('tick rc ' + r + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
    s.units = M._ec_stat(1); s.ticks++;
    const t = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len()); M._ec_log_clear();
    const nums = [];
    for (const l of t.split('\n')) { if (!l) continue; if (/^-?\d+$/.test(l)) nums.push(+l); else s.other.push(l); }
    return nums;
  };
  s.seed = (v) => s.op(9, 0, v);
  s.cap = (v) => s.op(9, 6, v);          // the newest rule the cart makes: 1 gives the land of rule 1 for every piece
  s.site = (lx, lz) => { const r = s.op(40, lx, lz); return { k: r[0], x: r[1], y: r[2], z: r[3], dx: r[4], dz: r[5], b: r[6], h: r[7], a: r[8], c: r[9], e: r[10], x0: r[11], z0: r[12], x1: r[13], z1: r[14] }; };
  s.box = (x0, y0, z0, x1, y1, z1) => {          // the blocks of a box, x then z then y (one number each); the log holds about 4000 numbers, so it is read in slices
    const ny = y1 - y0 + 1, nz = z1 - z0 + 1, out = [];
    const px = nz * ny <= 3500 ? Math.floor(3500 / (nz * ny)) : 1, pz = nz * ny <= 3500 ? nz : Math.max(1, Math.floor(3500 / ny));
    for (let x = x0; x <= x1; x += px) for (let z = z0; z <= z1; z += pz) out.push(...s.op(42, x, y0, z, Math.min(x1, x + px - 1), y1, Math.min(z1, z + pz - 1)));
    return out;
  };
  s.hashEx = (x0, z0, bx0, bz0, bx1, bz1) => s.op(43, x0, z0, bx0, bz0, bx1, bz1)[0];          // the hash of a piece without the columns of a box
  s.light = (x, y, z) => s.op(44, x, y, z)[0];
  // the camera to (x, z) and ticks until the land round it is made (vox_ready 64 or more); returns the ticks it took
  s.settle = (x, z, want) => {
    let n = 0;
    for (; n < 4000; n++) { const r = s.op(1, x, z); if (r[0] >= (want || 64)) break; }
    if (n >= 4000) throw new Error('the land at ' + x + ',' + z + ' was not made in 4000 ticks');
    return n;
  };
  s.measureBase = () => { for (let i = 0; i < 3; i++) s.op(0); s.op(0); s.base = s.units; };
  if (seed !== undefined) s.seed(seed);
  s.op(1, 160, 160);
  s.measureBase();
  return s;
}
module.exports = { session, cartText, loadFiles };
