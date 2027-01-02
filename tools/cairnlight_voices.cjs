#!/usr/bin/env node
// cairnlight_voices.cjs --render BIN --out DIR [--cart FILE] [--module FILE] [--only NAME,NAME] [--quality 0|1]
// What one hears in THE LONG LAND (plan_LONG_LAND.md, package ll-voices), as files for an ear: the game itself runs in the web module, stands in each of the eight lands by day (30 s) and by night (15 s),
// beside a village that is awake and in a cave, and is carried through all eight lands in two minutes. What it asks the console to play goes through the native synth with its filters
// (BIN: the CMake target pocket_audio_render). Each file is exactly as loud as the console plays it at volume 7. Beside each NAME.wav a NAME.png: its loudness over time, and that of the land's sounds without the music.
// NUMBERS.txt: peak, loudness (ITU-R BS.1770, integrated, and the loudest 0.4 s), notes that were pushed out while they sounded, and clicks. A click is a stroke of high sound (over 12 kHz) shorter than 3 ms that
// stands 3 times over all else within 40 ms. The controls: the same file with twenty jumps in it, and how high they must be until sixteen are found: in the sounds of the land (wind is noise) 0.03 of full scale, or the file fails.
// Under the music the same look finds only gross ones, for its own waves have edges; there the synth itself counts the notes that were pushed out while they sounded (the one way to an edge it has), and sixteen
// notes too many must be counted. ASCII only. Needs chromium (HS) for the pictures.
'use strict';
const fs = require('fs'), path = require('path'), cp = require('child_process');
const REPO = path.resolve(__dirname, '..'), T = path.join(REPO, 'console', 'tests');
const L = require(path.join(T, 'cairnlight_lib.cjs')), { Bot, Host } = require(path.join(T, 'cairnlight_bot.cjs'));
const LANDS = ['meadows', 'emberwood', 'fens', 'teeth', 'rime', 'sands', 'kettles', 'cinderlands'], SR = 48000;
const OPS = `
    if (op == 700) { let k: i64 = load(51); let mut bd: i64 = 1 << 50; for (let mut a: i64 = 0 - 12; a <= 12; a += 1) { for (let mut b: i64 = 0 - 12; b <= 12; b += 1) { if (march_kind(a, b) == k && abs(a) + abs(b) > 1) { let d: i64 = a * a + b * b; if (d < bd) { bd = d; save(51, a); save(52, b); } } } } tracen(load(51)); tracen(load(52)); }
    if (op == 701) { g_time = load(51) + g_t0 + DAY_LEN * 2; g_wnext = g_time + 60; }
    if (op == 702) { g_fall = 0; g_px = load(51); g_pz = load(52); g_py = (max(ll_ground(g_px >> 8, g_pz >> 8), LL_SEA + 1) + load(53)) * 256; g_vx = 0; g_vy = 0; g_vz = 0; player_place(); g_warm = 600; }
    if (op == 703) { tracen(vo_k); tracen(vo_f); tracen(fi_land_here()); tracen(music_pos()); tracen(vo_low ? 1 : 0); tracen(g_under); tracen(vo_dep ? 1 : 0); tracen(vo_rd); tracen(g_gale); tracen(g_sleet); }
    if (op == 704) { let mx: i64 = load(51); let mz: i64 = load(52); tracen(village_at(mx, mz) ? 1 : 0); tracen(g_vp_x); tracen(g_vp_y); tracen(g_vp_z); tracen(fw_on); tracen(fw_ws); }
    if (op == 705) { for (let mut i: i64 = 0; i < NC; i += 1) { if (c_k[i] > 9) { tracen(i); tracen(c_k[i]); tracen(c_x(i)); tracen(c_y(i)); tracen(c_z(i)); tracen(c_st[i]); tracen(c_t[i]); } } }
    if (op == 706) { g_diff = 0; g_warm = 600; g_hint_seen = (1 << 62) - 1; g_hint_now = 0 - 1; g_hint_q = 0; }
`;

