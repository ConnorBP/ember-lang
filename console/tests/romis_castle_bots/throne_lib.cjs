// throne_lib.cjs - the harness of the Crown's tests and renders: lib.cjs plus a private op (30 sets the Gloam's state, 31 dumps it) added by string-replace on the instrumented
// bundle (the common dump is bounded at 512 bytes and stays untouched). ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const zlib = require('zlib');
const lib = require('./lib.cjs');
const { L, R, U, D, A, B } = lib;

const EXTRA = `
    } else if (op == 30) {
        g_gl_st = load(55); g_gl_t = load(56); g_gl_lamps = load(57) & 255; g_gl_cur = (load(57) >> 8) - 1;
    } else if (op == 31) {
        tracen(g_gl_st); tracen(g_gl_t); tracen(g_gl_x); tracen(g_gl_y); tracen(g_gl_hits); tracen(g_gl_lamps); tracen(g_gl_cur); tracen(g_gl_live); tracen(g_hub_hp); tracen(g_gl_ai); tracen(g_end_page);
        tracen(hub_px()); tracen(hub_py()); tracen(g_hub_room); tracen(g_sv[SAV_WING_E]); tracen(g_sv[SAV_PROGRESS]); tracen(g_sv[SAV_POS]); tracen(g_mode); tracen(g_scene); tracen(g_hub_ground ? 1 : 0);
        tracen(g_gd_on[0] + g_gd_on[1] + g_gd_on[2] + g_gd_on[3] + g_gd_on[4] + g_gd_on[5] + g_gd_on[6] + g_gd_on[7]);
    } else if (op == 32) {
        g_hub_x = load(55) * FP; g_hub_y = (load(56) - HB_H) * FP; g_hub_vx = 0; g_hub_vy = 0;
    } else if (op == 33) {
        g_gl_x = load(55); g_gl_y = load(56);
    } else if (op == 34) {
        g_hub_hp = hub_maxhp(); g_hub_inv = 0;
    } else if (op == 39) {
        g_hub_hp = 1; g_hub_inv = 0; hub_hurt(1);
    } else if (op == 36) {
        g_hub_state = load(55); g_hub_menu = load(56);
    } else if (op == 37) {
        hub_note_open(load(55));
    } else if (op == 38) {
        mode_enter(load(55), load(56));
    } else if (op == 35) {
        g_scene_t = load(55); g_end_page = load(56);
    } else {
        rc_inner();`;
const FIELDS = ['st', 't', 'x', 'y', 'hits', 'lamps', 'cur', 'live', 'hp', 'ai', 'page', 'px', 'py', 'room', 'wingE', 'prog', 'pos', 'mode', 'scene', 'ground', 'dust'];

function instrument(src) {
  let ins = lib.instrument(src);
  const k = '    } else {\n        rc_inner();';
  if (ins.indexOf(k) < 0) throw new Error('instrument anchor not found');
  return ins.replace(k, EXTRA);
}

const crcT = new Int32Array(256).map((_, n) => { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; return c; });
const crc = (b) => { let c = -1; for (const x of b) c = crcT[(c ^ x) & 255] ^ (c >>> 8); return (c ^ -1) >>> 0; };
function chunk(t, d) { const l = Buffer.alloc(4); l.writeUInt32BE(d.length); const td = Buffer.concat([Buffer.from(t), d]); const c = Buffer.alloc(4); c.writeUInt32BE(crc(td)); return Buffer.concat([l, td, c]); }
function png(file, fb, pal, sc, crop) {
  const [cx, cy, cw, ch] = crop || [0, 0, 160, 144];
  const W = cw * sc, H = ch * sc, raw = Buffer.alloc((W * 3 + 1) * H);
  for (let y = 0; y < H; y++) { raw[y * (W * 3 + 1)] = 0; for (let x = 0; x < W; x++) { const i = fb[(cy + Math.floor(y / sc)) * 160 + cx + Math.floor(x / sc)] & 15; const o = y * (W * 3 + 1) + 1 + x * 3; raw[o] = pal[i * 4]; raw[o + 1] = pal[i * 4 + 1]; raw[o + 2] = pal[i * 4 + 2]; } }
  const ih = Buffer.alloc(13); ih.writeUInt32BE(W, 0); ih.writeUInt32BE(H, 4); ih[8] = 8; ih[9] = 2;
  fs.writeFileSync(file, Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ih), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]));
}

// a session on the instrumented bundle of REPO
async function open(REPO, opts) {
  const o = opts || {};
  const M = await require(path.join(REPO, 'web/console/ember_console.js'))();
  const S = new lib.Sess(M);
  const bundle = fs.readFileSync(path.join(REPO, 'console/carts/romis_castle.ember'), 'utf8');
  const ins = instrument(bundle);
  const palPtr = M._ec_palette_rgba(); const pal = M.HEAPU8.slice(palPtr, palPtr + 64);
  const T = attach(S);
  Object.assign(T, { M, ins, lib, L, R, U, D, A, B, pal });
  T.start = (saves) => { S.start(o.real ? bundle : ins, { saves: saves || [], real: !!o.real, seed: 1 }); for (let i = 0; i < 4; i++) S.tick(0); S.tick(A); for (let i = 0; i < 70; i++) S.tick(0); };
  T.shot = (file, sc, crop) => png(file, S.fb(), pal, sc || 3, crop);
  return T;
}
// the private ops over a Sess that runs the instrumented bundle of throne_lib.instrument
function attach(S) {
  const T = { S };
  T.op = (n, a, b, c) => { S.setSlot(54, n); S.setSlot(55, a || 0); S.setSlot(56, b || 0); S.setSlot(57, c || 0); const nums = S.tick(0); for (let i = 54; i < 58; i++) S.setSlot(i, 0); return nums; };
  T.gl = () => { const n = T.op(31); const base = n.length - FIELDS.length; const g = {}; FIELDS.forEach((k, i) => { g[k] = n[base + i]; }); return g; };
  T.setGl = (st, t, lamps, cur) => T.op(30, st, t, (lamps | 0) | ((((cur === undefined ? -1 : cur) + 1)) << 8));
  T.place = (x, feet) => T.op(32, x, feet);
  T.tp = (room, x, feet) => S.tp(room, x, feet);
  T.step = (m) => S.st(m);
  T.run = (m, n) => { let s = null; for (let i = 0; i < n; i++) s = S.st(m); return s; };
  return T;
}
module.exports = { open, attach, instrument, FIELDS, png, lib };
