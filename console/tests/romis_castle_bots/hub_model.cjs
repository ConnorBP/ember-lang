// hub_model.cjs - a JS replica of the Castle's physics (plan 8.4): Romi's run, jump, coyote time, jump buffer, corner nudge, planks, cobwebs and the four abilities.
// The constants are parsed from console/carts/romis_castle/constants.ember and the rooms from hub_rooms_a..e.ember, so a hot-swapped number or a moved tile is
// followed at once. hub_test.cjs proves the model equal to the cart tick for tick on seeded scripts, then uses it for the enumerated reach search (HUB-2).
// Nothing here reads the platform's random: scripts come from a small LCG.
'use strict';
const fs = require('fs');
const path = require('path');

function loadCart(repo) {
  const dir = path.join(repo, 'console', 'carts', 'romis_castle');
  const read = (n) => fs.readFileSync(path.join(dir, n), 'utf8');
  const C = {};
  const consts = read('constants.ember');
  for (const m of consts.matchAll(/^const\s+([A-Za-z_][A-Za-z0-9_]*)\s*:\s*i64\s*=\s*([^;]+);/gm)) {
    const expr = m[2].replace(/\/\/.*$/, '').trim();
    const t = expr.replace(/\b0x[0-9A-Fa-f]+\b/g, (h) => String(parseInt(h, 16))).replace(/\b[A-Za-z_][A-Za-z0-9_]*\b/g, (n) => (n in C ? String(C[n]) : 'NaN'));
    if (/^[0-9+\-*<>/ ()]*$/.test(t)) { try { C[m[1]] = Function('"use strict"; return Math.trunc(' + t + ');')(); } catch (e) { /* not a number */ } }
  }
  // char -> tile kind, from hub_kind_init
  const tiles = read('hub_tiles.ember');
  const kindOf = {};
  for (const m of tiles.matchAll(/kt\[(\d+)\]\s*=\s*(T_[A-Z]+)\s+as u8;/g)) kindOf[String.fromCharCode(+m[1])] = C[m[2]];
  // a wing's own tile characters: `kt[105] = 12 as u8;     // model: spike` in a hub_c_kinds-style hook says the model reads that character as a thorn (or a wall)
  for (const n of fs.readdirSync(dir).filter((f) => /^hub_rooms_[a-z]\.ember$/.test(f))) {
    for (const m of read(n).matchAll(/kt\[(\d+)\]\s*=\s*\d+ as u8;\s*\/\/\s*model:\s*([a-z]+)/g)) kindOf[String.fromCharCode(+m[1])] = C['T_' + m[2].toUpperCase()];
  }
  for (const n of fs.readdirSync(dir).filter((f) => /^hub_rooms_[a-z]\.ember$/.test(f))) {
    for (const m of read(n).matchAll(/kt\[(\d+)\]\s*=\s*(\d+) as u8;(?!\s*\/\/\s*model:)/g)) kindOf[String.fromCharCode(+m[1])] = +m[2];
  }
  // the room literals, by function name
  const rooms = {};
  for (const n of fs.readdirSync(dir).filter((f) => /^hub_rooms_[a-z]\.ember$/.test(f))) {      // every wing file: a, b (finished), c, d, e (the Undercroft, the Roof, the Crown)
    for (const m of read(n).matchAll(/fn hub_room_([a-z0-9]+)\(\) \{\s*hub_load\(r"""([\s\S]*?)"""\);/g)) {
      const chars = m[2].replace(/\s+/g, '');
      if (chars.length !== 320) throw new Error('room ' + m[1] + ' has ' + chars.length + ' tiles');
      rooms[m[1].toUpperCase()] = { text: m[2], kinds: Array.from(chars, (c) => (c === '.' ? 0 : (kindOf[c] || 0))), chars };
    }
  }
  // the room table of the running cart's source: the room index -> its name (the order of hub_load_room and hub_load_wing), HUB_EXITS and HUB_NROOMS. A room that has no literal, or an
  // index without a name, throws: a test built on this can never silently skip a room of the cart
  const rsrc = read('hub_rooms.ember');
  const order = [];
  for (const m of rsrc.matchAll(/(?:if|else if) \(r == (\d+)\) \{ hub_room_([a-z0-9]+)\(\); \}/g)) order[+m[1]] = m[2].toUpperCase();
  const nrooms = C.HUB_NROOMS || +rsrc.match(/const HUB_NROOMS: i64 = (\d+);/)[1];
  const lastElse = rsrc.match(/else \{ hub_room_([a-z0-9]+)\(\); \}/g);
  if (lastElse) order[nrooms - 1] = order[nrooms - 1] || lastElse[lastElse.length - 1].match(/hub_room_([a-z0-9]+)/)[1].toUpperCase();
  if (order.length !== nrooms || order.some((n) => !n || !rooms[n])) throw new Error('the cart has ' + nrooms + ' rooms but ' + JSON.stringify(order) + ' have names and literals');
  const exits = rsrc.match(/const HUB_EXITS: i64\[\d+\] = \[([\s\S]*?)\];/)[1].replace(/\/\/.*$/gm, '').split(',').map((x) => x.trim()).filter((x) => x).map(Number);
  if (exits.length !== nrooms * 4) throw new Error('HUB_EXITS has ' + exits.length + ' entries for ' + nrooms + ' rooms');
  return { C, rooms, kindOf, order, nrooms, exits, src_rooms: rsrc };
}

// a deterministic LCG (cosmetic scripts for the equality test)
function lcg(seed) { let s = (seed >>> 0) || 1; return () => { s = (Math.imul(s, 1103515245) + 12345) >>> 0; return s >>> 8; }; }

const L = 1, R = 2, U = 4, D = 8, A = 16, B = 32;

class Model {
  // cart = loadCart() result; tiles = array of 320 kinds; abilities = bit mask (1 flutter, 2 glide, 4 dash, 8 hover)
  constructor(cart, tiles, abilities) {
    this.C = cart.C; this.t = tiles.slice(); this.ab = abilities | 0;
    Object.assign(this, { x: 0, y: 0, vx: 0, vy: 0, face: 0, ground: false, coyote: 0, buf: 0, drop: 0, flut: 0, dashed: 0, dash_t: 0, grace: 0, pips: cart.C.HOVER_T, hovering: false, gliding: false,
      flut_t: 0, kb_t: 0, kb_dir: 0, web: false, prev: 0, hp: 3, inv: 0, bUsed: false, dash_end: false, crest: !!Model.crestDefault });
  }
  // the pixel position of the hitbox's left and top edge
  get px() { return this.x >> 8; }
  get py() { return this.y >> 8; }
  place(px, feet) { this.x = px * 256; this.y = (feet - this.C.HB_H) * 256; this.vx = 0; this.vy = 0; }
  has(a) { return ((this.ab >> a) & 1) === 1; }
  isSolid(k) { if (k === 20) return !this.crest; return k === this.C.T_STONE || k === this.C.T_LIP || k === this.C.T_BRICK || k === this.C.T_CHALK || (k === this.C.T_VEIL && !this.has(this.C.AB_DASH)); }   // a Hush veil is a wall until Dash is owned
  hitSolid(x, y, w, h) {
    const tx1 = (x + w - 1) >> 3, ty1 = (y + h - 1) >> 3;
    for (let ty = y >> 3; ty <= ty1; ty++) for (let tx = x >> 3; tx <= tx1; tx++) {
      if (tx < 0 || tx > 19 || ty < 0 || ty > 15) continue;
      if (this.isSolid(this.t[ty * 20 + tx])) return true;
    }
    return false;
  }
  hitKind(x, y, w, h, kind) {
    const tx1 = (x + w - 1) >> 3, ty1 = (y + h - 1) >> 3;
    for (let ty = y >> 3; ty <= ty1; ty++) for (let tx = x >> 3; tx <= tx1; tx++) {
      if (tx < 0 || tx > 19 || ty < 0 || ty > 15) continue;
      if (this.t[ty * 20 + tx] === kind) return true;
    }
    return false;
  }
  floorRow(x, feet, w) {
    if ((feet & 7) !== 0) return 0;
    const ty = feet >> 3;
    if (ty < 0 || ty > 15) return 0;
    let r = 0;
    for (let tx = x >> 3; tx <= (x + w - 1) >> 3; tx++) {
      if (tx < 0 || tx > 19) continue;
      const k = this.t[ty * 20 + tx];
      if (this.isSolid(k)) return 1;
      if (k === this.C.T_PLANK) r = 2;
    }
    return r;
  }
  support() {
    if ((this.y & 255) !== 0) return 0;
    const f = this.floorRow(this.px, this.py + this.C.HB_H, this.C.HB_W);
    if (f === 2 && this.drop > 0) return 0;
    return f;
  }
  approach(v, target, step) {
    if (v < target) { const n = v + step; return n > target ? target : n; }
    if (v > target) { const n = v - step; return n < target ? target : n; }
    return v;
  }
  vxStep(sup, dx) {
    const C = this.C;
    if (this.kb_t > 0) { this.vx = this.kb_dir * C.KB_V; this.kb_t--; return; }
    if (this.dash_t > 0) { this.vx = (this.face === 0 ? 1 : -1) * C.DASH_V; return; }
    if (this.dash_end) { this.dash_end = false; if (this.vx > C.VX_MAX) this.vx = C.VX_MAX; if (this.vx < -C.VX_MAX) this.vx = -C.VX_MAX; }
    if (dx !== 0) this.face = dx > 0 ? 0 : 1;
    let cap = this.hovering ? C.HOVER_VX : C.VX_MAX;
    if (this.web) cap = Math.trunc(cap / 2);
    if (dx !== 0) this.vx = this.approach(this.vx, dx * cap, sup ? C.ACC_G : C.ACC_A);
    else this.vx = this.approach(this.vx, 0, sup ? C.FRIC_G : C.FRIC_A);
  }
  vyStep(sup, heldA) {
    const C = this.C;
    if (this.dash_t > 0) { this.vy = 0; this.dash_t--; if (this.dash_t === 0) { this.grace = C.DASH_GRACE; this.dash_end = true; } return; }
    if (this.hovering) { this.vy = 0; this.pips--; return; }
    if (sup && this.vy >= 0) { this.vy = 0; return; }
    let g = C.G_FALL;
    if (this.vy < 0) g = heldA ? C.G_RISE : C.G_CUT;
    this.vy += g;
    if (this.vy > C.VY_MAX) this.vy = C.VY_MAX;
    if (this.web && this.vy < -C.WEB_VY) this.vy = -C.WEB_VY;
    this.gliding = false;
    if (this.vy > C.GLIDE_VY && heldA && this.has(C.AB_GLIDE)) { this.vy = C.GLIDE_VY; this.gliding = true; }
  }
  actions(sup, m, pressed) {
    const C = this.C;
    const pA = (pressed & A) !== 0, pB = (pressed & B) !== 0;
    if (pA) this.buf = C.BUFFER_T;
    let dashed = false;
    if (sup) { this.coyote = C.COYOTE_T; this.flut = 0; this.dashed = 0; this.pips = C.HOVER_T; }
    if (this.support() === 2 && (m & D) && pA) {
      this.drop = 8; this.buf = 0; this.coyote = 0; this.ground = false;
      return false;
    }
    if (this.buf > 0 && (sup || this.coyote > 0)) {
      this.vy = -C.JUMP_V; this.buf = 0; this.coyote = 0; this.ground = false;
    } else if (pA && !sup && this.coyote === 0 && this.flut === 0 && this.has(C.AB_FLUTTER)) {
      this.vy = -C.FLUTTER_V; this.flut = 1; this.buf = 0; this.flut_t = 6;
    }
    if (!pA && this.buf > 0) this.buf--;
    if (!sup && this.coyote > 0 && this.vy >= 0) this.coyote--;
    if (pB && !sup && this.dashed === 0 && this.has(C.AB_DASH)) {
      const ddx = ((m & R) ? 1 : 0) - ((m & L) ? 1 : 0); if (ddx !== 0) this.face = ddx > 0 ? 0 : 1;
      this.dash_t = C.DASH_T; this.dashed = 1; dashed = true;
    }
    return dashed;
  }
  moveX() {
    const C = this.C;
    if (this.vx === 0) return;
    const nx = this.x + this.vx, left = nx >> 8, top = this.py;
    if (!this.hitSolid(left, top, C.HB_W, C.HB_H)) { this.x = nx; return; }
    if (this.vx > 0) { const col = (left + C.HB_W - 1) >> 3; this.x = (col * 8 - C.HB_W) * 256; }
    else { const col = left >> 3; this.x = (col + 1) * 8 * 256; }
    this.vx = 0;
    if (this.dash_t > 1) this.dash_t = 1;
  }
  nudge(top) {
    const C = this.C, left = this.px;
    for (let d = 1; d <= C.NUDGE_PX; d++) {
      if (left - d >= -3 && !this.hitSolid(left - d, top, C.HB_W, C.HB_H)) { this.x = (left - d) * 256; return true; }
      if (left + d <= 156 && !this.hitSolid(left + d, top, C.HB_W, C.HB_H)) { this.x = (left + d) * 256; return true; }
    }
    return false;
  }
  plankLand(oldFeet, newTop) {
    const C = this.C;
    if (this.drop > 0) return -1;
    const feet = newTop + C.HB_H, row = (feet - 1) >> 3, line = row * 8;
    if (oldFeet > line || feet <= line) return -1;
    if (row < 0 || row > 15) return -1;
    const left = this.px;
    for (let tx = left >> 3; tx <= (left + C.HB_W - 1) >> 3; tx++) if (tx >= 0 && tx <= 19 && this.t[row * 20 + tx] === C.T_PLANK) return line - C.HB_H;
    return -1;
  }
  moveY() {
    const C = this.C;
    if (this.vy === 0) return;
    const ny = this.y + this.vy, top = ny >> 8, left = this.px;
    if (this.vy > 0) {
      if (this.hitSolid(left, top, C.HB_W, C.HB_H)) {
        const row = (top + C.HB_H - 1) >> 3;
        this.y = (row * 8 - C.HB_H) * 256; this.vy = 0; return;
      }
      const pl = this.plankLand(this.py + C.HB_H, top);
      if (pl >= 0) { this.y = pl * 256; this.vy = 0; return; }
      this.y = ny; return;
    }
    if (this.hitSolid(left, top, C.HB_W, C.HB_H)) {
      if (this.nudge(top)) { this.y = ny; return; }
      this.y = ((top >> 3) + 1) * 8 * 256; this.vy = 0; return;
    }
    this.y = ny;
  }
  // one tick with the mask m (the press edges are m & ~prev: every button is armed in the lab)
  step(m) {
    const C = this.C;
    const pressed = m & ~this.prev;
    const dx = ((m & R) ? 1 : 0) - ((m & L) ? 1 : 0);
    if (this.drop > 0) this.drop--;
    const sup0 = this.support(), sup = sup0 !== 0;
    this.ground = sup;
    if (this.flut_t > 0) this.flut_t--;
    const dashed = this.actions(sup, m, pressed);
    this.web = this.hitKind(this.px, this.py, C.HB_W, C.HB_H, C.T_WEB);
    this.hovering = false;
    if (!sup && this.dash_t === 0 && this.vy >= 0 && (m & U) && this.has(C.AB_HOVER) && this.pips > 0) this.hovering = true;
    const air = sup && this.vy >= 0;
    this.vxStep(air, dx);
    this.vyStep(air, (m & A) !== 0);
    this.moveX();
    this.moveY();
    if (this.grace > 0 && this.dash_t === 0) this.grace--;
    this.ground = this.support() !== 0;
    this.bUsed = dashed;
    this.prev = m;
  }
  // an enemy hit: 1 damage, knock-back away from it (plan 2.3); the model keeps no hearts
  hurt(dir) {
    if (this.inv > 0) return;
    this.inv = this.C.INV_T; this.kb_t = this.C.KB_T; this.kb_dir = dir;
    if (this.vy < 0) this.vy = 0;
    this.dash_t = 0;
  }
  snap() { return [this.x, this.y, this.vx, this.vy, this.face, this.ground ? 1 : 0, this.coyote, this.buf, this.drop, this.flut, this.dash_t, this.grace, this.pips, this.kb_t, this.flut_t]; }
}

module.exports = { loadCart, Model, lcg, L, R, U, D, A, B };
