#!/usr/bin/env node
// shots.cjs REPO OUTDIR [rooms=all|3,4,..] - the look proof of ROMI'S CASTLE: every room (one still, Romi on a floor spot), through the real display path
// (web/console/display.js in headless Chromium, the Soft LCD look, 3x), as PNG files NAME.png plus raw palette-index frames NAME.idx.
// Not a test; a tool for the art passes. Needs the bundle (node tools/bundle_carts.cjs .) and the web module.
'use strict';
const fs = require('fs'), path = require('path'), os = require('os'), cp = require('child_process');
const repo = path.resolve(process.argv[2] || '.');
const out = path.resolve(process.argv[3] || '.');
const want = (process.argv[4] || 'all');
const BOTS = path.join(repo, 'console/tests/romis_castle_bots');
const lib = require(path.join(BOTS, 'lib.cjs'));
const HM = require(path.join(BOTS, 'hub_model.cjs'));
const tidy = require('../../../tools/test_tmp/tidy.cjs');
const cart = HM.loadCart(repo);
const INSTR = lib.instrument(require('../cart_text.cjs').readCartFile(process.env.ROMI_BUNDLE || path.join(repo, 'console/carts/romis_castle.ember')));
const TICKS = +(process.env.SHOT_TICKS || 40);
const solid = (k) => k === 1 || k === 2 || k === 3 || k === 8 || k === 20;
// the tile column Romi stands nearest to in the picture (10 unless the room's scenery is there)
const COL = { L3: 17, H1: 12, H3: 15, U5: 17 };
function spot(name) {
  const col = COL[name] || 10;
  const kinds = cart.rooms[name].kinds, at = (x, y) => (x < 0 || x > 19 || y < 0 || y > 15 ? 1 : kinds[y * 20 + x]);
  const best = [];
  for (let x = 1; x < 19; x++) for (let y = 3; y < 15; y++) {
    if (!solid(at(x, y)) && !solid(at(x, y - 1)) && solid(at(x, y + 1)) && at(x, y + 1) !== 7 && ![7, 12].includes(at(x, y)) && at(x + 1, y) !== 7) best.push([x, y]);
  }
  if (!best.length) return [10, 14];
  best.sort((a, b) => (b[1] - a[1]) || (Math.abs(a[0] - col) - Math.abs(b[0] - col)));
  return best[0];
}
(async () => {
  const M = await require(path.join(repo, 'web/console/ember_console.js'))();
  const S = new lib.Sess(M);
  S.start(INSTR, { saves: lib.validBlock({ 1: (1 << 10) | 15, 2: (3 << 3), 3: 2047, 4: 0, 24: 7 }) });
  for (let i = 0; i < 4; i++) S.tick(0);
  S.tick(lib.A);
  for (let i = 0; i < 70; i++) S.tick(0);
  const frames = [];
  const sel = want === 'all' ? cart.order.map((_, i) => i) : want.split(',').map(Number);
  for (const r of sel) {
    const name = cart.order[r], [tx, ty] = spot(name);
    S.tp(r, tx * 8 + 1, ty * 8 + 8 + 0);
    const FILM = (process.env.SHOT_FILM || '').split(',').map(Number);     // SHOT_FILM=n,step: n pictures of one room, one every step ticks (the boss states)
    const shots = FILM.length === 2 ? FILM[0] : 1, step = FILM.length === 2 ? FILM[1] : TICKS;
    for (let k = 0; k < shots; k++) {
    for (let i = 0; i < step; i++) S.tick(0);
    const p = M._ec_palette_rgba();
    const d = M._ec_display(), b = M.HEAPU8.subarray(d, d + 16), g = M._ec_palette_glow();       // the display block the page reads: the backlight level and the light plane
    const plane = b[2] && typeof M._ec_light_plane === 'function' ? Buffer.from(M.HEAPU8.subarray(M._ec_light_plane(), M._ec_light_plane() + 23040)).toString('base64') : null;
    frames.push({ name: String(r).padStart(2, '0') + '_' + name + (shots > 1 ? '_f' + String(k).padStart(2, '0') : ''), pal: Array.from(M.HEAPU8.slice(p, p + 64)), glow: Array.from(M.HEAPU8.slice(g, g + 32)), level: b[1], plane, fb: Buffer.from(S.fb()).toString('base64') });
    }
  }
  const dir = tidy.mk('shots.');
  const html = path.join(dir, 'p.html');
  const disp = fs.readFileSync(path.join(repo, 'tools/display/display.js'), 'latin1');
  const presets = JSON.parse(fs.readFileSync(path.join(repo, 'tools/display/presets.json'), 'utf8')).presets;
  fs.writeFileSync(html, `<!doctype html><meta charset=utf-8><pre id=o>x</pre><script>
const w = {}; new Function('window', ${JSON.stringify(disp)})(w); const E = w.EPD;
const F = ${JSON.stringify(frames)}, P = ${JSON.stringify(presets)}, S = 3, lines = [];
const c = document.createElement('canvas'); c.width = 160 * S; c.height = 144 * S; const p = E.create(c, { preserve: true });
for (const f of F) { const fb = Uint8Array.from(atob(f.fb), (q) => q.charCodeAt(0)); p.setPalette(Uint8Array.from(f.pal), Uint8Array.from(f.glow)); p.setLook(P.soft, 0);
  const pl = f.plane ? Uint8Array.from(atob(f.plane), (q) => q.charCodeAt(0)) : null;
  p.draw({ s: S, fx: true, pal: Uint8Array.from(f.pal), fb, plane: pl, level: f.level, glow: 1, gain: 1 }); lines.push(f.name + ' ' + c.toDataURL('image/png')); }
document.getElementById('o').textContent = lines.join('\\n');
</script>`);
  const r = cp.spawnSync('/usr/bin/chromium', ['--headless=new', '--no-sandbox', '--disable-gpu-sandbox', '--use-gl=angle', '--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--user-data-dir=' + path.join(dir, 'profile'), '--virtual-time-budget=60000', '--dump-dom', 'file://' + html], { encoding: 'latin1', maxBuffer: 1 << 30 });
  fs.mkdirSync(out, { recursive: true });
  const m = r.stdout.match(/<pre id="o">([\s\S]*?)<\/pre>/);
  if (!m) { console.error(r.stdout.slice(0, 500), r.stderr.slice(0, 500)); process.exit(1); }
  let n = 0;
  for (const l of m[1].split('\n')) { const mm = l.match(/^(\S+) data:image\/png;base64,(.*)$/); if (!mm) continue; fs.writeFileSync(path.join(out, mm[1] + '.png'), Buffer.from(mm[2], 'base64')); n++; }
  frames.forEach((f) => fs.writeFileSync(path.join(out, f.name + '.idx'), Buffer.from(f.fb, 'base64')));
  console.log('wrote ' + n + ' pictures to ' + out);
})();
