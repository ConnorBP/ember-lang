// Global Scoreboard on WYRM GRID: three boards, one per mode (main = CLASSIC, portals, duel); SELECT on the title opens the board of the
// selected mode, SELECT on the game-over screen the entry, B leads back to the title (SELECT does too while offline).
'use strict';
const { scoreboardSpec, BTN } = require('../showcase_lib.cjs');
module.exports = scoreboardSpec({
  id: 'wyrm_grid',
  fields: { st: '(g_state as i64)', frozen: 'g_demo_t', score: 'g_score', sel: 'g_menu_sel' },
  isTitle: (s) => s.st === 0, isPlay: (s) => s.st === 1, isOver: (s) => s.st === 4,
  forceInject: 'if (sbx_t >= 8 && !sbx_done && g_state == Wyrm::State::Play) { sbx_done = true; g_score = 4321; trigger_game_over(1); }',
  score: 4321, overLock: 30, overSel: 'title',
  pickBoard: (c, idx, press) => { let s = null; for (let i = 0; i < idx; i++) s = press(c, BTN.D); return s || c.tick(0); },
  titleBoard: 'portals', overBoard: 'portals', overBoardIdx: 1,
  pauseSelect: (c, check, press) => {
    let s = c.tick(BTN.START);
    check(s.st === 2, 'wyrm_grid pause: START pauses');
    s = c.tick(BTN.SELECT);
    check(s.st === 0 && !s.lb.open, 'wyrm_grid pause: SELECT still leads to the title');
  },
});
