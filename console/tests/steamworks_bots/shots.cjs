'use strict';
// shots.cjs: pictures of the real STEAMWORKS cart, played with real button masks through the console ABI.
//   node console/tests/steamworks_bots/shots.cjs REPO OUTDIR [--module path] [--scale 4]   (primer pieces and room 2: see the code)
// As a module: frame(M) gives { w, h, rgb } of the screen as it is now, png(frame, scale) a PNG buffer.
const fs = require('fs');
const path = require('path');
const zlib = require('zlib');
function frame(M) {
  const fb = M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 23040), pal = M.HEAPU8.slice(M._ec_palette_rgba(), M._ec_palette_rgba() + 64);
  const rgb = Buffer.alloc(160 * 144 * 3);
  for (let i = 0; i < 23040; i++) { const c = fb[i] & 15; rgb[3 * i] = pal[4 * c]; rgb[3 * i + 1] = pal[4 * c + 1]; rgb[3 * i + 2] = pal[4 * c + 2]; }
  return { w: 160, h: 144, rgb, idx: Buffer.from(fb) };
}
const crcT = (() => { const t = new Int32Array(256); for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; t[n] = c; } return t; })();
const crc = (b) => { let c = -1; for (let i = 0; i < b.length; i++) c = crcT[(c ^ b[i]) & 255] ^ (c >>> 8); return (c ^ -1) >>> 0; };
const chunk = (type, data) => { const len = Buffer.alloc(4); len.writeUInt32BE(data.length); const td = Buffer.concat([Buffer.from(type), data]); const cr = Buffer.alloc(4); cr.writeUInt32BE(crc(td)); return Buffer.concat([len, td, cr]); };
function png(f, scale) {
  const s = scale || 4, W = f.w * s, H = f.h * s, raw = Buffer.alloc((W * 3 + 1) * H);
  for (let y = 0; y < H; y++) { raw[y * (W * 3 + 1)] = 0; for (let x = 0; x < W; x++) { const o = ((y / s | 0) * f.w + (x / s | 0)) * 3, d = y * (W * 3 + 1) + 1 + x * 3; raw[d] = f.rgb[o]; raw[d + 1] = f.rgb[o + 1]; raw[d + 2] = f.rgb[o + 2]; } }
  const ihdr = Buffer.alloc(13); ihdr.writeUInt32BE(W, 0); ihdr.writeUInt32BE(H, 4); ihdr[8] = 8; ihdr[9] = 2;
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}
module.exports = { frame, png };