// ---- the game ----
async function begin(cart, module, seed, ops) {
  const M = await L.openModule(module), b = new Bot(M, new Host(), { LL_BOWL: 12 });
  await b.boot(cart, { seed: seed || 42, ops: OPS + (ops || '') }); await b.toTitle(); await b.press(4, 5); await b.cmd(706); return b;
}
async function place(b, x, z, up) { for (let i = 0; i < 600; i++) { await b.cmd(120, x, 60, z, 0, 0); if (i > 4 && b.M._ec_vox_info(9) >= 64) break; } const y = (await b.cmd(121, x, z))[2]; await b.cmd(120, x, y + 1 + (up || 0), z, 0, 0); return { x, y: y + 1, z }; }
async function toLand(b, k, dx, dz) { const e = await b.cmd(700, k), w = await b.bowl(e[0], e[1]); return Object.assign(await place(b, w.x + (dx === undefined ? 46 : dx), w.z + (dz === undefined ? 34 : dz)), { bowl: w }); }
// the records of one tick, as pocket_audio_render and the test read them
function drain(M, t, ev, fl) {
  const n = M._ec_audio_count(); if (n <= 0) return [];
  const p = M._ec_audio_ptr() >> 2, mf = Math.min(M._ec_audio_music(), n), row = [t, t, mf], cart = [];
  for (let i = 0; i < n * 5; i++) row.push(M.HEAP32[p + i]);
  for (let i = 0; i < mf; i++) cart.push(row.slice(3 + i * 5, 8 + i * 5));
  const f = M._ec_audio_filters() >> 2; if (ev) { ev.push(row); fl[t] = Array.from(M.HEAP32.subarray(f, f + 24)); }
  return cart;
}
const HOUR = { day: 9000, night: 32000 };
async function stay(b, seconds, warm) { const ev = [], fl = {}; await b.idle(warm === undefined ? 900 : warm); for (let t = 1; t <= seconds * 60; t++) { if (t % 600 === 1) await b.cmd(706); else await b.raw(0); drain(b.M, t, ev, fl); } return { ticks: seconds * 60, events: ev, filters: fl }; }
async function scene(name, cart, module) {
  const b = await begin(cart, module);
  const m = /^\d+_([a-z]+)_(day|night)$/.exec(name);
  if (m && LANDS.includes(m[1])) { await toLand(b, LANDS.indexOf(m[1])); await b.cmd(701, HOUR[m[2]]); return stay(b, m[2] === 'day' ? 30 : 15); }
  if (name === '10_village') {          // home's fire burns, and one stands on the square when the Wicks are awake
    await b.cmd(147, 0, 0); const v = await b.cmd(704, 0, 0); await b.cmd(701, HOUR.day); await place(b, v[1] + 3, v[3] + 3); await b.idle(2400); const e = await b.cmd(704, 0, 0); if (e[5] !== 2) console.log('  the village does not wake: ' + e); return stay(b, 30, 60);
  }
  if (name === '11_cave') {             // a shaft of 14 blocks and a hole at its foot, closed above
    const at = await toLand(b, 3); await b.cmd(701, HOUR.day); const y = at.y - 14; await b.cmd(99, at.x - 3, y, at.z - 3, 7, 0, 4, 7); await b.cmd(99, at.x - 3, y, at.z - 3, 7, 0); await place(b, at.x, at.z); await b.cmd(57, 0); await b.cmd(120, at.x, y, at.z, 0, 0); return stay(b, 30, 700);
  }
  // all eight lands in two minutes: nearest neighbour after nearest neighbour; eleven seconds at a walk in each, four from one to the next
  const pts = []; for (let k = 0; k < 8; k++) { const e = await b.cmd(700, k); const w = await b.bowl(e[0], e[1]); pts.push({ k, x: w.x + 46, z: w.z + 34 }); }
  const way = [pts.shift()]; while (pts.length) { const a = way[way.length - 1]; pts.sort((p, q) => Math.hypot(p.x - a.x, p.z - a.z) - Math.hypot(q.x - a.x, q.z - a.z)); way.push(pts.shift()); }
  await place(b, way[0].x, way[0].z); await b.cmd(701, HOUR.day); await b.idle(600);
  const ev = [], fl = {}, walk = []; let t = 0, heard = -1;
  for (let i = 0; i < 8; i++) {
    const p = way[i], q = way[i + 1];
    for (let j = 0; j < 900; j++) {
      const go = j < 660 || !q ? 0 : (j - 660) / 240, s = go * go * (3 - 2 * go), x = p.x + Math.min(j, 660) * 0.07, z = p.z;
      const tx = q ? x + (q.x - x) * s : x, tz = q ? z + (q.z - z) * s : z;
      t++; b.s.cmd(702, Math.round(tx * 256), Math.round(tz * 256), go > 0 && go < 1 ? 12 : 1)          /* (a block over the ground: nobody steps, lands or burns) */; await b.raw(0); drain(b.M, t, ev, fl);
      if (t % 20 === 0) { const e = await b.cmd(703); t++; j++; drain(b.M, t, ev, fl); if (e[0] !== heard) { heard = e[0]; walk.push((t / 60).toFixed(1) + ' s ' + LANDS[heard]); } }
    }
  }
  console.log('  the way: ' + walk.join(', '));
  return { ticks: t, events: ev, filters: fl };
}

