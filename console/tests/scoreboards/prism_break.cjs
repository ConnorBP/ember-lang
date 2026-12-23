// Global Scoreboard on PRISM BREAK: one board, the score; SELECT on the title and on the end screens opens the board while online
// (B switches the music there instead); in play and on pause SELECT still switches the music.
'use strict';
const { scoreboardSpec, BTN } = require('../showcase_lib.cjs');
module.exports = scoreboardSpec({
  id: 'prism_break',
  fields: { st: 'g_mode', frozen: 'g_ticks', score: 'g_score', muted: 'g_music_muted' },
  isTitle: (s) => s.st === 0, isPlay: (s) => s.st === 1, isOver: (s) => s.st >= 4,
  // one life, the ball dropped out of the field: the run ends
  forceInject: 'if (sbx_t >= 8 && g_mode == 1) { if (!sbx_done) { sbx_done = true; g_lives = 1; g_score = 4321; } if (sbx_t >= 12 && g_balls.len > 0) { g_balls[0].stuck = 0 as i32; g_balls[0].y = 170 * FP; g_balls[0].vy = FP; } }',
  score: 4321, overLock: 5, titleSel: 'muted', playSel: 'muted', overSel: 'muted', moved: { field: 'muted', what: 'music switch' },
  pauseSelect: (c, check) => {
    let s = c.tick(BTN.START);
    check(s.st === 3, 'prism_break pause: START pauses');
    const v = s.muted;
    s = c.tick(BTN.SELECT);
    check(s.st === 3 && s.muted !== v && !s.lb.open, 'prism_break pause: SELECT still switches the music');
  },
});
