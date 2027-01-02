'use strict';
// Global Scoreboard on EMBER PONG (board "main": the score of a won 1P match).
//   points = tier (1000 SPARK, 2000 FLAME, 3000 INFERNO) + 150 for each point the AI did not score
//            + 5 for each second under the tier's par LB_TIME_PAR_SECS[g_opt] (counted in unpaused play ticks only); the
//            pars are measured: see the pin checks at the end and console/tests/scoreboards/pars.json
// A loss and a 2P match end with no points, so their latch stays closed. See console/tests/scoreboards_test.cjs.
const A = 16, B = 32, START = 64, SELECT = 128, RIGHT = 2;
const M_TITLE = 0, M_PLAY = 1, M_END = 2;
const FIELDS = { mode: 'g_mode', t: 'g_t', opt: 'g_opt', s0: 'g_score0', s1: 'g_score1', mt: 'g_match_ticks', paused: 'sbx_b(g_paused)', winner: 'g_winner' };

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  const pristine = H.readCart(root, 'ember_pong');
  // the board is live (EP_PAR_MEASURED 1 since the owner chose the capped speed bonus). The gate stays in the cart as a switch:
  // `dark` is the cart with it off (a won match scores 0 and posts nothing, see chkUnmeasured), and GATE turns it on again
  const GATE = ['const EP_PAR_MEASURED: i64 = 0;', 'const EP_PAR_MEASURED: i64 = 1;'];
  const src = pristine;
  const dark = H.patchSource(pristine, [GATE[1], GATE[0]]);
  const SPEED_CAP = +/^const EP_SPEED_CAP: i64 = (\d+);/m.exec(src)[1];
  const load = (s, online, inject) => H.loadCart(M, { src: s, online, seed: 7, fields: FIELDS, inject: inject || '' });
  const noReq = (c) => c.takeRequest().type === 0;
  const PARS = /^const LB_TIME_PAR_SECS: i64\[3\] = \[(\d+), (\d+), (\d+)\];/m.exec(src).slice(1).map(Number);
  const points = (opt, oppScore, ticks) => (opt + 1) * 1000 + (7 - oppScore) * 150 + Math.min(SPEED_CAP, Math.max(0, PARS[opt] - Math.floor(ticks / 60)) * 5);

  // pick the match choice on the title (RIGHT cycles SPARK, FLAME, INFERNO, 2P), then start the match with A.
  // The inject code ends the match at tick `at`: side 0 scores its 7th point (P1 wins) or side 1 does (P1 loses),
  // the other side holding `other` points. Returns the dump at the first tick of the end screen with input open.
  function match(s0, o) {
    // a long match: until the end tick both sides are held under 4 points, so the match cannot end by itself
    const hold = o.at > 1000 ? `if (frame() < ${o.at}) { if (g_score0 > 3) { g_score0 = 3; } if (g_score1 > 3) { g_score1 = 3; } }` : '';
    const inject = hold + `if (frame() == ${o.at}) { if (${o.lose ? 1 : 0} == 1) { g_score1 = 6; g_score0 = ${o.other}; score_goal(1, 70, false); } else { g_score0 = 6; g_score1 = ${o.other}; score_goal(0, 70, false); } }`;
    const c = load(s0, o.online !== false, inject);
    c.tick(0);
    for (let i = 0; i < o.opt; i++) c.tick(RIGHT), c.tick(0);
    let s = c.tick(A);
    if (s.mode !== M_PLAY) throw new Error('A did not start the match');
    const startTick = s.frame;
    let ticksIn = 0;
    for (let i = 0; i < Math.max(6000, o.at + 600); i++) {
      s = c.tick(0);
      if (s.mode === M_END && s.t > 25) { ticksIn = (s.frame - s.t) - startTick; break; }
    }
    if (s.mode !== M_END) throw new Error('the match never ended');
    return { c, s, ticksIn };
  }

  // (a) offline: SELECT on the title still cycles the mode, on the end screen it opens nothing, nothing is queued
  function chkOffline(s0, say) {
    const c = load(s0, false);
    c.tick(0);
    let s = c.tick(SELECT);
    say(s.opt === 1 && !s.lb.open, 'offline, title: SELECT cycles the mode as before');
    say(noReq(c), 'offline, title: nothing queued');
    const m = match(s0, { at: 120, opt: 0, other: 2, online: false });
    s = m.c.tick(SELECT);
    say(!m.s.lb.open && !s.lb.open && noReq(m.c), 'offline, end screen: SELECT opens nothing and queues nothing');
  }

  // (b) online: SELECT on the title opens the board (no mode cycle) and fetches main; B closes it
  function chkBrowse(s0, say) {
    const c = load(s0, true);
    c.tick(0);
    let s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runMode && s.opt === 0, 'title: SELECT opens the board and does not cycle the mode');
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
    s = c.tick(0);
    say(s.t > t0 && s.mode === M_TITLE, 'the title plays on');
    s = c.tick(RIGHT);
    say(s.opt === 1, 'RIGHT still cycles the mode online');
  }

  // (c) one submit per won match, with the formula; reopening queues none; a failed post is sent again; a new match clears
  function chkSubmit(s0, say) {
    const m = match(s0, { at: 150, opt: 2, other: 2 });
    const c = m.c;
    let s = m.s;
    const want = points(2, 2, s.mt);
    say(s.winner === 0 && s.s0 === 7 && s.s1 === 2, 'the injected INFERNO win is 7-2');
    say(s.lb.runOpen && s.lb.runScore === want && s.lb.runBoard === 0, 'the latch opens with the formula score ' + want + ' (got ' + s.lb.runScore + ')');
    say(noReq(c), 'the match end queues nothing');
    s = c.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'SELECT on the end screen opens initials entry');
    let r = c.takeRequest();
    say(r.type === 1 && r.board === 'main', 'opening fetches "main"');
    c.setStatus(2); c.run(9, 0);
    say(noReq(c), 'nothing is queued while the initials are shown');
    c.tick(A);
    r = c.takeRequest();
    say(r.type === 2 && r.board === 'main' && r.score === want && r.tag === 'EMB', 'A posts the formula score to "main" (' + JSON.stringify(r) + ')');
    say(noReq(c), 'one press, one request');
    c.setMyRank(3); c.setStatus(2);
    s = c.tick(0);
    say(!s.lb.runOpen && !s.lb.subWait, 'a settled post leaves the latch closed');
    c.tick(A);
    say(noReq(c), 'A after the post queues nothing');
    s = c.tick(B);
    say(!s.lb.open && s.mode === M_END, 'B closes the board and stays on the end screen');
    s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runOpen, 'reopening on the same screen is browse only');
    say(c.takeRequest().type === 1, 'reopening queues a fetch, not a post');
    c.setStatus(2); c.run(10, 0); c.tick(A); c.tick(0); c.tick(START);
    say(noReq(c), 'A or START on the reopened board queues nothing');
    c.tick(B);
    s = c.tick(A);
    say(s.mode === M_PLAY && !s.lb.runOpen && !s.lb.sent, 'A starts a rematch and closes the latch');

    // a failed post can be sent again, once (a SPARK win this time)
    const m2 = match(s0, { at: 150, opt: 0, other: 0 });
    const c2 = m2.c;
    const want2 = points(0, 0, m2.s.mt);
    c2.tick(SELECT); c2.takeRequest(); c2.setStatus(2); c2.run(9, 0);
    c2.tick(A);
    r = c2.takeRequest();
    say(r.type === 2 && r.score === want2, 'the SPARK shutout posts ' + want2);
    c2.setStatus(3);
    s = c2.tick(0);
    say(s.lb.runOpen && s.lb.failed, 'a failed post opens the latch again');
    c2.tick(A);
    r = c2.takeRequest();
    say(r.type === 2 && r.score === want2 && r.board === 'main', 'A sends the failed score again');
    say(noReq(c2), 'the retry is one request');
    c2.setStatus(2); c2.tick(0); c2.tick(A);
    say(noReq(c2), 'after the retry is accepted, A queues nothing');
  }

  // (d) the metric: the formula, ticks counted only unpaused, a loss and a 2P match never open the latch
  function chkMetric(s0, say) {
    for (const opt of [0, 1, 2]) {
      for (const other of [0, 6]) {
        const m = match(s0, { at: 90 + opt * 20, opt, other });
        say(m.s.lb.runScore === points(opt, other, m.s.mt), 'tier ' + opt + ', AI on ' + other + ': ' + m.s.lb.runScore + ' == ' + points(opt, other, m.s.mt));
      }
    }
    // the pars are per tier: a match that ends 10 s after the SPARK par has no speed bonus on SPARK, and the same
    // length still earns one on FLAME (its par is longer)
    const at = PARS[0] * 60 + 600;
    const slowS = match(s0, { at, opt: 0, other: 3 });
    say(slowS.s.mt > at - 100, 'the long SPARK match ran past its injected end (' + slowS.s.mt + ' ticks)');
    say(slowS.s.lb.runScore === 1000 + 4 * 150, 'a SPARK match slower than its par earns no speed bonus (' + slowS.s.lb.runScore + ')');
    const slowF = match(s0, { at, opt: 1, other: 3 });
    say(slowF.s.lb.runScore === 2000 + 4 * 150 + Math.min(SPEED_CAP, (PARS[1] - Math.floor(slowF.s.mt / 60)) * 5) && slowF.s.lb.runScore > 2000 + 4 * 150, 'the same length on FLAME still earns its speed bonus (' + slowF.s.lb.runScore + ')');
    // exact tick count: the cart's counter equals the ticks counted from outside, from the A press to the end screen
    const fast = match(s0, { at: 100, opt: 0, other: 0 });
    say(fast.s.mt === fast.ticksIn, 'g_match_ticks is the number of play ticks from the start to the end (' + fast.s.mt + ' vs ' + fast.ticksIn + ')');
    say(fast.s.lb.runScore === 1000 + 1050 + Math.min(SPEED_CAP, (PARS[0] - Math.floor(fast.ticksIn / 60)) * 5), 'a fast shutout earns the speed bonus (' + fast.s.lb.runScore + ')');
    // the cap: a FLAME or INFERNO win faster than par - 199 s would earn more than the 1000 between two tiers uncapped
    for (const opt of [1, 2]) {
      const quick = match(s0, { at: 100, opt, other: 0 });
      say(5 * (PARS[opt] - Math.floor(quick.ticksIn / 60)) > 1000, 'tier ' + opt + ': the quick win is far enough under par to earn over 1000 uncapped');
      say(quick.s.lb.runScore === (opt + 1) * 1000 + 1050 + SPEED_CAP && SPEED_CAP < 1000, 'tier ' + opt + ': a win far under par earns the capped speed bonus (' + quick.s.lb.runScore + ' = ' + ((opt + 1) * 1000 + 1050) + ' + ' + SPEED_CAP + ')');
    }
    // a loss
    const lost = match(s0, { at: 110, opt: 1, other: 4, lose: true });
    say(lost.s.winner === 1 && !lost.s.lb.runOpen && lost.s.lb.runScore === 0, 'a loss leaves the latch closed');
    lost.c.tick(SELECT);
    lost.c.takeRequest(); lost.c.setStatus(2); lost.c.run(12, 0); lost.c.tick(A);
    say(noReq(lost.c), 'a loss cannot be submitted');
    // 2P
    const two = match(s0, { at: 110, opt: 3, other: 1 });
    say(two.s.opt === 3 && two.s.winner === 0 && !two.s.lb.runOpen, 'a 2P win leaves the latch closed');
    two.c.tick(SELECT);
    two.c.takeRequest(); two.c.setStatus(2); two.c.run(12, 0); two.c.tick(A);
    say(noReq(two.c), 'a 2P match cannot be submitted');
    // pause: the ticks do not count
    const c = load(s0, true);
    c.tick(0);
    let s = c.tick(A);
    s = c.run(70, 0);
    s = c.tick(START);
    say(s.paused, 'START pauses');
    const mt = s.mt;
    s = c.run(300, 0);
    say(s.mt === mt && s.paused, 'a 300-tick pause adds no match ticks');
    s = c.tick(START);
    say(s.mt === mt + 1 && !s.paused, 'play resumes counting on the resume tick');
    s = c.tick(0);
    say(s.mt === mt + 2, 'and on the next');
  }

  // (f) the end screen's hint names the board score: two wins with different points draw different hint strips
  // (the strip is y = 124..132; the screens differ only in the AI's points, so only the hint text can differ there)
  function chkEndHint(s0, say) {
    // the module is shared by every loaded cart, so a strip is read right after its match
    const strip = (o, cs) => { const m = match(cs || s0, o); return { score: m.s.lb.runScore, h: H.rectHash(m.c.fb(), 24, 124, 112, 9), mt: m.s.mt }; };
    const a = strip({ at: 120, opt: 1, other: 0 });
    const b = strip({ at: 120, opt: 1, other: 5 });
    const a2 = strip({ at: 120, opt: 1, other: 0 });
    say(a.score !== b.score && a.score > 0 && b.score > 0, 'two wins with different board scores (' + a.score + ', ' + b.score + ')');
    say(a.h === a2.h, 'the same win draws the same hint strip');
    say(a.h !== b.h, 'the hint strip carries the board score (it differs between those two wins)');
    // the number is the formula's: a reference cart (the pristine source) prints the expected number at the same cursor
    const wa = points(1, 0, a.mt), wb = points(1, 5, b.mt);
    const ra = strip({ at: 120, opt: 1, other: 0 }, H.hintRef(src, wa)), rb = strip({ at: 120, opt: 1, other: 5 }, H.hintRef(src, wb));
    say(a.h === ra.h && b.h === rb.h, 'the hint prints the formula\'s number (' + wa + ' and ' + wb + ')');
    const off = strip({ at: 120, opt: 1, other: 0, online: false });
    say(off.h !== a.h, 'offline the end screen draws no hint');
  }

  // (e) a rematch starts its own clock: the second match's speed bonus counts only its own play ticks
  function chkRematch(s0, say) {
    const cap = 'if (g_score0 > 3) { g_score0 = 3; } if (g_score1 > 3) { g_score1 = 3; }';
    const inject = `if (frame() < 4000 || (frame() > 4100 && frame() < 4400)) { ${cap} }
if (frame() == 4000) { g_score0 = 6; g_score1 = 1; score_goal(0, 70, false); }
if (frame() == 4400) { g_score0 = 6; g_score1 = 0; score_goal(0, 70, false); }`;
    const c = load(s0, true, inject);
    c.tick(0);
    let s = c.tick(A);
    let first = null;
    for (let i = 0; i < 6000; i++) { s = c.tick(0); if (s.mode === M_END && s.t > 25) { first = s; break; } }
    say(first !== null && first.mt > 3900, 'the first match ran past 3,900 ticks (' + (first && first.mt) + ')');
    say(first.lb.runScore === points(0, 1, first.mt), 'the long first match scores by the formula (' + first.lb.runScore + ')');
    s = c.tick(A);
    if (s.lb.open) {
      // New best score intercepts A/START to open submit instead of wiping the score; dismiss with B first to rematch.
      c.run(25, 0);
      c.tick(B);
      s = c.tick(A);
    }
    say(s.mode === M_PLAY && s.mt <= 1, 'A on the end screen starts a rematch with its own clock (' + s.mt + ' ticks)');
    const startFrame = s.frame - s.mt;
    let second = null;
    for (let i = 0; i < 3000; i++) { s = c.tick(0); if (s.mode === M_END && s.t > 25) { second = s; break; } }
    if (!second) throw new Error('the rematch never ended');
    const ticksIn = (second.frame - second.t) - startFrame;
    say(second.mt === ticksIn && second.mt < 500, 'the rematch counted only its own play ticks (' + second.mt + ' vs ' + ticksIn + ' from outside)');
    say(second.lb.runScore === points(0, 0, second.mt) && second.lb.runScore > points(0, 0, second.mt + first.mt), 'and its points use only its own ticks, not the first match\'s (' + second.lb.runScore + ')');
  }

  H.verify(check, 'the end screen\'s hint names the board score', chkEndHint, src, [
    { name: 'the plain hint on the end screen', patches: ['{ lb_end_hint(124); }', '{ lb_ui_draw_hint(124); }'] },
    { name: 'a wrong number in the hint (g_lb_run_score + 1)', patches: ['text("SELECT: SCORE "); num(g_lb_run_score);', 'text("SELECT: SCORE "); num(g_lb_run_score + 1);'] },
  ]);
  H.verify(check, 'a rematch resets the match clock', chkRematch, src, [
    { name: 'not resetting g_match_ticks in start_match', patches: ['    g_match_ticks = 0;\n    lb_ui_run_begin();', '    lb_ui_run_begin();'] },
  ]);
  H.verify(check, 'offline: SELECT opens no board; the title still cycles the mode', chkOffline, src, [
    { name: 'dropping the lb_available() guard on the title SELECT', patches: ['if (btnp(SELECT) && EP_PAR_MEASURED != 0 && lb_available() != 0) {\n            lb_ui_open_browse(0);', 'if (btnp(SELECT) && EP_PAR_MEASURED != 0) {\n            lb_ui_open_browse(0);'] },
    { name: 'dropping the lb_available() guard on the end-screen SELECT', patches: ['if (btnp(SELECT) && EP_PAR_MEASURED != 0 && lb_available() != 0) {\n            lb_ui_open_run();', 'if (btnp(SELECT) && EP_PAR_MEASURED != 0) {\n            lb_ui_open_run();'] },
  ]);
  H.verify(check, 'online: SELECT on the title opens the board and fetches main', chkBrowse, src, [
    { name: 'removing the title SELECT branch', patches: ['if (btnp(SELECT) && EP_PAR_MEASURED != 0 && lb_available() != 0) {\n            lb_ui_open_browse(0);', 'if (false) {\n            lb_ui_open_browse(0);'] },
    { name: 'letting the game step under the board', patches: ['if (lb_ui_tick()) { lb_ui_draw(); }\n        return;\n    }', 'if (lb_ui_tick()) { lb_ui_draw(); }\n    }'] },
  ]);
  H.verify(check, 'one submit per won match, at the match end only, with the retry', chkSubmit, src, [
    { name: 'not closing the latch when the post is queued', patches: ['g_lb_run_open = false;\n                    g_lb_sub_wait = true;', 'g_lb_sub_wait = true;'] },
    { name: 'not reopening the latch after a failed post', patches: ['g_lb_run_open = true;\n        g_lb_sent = false;\n        g_lb_failed = true;', 'g_lb_sent = false;\n        g_lb_failed = true;'] },
    { name: 'calling lb_ui_run_end from the per-tick end-screen branch', patches: ['    draw_end_overlay();\n    if (lb_ui_auto_tick())', '    draw_end_overlay();\n    lb_ui_run_end(lb_match_points(), 0);\n    if (lb_ui_auto_tick())'] },
    { name: 'removing the new-match latch reset', patches: ['    lb_ui_run_begin();\n    g_new_record', '    g_new_record'] },
  ]);
  H.verify(check, 'the metric: the formula, unpaused ticks only, no loss, no 2P', chkMetric, src, [
    { name: 'counting paused ticks in g_match_ticks', patches: ['        if (g_paused) {\n            if (btnp(BTN_B)) {', '        if (g_paused) {\n            g_match_ticks += 1;\n            if (btnp(BTN_B)) {'] },
    { name: 'letting 2P submit', patches: [['if (EP_PAR_MEASURED == 0 || g_opt == OPT_2P || g_winner != 0) { return 0; }', 'if (EP_PAR_MEASURED == 0 || g_winner != 0) { return 0; }'], ['let par: i64 = LB_TIME_PAR_SECS[g_opt];', 'let par: i64 = LB_TIME_PAR_SECS[g_opt > 2 ? 2 : g_opt];']] },
    { name: 'letting a loss submit', patches: ['if (EP_PAR_MEASURED == 0 || g_opt == OPT_2P || g_winner != 0) { return 0; }', 'if (EP_PAR_MEASURED == 0 || g_opt == OPT_2P) { return 0; }\n    if (g_winner != 0) { return 500; }'] },
    { name: 'no cap on the speed term', patches: ['if (speed > EP_SPEED_CAP) { speed = EP_SPEED_CAP; }', ''] },
    { name: 'dropping the margin term', patches: ['(WIN_SCORE - g_score1) * 150', '150'] },
    { name: 'one par for every tier (LB_TIME_PAR_SECS[0])', patches: ['let par: i64 = LB_TIME_PAR_SECS[g_opt];', 'let par: i64 = LB_TIME_PAR_SECS[0];'] },
  ]);
  // (z) the cart with the gate off (EP_PAR_MEASURED 0): a won match scores 0, opens no latch and posts nothing
  function chkUnmeasured(s0, say) {
    const m = match(s0, { at: 120, opt: 1, other: 0 });
    const s = m.s;
    say(s.mode === M_END && s.winner === 0, 'a 1P FLAME win ends the match');
    say(s.lb.runScore === 0 && !s.lb.runOpen, 'its board score is 0 and the latch stays closed (got ' + s.lb.runScore + ')');
    let posted = 0;
    for (let i = 0; i < 400; i++) {
      m.c.tick([0, SELECT, A, 0, B, A][i % 6]);
      const r = m.c.takeRequest();
      if (r.type === 2) posted++;
      if (r.type === 1) m.c.setStatus(2);
    }
    say(posted === 0, 'SELECT and A for 400 ticks after the win post nothing (' + posted + ' posts)');
  }
  // (z2) dark: the title shows no board hint and SELECT opens no board (it cycles the match choice, as offline); with the
  // gate on both work
  function chkTitleDark(s0, say) {
    const strip = (cs, online) => { const c = load(cs, online); c.run(3, 0); return H.rectHash(c.fb(), 24, 112, 112, 9); };
    const lit = H.patchSource(s0, GATE);
    const off = strip(s0, false);
    say(strip(s0, true) === off, 'dark and online: the title draws no board hint (the offline strip)');
    say(strip(lit, true) !== off, 'gate on and online: the title draws the hint');
    const c = load(s0, true);
    c.tick(0);
    const s = c.tick(SELECT);
    say(!s.lb.open && s.mode === M_TITLE && noReq(c), 'dark: title SELECT opens no board and queues nothing');
    const l = load(lit, true);
    l.tick(0);
    const t = l.tick(SELECT);
    say(t.lb.open && l.takeRequest().type === 1, 'gate on: title SELECT opens the board');
  }
  H.verify(check, 'dark: no title hint and no title board', chkTitleDark, dark, [
    { name: 'the title SELECT ignoring the gate', patches: ['if (btnp(SELECT) && EP_PAR_MEASURED != 0 && lb_available() != 0) {\n            lb_ui_open_browse(0);', 'if (btnp(SELECT) && lb_available() != 0) {\n            lb_ui_open_browse(0);'] },
    { name: 'the title hint ignoring the gate', patches: ['if (EP_PAR_MEASURED != 0) { lb_ui_draw_hint(112); }   // dark: no board to open, so no hint', 'lb_ui_draw_hint(112);'] },
  ]);
  // (z3) dark: the end screen draws no board hint and SELECT opens no board; with the gate on both work
  function chkEndDark(s0, say) {
    const strip = (c) => H.rectHash(c.fb(), 0, 122, 160, 12);
    const lit = H.patchSource(s0, GATE);
    // one cart is live at a time (they share the module), so each is read before the next loads
    const off = strip(match(s0, { at: 120, opt: 1, other: 0, online: false }).c);
    const dark = match(s0, { at: 120, opt: 1, other: 0 });
    const darkStrip = strip(dark.c);
    const s = dark.c.tick(SELECT);
    const darkOk = !s.lb.open && s.mode === M_END && noReq(dark.c);
    const on = match(lit, { at: 120, opt: 1, other: 0 });
    const onStrip = strip(on.c);
    const t = on.c.tick(SELECT);
    say(darkStrip === off, 'dark and online: the end screen draws no board hint (the offline strip)');
    say(onStrip !== off, 'gate on and online: the end screen draws the hint');
    say(darkOk, 'dark: end-screen SELECT opens no board and queues nothing');
    say(t.lb.open, 'gate on: end-screen SELECT opens the board');
  }
  H.verify(check, 'dark: no end-screen hint and no end-screen board', chkEndDark, dark, [
    { name: 'the end-screen SELECT ignoring the gate', patches: ['if (btnp(SELECT) && EP_PAR_MEASURED != 0 && lb_available() != 0) {\n            lb_ui_open_run();', 'if (btnp(SELECT) && lb_available() != 0) {\n            lb_ui_open_run();'] },
    { name: 'the end-screen hint ignoring the gate', patches: ['if (EP_PAR_MEASURED != 0) { lb_end_hint(124); }   // dark: no board to open, so no hint', 'lb_end_hint(124);'] },
  ]);
  H.verify(check, 'the gate off: no score is posted', chkUnmeasured, dark, [
    { name: 'the gate switched on', patches: GATE },
  ]);
  require('./pars/pin.cjs').pong({ root, M, H, check, src });
};
