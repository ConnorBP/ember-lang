// throne_bot.cjs - plays the Gloam's fight with real button masks on top of the route bot (hub_route.cjs): climb to a lamp, UP, walk to the stunned Gloam, cast at it.
// The Gloam's own state comes from throne_lib's private dump (op 31). ASCII only.
'use strict';
const { L, R, U, D, A, B } = require('./hub_model.cjs');
const LAMP = [{ feet: 40, x0: 8, x1: 24, cx: 20 }, { feet: 32, x0: 72, x1: 100, cx: 84 }, { feet: 72, x0: 124, x1: 146, cx: 140 }];     // W, M, E: the footing near each lamp
const node = (room, feet, x0, x1) => (n) => n.room === room && n.feet === feet && n.x1 >= x0 && n.x0 <= x1;

class FightBot {
  // T: throne_lib session; Rn: a Runner on T.S with its model world
  constructor(T, Rn, order) { this.T = T; this.Rn = Rn; this.order = order || [0, 1, 2]; this.log = null; this.heal = false; this.hits = 0; this.ticksIn = 0; }
  gl() { return this.T.gl(); }
  say(m) { if (this.log) this.log(m); }
  // walk to a lamp and press UP; returns true when the Gloam falls (state 9 or 10)
  light(i) {
    const Rn = this.Rn, T = this.T, lp = LAMP[i];
    for (let tries = 0; tries < 4; tries++) {
      if (!Rn.goto(node(21, lp.feet, lp.x0, lp.x1), 80)) return false;
      Rn.settle(100);
      if (Math.abs(Rn.px() + 3 - lp.cx) > 8) Rn.walkTo(lp.cx - 3, 120, 3);
      Rn.step(0); Rn.step(U); Rn.step(0); Rn.idle(3);
      const g = this.gl();
      this.say('lamp ' + i + ' UP try ' + tries + ': state ' + g.st + ' lamps ' + g.lamps + ' hp ' + g.hp);
      if (g.st === 9 || g.st === 10) return true;
    }
    return false;
  }
  // from the floor: wait for the stun, go to the Gloam's west side, face it and cast until its strikes are done (or the stun ends)
  strike() {
    const Rn = this.Rn;
    let g = this.gl();
    let k = 0; while (g.st === 9 && k++ < 200) { Rn.step(0); g = this.gl(); }
    if (g.st !== 10) return false;
    const fromEast = Rn.px() > g.x;
    // the floor line: go down to it first (the stun is long)
    Rn.goto((n) => n.room === 21 && n.feet === 120 && n.x1 >= 8 && n.x0 <= 50, 60);
    const hits0 = g.hits, lamps0 = g.lamps;
    let cast = 0;
    for (let t = 0; t < 560; t++) {
      g = this.gl();
      if (g.st !== 10) break;
      Rn.settle(60);
      const want = g.x - 34;      // the west side, 34 px off the centre: the bolt (4 px ahead, 2 px a tick, 24 ticks) reaches 52 px
      if (Math.abs(Rn.px() - want) > 6) { Rn.walkTo(want, 200, 5); }
      if (Rn.s.face !== 0) { Rn.step(R); Rn.step(0); }      // face east
      Rn.step(B); cast++;
      Rn.idle(22);
    }
    g = this.gl();
    this.say('strike: lamps ' + g.lamps + ' (was ' + lamps0 + ') casts ' + cast + ' hp ' + g.hp + ' state ' + g.st);
    return true;
  }
  // heal the harm: the test may refill the hearts between lamps (op 34); the fight itself is measured by the hearts lost
  play(maxTicks) {
    const Rn = this.Rn, T = this.T;
    const t0 = Rn.masks.length;
    const hpLost = [];
    let guard = 0;
    while (guard++ < 12) {
      let g = this.gl();
      if (g.mode !== 1 || g.room !== 21) break;
      if (g.st === 12) { Rn.idle(200); break; }
      const lamp = this.order.find((i) => ((g.lamps >> i) & 1) === 0);
      if (lamp === undefined) { Rn.idle(200); break; }
      const hp0 = g.hp;
      if (!this.light(lamp)) { this.say('could not light ' + lamp); return { ok: false, hpLost, ticks: Rn.masks.length - t0 }; }
      if (!this.strike()) { this.say('no stun'); }
      g = this.gl();
      hpLost.push(hp0 - g.hp);
      if (this.heal) T.op(34);
      if (Rn.masks.length - t0 > (maxTicks || 20000)) break;
    }
    const g = this.gl();
    return { ok: g.mode !== 1 || (g.prog >> 9 & 1) === 1, hpLost, ticks: Rn.masks.length - t0, g };
  }
}
module.exports = { FightBot, LAMP, node };
