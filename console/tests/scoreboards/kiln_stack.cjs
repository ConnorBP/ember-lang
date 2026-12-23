// Global Scoreboard on KILN STACK: one board, the score; SELECT on the title opens it, on the game-over screen the entry (B leads back to the
// title there; SELECT does while offline); SELECT in play still rotates counter-clockwise.
'use strict';
const { scoreboardSpec, BTN } = require('../showcase_lib.cjs');
module.exports = scoreboardSpec({
  id: 'kiln_stack',
  fields: { st: 'g_scene', frozen: 'g_title_tick', score: 'g_score', rot: 'g_active.rot' },
  isTitle: (s) => s.st === 0, isPlay: (s) => s.st === 1, isOver: (s) => s.st >= 3,
  // fill the top rows, then drop: the next piece cannot spawn
  forceInject: 'if (sbx_t >= 8 && !sbx_done && g_scene == 1) { sbx_done = true; g_score = 4321; for (let mut i: i64 = 0; i < 60; i += 1) { g_board[i] = 1; } }',
  score: 4321, overSel: 'title', playSel: 'rot', overKeys: (i) => (i % 8 === 3 ? BTN.U : 0), overLock: 5,
  pauseSelect: (c, check) => {
    let s = c.tick(BTN.START);
    check(s.st === 2, 'kiln_stack pause: START pauses');
    s = c.tick(BTN.SELECT);
    check(s.st === 0 && !s.lb.open, 'kiln_stack pause: SELECT still leads to the title');
  },
});
