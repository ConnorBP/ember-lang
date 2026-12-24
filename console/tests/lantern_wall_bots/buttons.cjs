// buttons.cjs - a player that uses only the buttons: the real title, list, night card, wheel, building card, aim, night menu and dawn card.
// It reads the cart's state dump (cursor, menu, selection, glimmers) but never the harness build ops. Every mask it sends is logged,
// so a run can be replayed in the native runner (console_run --input) and compared picture for picture.
'use strict';
const lib = require('./lib.cjs');
const { L, R, U, D, A, B, ST } = lib;
const BD_COST = [0, 30, 40, 50, 45, 8, 15, 12, 20], BD_UP1 = [0, 25, 30, 35, 30], BD_UP2 = [0, 40, 40, 50, 40];
const BD_NIGHT = [0, 1, 3, 3, 4, 6, 1, 2, 2];
const NIGHT_MAP = [0, 0, 0, 1, 1, 2, 2, 2];
const UI = { FREE: 0, WHEEL: 1, CARD: 2, AIM: 3, START: 4 };

class Player {
  constructor(S, opts) { this.S = S; this.log = []; this.s = null; this.o = opts || {}; this.t = 0; }
  tick(mask) { this.s = this.S.st(mask); this.log.push(mask); this.t++; if (this.o.onTick) this.o.onTick(this); return this.s; }
  wait(n) { for (let i = 0; i < n; i++) this.tick(0); return this.s; }
  press(mask, down, up) { for (let i = 0; i < (down || 2); i++) this.tick(mask); for (let i = 0; i < (up || 2); i++) this.tick(0); return this.s; }
  goto(c) {
    const x = c % 10, y = Math.floor(c / 10);
    for (let g = 0; g < 40 && this.s.cx !== x; g++) this.press(this.s.cx < x ? R : L);
    for (let g = 0; g < 40 && this.s.cy !== y; g++) this.press(this.s.cy < y ? D : U);
    if (this.s.cx !== x || this.s.cy !== y) throw new Error('cursor did not reach cell ' + c);
  }
  // the wheel's list for a cell on the night's map: the kinds unlocked that fit, ascending (slot 0 is CANCEL)
  wheelKinds(c, n, pad) {
    const out = [];
    for (let k = 1; k <= 8; k++) {
      if (BD_NIGHT[k] > n + 1) continue;
      const tower = k <= 4;
      let fits;
      if (NIGHT_MAP[n] === 2) fits = true; else if (tower) fits = pad; else fits = !pad && k !== 5;
      if (fits) out.push(k);
    }
    return out;
  }
  build(c, k, aim, pad) {
    this.goto(c);
    this.press(A);
    if (this.s.ui !== UI.WHEEL) return false;
    const idx = 1 + this.wheelKinds(c, this.s.night, pad).indexOf(k);
    for (let g = 0; g < 12 && this.s.sel !== idx; g++) this.press(R);
    if (this.s.sel !== idx) { this.press(B); return false; }
    const gold = this.s.gold;
    this.press(A);
    if (this.s.ui === UI.AIM) { this.press([U, R, D, L][aim || 0]); this.press(A); }
    if (this.s.ui !== UI.FREE) { this.press(B); }
    return this.s.gold < gold;
  }
  // open the card of the building at c and press UP once; leave the card
  upgrade(c) {
    this.goto(c);
    this.press(A);
    if (this.s.ui !== UI.CARD) return false;
    this.press(R);
    const gold = this.s.gold;
    this.press(A);
    const ok = this.s.gold < gold;
    this.press(B);
    return ok;
  }
  price(kind, lv, night) { const base = lv ? (lv === 1 ? BD_UP1[kind] : BD_UP2[kind]) : BD_COST[kind]; return night ? Math.floor((base * 125 + 99) / 100) : base; }
  // Dusk: build the plan's dusk list, begin the night, then keep building while it runs; returns once the dawn card is up
  playNight(plan, pads) {
    const built = new Map();
    const place = (it, night) => {
      const [c, k, lv, aim] = it, have = built.get(c);
      const cost = have ? this.price(k, have.lv, night) : this.price(k, 0, night);
      if (this.s.gold < cost) return 1;
      if (!have) { if (!this.build(c, k, aim || 0, pads.has(c))) return 2; built.set(c, { k, lv: 1 }); }
      else { if (!this.upgrade(c)) return 2; have.lv++; }
      return 0;
    };
    const want = (it) => { const h = built.get(it[0]); return !h || h.lv < (it[2] || 1); };
    for (const it of plan.dusk || []) { for (let g = 0; g < 3 && want(it); g++) { if (place(it, false) === 2) break; } }
    this.press(ST); this.press(A);                         // the night menu, BEGIN THE NIGHT
    const later = (plan.later || []).slice();
    for (let guard = 0; guard < 2000 && this.s.ph === 1; guard++) {
      while (later.length && !want(later[0])) later.shift();
      if (later.length) {
        const r = place(later[0], true);
        if (r === 0) continue;
        if (r === 2) later.shift();
      }
      this.wait(10);
    }
    return this.s;
  }
}

module.exports = { Player };
