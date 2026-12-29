// cairnlight_reader.cjs - what a player READS in CAIRNLIGHT, as text: a copy of the cart whose words and marks are written to the log beside being drawn (a test then asks what stood
// on the screen, not what a variable held). readable(src, every): the cart that reads its own screen every `every` ticks of play. parse(lines): the readings. ASCII only.
'use strict';
const HOOK = `
global zr_n: i64 = 0; global zr_on: i64 = 0; global zr_x: i64 = 0; global zr_y: i64 = 0; global zr_c: i64 = 0; global zr_b: u8[200]; global zr_l: i64 = 0;
fn zr_ch(c: i64) { if (zr_l < 199) { zr_b[zr_l] = c as u8; zr_l += 1; } }
fn zr_dg(v: i64) { if (v < 0) { zr_ch(45); zr_dg(0 - v); return; } if (v >= 10) { zr_dg(v / 10); } zr_ch(48 + v % 10); }
fn zr_nx(v: i64) { zr_ch(32); zr_dg(v); }
fn zr_end() { trace(zr_b[0..zr_l]); zr_l = 0; }
fn zc(x: i64, y: i64) { zr_x = x; zr_y = y; cursor(x, y); }
fn zk(c: i64) { zr_c = c; color(c); }
fn zr_seen(x: i64) -> bool { return x >= 0 && x < 160 && zr_y >= 0 && zr_y < 144 && zr_c != C_TEXT_SHADOW; }
fn zr_at(x: i64) { zr_ch(84); zr_nx(x); zr_nx(zr_y); zr_nx(zr_x); zr_ch(32); }          // where it begins, its row, where it ends
fn zt(s: u8[]) -> i64 { let x: i64 = zr_x; zr_x = text(s); if (zr_on != 0 && zr_seen(x)) { zr_at(x); for (let mut i: i64 = 0; i < s.len; i += 1) { zr_ch(s[i] as i64); } zr_end(); } return zr_x; }
fn zm(v: i64) -> i64 { let x: i64 = zr_x; zr_x = num(v); if (zr_on != 0 && zr_seen(x)) { zr_at(x); zr_dg(v); zr_end(); } return zr_x; }
fn marker_at(tx: i64, tz: i64, my: i64, c: i64) { if (zr_on != 0 && !is_none(tx)) { zr_ch(77); zr_nx(tx >> 8); zr_nx(tz >> 8); zr_nx(my); zr_nx(c); zr_end(); } marker_at0(tx, tz, my, c); }
fn zr_begin() {
    if (g_mode == M_PLAY || g_mode == M_DEAD) { zr_n += 1; }
    zr_on = (zr_n % ZR_EVERY == 0 && (g_mode == M_PLAY || g_mode == M_DEAD)) ? 1 : 0;
    if (zr_on == 0) { return; }
    zr_ch(82); zr_nx(zr_n); zr_nx(g_mode); zr_nx(g_px >> 8); zr_nx(g_py >> 8); zr_nx(g_pz >> 8); zr_nx(fi_n); zr_nx(fi_ps); zr_nx(g_pot); zr_nx(inv_count(B_STONE)); zr_nx(fi_g); zr_nx(night_level()); zr_nx(fi_ban_t); zr_nx(g_warm); zr_nx(fi_rv_n); zr_nx(g_yaw16); zr_end();
    if (g_world != 3) { return; }
    for (let mut i: i64 = 0; i < fi_n && i < 40; i += 1) { fire_bowl(fi_ex[i], fi_ez[i]); zr_ch(70); zr_nx(g_fb_x); zr_nx(g_fb_y); zr_nx(g_fb_z); zr_end(); }
    for (let mut i: i64 = 0; i < 3; i += 1) { home_hut(i); zr_ch(72); zr_nx(i); zr_nx(g_hh_x); zr_nx(g_hh_y); zr_nx(g_hh_z); zr_end(); }
}
`;
const HEAD = '@on_tick\nfn tick() {', MARK = 'fn marker_at(';
function readable(src, every) {
  if (src.split(HEAD).length !== 2 || src.split(MARK).length !== 2) throw new Error('the reader does not know this cart');
  const out = src.replace(/(?<![\w.])text\(/g, 'zt(').replace(/(?<![\w.])num\(/g, 'zm(').replace(/(?<![\w.])cursor\(/g, 'zc(').replace(/(?<![\w.])color\(/g, 'zk(').replace(MARK, 'fn marker_at0(');
  return out.replace(HEAD, HOOK.split('ZR_EVERY').join(String(every)) + HEAD + '\n    zr_begin();');
}
const FACTS = ['t', 'mode', 'x', 'y', 'z', 'n', 'ps', 'pot', 'stones', 'g', 'night', 'ban', 'warm', 'rv', 'yaw'];
// lines of the log -> readings: { t, ..., fires: [{x, y, z}], huts, marks: [{x, z, row, c}], lines: [{y, s, e}] (one a row, left to right; e: where it ends), goal: [first line, second line] (the Long Land's stand under its strip), all: every word on the screen }
function parse(log) {
  const out = []; let r = null;
  for (const l of log) {
    const k = l[0], a = l.slice(2).split(' ');
    if (k === 'R' && a.length === FACTS.length) { r = { fires: [], huts: [], marks: [], items: [] }; FACTS.forEach((f, i) => { r[f] = +a[i]; }); out.push(r); continue; }
    if (!r) continue;
    if (k === 'F') r.fires.push({ x: +a[0], y: +a[1], z: +a[2] });
    else if (k === 'H') r.huts.push({ i: +a[0], x: +a[1], y: +a[2], z: +a[3] });
    else if (k === 'M') r.marks.push({ x: +a[0], z: +a[1], row: +a[2], c: +a[3] });
    else if (k === 'T') r.items.push({ x: +a[0], y: +a[1], e: +a[2], s: a.slice(3).join(' ') });
  }
  for (const q of out) {
    const rows = new Map(); for (const i of q.items) { const e = rows.get(i.y) || []; if (!e.some((p) => p.x === i.x && p.s === i.s)) e.push(i); rows.set(i.y, e); }
    q.lines = [...rows.entries()].sort((a, b) => a[0] - b[0]).map(([y, e]) => ({ y, s: e.sort((a, b) => a.x - b.x).map((i, k) => (k && i.x > e[k - 1].e + 2 ? '  ' : '') + i.s).join(''), e: Math.max(...e.map((i) => i.e)) }));
    q.goal = (rows.has(7) ? [7, 16] : [2, 11]).map((y) => (q.lines.find((l) => l.y === y) || { s: '' }).s); q.all = q.lines.map((l) => l.s).join(' / ');
  }
  return out;
}
module.exports = { readable, parse };
