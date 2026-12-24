// Global Scoreboard on STEAMWORKS: one board, "main" = the sum of the best marks of all chambers (at most 1000 each). It is sent only when a
// chamber's best mark rises (the win screen is the run-end screen: the latch opens with the new total); SELECT on the title opens the board
// online, SELECT on the win screen opens the entry while the latch is open (offline it still repeats the chamber).
'use strict';
const { scoreboardSpec, BTN } = require('../showcase_lib.cjs');
module.exports = scoreboardSpec({
  id: 'steamworks',
  fields: { st: 'g_mode', frozen: 'g_tick', score: 'g_last_mark', paused: 'g_paused ? 1 : 0', lv: 'g_lv' },
  isTitle: (s) => s.st === 0, isPlay: (s) => s.st === 2, isOver: (s) => s.st === 3,
  // a fresh game starts with practice piece 1: it is skipped first (a piece never gives a mark); then the first chamber is won at once: no moves, no lost cells, no time: the mark is 1000 and it is the only mark, so the total is 1000
  forceInject: 'if (sbx_t >= 8 && g_pz >= 0 && g_mode == 2) { pz_skip_all(); sbx_t = 0; }\n  if (sbx_t >= 8 && !sbx_done && g_mode == 2) { sbx_done = true; g_won = true; }',
  score: 1000, overLock: 25, overSel: 'st',
  pauseSelect: (c, check) => {
    let s = c.tick(BTN.START);
    check(s.paused === 1, 'steamworks pause: START pauses');
    s = c.tick(BTN.SELECT);
    check(s.paused === 1 && !s.lb.open, 'steamworks pause: SELECT opens no board');
  },
});