// ---- the ear ----
function readWav(f) { const d = fs.readFileSync(f), n = (d.length - 44) >> 3, x = new Float32Array(n); for (let i = 0; i < n; i++) x[i] = d.readFloatLE(44 + i * 8); return x; }
function writeWav(f, x) { const d = Buffer.alloc(44 + x.length * 2); d.write('RIFF', 0); d.writeUInt32LE(36 + x.length * 2, 4); d.write('WAVEfmt ', 8); d.writeUInt32LE(16, 16); d.writeUInt16LE(1, 20); d.writeUInt16LE(1, 22); d.writeUInt32LE(SR, 24); d.writeUInt32LE(SR * 2, 28); d.writeUInt16LE(2, 32); d.writeUInt16LE(16, 34); d.write('data', 36); d.writeUInt32LE(x.length * 2, 40); for (let i = 0; i < x.length; i++) d.writeInt16LE(Math.max(-32768, Math.min(32767, Math.round(x[i] * 32767))), 44 + i * 2); fs.writeFileSync(f, d); }
function biquad(x, b0, b1, b2, a1, a2) { const y = new Float32Array(x.length); let x1 = 0, x2 = 0, y1 = 0, y2 = 0; for (let i = 0; i < x.length; i++) { const v = b0 * x[i] + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2; x2 = x1; x1 = x[i]; y2 = y1; y1 = v; y[i] = v; } return y; }
// BS.1770 at 48 kHz: blocks of 0.4 s every 0.1 s, gated at -70 and 10 under the mean. A mono file is counted as it is heard, from two loudspeakers (+3 dB)
function loudness(x) {
  const k = biquad(biquad(x, 1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585), 1, -2, 1, -1.99004745483398, 0.99007225036621);
  const P = [], n = SR * 0.4, h = SR * 0.1; for (let i = 0; i + n <= k.length; i += h) { let e = 0; for (let j = i; j < i + n; j++) e += k[j] * k[j]; P.push(2 * e / n); }
  const db = (p) => -0.691 + 10 * Math.log10(Math.max(p, 1e-12)), mean = (a) => a.reduce((s, v) => s + v, 0) / Math.max(1, a.length);
  const g1 = P.filter((p) => db(p) > -70), g2 = g1.filter((p) => db(p) > db(mean(g1)) - 10);
  return { integrated: db(mean(g2)), most: Math.max(...P.map(db)), line: P.map(db) };
}
function peak(x) { let p = 0; for (const v of x) p = Math.max(p, Math.abs(v)); return p; }
function clicks(x) {
  // over 12 kHz (the wind ends below): a second order high-pass, twice; then the strongest sample of each millisecond
  const w = 2 * Math.PI * 12000 / SR, al = Math.sin(w) / Math.SQRT2, c = Math.cos(w), a0 = 1 + al, hp = (y) => biquad(y, (1 + c) / 2 / a0, -(1 + c) / a0, (1 + c) / 2 / a0, -2 * c / a0, (1 - al) / a0);
  const y = hp(hp(x)), ms = SR / 1000, e = new Float32Array(Math.floor(y.length / ms)); for (let i = 0; i < e.length; i++) { let m = 0; for (let j = 0; j < ms; j++) m = Math.max(m, Math.abs(y[i * ms + j])); e[i] = m; }
  const at = []; for (let i = 45; i < e.length - 45; i++) {
    if (e[i] < 0.0005 || e[i] < e[i - 1] || e[i] <= e[i + 1]) continue;
    let rest = 0; for (let j = -40; j <= 40; j++) if (Math.abs(j) > 2) rest = Math.max(rest, e[i + j]);
    if (e[i] > 3 * rest) at.push(i);
  }
  return at;
}
// the control: twenty jumps of a given height (a step that falls back within 2 ms); which height is found in sixteen places of twenty?
function withJumps(x, n, h) { const y = Float32Array.from(x), at = []; let r = 12345; for (let k = 0; k < n; k++) { r = (r * 1103515245 + 12345) & 0x7fffffff; const i = Math.floor((k + 0.2 + 0.6 * (r / 0x7fffffff)) * x.length / n); for (let j = 0; j < SR * 0.01 && i + j < y.length; j++) y[i + j] += h * Math.exp(-j / (SR * 0.002)) * (k & 1 ? 1 : -1); at.push(i / SR * 1000); } return { y, at }; }
function sharpness(x) { for (const h of [0.002, 0.004, 0.008, 0.016, 0.03, 0.06, 0.12, 0.25, 0.5]) { const w = withJumps(x, 20, h), f = clicks(w.y); if (w.at.filter((m) => f.some((k) => Math.abs(k - m) < 4)).length >= 16) return h; } return 1; }

