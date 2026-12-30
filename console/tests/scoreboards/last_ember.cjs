'use strict';
// Global Scoreboard on LAST EMBER (board "main": the run score g_score, final when the flame goes out).
// See console/tests/scoreboards_test.cjs. Every check runs on the real cart and on patched carts (negative controls).
const A = 16, B = 32, START = 64, SELECT = 128;
const M_TITLE = 0, M_PLAY = 1, M_OVER = 2;
const FIELDS = { mode: 'g_mode', t: 'g_t', score: 'g_score', hi: 'g_hi', heat: 'g_heat', paused: 'sbx_b(g_paused)', dist: 'g_dist', debug: 'sbx_b(g_debug)' };
// an idle flame (no input at all) must be dead within this many ticks of the run start; measured on seeds 1..8
const IDLE_DEATH_BOUND = 700;

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  const src = H.readCart(root, 'last_ember');
  const load = (s, online, seed) => H.loadCart(M, { src: s, online, seed: seed || 42, fields: FIELDS });

  // from the title to the play mode: tick 1 idle, then A
  function startRun(c) { c.tick(0); const s = c.tick(A); if (s.mode !== M_PLAY) throw new Error('A did not start a run'); return s; }
  // idle until the flame is out and the over screen accepts input (g_t > 40); returns the state there
  function idleToOver(c, limit) {
    let s = null;
    for (let i = 0; i < (limit || 4000); i++) {
      s = c.tick(0);
      if (s.mode === M_OVER && s.t > 41) return s;
    }
    throw new Error('the flame never went out');
  }
  const noReq = (c) => c.takeRequest().type === 0;

  // (a) offline: SELECT opens nothing and queues nothing; it is still the hitbox key on every screen
  function chkOffline(s0, say) {
    const c = load(s0, false);
    c.tick(0);
    let s = c.tick(SELECT);
    say(!s.lb.open && s.debug === 1, 'offline, title: SELECT toggles hitboxes and opens no board');
    say(noReq(c), 'offline, title: SELECT queues no request');
    startRun(c);
    s = c.tick(SELECT);
    say(!s.lb.open && s.debug === 0, 'offline, play: SELECT toggles hitboxes back');
    s = idleToOver(c);
    const before = s.debug;
    s = c.tick(SELECT);
    say(!s.lb.open && s.debug !== before, 'offline, snuffed out: SELECT toggles hitboxes and opens no board');
    say(noReq(c), 'offline, snuffed out: no request queued');
    c.press(A, 2);
    say(c.takeRequest().type === 0 && !c.tick(0).lb.open, 'offline: nothing was queued or opened by playing on');
  }

  // (b) online, the title: SELECT opens the board (browse) and queues lb_fetch("main"); B closes it; play goes on
  function chkBrowse(s0, say) {
    const c = load(s0, true);
    c.tick(0);
    let s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runMode, 'title: SELECT opens the board in browse mode');
    const r = c.takeRequest();
    say(r.type === 1 && r.board === 'main', 'title: SELECT queues lb_fetch("main")');
    say(s.debug === 0, 'title: opening the board does not toggle hitboxes');
    const t0 = s.t;
    c.setEntries([{ tag: 'ACE', score: 25000 }]);
    c.setStatus(2);
    s = c.run(20, 0);
    say(s.lb.open && s.t === t0, 'the game is frozen while the board is open');
    s = c.tick(A);
    say(s.lb.open && s.mode === M_TITLE, 'A on a browse board does not start the game');
    s = c.tick(SELECT);
    say(c.takeRequest().type === 1, 'SELECT on the open board refreshes (queues a fetch)');
    c.setStatus(2);
    s = c.tick(B);
    say(!s.lb.open, 'B closes the board');
    say(noReq(c), 'closing queues nothing');
    const s2 = c.tick(0);
    say(s2.t > s.t - 0 && s2.mode === M_TITLE, 'the title plays on after the board closes');
    s = c.tick(A);
    say(s.mode === M_PLAY, 'A starts a run after the board');
    // in play SELECT is still the hitbox key
    s = c.tick(SELECT);
    say(!s.lb.open && s.debug === 1 && noReq(c), 'play: online SELECT is still the hitbox key');
  }

  // (b2) online, the snuffed-out screen before it takes input (g_t <= 40, the A: RELIGHT prompt is not up yet):
  // SELECT is still the hitbox key and opens nothing; once it takes input SELECT opens initials entry
  function chkEarlyOver(s0, say) {
    const c = load(s0, true);
    startRun(c);
    let s = null;
    for (let i = 0; i < 4000; i++) { s = c.tick(0); if (s.mode === M_OVER) break; }
    say(s.mode === M_OVER && s.t <= 2 && s.lb.runOpen, 'the flame is out and the screen has just come up (g_t ' + s.t + ')');
    const before = s.debug;
    s = c.tick(SELECT);
    say(!s.lb.open && s.debug !== before && noReq(c), 'SELECT before the screen takes input toggles hitboxes and opens no board');
    s = c.run(20, 0);
    s = c.tick(SELECT);
    say(!s.lb.open && s.t <= 40 && noReq(c), 'and still at g_t ' + s.t + ' (before 41)');
    s = c.run(25, 0);
    say(s.mode === M_OVER && s.t > 41, 'the screen takes input');
    s = c.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'SELECT then opens initials entry');
  }

  // (c) a play segment queues no submit; one submit at the run end, on the right board, with the run's score;
  // reopening queues none; a failed post can be sent again once; a new run clears the latch
  function chkSubmit(s0, say) {
    const c = load(s0, true);
    // a scripted play segment of 700+ ticks (A jumps, START pauses and resumes) that includes a run end
    c.tick(0);
    let deaths = 0, prev = M_TITLE, playReqs = 0, submitReqs = 0, lastScore = 0;
    for (let i = 0; i < 720; i++) {
      let m = 0;
      if (i % 24 === 0) m |= A;
      if (i === 100 || i === 110) m = START;
      const s = c.tick(m);
      if (s.mode === M_OVER && prev !== M_OVER) deaths++;
      prev = s.mode;
      const rq = c.takeRequest();
      if (rq.type === 2) submitReqs++;
      else if (rq.type !== 0 && deaths === 0) playReqs++;
      lastScore = s.score;
    }
    say(deaths >= 1, 'the play segment included a run end (' + deaths + ')');
    say(playReqs === 0 && submitReqs === 0, 'a 720-tick play segment with A and START presses queued no request before death and no accidental submit');

    // a fresh online run to its end
    const c2 = load(s0, true);
    startRun(c2);
    let s = idleToOver(c2);
    say(s.lb.runOpen && s.lb.runScore === s.score && s.score > 0, 'at the run end the latch is open with the run score (' + s.score + ')');
    say(s.lb.runBoard === 0, 'the run board is board 0');
    say(noReq(c2), 'no request is queued by the run end itself');
    const score1 = s.score;
    s = c2.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'SELECT on the snuffed-out screen opens initials entry');
    let r = c2.takeRequest();
    say(r.type === 1 && r.board === 'main', 'opening fetches "main"');
    c2.setEntries([{ tag: 'ACE', score: 25000 }]);
    c2.setStatus(2);
    c2.run(9, 0);
    say(noReq(c2), 'nothing is queued while the initials are shown');
    s = c2.tick(A);
    r = c2.takeRequest();
    say(r.type === 2 && r.board === 'main' && r.score === score1 && r.tag === 'EMB', 'A posts exactly the run score to "main" (' + JSON.stringify(r) + ')');
    say(noReq(c2), 'exactly one request for one press');
    say(!s.lb.runOpen && s.lb.subWait && s.lb.sent, 'the latch closes when the post is queued');
    c2.setMyRank(4); c2.setStatus(2);
    s = c2.tick(0);
    say(!s.lb.subWait && !s.lb.runOpen, 'a settled post clears the wait and the latch stays closed');
    c2.tick(A);
    say(noReq(c2), 'pressing A again after the post queues nothing');
    c2.tick(B);
    // reopen on the same screen: browse only, a refresh is queued, no second post
    s = c2.tick(SELECT);
    say(s.lb.open && !s.lb.runOpen, 'reopening on the same screen shows browse only');
    r = c2.takeRequest();
    say(r.type === 1, 'reopening queues a fetch, not a post');
    c2.setStatus(2);
    c2.run(10, 0);
    c2.tick(A); c2.tick(0); c2.tick(START);
    say(noReq(c2), 'A or START on the reopened board queues nothing (one submit per finished run)');
    c2.tick(B);
    // a new run clears the latch; its own end opens it again
    s = c2.tick(A);
    say(s.mode === M_PLAY && !s.lb.runOpen && !s.lb.sent, 'a new run closes the latch');

    // a failed post: the latch opens again and A sends the same score once more
    s = idleToOver(c2);
    const score2 = s.score;
    say(s.lb.runOpen && s.lb.runScore === score2, 'the second run end opens the latch with its own score');
    c2.tick(SELECT); c2.takeRequest(); c2.setStatus(2); c2.run(9, 0);
    c2.tick(A);
    r = c2.takeRequest();
    say(r.type === 2 && r.score === score2, 'the second run posts its own score');
    c2.setStatus(3);
    s = c2.tick(0);
    say(s.lb.runOpen && s.lb.failed && !s.lb.subWait, 'a failed post opens the latch again');
    c2.tick(A);
    r = c2.takeRequest();
    say(r.type === 2 && r.score === score2 && r.board === 'main', 'A sends the failed score again (the retry)');
    say(noReq(c2), 'the retry is one request');
    c2.setStatus(2);
    c2.tick(0); c2.tick(A);
    say(noReq(c2), 'after the retry is accepted, A queues nothing');
  }

  // (d) the metric: the score of a run is g_score at the run end (checked in chkSubmit); idling cannot farm; pause adds 0
  function chkMetric(s0, say) {
    let worst = 0;
    for (let seed = 1; seed <= 8; seed++) {
      const c = load(s0, true, seed);
      startRun(c);
      let died = -1;
      for (let i = 1; i <= IDLE_DEATH_BOUND + 50; i++) {
        const s = c.tick(0);
        if (s.mode === M_OVER) { died = i; break; }
      }
      say(died > 0 && died <= IDLE_DEATH_BOUND, 'seed ' + seed + ': an idle flame is out within ' + IDLE_DEATH_BOUND + ' ticks (' + died + ')');
      worst = Math.max(worst, died);
    }
    if (s0 === src) ctx.idleWorst = worst;
    const c = load(s0, true);
    startRun(c);
    let s = c.run(30, 0);
    s = c.tick(START);
    say(s.paused, 'START pauses');
    const frozen = { score: s.score, dist: s.dist };
    s = c.run(300, 0);
    say(s.score === frozen.score && s.dist === frozen.dist && s.mode === M_PLAY, 'a 300-tick pause adds no score and no distance');
  }

  H.verify(check, 'offline: SELECT never opens the board and stays the hitbox key', chkOffline, src, [
    { name: 'dropping the lb_available() guard on the title SELECT', patches: ['if (lb_available() != 0 && g_mode == M_TITLE) {', 'if (g_mode == M_TITLE) {'] },
    { name: 'dropping the lb_available() guard on the over-screen SELECT', patches: ['else if (lb_available() != 0 && g_mode == M_OVER && g_t > 40) {', 'else if (g_mode == M_OVER && g_t > 40) {'] },
  ]);
  H.verify(check, 'online: SELECT on the title opens the board and fetches main; B closes it', chkBrowse, src, [
    { name: 'removing the title SELECT branch', patches: ['if (lb_available() != 0 && g_mode == M_TITLE) { lb_ui_open_browse(0); lb_opened = true; }', 'if (false) { lb_ui_open_browse(0); lb_opened = true; }'] },
    { name: 'letting the game step under the board', patches: ['if (lb_ui_tick()) { tick_seq(); lb_ui_draw(); return; }', 'if (lb_ui_tick()) { lb_ui_draw(); }'] },
  ]);
  H.verify(check, 'online: SELECT on the snuffed-out screen opens the board only once it takes input', chkEarlyOver, src, [
    { name: 'opening the end-screen board before it takes input (the g_t > 40 guard removed)', patches: ['else if (lb_available() != 0 && g_mode == M_OVER && g_t > 40) {', 'else if (lb_available() != 0 && g_mode == M_OVER) {'] },
  ]);
  H.verify(check, 'one submit per finished run, at the run end only, with the retry', chkSubmit, src, [
    { name: 'not closing the latch when the post is queued', patches: ['g_lb_run_open = false;\n                    g_lb_sub_wait = true;', 'g_lb_sub_wait = true;'] },
    { name: 'not reopening the latch after a failed post', patches: ['g_lb_run_open = true;\n        g_lb_sent = false;\n        g_lb_failed = true;', 'g_lb_sent = false;\n        g_lb_failed = true;'] },
    { name: 'calling lb_ui_run_end from the per-tick run-end branch', patches: ['    if (g_mode == M_OVER) {\n        color(VOID); rect(22, 34, 116, 64);', '    if (g_mode == M_OVER) {\n        lb_ui_run_end(g_score, 0);\n        color(VOID); rect(22, 34, 116, 64);'] },
    { name: 'submitting g_hi instead of g_score', patches: ['lb_ui_run_end_best(g_score, 0, is_new_best);', 'lb_ui_run_end_best(g_hi + 1, 0, is_new_best);'] },
    { name: 'removing the new-run latch reset', patches: ['    lb_ui_run_begin();\n}', '}'] },
  ]);
  H.verify(check, 'the metric: idle runs end soon, pause adds nothing', chkMetric, src, [
    { name: 'a flame that never dies (no hit)', patches: ['    g_heat -= 1;\n    g_shake = 8; g_hflash = 2;', '    g_shake = 8; g_hflash = 2;'] },
    { name: 'score that grows while paused', patches: ['        if (!g_paused) {\n            update_play();', '        if (g_paused) { g_score += 1; }\n        if (!g_paused) {\n            update_play();'] },
  ]);
  // (e) auto-submit on new personal best: 45-tick countdown, A jumps straight to submit, B mash guard, non-best stays quiet
  function chkAutoSubmit(s0, say) {
    // 1. Auto-open after countdown on new best
    const c1 = load(s0, true);
    startRun(c1);
    let s = idleToOver(c1);
    say(s.lb.runOpen && !s.lb.open, 'new best: still showing over screen before countdown ends');
    let opened = false;
    for (let i = 0; i < 60; i++) { s = c1.tick(0); if (s.lb.open) { opened = true; break; } }
    say(opened && s.lb.runMode && s.lb.runOpen, 'new best: submit overlay auto-opens after countdown');
    const r1 = c1.takeRequest();
    say(r1.type === 1 && r1.board === 'main', 'auto-open fetches "main"');
    // B within 24-tick mash guard is ignored
    s = c1.tick(B);
    say(s.lb.open, 'auto-open: early B is ignored by mash guard');
    // A within 24-tick mash guard does not submit
    s = c1.tick(A);
    say(noReq(c1) && s.lb.runOpen, 'auto-open: early A is ignored by mash guard');
    c1.run(25, 0);
    s = c1.tick(B);
    say(!s.lb.open && s.lb.runOpen, 'auto-open: B after guard dismisses while keeping latch open');
    // 2. Pressing A during countdown (> 15 elapsed) jumps straight into submit instead of restarting
    const c2 = load(s0, true);
    startRun(c2);
    s = idleToOver(c2);
    say(!s.lb.open && s.mode === M_OVER, 'jump test: over screen reached');
    s = c2.tick(A);
    say(s.lb.open && s.lb.runOpen && s.mode === M_OVER, 'pressing A on new-best end screen jumps into submit instead of wiping score');
    // 3. Non-best run does NOT auto-open (pre-seeded high score > run score)
    const c3 = H.loadCart(M, { src: s0, online: true, seed: 42, fields: FIELDS, inject: 'if (g_hi < 999999) { g_hi = 999999; }' });
    startRun(c3);
    s = idleToOver(c3);
    say(s.score < s.hi, 'non-best test: run score (' + s.score + ') is below g_hi (' + s.hi + ')');
    for (let i = 0; i < 60; i++) s = c3.tick(0);
    say(!s.lb.open && s.lb.runOpen, 'non-best run does not auto-open (latch stays open for SELECT)');
  }

  H.verify(check, 'auto-submit opens on new personal best with mash guard', chkAutoSubmit, src, [
    { name: 'passing false as is_new_best', patches: ['lb_ui_run_end_best(g_score, 0, is_new_best);', 'lb_ui_run_end_best(g_score, 0, false);'] },
  ]);

  console.log('   idle flame: worst run-start-to-out ' + ctx.idleWorst + ' ticks (bound ' + IDLE_DEATH_BOUND + ')');
};
