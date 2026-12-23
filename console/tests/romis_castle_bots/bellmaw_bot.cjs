// bellmaw_bot.cjs - plays Bellmaw (R3 Belfry) with real button masks on a route-bot Runner (hub_route.cjs), the way a player who has understood the fight does:
// pull the rope, climb to a plank ledge, jump with A and UP held over the hover socket, hover 45 ticks in its lamp; the bell stops, then walk under the clapper and
// strike it twice (casts, UP held so Romi keeps facing it). bs() reads the harness op that reports { st, cr, hit, sp, stun, bx } (g_hd_*), which runs in place of a tick.
'use strict';
const { L, R, U, A, B } = require('./lib.cjs');

// one try: from anywhere in the Belfry with Hover; returns { won, died, cracks, ticks, hp }
function fightBellmaw(Rn, bs, opts) {
  const o = opts || {};
  const t0 = Rn.masks.length;
  const px = () => Rn.s.x / 256, feet = () => Math.floor(Rn.s.y / 256) + 10;
  const until = (c, m, max) => { let n = 0; while (!c() && n < max) { Rn.step(typeof m === 'function' ? m() : m); n++; } return n < max; };
  const steer = (tx) => (px() + 3 < tx - 1 ? R : px() + 3 > tx + 1 ? L : 0);
  const here = () => Rn.s.mode === 1 && Rn.s.room === 16;
  let cycles = 0, lastHp = Rn.s.hp;
  while (here() && bs().st !== 3 && !(o.stopAt && bs().cr >= o.stopAt) && cycles++ < (o.cycles || 40)) {
    const b0 = bs();
    if (Rn.s.hstate !== 0) { Rn.step(A); continue; }
    if (b0.st === 0) { Rn.settle(120); Rn.walkTo(105); Rn.step(U); Rn.idle(2); continue; }
    if (b0.st === 1) {
      Rn.settle(150);
      if (feet() === 120) { until(() => Math.abs(px() + 3 - 24) <= 2, () => (px() + 3 > 24 ? L : R), 200); Rn.idle(2); Rn.step(A); until(() => feet() === 96, A, 40); until(() => Rn.s.ground, 0, 40); }
      if (feet() === 96 && px() < 40) {
        Rn.step(A | U); for (let i = 0; i < 24; i++) Rn.step(A | U | steer(28));
        for (let i = 0; i < 70 && bs().st === 1 && here(); i++) Rn.step(U | steer(28));
      } else Rn.idle(10);
    }
    if (bs().st === 2 && here()) {
      const bx = bs().bx;
      until(() => (feet() === 120 && Rn.s.ground) || !here(), R, 120);
      until(() => Math.abs(px() + 3 - bx) <= 1 || !here(), () => (px() + 3 < bx ? R : L), 120);
      Rn.idle(2);
      for (let k = 0; k < 2 && here() && bs().st === 2; k++) { for (let i = 0; i < 3; i++) Rn.step(U); Rn.step(U | B); for (let i = 0; i < 19; i++) Rn.step(U); }
    }
    if (process.env.ROMI_V) console.log('   bellmaw cycle ' + cycles + ' ' + JSON.stringify(bs()) + ' hp ' + Rn.s.hp + ' at ' + px().toFixed(0) + ',' + feet());
  }
  const won = here() && bs().st === 3;
  return { won, died: !here(), cracks: here() ? bs().cr : -1, ticks: Rn.masks.length - t0, hp: Rn.s.hp };
}

module.exports = { fightBellmaw };