function picture(file, name, all, land, numbers) {
  const W = 1120, H = 420, l = 64, r = 150, t = 62, b = 44, lo = -70, hi = -10, n = all.length, X = (i) => l + (W - l - r) * i / Math.max(1, n - 1), Y = (v) => t + (H - t - b) * (hi - Math.max(lo, Math.min(hi, v))) / (hi - lo);
  const line = (a) => a.map((v, i) => (i ? 'L' : 'M') + X(i).toFixed(1) + ' ' + Y(v).toFixed(1)).join(''), sec = (n - 1) / 10;
  const step = sec > 60 ? 15 : 5; let g = '';
  for (let v = lo; v <= hi; v += 10) g += `<line x1="${l}" x2="${W - r}" y1="${Y(v)}" y2="${Y(v)}" stroke="#e4e4e4"/><text x="${l - 8}" y="${Y(v) + 4}" text-anchor="end">${v}</text>`;
  for (let s = 0; s <= sec + 0.01; s += step) g += `<text x="${X(s * 10)}" y="${H - b + 20}" text-anchor="middle">${s} s</text>`;
  const end = (a) => Y(a.slice(-10).reduce((p, q) => p + Math.max(lo, q), 0) / Math.min(10, a.length)); let ya = end(all), yl = end(land); if (yl - ya < 18) yl = ya + 18;
  const svg = `<svg xmlns="http://www.w3.org/2000/svg" width="${W}" height="${H}" font-family="sans-serif" font-size="12" fill="#666"><rect width="${W}" height="${H}" fill="#fff"/><text x="${l}" y="24" font-size="16" fill="#191919">${name}: loudness over time</text><text x="${l}" y="44">${numbers}. Height: loudness of 0.4 s in LUFS</text>${g}<path d="${line(land)}" fill="none" stroke="#f47230" stroke-width="2"/><path d="${line(all)}" fill="none" stroke="#257de0" stroke-width="2"/><circle cx="${W - r + 12}" cy="${ya}" r="4" fill="#257de0"/><text x="${W - r + 22}" y="${ya + 4}" fill="#191919">all of it</text><circle cx="${W - r + 12}" cy="${yl}" r="4" fill="#f47230"/><text x="${W - r + 22}" y="${yl + 4}" fill="#191919">without the music</text></svg>`;
  const html = file.replace(/\.png$/, '.html'); fs.writeFileSync(html, `<body style="margin:0">${svg}</body>`);
  cp.spawnSync(process.env.HS || '/usr/bin/chromium', ['--headless', '--no-sandbox', '--disable-gpu', '--hide-scrollbars', `--window-size=${W},${H + 100}`, '--screenshot=' + file, 'file://' + html], { stdio: 'ignore' }); fs.unlinkSync(html); cp.spawnSync('convert', [file, '-crop', W + 'x' + H + '+0+0', '+repage', file], { stdio: 'ignore' });          // (the window is taller than the page)
}

