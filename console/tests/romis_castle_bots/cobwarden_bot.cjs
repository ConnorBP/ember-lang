// cobwarden_bot.cjs - plays the Cobwarden fight (U5 Cobweb Hall) with real button masks, on a route-bot Runner (hub_route.cjs). The boss mirrors its state into the dump's e5 fields:
// e5y the state (0 walking, 1 tell, 2 slam, 3 lantern bare, 4 hit, 5 falling), e5v its facing (0 east, 1 west), e5z the lantern hits left, e5hp 1 while it lives.
// The plan: wait on a side plank; when the tell starts the boss has locked its facing at Romi, so cross (by the middle plank, above its head) to the other side and cast at its bare back lantern.
'use strict';
const { L, R, B } = require('./lib.cjs');
const node = (feet, x0, x1) => (n) => n.room === 15 && n.feet === feet && n.x1 >= x0 && n.x0 <= x1;
const WEST = node(96, 11, 47), EAST = node(96, 107, 143), MID = node(72, 59, 95);

// Rn: a Runner whose Romi stands in U5 (the Cobwarden alive); returns { ok, ticks, hits }
function fightCobwarden(Rn, opts) {
  const o = opts || {};
  const t0 = Rn.masks.length;
  const west = () => Rn.px() < 80;
  const alive = () => Rn.s.e5hp === 1;
  const was = Rn.roomsOnly; Rn.roomsOnly = new Set([15]);      // the planks only: never out of the hall
  let casts = 0;
  if (!Rn.goto(EAST, 40)) { Rn.roomsOnly = was; return { ok: false, why: 'could not reach the east plank', ticks: 0 }; }
  let crossed = false;
  for (let guard = 0; guard < 14000 && alive(); guard++) {
    if (Rn.s.mode !== 1 || Rn.s.room !== 15) { Rn.roomsOnly = was; return { ok: false, why: "left the hall (died?)", hp: Rn.s.hp, ticks: Rn.masks.length - t0, casts }; }
    const st = Rn.s.e5y, f = Rn.s.e5v;
    if ((st === 1 || st === 2) && !crossed) {
      // the boss faces Romi: its back is on the other side
      const goal = Rn.px() < 80 ? EAST : WEST;
      // over the middle plank, above its head (a flat leap from one side plank to the other passes through its belly)
      if (Rn.goto(MID, 20)) { if (!Rn.goto(goal, 20)) Rn.idle(1); } else Rn.idle(1);
      crossed = true;
      continue;
    }
    if (st === 3 && crossed) {
      const behind = (f === 0 && west()) || (f === 1 && !west());
      if (behind) {
        Rn.step(west() ? R : L); Rn.step(0);          // face the boss
        Rn.step(B); casts++; Rn.idle(19);
        continue;
      }
    }
    if (st === 0 || st === 4) crossed = false;
    if (st === 5 && o.fall !== false) { Rn.idle(1); continue; }
    Rn.idle(1);
  }
  Rn.roomsOnly = was;
  return { ok: Rn.s.room === 15 && !alive(), ticks: Rn.masks.length - t0, casts, hp: Rn.s.hp };
}

module.exports = { fightCobwarden, WEST, EAST, node };