// ---- the command line: pictures of every primer piece and of chamber 2, and the frames of a play up to the solved chamber 2 ----
if (require.main === module) (async () => {
  const argv = process.argv.slice(2);
  const repo = path.resolve(argv[0]), out = path.resolve(argv[1]); fs.mkdirSync(out, { recursive: true });
  const opt = (n, d) => { const i = argv.indexOf(n); return i >= 0 ? argv[i + 1] : d; };
  const scale = +opt('--scale', 4), modPath = path.resolve(opt('--module', path.join(repo, 'web/console/ember_console.js')));
  const ABI = require('./abi.cjs'), PB = require('./primer_bot.cjs'), { BTN, MODE } = ABI;
  const pieces = require(path.join(repo, 'console/tests/steamworks_ref/primer.js')), rooms = require(path.join(repo, 'console/tests/steamworks_ref/levels.js'));
  const src = ABI.instrument(fs.readFileSync(path.join(repo, 'console/carts/steamworks.ember'), 'utf8'));
  const M = await require(modPath)(); const s = new ABI.Sess(M);
  const save = (name, scl) => fs.writeFileSync(path.join(out, name + '.png'), png(frame(M), scl || scale));
  const names = [];
  // every piece, from the HOW IT WORKS list
  for (let k = 0; k < pieces.length; k++) {
    const P = pieces[k]; s.clearSaves(); s.setSlot(47, 1073741824); s.boot(src); s.ticks(3, 0); s.press(BTN.D); s.press(BTN.D); s.press(BTN.A); for (let i = 0; i < k; i++) s.press(BTN.D); s.press(BTN.A); s.ticks(40, 0);
    const id = String(k + 1).padStart(2, '0') + '_' + P.id.replace('pz_', ''); save(id + '_start'); names.push(id);
    let mid = 0; PB.play(s, P, { onTick: (n) => { if (s.s.moves >= 1 && !mid && n % 4 === 0) { mid = 1; save(id + '_mid'); } } });
    for (let i = 0; i < 400 && s.s.pzEnd < 110 && s.s.pz === k; i++) s.tick(0);                // the quiet second, then the rule box
    save(id + '_end');
  }
  fs.writeFileSync(path.join(out, 'names.json'), JSON.stringify(names));
  if (argv.includes('--allgif')) {                                                                       // one gif with every piece: start, action, the quiet second and the rule
    const gf = []; let q = 0; const grec = () => { if (q++ % 6 === 0) gf.push(frame(M)); };
    for (let k = 0; k < pieces.length; k++) { s.clearSaves(); s.setSlot(47, 1073741824); s.boot(src); s.ticks(3, 0); s.press(BTN.D); s.press(BTN.D); s.press(BTN.A); for (let i = 0; i < k; i++) s.press(BTN.D); s.press(BTN.A); for (let i = 0; i < 40; i++) { s.tick(0); grec(); }
      PB.play(s, pieces[k], { onTick: grec }); for (let i = 0; i < 700 && s.s.pz === k; i++) { s.tick(s.s.pzEnd >= 150 ? BTN.A : 0); grec(); } }
    gf.forEach((f, i) => fs.writeFileSync(path.join(out, 'g' + String(i).padStart(4, '0') + '.png'), png(f, 2)));
    console.log('allgif frames ' + gf.length); }
  // the play up to the solved chamber 2 with frames every 3rd tick
  const frames = []; let tk = 0; const rec = () => { if (tk++ % 3 === 0) frames.push(frame(M)); };
  s.boot(src); s.ticks(3, 0); rec(); s.ticks(40, 0); s.press(BTN.A);                                     // title: PLAY LV 1
  const st = (w) => { if (argv.includes('--debug')) console.log(w, JSON.stringify([s.s.mode, s.s.lv, s.s.pz, s.s.moves, s.s.won])); };
  const run = (P, seq) => { PB.play(s, P, { seq, onTick: rec }); const k = pieces.indexOf(P); if (k >= 0) { for (let i = 0; i < 700 && s.s.pz === k; i++) { s.tick(s.s.pzEnd >= 100 ? BTN.A : 0); rec(); } } };
 
  const idle = (n) => { for (let i = 0; i < n; i++) { s.tick(0); rec(); } };
  st('start'); idle(60); run(pieces[0]); idle(20); st('piece1 done');                                                                    // piece CUT
  const save2 = (name) => save(name);
  idle(30); run(rooms[0]); idle(150);                                                                    // chamber 1
  for (let i = 0; i < 900 && s.s.mode !== MODE.win; i++) idle(1); idle(60); save2('room1_won'); st('room1');
  for (let i = 0; i < 40; i++) { s.press(BTN.A); idle(10); if (s.s.mode === MODE.play) break; }           // A on the win screen
  idle(40); st('before piece 2'); run(pieces[1]); idle(20); st('piece2 done');                                                                   // piece AIR
  idle(30); save2('room2_start'); run(rooms[1]); for (let i = 0; i < 900 && s.s.mode !== MODE.win; i++) idle(1); idle(40); save2('room2_won');
  fs.writeFileSync(path.join(out, 'frames.json'), JSON.stringify({ n: frames.length }));
  frames.forEach((f, i) => fs.writeFileSync(path.join(out, 'f' + String(i).padStart(4, '0') + '.png'), png(f, 2)));
  console.log('pieces ' + names.length + ', frames ' + frames.length + ', last mode ' + s.s.mode + ' lv ' + s.s.lv + ' pz ' + s.s.pz);
})().catch((e) => { console.error(e); process.exit(1); });
