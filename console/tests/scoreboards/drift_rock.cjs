// Global Scoreboard on DRIFT ROCK: one board, the score; SELECT on the title and on the game-over screen opens the board while online
// (B steps the volume there instead); in play and on pause SELECT still steps the volume.
'use strict';
const { scoreboardSpec, BTN } = require('../showcase_lib.cjs');
module.exports = scoreboardSpec({
  id: 'drift_rock',
  fields: { st: 'g_phase', frozen: 'g_tick_n', score: 'g_score', vol: 'g_mu_vol' },
  isTitle: (s) => s.st === 0, isPlay: (s) => s.st === 1, isOver: (s) => s.st === 4,
  forceInject: 'if (sbx_t >= 8 && !sbx_done && g_phase == 1) { sbx_done = true; g_lives = 1; g_score = 4321; g_ship.invuln = 0; kill_ship(); }',
  score: 4321, overLock: 5, titleSel: 'vol', playSel: 'vol', overSel: 'vol', moved: { field: 'vol', what: 'volume step' },
  pauseSelect: (c, check) => {
    let s = c.tick(BTN.START);
    check(s.st === 3, 'drift_rock pause: START pauses');
    const v = s.vol;
    s = c.tick(BTN.SELECT);
    check(s.st === 3 && s.vol !== v && !s.lb.open, 'drift_rock pause: SELECT still steps the volume');
  },
});
