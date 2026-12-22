// play.cjs - drives a Sess through a stage with the planner (bot.cjs). runStage(S, stage, opts) -> a report.
'use strict';
const bot = require('./bot.cjs');
const lib = require('./lib.cjs');

function runStage(S, stage, o) {
  const opts = Object.assign({ cp: 0, boon: 0, max: 14000, cont: true, godMode: false, noBloom: false, onTick: null }, o || {});
  let s = S.into(stage, opts.cp, opts.boon);
  const rep = { stage, ticks: 0, lives0: s.lives, lost: 0, conts: 0, blooms: 0, bossTicks: 0, minUnits: 0, maxBullets: 0, cleared: false, maxUnits: 0, hist: [] };
  let prevLives = s.lives, bloomLatch = false;
  for (let i = 0; i < opts.max; i++) {
    let mask = 0;
    if (s.mode !== 4) break;
    if (s.fs === 4) {                    // out of lives or the boss left
      if (!opts.cont) break;
      s = S.st(0); for (let k = 0; k < 60; k++) s = S.st(0);
      s = S.st(lib.A); s = S.st(0); rep.conts++; prevLives = s.lives; continue;
    }
    if (s.fs === 5) { rep.cleared = true; break; }
    if (s.fs === 0) { mask = lib.A; }   // the stage card
    else if (s.fs === 1 || s.fs === 2) {
      const d = bot.decide(s, {});
      mask = d.mask;
      if (d.bloom && !opts.noBloom && !bloomLatch) { mask |= lib.B; rep.blooms++; bloomLatch = true; } else if (!d.bloom) bloomLatch = false;
    }
    s = S.st(mask);
    rep.ticks++;
    if (s.lives < prevLives) rep.lost++;
    prevLives = s.lives;
    if (s.bo_on && s.bo_st === 1) rep.bossTicks++;
    if (s.bullets.length > rep.maxBullets) rep.maxBullets = s.bullets.length;
    if (opts.onTick) opts.onTick(s, i, mask);
  }
  rep.state = s;
  rep.maxUnits = Math.max(...S.units);
  return rep;
}
module.exports = { runStage };
