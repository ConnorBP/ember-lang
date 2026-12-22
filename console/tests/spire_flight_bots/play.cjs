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

// driveGame: plays the whole game from the title with button masks only: NEW GAME, the story skipped, a gift, three stages with the planner,
// every result screen, the ending. Returns a report; rep.masks is the mask of every tick (for the un-instrumented replay).
function driveGame(S, opts) {
  const o = Object.assign({ max: 90000, boon: [0, 1, 2], onTick: null }, opts || {});
  const rep = { ticks: 0, masks: [], stages: [{}, {}, {}], conts: 0, lost: 0, blooms: 0, maxBullets: 0, dropped: 0, kinds: [new Set(), new Set(), new Set()], ending: false, modes: new Set(), score: 0 };
  for (let k = 0; k < 30; k++) rep.masks.push(0);
  let s = S.idle(30), pulse = 0, prevLives = 0, bloomLatch = false, waited = 0, sawEnding = false, boonN = 0;
  for (let i = 0; i < o.max; i++) {
    let mask = 0;
    const m = s.mode;
    rep.modes.add(m);
    pulse = (pulse + 1) & 3;
    if (s.fade > 0) mask = 0;
    else if (m === 0) { if (sawEnding) break; mask = pulse === 0 ? lib.A : 0; }
    else if (m === 1) mask = pulse === 0 ? lib.ST : 0;
    else if (m === 3) { if (s.row !== (o.boon[boonN % o.boon.length] || 0) && false) mask = 0; else mask = pulse === 0 ? lib.A : 0; }
    else if (m === 5) mask = pulse === 0 ? lib.A : 0;
    else if (m === 6) { mask = pulse === 0 ? lib.A : 0; if (s.endpage === 2) { rep.ending = true; sawEnding = true; } }
    else if (m === 4) {
      if (s.fs === 0) mask = 0;
      else if (s.fs === 1 || s.fs === 2) {
        const d = bot.decide(s, {});
        mask = d.mask;
        if (d.bloom && !bloomLatch) { mask |= lib.B; rep.blooms++; bloomLatch = true; } else if (!d.bloom) bloomLatch = false;
      } else if (s.fs === 4) { rep.lostScreens = (rep.lostScreens || 0) + 1; mask = s.fs_t > 60 && pulse === 0 ? lib.A : 0; if (s.fs_t > 60 && pulse === 0) rep.conts++; }
      else mask = 0;
      if (s.lives < prevLives) rep.lost++;
      prevLives = s.lives;
      rep.maxBullets = Math.max(rep.maxBullets, s.bullets.length);
      rep.dropped = Math.max(rep.dropped, s.dropped);
      for (const e of s.enemies) rep.kinds[s.stage].add(e.k);
      const st = rep.stages[s.stage];
      st.ticks = (st.ticks || 0) + 1;
    }
    if (m === 3 && s.fade === 0 && false) boonN++;
    s = S.st(mask);
    rep.masks.push(mask);
    rep.ticks++;
    if (o.onTick) o.onTick(s, i, mask);
    if (sawEnding && s.mode === 0) { break; }
  }
  rep.state = s;
  rep.score = s.run;
  return rep;
}
module.exports.driveGame = driveGame;
