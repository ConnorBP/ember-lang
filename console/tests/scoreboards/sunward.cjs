'use strict';
// Global Scoreboard on SUNWARD (board "main": the campaign total, the sum over the 8 stages of each stage's best
// victory score, kept in save slots 9..16). See console/tests/scoreboards_test.cjs. Every check runs on the real
// cart and on patched carts (negative controls).
const L = 1, R = 2, U = 4, D = 8, A = 16, B = 32, START = 64, SELECT = 128;
const M_TITLE = 0, M_CAMP = 1, M_BATTLE = 2, M_VICTORY = 3, M_DEFEAT = 4;
const MAX_TURNS = 5;
const FIELDS = {
  mode: 'g_mode', mt: 'g_mode_t', stage: 'g_stage', turn: 'g_turn', sscore: 'g_stage_score', total: 'sw_board_total()',
  tsel: 'g_title_sel', order: 'sbx_b(g_order_ov)', unlock: 'g_stage_unlock',
};
// a command channel through save slots 40..42 (the cart uses 0..16 and the tag 58..63): the injected code runs
//   1 = a stage victory   (stage = slot 41, base score = slot 42; finish_battle_victory adds the beacon and turn bonus)
//   2 = a stage defeat    (stage = slot 41)
//   3 = begin the stage   (stage = slot 41)
//   4 = begin a player phase on turn slot 41 (the +50 a turn)
//   5 = load_progress() (a reload of the save)
const S_OP = 40, S_A = 41, S_B = 42;
const INJECT = `let sbx_c: i64 = load(${S_OP});
    if (sbx_c != 0) {
        save(${S_OP}, 0);
        let sbx_a: i64 = load(${S_A});
        let sbx_s: i64 = load(${S_B});
        if (sbx_c == 1) { start_stage(sbx_a, false); g_stage_score = sbx_s; finish_battle_victory(); }
        else if (sbx_c == 2) { start_stage(sbx_a, false); finish_battle_defeat(); }
        else if (sbx_c == 3) { start_stage(sbx_a, false); }
        else if (sbx_c == 4) { g_turn = sbx_a; begin_player_phase(); }
        else if (sbx_c == 5) { load_progress(); }
    }`;

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  let src = H.readCart(root, 'sunward');
  // The victory fanfare's second drum bar ends in "----", which is not a drum code: the cue is rejected and the engine
  // logs a diagnostic line that the harness cannot parse as a number. That is a bug in the cart's audio, which this
  // work leaves alone (fixing it would make the fanfare play offline). The spec only mutes the diagnostic.
  const BAD_DRUMS = 'drums  5...4.2.1...2.6.|5...2...1...----';
  if (src.includes(BAD_DRUMS)) src = src.replace(BAD_DRUMS, 'drums  5...4.2.1...2.6.|5...2...1.......');
  const load = (s, online, seed) => H.loadCart(M, { src: s, online, seed: seed || 42, fields: FIELDS, inject: INJECT });
  const noReq = (c) => c.takeRequest().type === 0;
  const cmd = (c, op, a, b) => { c.setSave(S_OP, op); c.setSave(S_A, a || 0); c.setSave(S_B, b || 0); return c.tick(0); };
  const slots = (c) => c.saves().slice(9, 17);
  const sum = (v) => v.reduce((x, y) => x + y, 0);
  // to the victory screen where it takes input (g_mode_t >= 15)
  const toVictory = (c, stage, base) => { cmd(c, 1, stage, base); return c.run(16, 0); };

  // (a) offline: SELECT opens nothing on the title or the victory screen and queues nothing; in battle it is still the
  // threat overlay key and in the camp the LEFT duplicate
  function chkOffline(s0, say) {
    const c = load(s0, false);
    c.tick(0);
    let s = c.tick(SELECT);
    say(!s.lb.open && s.mode === M_TITLE && noReq(c), 'offline, title: SELECT opens no board and queues nothing');
    s = toVictory(c, 0, 500);
    say(s.mode === M_VICTORY && s.mt >= 15, 'a victory screen is reached');
    s = c.tick(SELECT);
    say(!s.lb.open && s.mode === M_VICTORY && noReq(c), 'offline, victory: SELECT opens no board and queues nothing');
    c.tick(0); c.tick(A);
    s = c.tick(0);
    say(s.mode === M_CAMP, 'A leaves the victory screen for the camp');
    cmd(c, 3, 0);
    s = c.tick(0);
    say(s.mode === M_BATTLE && s.order === 0, 'a battle starts');
    s = c.tick(SELECT);
    say(s.order === 1 && !s.lb.open && noReq(c), 'offline, battle: SELECT still toggles the threat overlay');
  }

  // (b) online, the title: SELECT opens the board in browse mode and queues lb_fetch("main"); B closes it; the game plays on
  function chkBrowse(s0, say) {
    const c = load(s0, true);
    c.tick(0);
    let s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runMode && s.mode === M_TITLE, 'title: SELECT opens the board in browse mode');
    const r = c.takeRequest();
    say(r.type === 1 && r.board === 'main', 'title: SELECT queues lb_fetch("main")');
    c.setEntries([{ tag: 'ACE', score: 25000 }]);
    c.setStatus(2);
    const t0 = c.tick(0).mt;
    s = c.run(20, 0);
    say(s.lb.open && s.mt === t0, 'the game is frozen while the board is open');
    s = c.tick(A);
    say(s.lb.open && s.mode === M_TITLE, 'A on a browse board does not start the game');
    s = c.tick(D);
    say(s.lb.open && s.tsel === 0, 'the d-pad on a browse board does not move the title menu');
    c.tick(SELECT);
    say(c.takeRequest().type === 1, 'SELECT on the open board refreshes (queues a fetch)');
    c.setStatus(2);
    s = c.tick(B);
    say(!s.lb.open && noReq(c), 'B closes the board and queues nothing');
    s = c.tick(0);
    say(s.mt > t0 && s.mode === M_TITLE, 'the title plays on after the board closes');
    s = c.tick(D);
    say(s.tsel === 1, 'the title menu answers the d-pad again');
    s = c.tick(0); s = c.tick(A);
    s = c.tick(0);
    say(s.mode === M_BATTLE, 'A on QUICK SORTIE starts a battle after the board');
    // in battle online SELECT is still the threat overlay
    s = c.tick(SELECT);
    say(!s.lb.open && s.order === 1 && noReq(c), 'battle: online SELECT is still the threat overlay key');
  }

  // (c) a play segment queues no submit; one submit at the end of a won stage, on "main", with the campaign total;
  // reopening queues none; a failed post can be sent again once; a new run clears the latch; a defeat opens nothing
  function chkSubmit(s0, say) {
    // a scripted segment of real battle play (700 ticks of A, B, d-pad and START) queues no request
    const p = load(s0, true);
    p.tick(0); p.tick(D); p.tick(0); p.tick(A);
    let reqs = 0, battles = 0, lcg = 12345;
    for (let i = 0; i < 720; i++) {
      lcg = (Math.imul(lcg, 1103515245) + 12345) >>> 0;
      const r = (lcg >>> 16) % 11;
      const m = [0, 0, A, A, B, L, R, U, D, START, 0][r];
      const s = p.tick(m);
      if (s.mode === M_BATTLE) battles++;
      if (p.takeRequest().type !== 0) reqs++;
    }
    say(battles > 100, 'the play segment is mostly real battle (' + battles + ' ticks)');
    say(reqs === 0, 'a 720-tick play segment with A, B, START and the d-pad queued no request');

    const c = load(s0, true);
    c.tick(0);
    let s = toVictory(c, 2, 600);
    say(s.mode === M_VICTORY && s.lb.runOpen, 'a won stage opens the latch');
    const want = sum(slots(c));
    say(s.lb.runScore === want && want > 0 && s.total === want, 'the run score is the campaign total, the sum of slots 9..16 (' + want + ')');
    say(slots(c)[2] === s.sscore && slots(c).filter((x) => x > 0).length === 1, 'only the won stage has a best (slot 11 = this stage\'s victory score ' + s.sscore + ')');
    say(s.lb.runBoard === 0, 'the run board is board 0');
    say(noReq(c), 'no request is queued by the run end itself');
    s = c.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'SELECT on the victory screen opens initials entry');
    let r = c.takeRequest();
    say(r.type === 1 && r.board === 'main', 'opening fetches "main"');
    c.setEntries([{ tag: 'ACE', score: 25000 }]);
    c.setStatus(2);
    c.run(9, 0);
    say(noReq(c), 'nothing is queued while the initials are shown');
    c.tick(A);
    r = c.takeRequest();
    say(r.type === 2 && r.board === 'main' && r.score === want && r.tag === 'EMB', 'A posts exactly the campaign total to "main" (' + JSON.stringify(r) + ')');
    say(noReq(c), 'exactly one request for one press');
    s = c.tick(0);
    say(!s.lb.runOpen && s.lb.subWait && s.lb.sent, 'the latch closes when the post is queued');
    c.setMyRank(3); c.setStatus(2);
    s = c.tick(0);
    say(!s.lb.subWait && !s.lb.runOpen, 'a settled post clears the wait and the latch stays closed');
    c.tick(A);
    say(noReq(c), 'pressing A again after the post queues nothing');
    c.tick(B);
    s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runOpen, 'reopening on the same screen shows browse only');
    say(c.takeRequest().type === 1, 'reopening queues a fetch, not a post');
    c.setStatus(2);
    c.run(10, 0);
    c.tick(A); c.tick(0); c.tick(START);
    say(noReq(c), 'A or START on the reopened board queues nothing (one submit per finished run)');
    c.tick(B);

    // a new run closes the latch (A leaves the screen for the camp, A again starts the stage)
    c.tick(A); c.tick(0);
    s = c.tick(A);
    s = c.tick(0);
    say(s.mode === M_BATTLE && !s.lb.runOpen && !s.lb.sent, 'a new stage closes the latch');

    // a defeat submits nothing and opens nothing; SELECT on it is not the board
    cmd(c, 2, 3);
    s = c.run(16, 0);
    say(s.mode === M_DEFEAT && !s.lb.runOpen, 'a lost stage leaves the latch closed');
    s = c.tick(SELECT);
    say(!s.lb.open && noReq(c), 'SELECT on the defeat screen opens nothing');

    // a second win raises the total; a failed post opens the latch again and A sends the same total once more
    toVictory(c, 4, 900);
    s = c.tick(0);
    const want2 = sum(slots(c));
    say(s.lb.runOpen && s.lb.runScore === want2 && want2 > want, 'the second win opens the latch with the larger total (' + want2 + ')');
    c.tick(SELECT); c.takeRequest(); c.setStatus(2); c.run(9, 0);
    c.tick(A);
    r = c.takeRequest();
    say(r.type === 2 && r.score === want2, 'the second win posts the new total');
    c.setStatus(3);
    s = c.tick(0);
    say(s.lb.runOpen && s.lb.failed && !s.lb.subWait, 'a failed post opens the latch again');
    c.tick(A);
    r = c.takeRequest();
    say(r.type === 2 && r.score === want2 && r.board === 'main', 'A sends the failed total again (the retry)');
    say(noReq(c), 'the retry is one request');
    c.setStatus(2);
    c.tick(0); c.tick(A);
    say(noReq(c), 'after the retry is accepted, A queues nothing');
  }

  // (d) the metric
  function chkMetric(s0, say) {
    // the stage-7 stall: a boss fight has no turn cap, but the +50 a turn stops at MAX_TURNS
    const c = load(s0, true);
    c.tick(0);
    cmd(c, 3, 7);
    c.tick(0);
    let s = cmd(c, 4, MAX_TURNS);
    const atCap = s.sscore;
    for (let t = MAX_TURNS + 1; t <= 40; t++) s = cmd(c, 4, t);
    say(s.sscore === atCap, 'stage 7 stall: 35 more turns past turn ' + MAX_TURNS + ' add nothing (' + atCap + ' -> ' + s.sscore + ')');
    const c1 = load(s0, true);
    c1.tick(0);
    cmd(c1, 3, 7);
    c1.tick(0);
    const base = cmd(c1, 4, 1).sscore;
    let s1 = base;
    for (let t = 2; t <= MAX_TURNS; t++) s1 = cmd(c1, 4, t).sscore;
    say(s1 === base + 50 * (MAX_TURNS - 1), 'turns 2..' + MAX_TURNS + ' still add 50 each (' + base + ' -> ' + s1 + ')');

    // the total is the sum of the stage bests: a replay only raises its own stage, a worse replay changes nothing
    const d = load(s0, true);
    d.tick(0);
    for (let i = 0; i < 8; i++) toVictory(d, i, 100 * (i + 1));
    const v = slots(d);
    say(v.every((x) => x > 0), 'a win on each of the 8 stages fills the 8 slots (' + v.join(',') + ')');
    let sd = d.tick(0);
    say(sd.total === sum(v) && sd.lb.runScore === sum(v), 'the total is the sum of the 8 stage bests (' + sum(v) + ')');
    toVictory(d, 3, 50);
    const v2 = slots(d);
    say(JSON.stringify(v2) === JSON.stringify(v), 'a worse replay of stage 3 leaves every best as it was');
    toVictory(d, 3, 5000);
    const v3 = slots(d);
    say(v3[3] > v[3] && v3.every((x, i) => i === 3 || x === v[i]), 'a better replay of stage 3 raises only stage 3');
    say(d.tick(0).lb.runScore === sum(v3), 'and the posted total follows (' + sum(v3) + ')');
    // a defeat never changes a best
    cmd(d, 2, 5);
    say(JSON.stringify(slots(d)) === JSON.stringify(v3), 'a defeat changes no stage best');
    // the bests survive a reload of the save
    const sv = d.saves();
    const e = load(s0, true);
    e.tick(0);
    for (let i = 0; i < 40; i++) e.setSave(i, sv[i]);
    cmd(e, 5);
    say(e.tick(0).total === sum(v3), 'the stage bests reload from the save slots: the total is the same (' + sum(v3) + ')');
  }

  H.verify(check, 'offline: SELECT never opens the board; the battle and camp SELECT keys are kept', chkOffline, src, [
    { name: 'dropping the lb_available() guard on the title SELECT', patches: ['if (btnp(BTN_SELECT) && lb_available() != 0) {\n        lb_ui_open_browse(0);', 'if (btnp(BTN_SELECT)) {\n        lb_ui_open_browse(0);'] },
    { name: 'dropping the lb_available() guard on the victory SELECT', patches: ['if (g_mode == MODE_VICTORY && btnp(BTN_SELECT) && lb_available() != 0) {', 'if (g_mode == MODE_VICTORY && btnp(BTN_SELECT)) {'] },
  ]);
  H.verify(check, 'online: SELECT on the title opens the board and fetches main; B closes it', chkBrowse, src, [
    { name: 'removing the title SELECT branch', patches: ['if (btnp(BTN_SELECT) && lb_available() != 0) {\n        lb_ui_open_browse(0);', 'if (false) {\n        lb_ui_open_browse(0);'] },
    { name: 'letting the game step under the board', patches: ['    if (g_lb_open) {\n        let open_now: bool = lb_ui_tick();\n        if (g_mode == MODE_TITLE) { draw_title(); } else { draw_summary(); }\n        if (open_now) { lb_ui_draw(); }\n        return;\n    }', '    if (g_lb_open) {\n        let open_now: bool = lb_ui_tick();\n        if (g_mode == MODE_TITLE) { draw_title(); } else { draw_summary(); }\n        if (open_now) { lb_ui_draw(); }\n    }'] },
  ]);
  H.verify(check, 'one submit per won stage, at the run end only, with the retry', chkSubmit, src, [
    { name: 'not closing the latch when the post is queued', patches: ['g_lb_run_open = false;\n                    g_lb_sub_wait = true;', 'g_lb_sub_wait = true;'] },
    { name: 'not reopening the latch after a failed post', patches: ['g_lb_run_open = true;\n        g_lb_sent = false;\n        g_lb_failed = true;', 'g_lb_sent = false;\n        g_lb_failed = true;'] },
    { name: 'calling lb_ui_run_end from the per-tick summary', patches: ['fn tick_summary() {\n    g_mode_t += 1;', 'fn tick_summary() {\n    lb_ui_run_end(sw_board_total(), 0);\n    g_mode_t += 1;'] },
    { name: 'a defeat that submits the total', patches: ['    lb_ui_run_end(0, 0);\n    g_mode = MODE_DEFEAT;', '    lb_ui_run_end(sw_board_total() + 1, 0);\n    g_mode = MODE_DEFEAT;'] },
    { name: 'removing the new-stage latch reset', patches: ['fn start_stage(st: i64, from_camp: bool) {\n    lb_ui_run_begin();\n', 'fn start_stage(st: i64, from_camp: bool) {\n'] },
  ]);
  // (e) the end screen's hint names the board score (the campaign total, not the stage score the screen shows): two
  // victories with different totals draw different hint strips (y = 108..116)
  function chkEndHint(s0, say) {
    // the module is shared by every loaded cart, so a strip is read right after its screen
    const strip = (online, stage, base, cs) => {
      const c = load(cs || s0, online);
      c.tick(0);
      const s = toVictory(c, stage, base);
      return { score: s.lb.runScore, want: sum(slots(c)), h: H.rectHash(c.fb(), 24, 108, 112, 9) };
    };
    const a = strip(true, 2, 600), b = strip(true, 2, 1500), a2 = strip(true, 2, 600);
    say(a.score !== b.score && a.score > 0 && b.score > 0, 'two victories with different totals (' + a.score + ', ' + b.score + ')');
    say(a.h === a2.h, 'the same victory draws the same hint strip');
    say(a.h !== b.h, 'the hint strip carries the board score (it differs between those two victories)');
    say(strip(false, 2, 600).h !== a.h, 'offline the victory screen draws no hint');
    // the number is the campaign total, the sum of the saved stage bests: a reference cart prints it at the same cursor
    const ra = strip(true, 2, 600, H.hintRef(src, a.want)), rb = strip(true, 2, 1500, H.hintRef(src, b.want));
    say(a.want > 0 && b.want > a.want && a.h === ra.h && b.h === rb.h, 'the hint prints the campaign total (' + a.want + ' and ' + b.want + ')');
  }

  H.verify(check, 'the end screen\'s hint names the board score', chkEndHint, src, [
    { name: 'the plain hint on the victory screen', patches: ['{ lb_end_hint(108); }', '{ lb_ui_draw_hint(108); }'] },
    { name: 'a wrong number in the hint (g_lb_run_score + 1)', patches: ['text("SEL: BOARD "); num(g_lb_run_score);', 'text("SEL: BOARD "); num(g_lb_run_score + 1);'] },
  ]);
  H.verify(check, 'the metric: the stage-7 stall is capped, the total is the sum of the stage bests', chkMetric, src, [
    { name: 'removing the g_turn <= MAX_TURNS cap on the +50 a turn', patches: ['if (g_turn <= MAX_TURNS) { g_stage_score += 50; }', 'g_stage_score += 50;'] },
    { name: 'posting only the stage just won', patches: ['lb_ui_run_end_best(sw_board_total(), 0, improved_total);\n    g_mode = MODE_VICTORY;', 'lb_ui_run_end_best(g_stage_score, 0, improved_total);\n    g_mode = MODE_VICTORY;'] },
    { name: 'a best that a worse replay overwrites', patches: ['if (g_stage_score > g_stage_win[g_stage]) { g_stage_win[g_stage] = g_stage_score; }', 'g_stage_win[g_stage] = g_stage_score;'] },
  ]);
};