async function main() {
  const o = {}; const a = process.argv.slice(2); for (let i = 0; i < a.length; i += 2) o[a[i].replace(/^--/, '')] = a[i + 1];
  if (!o.render || !o.out) { console.error('usage: cairnlight_voices.cjs --render BIN --out DIR [--cart FILE] [--module FILE] [--only NAME,NAME] [--quality 0|1]'); process.exit(2); }
  const cart = require('../console/tests/cart_text.cjs').readCartFile(o.cart || path.join(REPO, 'console', 'carts', 'cairnlight.ember')), module = path.resolve(o.module || path.join(REPO, 'web', 'console', 'ember_console.js')), out = path.resolve(o.out); fs.mkdirSync(out, { recursive: true });
  let names = LANDS.map((l, i) => '0' + (i + 1) + '_' + l + '_day').concat(LANDS.map((l, i) => '0' + (i + 1) + '_' + l + '_night'), ['09_walk_through_all_eight', '10_village', '11_cave']);
  if (o.only) names = names.filter((n) => o.only.split(',').some((q) => n.includes(q)));
  let bad = 0; const rows = [];
  for (const name of names) {
    const st = await scene(name, cart, module), base = path.join(out, name), js = base + '.stream.json';
    const render = (doc, wav) => { fs.writeFileSync(js, JSON.stringify(doc)); const r = cp.spawnSync(o.render, ['--stream', js, '--out', wav, '--rate', String(SR), '--fq', o.quality || '1', '--pad', '0.05', '--tail', '0'], { encoding: 'utf8' }); if (r.status !== 0) throw new Error(r.stderr || 'render'); const x = readWav(wav); return { x, cut: +(/sounded: (\d+)/.exec(r.stdout) || [0, -1])[1] }; };
    const all = render(st, base + '.wav'), land = render({ ticks: st.ticks, filters: {}, events: st.events.map((e) => [e[0], e[1], e[2]].concat(e.slice(3, 3 + e[2] * 5))).filter((e) => e.length > 3) }, base + '.land.wav');
    writeWav(base + '.wav', all.x); fs.unlinkSync(base + '.land.wav');
    const A = loudness(all.x), B = loudness(land.x), c = clicks(all.x), cl = clicks(land.x), sa = sharpness(all.x), sl = sharpness(land.x);
    // the control of the count: the same stream with eight notes more in one tick and eight in a later one must push some out
    const full = { ticks: st.ticks, filters: st.filters, events: st.events.map((e) => e.slice()) }, m0 = full.events.length >> 1, e0 = full.events[m0], e1 = full.events.find((e, i) => i > m0 && e[0] >= e0[0] + 8); for (const e of [e0, e1]) { for (let i = 0; i < 8; i++) e.splice(3, 0, 0, 300 + i * 20, 300 + i * 20, 900, 6); e[2] += 8; }
    const over = render(full, base + '.over.wav').cut; fs.unlinkSync(base + '.over.wav'); fs.unlinkSync(js);
    if (sl > 0.03 || over < 1) { bad++; console.log('  CONTROL FAILED: jumps of ' + sl + ' are needed before they are found, sixteen notes too many pushed out ' + over); }
    if (c.length || cl.length || all.cut !== 0) bad++;
    const line = name.padEnd(28) + ' peak ' + (20 * Math.log10(peak(all.x))).toFixed(1) + ' dBFS, loudness ' + A.integrated.toFixed(1) + ' LUFS, loudest 0.4 s ' + A.most.toFixed(1) + '; without the music: peak ' + (20 * Math.log10(peak(land.x) + 1e-9)).toFixed(1) + ' dBFS, loudest 0.4 s ' + B.most.toFixed(1) + '; clicks ' + c.length + ' and ' + cl.length + (c.length ? ' at ms ' + c.slice(0, 6) : '') + ' (jumps of ' + sa + ' and ' + sl + ' of full scale would be found), notes pushed out ' + all.cut + ' (control: ' + over + ')';
    console.log(line); rows.push(line); picture(base + '.png', name, A.line, B.line, 'Peak ' + (20 * Math.log10(peak(all.x))).toFixed(1) + ' dBFS, loudness ' + A.integrated.toFixed(1) + ' LUFS, loudest ' + A.most.toFixed(1));
  }
  fs.writeFileSync(path.join(out, 'NUMBERS.txt'), rows.join('\n') + '\n'); process.exit(bad ? 1 : 0);
}
module.exports = { begin, place, toLand, drain, stay, scene, loudness, clicks, withJumps, sharpness, peak, readWav, writeWav, LANDS, HOUR, OPS };
if (require.main === module) main().catch((e) => { console.error(e && e.stack || e); process.exit(1); });
