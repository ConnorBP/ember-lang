// Global Scoreboard on LANTERN CROSS: one board, the score; SELECT on the title and on the game-over screen opens the board while online
// (B mutes there instead); in play and on pause SELECT still mutes.
'use strict';
const { scoreboardSpec, BTN } = require('../showcase_lib.cjs');
module.exports = scoreboardSpec({
  id: 'lantern_cross',
  fields: { st: 'g_scene', frozen: 'g_tick_count', score: 'g_score', muted: 'g_muted' },
  isTitle: (s) => s.st === 0, isPlay: (s) => s.st === 1, isOver: (s) => s.st === 4,
  forceInject: 'if (sbx_t >= 8 && !sbx_done && g_scene == 1) { sbx_done = true; g_lives = 1; g_score = 4321; kill_frog(true); }',
  score: 4321, overLock: 5, titleSel: 'muted', playSel: 'muted', overSel: 'muted', moved: { field: 'muted', what: 'mute' },
  pauseSelect: (c, check) => {
    let s = c.tick(BTN.START);
    check(s.st === 2, 'lantern_cross pause: START pauses');
    const v = s.muted;
    s = c.tick(BTN.SELECT);
    check(s.st === 2 && s.muted !== v && !s.lb.open, 'lantern_cross pause: SELECT still mutes');
  },
});
