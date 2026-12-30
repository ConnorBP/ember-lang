'use strict';
// Global Scoreboard v2 spec for RIDGE RUN (board "main": g_score at game over).
const A = 16, B = 32, SELECT = 128;
const M_TITLE = 0, M_OVER = 2;
const FIELDS = { mode: 'g_mode', t: 'g_t', score: 'g_score' };

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  const src = H.readCart(root, 'ridge_run');
  const load = (s, online, inject) => H.loadCart(M, { src: s, online, seed: 11, fields: FIELDS, inject: inject || '' });
  const noReq = (c) => c.takeRequest().type === 0;

  function finishRun(s0, online, score) {
    const c = load(s0, online, `if (g_mode == M_PLAY && g_t == 5) { g_score = ${score}; trigger_game_over(OVER_FUEL); }`);
    c.tick(0);
    let s = c.tick(A);
    for (let i = 0; i < 200; i++) {
      s = c.tick(0);
      if (s.mode === M_OVER && s.t > 21) return { c, s };
    }
    throw new Error('ridge_run never reached M_OVER');
  }

  function chkOffline(s0, say) {
    const c = load(s0, false);
    c.tick(0);
    const s = c.tick(SELECT);
    say(!s.lb.open && noReq(c), 'offline, title: SELECT opens no board and queues nothing');
    const g = finishRun(s0, false, 700);
    const s2 = g.c.tick(SELECT);
    say(!s2.lb.open && noReq(g.c), 'offline, end screen: SELECT opens no board and queues nothing');
  }

  function chkBrowse(s0, say) {
    const c = load(s0, true);
    c.tick(0);
    let s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runMode, 'title: SELECT opens browse board');
    const r = c.takeRequest();
    say(r.type === 1 && r.board === 'main', 'title: SELECT queues lb_fetch("main")');
    const score0 = s.score; c.setStatus(2);
    s = c.run(10, 0);
    say(s.lb.open && s.mode === M_TITLE && s.score === score0, 'board stays open on title with attract score frozen');
    s = c.tick(A);
    say(s.lb.open && s.mode === M_TITLE, 'A on browse board starts nothing');
    s = c.tick(B);
    say(!s.lb.open && noReq(c), 'B closes browse board');
  }

  function chkSubmit(s0, say) {
    const g = finishRun(s0, true, 2300);
    const c = g.c; let s = g.s;
    say(s.lb.runOpen && s.lb.runScore === 2300 && s.lb.runBoard === 0, 'latch opens with g_score=2300');
    say(noReq(c), 'game over queues nothing by itself');
    s = c.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'end-screen SELECT opens initials entry');
    const rf = c.takeRequest();
    say(rf.type === 1 && rf.board === 'main', 'opening fetches main');
    c.setStatus(2); c.run(9, 0);
    c.tick(A);
    const r = c.takeRequest();
    say(r.type === 2 && r.board === 'main' && r.score === 2300 && r.tag === 'EMB', 'A posts score once');
    say(noReq(c), 'one press, one request');
    c.setStatus(3); s = c.tick(0);
    say(s.lb.runOpen && s.lb.failed, 'failed post reopens latch');
    c.tick(A);
    const r2 = c.takeRequest();
    say(r2.type === 2 && r2.score === 2300, 'A retries failed post');
    c.setMyRank(1); c.setStatus(2); s = c.tick(0);
    say(!s.lb.runOpen && !s.lb.subWait, 'settled post closes latch');
    c.tick(A); say(noReq(c), 'A after settled post queues nothing');
    c.tick(B);
    s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runOpen, 'reopening on same end screen is browse only');
    say(c.takeRequest().type === 1, 'reopening fetches, never posts');
    c.tick(B);
    s = c.tick(A);
    say(!s.lb.runOpen && !s.lb.sent, 'new game closes latch');
  }

  H.verify(check, 'offline: SELECT opens no board', chkOffline, src, [
    { name: 'dropping lb_available guard on title SELECT', patches: ['if (btnp(SELECT) && lb_available() != 0) {\n            lb_ui_open_browse(0);', 'if (btnp(SELECT)) {\n            lb_ui_open_browse(0);'] },
    { name: 'dropping lb_available guard on end-screen SELECT', patches: ['if (btnp(SELECT) && lb_available() != 0) {\n                lb_ui_open_run();', 'if (btnp(SELECT)) {\n                lb_ui_open_run();'] },
  ]);
  H.verify(check, 'online: title SELECT opens browse board', chkBrowse, src, [
    { name: 'removing title SELECT branch', patches: ['if (btnp(SELECT) && lb_available() != 0) {\n            lb_ui_open_browse(0);', 'if (false) {\n            lb_ui_open_browse(0);'] },
  ]);
  H.verify(check, 'one submit per run, retry on failure, new game resets latch', chkSubmit, src, [
    { name: 'not closing latch when post queued', patches: ['g_lb_run_open = false;\n                    g_lb_sub_wait = true;', 'g_lb_sub_wait = true;'] },
    { name: 'not reopening latch after failed post', patches: ['g_lb_run_open = true;\n        g_lb_sent = false;\n        g_lb_failed = true;', 'g_lb_sent = false;\n        g_lb_failed = true;'] },
    { name: 'removing lb_ui_run_begin in launch_play_run', patches: ['fn launch_play_run() {\n    lb_ui_run_begin();', 'fn launch_play_run() {'] },
  ]);
};
