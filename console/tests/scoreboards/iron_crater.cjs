'use strict';
// Global Scoreboard on IRON CRATER (board "main": the 1P campaign score g_score, final when all your tanks are lost
// or stage 5 is cleared). A 2P hotseat game is never scored. See console/tests/scoreboards_test.cjs.
const A = 16, B = 32, START = 64, SELECT = 128, RIGHT = 2;
const M_TITLE = 0, M_PLAY = 1, M_VICTORY = 2, M_OVER = 3;
const ST_AIM = 1;
const FIELDS = {
  mode: 'g_mode', t: 'g_t', state: 'g_state', stage: 'g_stage', score: 'g_score', hi: 'g_hi', vs: 'sbx_b(g_vs_p2)',
  hp0: 'tk_hp[0]', ang0: 'tk_ang[0]', crates: 'sbx_crates()', turn: 'g_turn_num',
};
const EXTRA = `fn sbx_crates() -> i64 { let mut n: i64 = 0; for (let mut i: i64 = 0; i < MAX_BLOCKS; i += 1) { if (bl_act[i] != 0 && bl_knd[i] == 2) { n += 1; } } return n; }`;

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  const src = H.readCart(root, 'iron_crater');
  const load = (s, online, inject) => H.loadCart(M, { src: s, online, seed: 11, fields: FIELDS, inject: inject || '', extra: EXTRA });
  const noReq = (c) => c.takeRequest().type === 0;

  // A scripted game that is cleared stage by stage (the enemy tanks are removed and advance_turn() runs, the cart's own
  // path to ST_CLEAR and its 200 + 3 * hp bonus), and in which P1 loses all its tanks on stage `dieAt` (0 = never).
  function game(s0, o) {
    const inject = `if (g_mode == M_PLAY && g_state == ST_AIM && g_st_t > 10) { if (${o.dieAt || 0} == g_stage) { tk_alive[0] = 0; tk_hp[0] = 0; advance_turn(); } else { tk_alive[1] = 0; tk_alive[2] = 0; advance_turn(); } }`;
    const c = load(s0, o.online !== false, inject);
    c.tick(0);
    if (o.vs) c.tick(RIGHT);          // RIGHT toggles 1P / 2P on the title
    let s = c.tick(A);
    if (s.mode !== M_PLAY) throw new Error('A did not start the game');
    for (let i = 0; i < 6000; i++) {
      s = c.tick(0);
      if ((s.mode === M_VICTORY || s.mode === M_OVER) && s.t > 37) return { c, s };
    }
    throw new Error('the game never ended');
  }

  // (a) offline: the title SELECT still toggles 1P/2P, in play SELECT still flips the turret, the end screen opens nothing
  function chkOffline(s0, say) {
    const c = load(s0, false);
    c.tick(0);
    let s = c.tick(SELECT);
    say(s.vs === 1 && !s.lb.open, 'offline, title: SELECT toggles 1P/2P and opens no board');
    c.tick(0);
    s = c.tick(SELECT);
    say(s.vs === 0, 'offline, title: and toggles back');
    say(noReq(c), 'offline, title: nothing queued');
    c.tick(A);
    let a0 = 0;
    for (let i = 0; i < 400; i++) { s = c.tick(0); if (s.state === ST_AIM) { a0 = s.ang0; break; } }
    s = c.tick(SELECT);
    say(s.ang0 === 180 - a0 && !s.lb.open, 'offline, play: SELECT still flips the turret');
    const g = game(s0, { online: false, dieAt: 2 });
    const s2 = g.c.tick(SELECT);
    say(g.s.mode === M_OVER && !s2.lb.open && noReq(g.c), 'offline, end screen: SELECT opens nothing and queues nothing');
  }

  // (b) online: SELECT on the title opens the board and fetches main (no 1P/2P toggle); in play it still flips the turret
  function chkBrowse(s0, say) {
    const c = load(s0, true);
    c.tick(0);
    let s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runMode && s.vs === 0, 'title: SELECT opens the board and does not toggle 1P/2P');
    const r = c.takeRequest();
    say(r.type === 1 && r.board === 'main', 'title: SELECT queues lb_fetch("main")');
    const t0 = s.t;
    c.setStatus(2);
    s = c.run(15, 0);
    say(s.lb.open && s.t === t0, 'the game is frozen while the board is open');
    s = c.tick(A);
    say(s.lb.open && s.mode === M_TITLE, 'A on a browse board starts nothing');
    s = c.tick(B);
    say(!s.lb.open && noReq(c), 'B closes the board and queues nothing');
    s = c.tick(RIGHT);
    say(s.vs === 1, 'RIGHT still toggles 1P/2P online');
    c.tick(RIGHT);
    c.tick(A);
    let a0 = 0;
    for (let i = 0; i < 400; i++) { s = c.tick(0); if (s.state === ST_AIM) { a0 = s.ang0; break; } }
    s = c.tick(SELECT);
    say(s.ang0 === 180 - a0 && !s.lb.open && noReq(c), 'play: online SELECT still flips the turret');
  }

  // (c) one submit per finished 1P campaign, with its g_score; reopening queues none; retry; a new game clears
  function chkSubmit(s0, say) {
    // a play segment: the player fires round after round; no request, crates never increase, the score never drops
    {
      const c = load(s0, true);
      c.tick(0); c.tick(A);
      let reqs = 0, prevScore = 0, maxCrates = 0, up = true, turn0 = 0, turnN = 0, mono = true;
      for (let i = 0; i < 2600; i++) {
        let m = 0;
        const ph = i % 70;
        if (ph < 38) m |= A;
        if (ph > 45 && ph < 52) m |= 4;      // UP nudges the barrel
        const s = c.tick(m);
        if (c.takeRequest().type !== 0) reqs++;
        if (s.score < prevScore) mono = false;
        prevScore = s.score;
        maxCrates = Math.max(maxCrates, s.crates);
        if (i === 100) turn0 = s.turn;
        turnN = s.turn;
        if (s.mode !== M_PLAY) break;
      }
      say(reqs === 0, 'a play segment of up to 2600 ticks with A presses queued no request');
      say(turnN > turn0, 'the play segment went through several turns (' + turn0 + ' -> ' + turnN + ')');
      say(maxCrates <= 1 && mono, 'the stage has at most one crate and the score never drops (crates ' + maxCrates + ')');
    }
    const g = game(s0, { dieAt: 3 });
    const c = g.c;
    let s = g.s;
    const score1 = s.score;
    say(s.mode === M_OVER && s.stage === 3 && score1 > 0, 'a campaign lost on stage 3 ended with ' + score1);
    say(s.lb.runOpen && s.lb.runScore === score1 && s.lb.runBoard === 0, 'the latch opens with g_score');
    say(noReq(c), 'the end queues nothing');
    s = c.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'SELECT on the end screen opens initials entry');
    let r = c.takeRequest();
    say(r.type === 1 && r.board === 'main', 'opening fetches "main"');
    c.setStatus(2); c.run(9, 0);
    say(noReq(c), 'nothing is queued while the initials are shown');
    c.tick(A);
    r = c.takeRequest();
    say(r.type === 2 && r.board === 'main' && r.score === score1 && r.tag === 'EMB', 'A posts g_score to "main" (' + JSON.stringify(r) + ')');
    say(noReq(c), 'one press, one request');
    c.setMyRank(2); c.setStatus(2);
    s = c.tick(0);
    say(!s.lb.runOpen && !s.lb.subWait, 'a settled post leaves the latch closed');
    c.tick(A);
    say(noReq(c), 'A after the post queues nothing');
    s = c.tick(B);
    say(!s.lb.open && s.mode === M_OVER, 'B closes the board and stays on the end screen');
    s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runOpen, 'reopening on the same screen is browse only');
    say(c.takeRequest().type === 1, 'reopening queues a fetch, not a post');
    c.setStatus(2); c.run(10, 0); c.tick(A); c.tick(0); c.tick(START);
    say(noReq(c), 'A or START on the reopened board queues nothing');
    c.tick(B);
    s = c.tick(A);
    say(s.mode === M_PLAY && !s.lb.runOpen && !s.lb.sent, 'A starts a new game and closes the latch');

    // a failed post can be sent again, once (a full campaign this time)
    const v = game(s0, {});
    const c2 = v.c;
    say(v.s.mode === M_VICTORY && v.s.lb.runOpen && v.s.lb.runScore === v.s.score && v.s.score >= 5 * 200, 'stage 5 cleared: M_VICTORY with latch open and g_score ' + v.s.score);
    c2.tick(SELECT); c2.takeRequest(); c2.setStatus(2); c2.run(9, 0);
    c2.tick(A);
    r = c2.takeRequest();
    say(r.type === 2 && r.score === v.s.score, 'the victory posts g_score');
    c2.setStatus(3);
    s = c2.tick(0);
    say(s.lb.runOpen && s.lb.failed, 'a failed post opens the latch again');
    c2.tick(A);
    r = c2.takeRequest();
    say(r.type === 2 && r.score === v.s.score && r.board === 'main', 'A sends the failed score again');
    say(noReq(c2), 'the retry is one request');
    c2.setStatus(2); c2.tick(0); c2.tick(A);
    say(noReq(c2), 'after the retry is accepted, A queues nothing');
  }

  // (d) the metric: g_score is the sum of the stage bonuses of the cleared stages here; 2P is never scored
  function chkMetric(s0, say) {
    const v = game(s0, {});
    // five stage clears at hp 100: 200 + 3 * 100 each (the player is untouched in this script)
    say(v.s.hp0 === 100 && v.s.score === 5 * (200 + 3 * 100), 'five stage clears score 5 x (200 + 3 hp) = ' + v.s.score);
    const l = game(s0, { dieAt: 3 });
    say(l.s.score === 2 * (200 + 3 * 100) && l.s.lb.runScore === 1000, 'two cleared stages then a loss: the loss scores what was earned (' + l.s.lb.runScore + ')');
    const p2l = game(s0, { vs: true, dieAt: 1 });
    say(p2l.s.vs === 1 && p2l.s.mode === M_OVER && !p2l.s.lb.runOpen, '2P: P1 losing leaves the latch closed');
    p2l.c.tick(SELECT); p2l.c.takeRequest(); p2l.c.setStatus(2); p2l.c.run(12, 0); p2l.c.tick(A);
    say(noReq(p2l.c), '2P: nothing can be submitted after a loss');
    const p2w = game(s0, { vs: true });
    say(p2w.s.vs === 1 && p2w.s.mode === M_VICTORY && !p2w.s.lb.runOpen, '2P: P1 winning leaves the latch closed');
    p2w.c.tick(SELECT); p2w.c.takeRequest(); p2w.c.setStatus(2); p2w.c.run(12, 0); p2w.c.tick(A);
    say(noReq(p2w.c), '2P: nothing can be submitted after a win');
  }

  H.verify(check, 'offline: SELECT opens no board; the title toggle and the turret flip stay', chkOffline, src, [
    { name: 'dropping the lb_available() guard on the title SELECT', patches: ['if (btnp(SELECT) && lb_available() != 0) {\n            lb_ui_open_browse(0);', 'if (btnp(SELECT)) {\n            lb_ui_open_browse(0);'] },
    { name: 'dropping the lb_available() guard on the end-screen SELECT', patches: ['if (btnp(SELECT) && lb_available() != 0) {\n            lb_ui_open_run();', 'if (btnp(SELECT)) {\n            lb_ui_open_run();'] },
  ]);
  H.verify(check, 'online: SELECT on the title opens the board and fetches main', chkBrowse, src, [
    { name: 'removing the title SELECT branch', patches: ['if (btnp(SELECT) && lb_available() != 0) {\n            lb_ui_open_browse(0);', 'if (false) {\n            lb_ui_open_browse(0);'] },
    { name: 'letting the game step under the board', patches: ['if (lb_ui_tick()) { lb_ui_draw(); }\n        return;\n    }', 'if (lb_ui_tick()) { lb_ui_draw(); }\n    }'] },
  ]);
  H.verify(check, 'one submit per finished campaign, at the end only, with the retry', chkSubmit, src, [
    { name: 'not closing the latch when the post is queued', patches: ['g_lb_run_open = false;\n                    g_lb_sub_wait = true;', 'g_lb_sub_wait = true;'] },
    { name: 'not reopening the latch after a failed post', patches: ['g_lb_run_open = true;\n        g_lb_sent = false;\n        g_lb_failed = true;', 'g_lb_sent = false;\n        g_lb_failed = true;'] },
    { name: 'calling lb_ui_run_end from the per-tick end-screen branch', patches: ['    draw_end_screen();\n    if (lb_ui_auto_tick())', '    draw_end_screen();\n    lb_ui_run_end(g_score, 0);\n    if (lb_ui_auto_tick())'] },
    { name: 'removing the new-game latch reset', patches: ['    lb_ui_run_begin();\n    start_stage(1);', '    start_stage(1);'] },
    { name: 'not scoring the stage 5 victory', patches: ['            lb_ui_run_end_best(g_score, 0, !g_vs_p2 && g_newbest);\n            g_winner = 0;', '            g_winner = 0;'] },
  ]);
  H.verify(check, 'the metric: g_score of a 1P campaign; 2P is never scored', chkMetric, src, [
    { name: 'letting 2P losses submit', patches: ['lb_ui_run_end_best(g_vs_p2 ? 0 : g_score, 0, !g_vs_p2 && g_newbest);', 'lb_ui_run_end_best(g_vs_p2 ? 5 : g_score, 0, !g_vs_p2 && g_newbest);'] },
    { name: 'letting 2P wins submit', patches: ['lb_ui_run_end(0, 0);   // a 2P game is never scored', 'lb_ui_run_end(5, 0);'] },
    { name: 'submitting the best score instead of the run score', patches: ['lb_ui_run_end_best(g_vs_p2 ? 0 : g_score, 0, !g_vs_p2 && g_newbest);', 'lb_ui_run_end_best(g_vs_p2 ? 0 : g_hi + 1, 0, !g_vs_p2 && g_newbest);'] },
  ]);
};
