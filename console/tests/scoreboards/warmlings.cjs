'use strict';
// Global Scoreboard on WARMLINGS (board "main": the score of a WON house, after the results add the hug bonus
// g_moves * PTS_HUG; final when the house ends live, never on the resume path). The tag lives in slots 57..62,
// because slot 63 is the save's checksum (SLOT_SUM).
// See console/tests/scoreboards_test.cjs. Every check runs on the real cart and on patched carts (negative controls).
const A = 16, B = 32, START = 64, SELECT = 128;
const M_TITLE = 0, M_LANE = 1, M_CARD = 2, M_BOARD = 3, M_RESULTS = 4, M_BASKET = 8;
const FIELDS = {
  mode: 'g_mode', phase: 'g_phase', end: 'g_end', won: 'sbx_b(g_r_won)', score: 'g_score', rpts: 'g_r_pts', moves: 'g_moves',
  rt: 'g_r_t', beat: 'g_r_beat', house: 'g_house', hasSave: 'sbx_b(g_has_save)', st: 'g_screen_t', hint: 'g_hint', sel: 'g_sel',
};

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  const src = H.readCart(root, 'warmlings');
  const PTS_HUG = +/^const PTS_HUG: i64 = (\d+);/m.exec(src)[1];
  const N = +/^const N: i64 = (\d+);/m.exec(src)[1];
  const load = (s, online, inject, seed) => H.loadCart(M, { src: s, online, seed: seed || 42, fields: FIELDS, inject: inject || '', slug: 'warmlings' });
  const noReq = (c) => c.takeRequest().type === 0;

  // a house that ends at once, once it is being played (the dumped state is the cart's own): won with `moves` left and
  // `score` so far (the results add moves * PTS_HUG), or lost
  const END_IF = 'g_mode == M_BOARD && g_phase == P_IDLE && g_end == 0';
  const winAt = (frame, moves, score) => `if (${END_IF} && frame() > ${frame}) { g_moves = ${moves}; g_score = ${score}; g_end = 1; g_phase = P_END; g_t = END_HOLD; }`;
  const loseAt = (frame) => `if (${END_IF} && frame() > ${frame}) { g_moves = 0; g_score = 300; g_end = 2; g_phase = P_END; g_t = END_HOLD; }`;
  // from the title: START starts the new game (the lane), then A every 15 ticks opens the card and starts the house
  const nav = (t, prev) => (t === 3 ? START : (t > 30 && t % 15 === 0 && prev.mode !== M_RESULTS ? A : 0));
  // the same, but A also moves on through the results, so the game goes on to the next house
  const navOn = (t) => (t === 3 ? START : (t > 30 && t % 15 === 0 ? A : 0));
  // run to the results of the first house with g_r_t >= 16 (the board accepts input after 15 ticks); no A in results
  function toResults(c, limit) {
    let s = { mode: M_TITLE };
    for (let t = 1; t <= (limit || 600); t++) {
      s = c.tick(nav(t, s));
      if (s.mode === M_RESULTS && s.rt >= 16) return s;
    }
    throw new Error('the house never reached its results');
  }

  // (a) offline: SELECT opens nothing and queues nothing on the title and on the results; the lane SELECT is still the basket
  function chkOffline(s0, say) {
    const c = load(s0, false, winAt(150, 5, 300));
    c.tick(0);
    let s = c.tick(SELECT);
    say(!s.lb.open && s.mode === M_TITLE && noReq(c), 'offline, title: SELECT opens no board and queues no request');
    s = c.run(60, 0);
    say(s.mode === M_TITLE && !s.lb.open, 'offline: the title stays the title');
    s = toResults(c);
    say(s.won && s.rpts === 5 * PTS_HUG && s.score === 300 + 5 * PTS_HUG, 'a won house adds the hug bonus (' + s.score + ')');
    s = c.tick(SELECT);
    say(!s.lb.open && s.mode === M_RESULTS && s.beat === 0 && noReq(c), 'offline, results: SELECT opens no board and queues no request');
    s = c.tick(A);
    say(s.beat === 1, 'offline, results: A still moves to the next beat');
    say(c.saves().slice(57, 63).every((v) => v === 0), 'offline: the tag slots 57..62 stay empty');
    // the lane SELECT is the basket
    const d = load(s0, false, '');
    d.tick(0); d.tick(0);
    s = d.tick(START);
    d.run(30, 0);
    s = d.tick(SELECT);
    say(s.mode === M_BASKET && noReq(d), 'offline: SELECT on the lane still opens Granny\'s basket');
  }

  // (b) online: SELECT on the title opens the board (browse) and fetches main; the game does not step under it; B
  // closes it; the lane SELECT is still the basket
  function chkBrowse(s0, say) {
    const c = load(s0, true, '');
    c.tick(0);
    const titleFb = c.fbHash();
    let s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runMode && s.mode === M_TITLE, 'title: SELECT (tick 2 of a fresh boot) opens the board in browse mode');
    const r = c.takeRequest();
    say(r.type === 1 && r.board === 'main', 'title: SELECT queues lb_fetch("main")');
    c.tick(0);
    say(c.fbHash() !== titleFb, 'the board is drawn over the title');
    c.setEntries([{ tag: 'ACE', score: 4000 }]);
    c.setStatus(2);
    s = c.tick(A);
    say(s.lb.open && s.mode === M_TITLE, 'A on a browse board does not start the game under it');
    s = c.tick(START);
    say(s.lb.open && s.mode === M_TITLE && noReq(c), 'START on a browse board does nothing');
    s = c.tick(0); s = c.tick(0);
    s = c.tick(SELECT);
    say(c.takeRequest().type === 1, 'SELECT on the open board refreshes it');
    c.setStatus(2);
    s = c.tick(B);
    say(!s.lb.open && noReq(c), 'B closes the board and queues nothing');
    s = c.tick(0);
    say(!s.lb.open && s.mode === M_TITLE, 'the title plays on after the board closes');
    s = c.tick(START);
    say(s.mode === M_LANE, 'START starts the game after the board');
    c.run(30, 0);
    s = c.tick(SELECT);
    say(s.mode === M_BASKET && !s.lb.open && noReq(c), 'online: SELECT on the lane is still Granny\'s basket');
  }

  // (c) a house posts its score once, at its live end, when won
  function chkSubmit(s0, say) {
    const c = load(s0, true, winAt(150, 5, 300));
    let s = { mode: M_TITLE }, reqs = 0;
    for (let t = 1; t <= 600; t++) {
      s = c.tick(nav(t, s));
      if (c.takeRequest().type !== 0) reqs++;
      if (s.mode === M_RESULTS && s.rt >= 16) break;
    }
    say(reqs === 0, 'from the title to the results of a house: no request was queued');
    say(s.won && s.lb.runOpen && s.lb.runBoard === 0 && s.lb.runScore === 300 + 5 * PTS_HUG && s.lb.runScore === s.score,
      'a won house opens the latch with g_score including the hug bonus (' + s.lb.runScore + ' = 300 + 5 * ' + PTS_HUG + ')');
    const slot63 = c.saves()[63];
    say(slot63 !== 0, 'the house end saved the game (slot 63 holds its checksum)');
    s = c.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'SELECT on the results opens initials entry');
    let r = c.takeRequest();
    say(r.type === 1 && r.board === 'main', 'opening fetches "main"');
    c.setEntries([{ tag: 'ACE', score: 5000 }]);
    c.setStatus(2);
    const rt = s.rt;
    s = c.run(300, 0);
    say(s.lb.open && s.mode === M_RESULTS && s.rt === rt, 'the results do not tick behind the open board');
    say(noReq(c), 'nothing is queued while the initials are shown');
    s = c.tick(A);
    r = c.takeRequest();
    say(r.type === 2 && r.board === 'main' && r.score === 300 + 5 * PTS_HUG && r.tag === 'EMB', 'A posts the house score to "main" (' + JSON.stringify(r) + ')');
    say(noReq(c), 'exactly one request for one press');
    say(!s.lb.runOpen && s.lb.subWait && s.lb.sent, 'the latch closes when the post is queued');
    const sv = c.saves();
    say(sv[57] === 5 && sv[58] === 13 && sv[59] === 2 && sv[60] === 0, 'the tag EMB is saved in slots 57..59 (' + sv.slice(57, 63) + ')');
    say(sv[63] === slot63, 'slot 63 (the checksum) is untouched by the tag');
    say(sv.slice(54, 57).every((v) => v === 0), 'slots 54..56 stay free');
    c.setMyRank(3); c.setStatus(2);
    c.tick(0);
    c.tick(A);
    say(noReq(c), 'pressing A again after the post queues nothing');
    c.tick(B);
    s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runOpen, 'reopening on the same results shows browse only');
    r = c.takeRequest();
    say(r.type === 1, 'reopening queues a fetch, not a post');
    c.setStatus(2);
    c.run(10, 0);
    c.tick(A); c.tick(0); c.tick(START);
    say(noReq(c), 'A or START on the reopened board queues nothing (one submit per won house)');
    c.tick(B);
    M._ec_reset();
    s = c.tick(0);
    say(s.hasSave, 'the save still loads after the tag was written (g_has_save)');

    // a failed post can be sent again, once
    const f = load(s0, true, winAt(150, 5, 300));
    toResults(f);
    f.tick(SELECT); f.takeRequest(); f.setStatus(2); f.run(9, 0);
    f.tick(A);
    r = f.takeRequest();
    const first = r.score;
    f.setStatus(3);
    s = f.tick(0);
    say(s.lb.runOpen && s.lb.failed && !s.lb.subWait, 'a failed post opens the latch again');
    f.tick(A);
    r = f.takeRequest();
    say(r.type === 2 && r.score === first && r.board === 'main', 'A sends the failed score again (the retry)');
    say(noReq(f), 'the retry is one request');
    f.setStatus(2);
    f.tick(0); f.tick(A);
    say(noReq(f), 'after the retry is accepted, A queues nothing');

    // the next house clears the latch: the first one was left unposted
    const n = load(s0, true, winAt(150, 5, 300));
    s = { mode: M_TITLE };
    let cleared = false, ended = 0, prevOver = false;
    for (let t = 1; t <= 900 && !cleared; t++) {
      s = n.tick(navOn(t));
      if (s.mode === M_RESULTS && !prevOver) ended++;
      prevOver = s.mode === M_RESULTS;
      if (ended === 1 && s.mode === M_BOARD) { cleared = true; say(!s.lb.runOpen && !s.lb.sent, 'the next house closes the latch'); }
    }
    say(cleared, 'the next house started');
    for (let t = 0; t < 400; t++) {
      s = n.tick(navOn(1000 + t));
      if (s.mode === M_RESULTS && s.rt >= 16) break;
    }
    say(s.lb.runOpen && s.lb.runScore === 300 + 5 * PTS_HUG, 'the next house end opens the latch again with its own score');
  }

  // (d) the metric: a lost house never submits; the resume path (a result shown again after a restart) never opens
  // the latch; real play queues nothing
  function chkMetric(s0, say) {
    // a lost house
    const l = load(s0, true, loseAt(150));
    let s = toResults(l);
    say(s.mode === M_RESULTS && !s.won, 'the injected loss reached a lost results screen');
    say(!s.lb.runOpen && s.lb.runScore === 0, 'a lost house leaves the latch closed');
    s = l.tick(SELECT);
    say(s.lb.open && !s.lb.runOpen, 'SELECT after a loss opens browse only');
    l.takeRequest(); l.setStatus(2);
    l.run(12, 0);
    l.tick(A); l.tick(0); l.tick(START);
    say(noReq(l), 'a lost house never submits');

    // the resume path: a house that ended (the end flag is in the saved board) but whose results were never shown;
    // the lane card's A rebuilds the house from the save and goes straight to its results
    const rs = load(s0, true, `if (${END_IF} && frame() > 150) { g_moves = 5; g_score = 5000; g_end = 1; save_board(); g_end = 0; g_mode = M_LANE; g_screen_t = 0; }`);
    s = { mode: M_TITLE };
    let reqs = 0, got = false;
    for (let t = 1; t <= 700; t++) {
      s = rs.tick(nav(t, s));
      if (rs.takeRequest().type !== 0) reqs++;
      if (s.mode === M_RESULTS && s.rt >= 16) { got = true; break; }
    }
    say(got && s.won && s.house === 0, 'the saved ended house shows its results again (resume)');
    say(!s.lb.runOpen && s.lb.runScore === 0, 'the resume path does not open the latch');
    s = rs.tick(SELECT);
    say(s.lb.open && !s.lb.runOpen, 'SELECT on a resumed result opens browse only');
    rs.takeRequest(); rs.setStatus(2);
    rs.run(12, 0);
    rs.tick(A); rs.tick(0); rs.tick(START);
    say(noReq(rs) && reqs === 0, 'a resumed result never submits');

    // real play: the game's own hint plays the house (SELECT lifts the hinted treat, a direction swaps it); 600+ ticks
    // queue nothing, SELECT stays the hint key online, and whatever ends the house, the latch is open only for a win
    // and holds exactly g_score
    const p = load(s0, true, '');
    s = { mode: M_TITLE, phase: 0, sel: -1, hint: -1 };
    let inBoard = 0, preq = 0, ended = false, lifted = 0;
    for (let t = 1; t <= 6000 && !ended; t++) {
      let m = nav(t, s);
      if (s.mode === M_BOARD) {
        m = 0;
        if (s.phase === 0 && s.hint >= 0) {
          if (s.sel < 0) m = SELECT;
          else {
            const a0 = (s.hint / 64) | 0, b0 = s.hint % 64;
            m = b0 === a0 + 1 ? 2 : (b0 === a0 - 1 ? 1 : (b0 === a0 + N ? 8 : (b0 === a0 - N ? 4 : 0)));
          }
        }
      }
      const prevSel = s.sel;
      s = p.tick(m);
      if (m === SELECT && s.sel >= 0 && prevSel < 0) lifted++;
      if (s.mode === M_BOARD) inBoard++;
      if (p.takeRequest().type !== 0) preq++;
      if (s.mode === M_RESULTS && s.rt >= 16) ended = true;
    }
    say(ended, 'a played house reached its results (' + inBoard + ' board ticks)');
    say(inBoard >= 600, 'the played house lasted at least 600 ticks (' + inBoard + ')');
    say(lifted >= 3 && !s.lb.open, 'online SELECT in play is still the hint key (it lifted ' + lifted + ' treats and opened no board)');
    say(preq === 0, 'a played house queued no request');
    const won = s.won === 1;
    say(s.lb.runOpen === won && (won ? s.lb.runScore === s.score : s.lb.runScore === 0),
      'the played house ended ' + (won ? 'won' : 'lost') + ': the latch is ' + (s.lb.runOpen ? 'open with ' + s.lb.runScore : 'closed'));
  }

  // (e) the hint: online the title and the results show it, offline neither does
  function chkHint(s0, say) {
    const shots = (online) => {
      const c = load(s0, online, winAt(150, 5, 300));
      c.tick(0);
      const title = c.fbHash();
      const s = toResults(c);
      return [title, c.fbHash(), s.rt];
    };
    const on = shots(true), off = shots(false);
    say(on[0] !== off[0], 'online the title shows the SEL: GLOBAL SCORES hint (its frame differs from the offline one)');
    say(on[2] === off[2] && on[1] !== off[1], 'online the results show the hint (their frame differs from the offline one)');
  }

  // (f) the results name the posted total, not the score before the hug bonus: the hint strip (y = 121..129) prints
  // g_lb_run_score, and the Cuddle Time beat's SCORE line counts up to the same total
  function chkEndHint(s0, say) {
    const SCORE_NUM = 'num(g_score - g_r_pts + min_i64(g_r_pts, g_r_t * 200))';
    const shot = (online, moves, score, cs) => {
      const c = load(cs || s0, online, winAt(150, moves, score));
      c.tick(0);
      let s = toResults(c);
      const total = s.score, posted = s.lb.runScore;
      const strip = H.rectHash(c.fb(), 24, 121, 112, 9);
      const beat0 = H.rectHash(c.fb(), 30, 36, 100, 8);
      c.run(40, 0);
      s = c.tick(A);
      c.run(60, 0);
      s = c.tick(0);
      return { total, posted, strip, beat0, beat: s.beat, cuddle: H.rectHash(c.fb(), 30, 52, 100, 8), pts: s.rpts };
    };
    const a = shot(true, 5, 300), b = shot(true, 9, 800), a2 = shot(true, 5, 300);
    say(a.posted === a.total && b.posted === b.total && a.total !== b.total && a.total === 300 + 5 * PTS_HUG, 'two won houses with different totals (' + a.total + ', ' + b.total + ')');
    say(a.strip === a2.strip && a.strip !== b.strip, 'the hint strip carries the number (same house same strip, another total another strip)');
    say(shot(false, 5, 300).strip !== a.strip, 'offline the results draw no hint');
    const ra = shot(true, 5, 300, H.hintRef(src, a.total)), rb = shot(true, 9, 800, H.hintRef(src, b.total));
    say(a.strip === ra.strip && b.strip === rb.strip, 'the hint prints the posted total, hug bonus included (' + a.total + ' and ' + b.total + ')');
    say(a.beat === 1 && b.beat === 1, 'the next beat is Cuddle Time');
    const fix = (n) => src.replace(SCORE_NUM, 'num(' + n + ')');
    const ca = shot(true, 5, 300, fix(a.total)), cb = shot(true, 9, 800, fix(b.total));
    say(a.cuddle === ca.cuddle && b.cuddle === cb.cuddle, 'Cuddle Time\'s SCORE line reaches the posted total (' + a.total + ' and ' + b.total + ')');
    const before = shot(true, 5, 300, fix(a.total - a.pts));
    say(before.cuddle !== a.cuddle, 'and that is not the score before the bonus (' + (a.total - a.pts) + ')');
  }

  H.verify(check, 'offline: SELECT never opens the board; the lane keeps the basket', chkOffline, src, [
    { name: 'dropping the lb_available() guard on the title SELECT', patches: ['if (btnp(SELECT) && lb_available() != 0) { lb_ui_open_browse(0); return; }', 'if (btnp(SELECT)) { lb_ui_open_browse(0); return; }'] },
    { name: 'dropping the lb_available() guard on the results SELECT', patches: ['if (btnp(SELECT) && g_r_t >= RESULTS_A_GUARD && lb_available() != 0) { lb_ui_open_run(); return; }', 'if (btnp(SELECT) && g_r_t >= RESULTS_A_GUARD) { lb_ui_open_run(); return; }'] },
  ]);
  H.verify(check, 'online: SELECT on the title opens the board and fetches main; B closes it', chkBrowse, src, [
    { name: 'removing the title SELECT branch', patches: ['if (btnp(SELECT) && lb_available() != 0) { lb_ui_open_browse(0); return; }', 'if (false) { lb_ui_open_browse(0); return; }'] },
    { name: 'letting the game step under the board', patches: ['if (open_now) { lb_ui_draw(); }\n        return;\n    }', 'if (open_now) { lb_ui_draw(); }\n    }'] },
  ]);
  H.verify(check, 'a won house posts g_score once, at its end only; a failed post retries once; a new house clears the latch', chkSubmit, src, [
    { name: 'not closing the latch when the post is queued', patches: ['g_lb_run_open = false;\n                    g_lb_sub_wait = true;', 'g_lb_sub_wait = true;'] },
    { name: 'not reopening the latch after a failed post', patches: ['g_lb_run_open = true;\n        g_lb_sent = false;\n        g_lb_failed = true;', 'g_lb_sent = false;\n        g_lb_failed = true;'] },
    { name: 'calling lb_ui_run_end from the per-tick results branch', patches: ['fn update_results() {\n    g_r_t += 1;', 'fn update_results() {\n    g_r_t += 1;\n    lb_ui_run_end(g_r_won ? g_score : 0, 0);'] },
    { name: 'posting the score without the hug bonus', patches: ['lb_ui_run_end(g_r_won ? g_score : 0, 0);', 'lb_ui_run_end(g_r_won ? g_score - g_r_pts : 0, 0);'] },
    { name: 'the tag in slots 58..63 (slot 63 is the checksum)', patches: ['const LB_SAV_TAG0: i64 = 57;', 'const LB_SAV_TAG0: i64 = 58;'] },
    { name: 'removing the new-house latch reset', patches: ['    g_score = 0;\n    lb_ui_run_begin();', '    g_score = 0;'] },
    { name: 'letting the results tick behind the open board (no freeze)', patches: ['if (open_now) { lb_ui_draw(); }\n        return;\n    }', 'if (open_now) { lb_ui_draw(); }\n    }'] },
  ]);
  H.verify(check, 'a lost house and a resumed result never submit; real play queues nothing', chkMetric, src, [
    { name: 'a lost house that posts its score', patches: ['lb_ui_run_end(g_r_won ? g_score : 0, 0);', 'lb_ui_run_end(g_score + 1, 0);'] },
    { name: 'the resume path opening the latch too', patches: ['        g_end = goals_met() ? 1 : 2;\n        begin_results();\n        return;', '        g_end = goals_met() ? 1 : 2;\n        begin_results();\n        lb_ui_run_end(g_r_won ? g_score : 0, 0);\n        return;'] },
  ]);
  H.verify(check, 'the results hint names the posted total and Cuddle Time shows it', chkEndHint, src, [
    { name: 'the plain hint on the results', patches: ['{ lb_end_hint(121); }', '{ lb_ui_draw_hint(121); }'] },
    { name: 'a wrong number in the hint (g_lb_run_score + 1)', patches: ['text("SELECT: SCORE "); num(g_lb_run_score);', 'text("SELECT: SCORE "); num(g_lb_run_score + 1);'] },
    { name: 'the hint naming the score before the hug bonus', patches: ['text("SELECT: SCORE "); num(g_lb_run_score);', 'text("SELECT: SCORE "); num(g_score - g_r_pts);'] },
    { name: 'Cuddle Time showing the score without the bonus', patches: ['num(g_score - g_r_pts + min_i64(g_r_pts, g_r_t * 200))', 'num(g_score - g_r_pts)'] },
  ]);
  H.verify(check, 'the hint shows online on the title and the results, never offline', chkHint, src, [
    { name: 'no hint on the results', patches: ['    if (g_r_t >= RESULTS_A_GUARD) { lb_end_hint(121); }\n', ''] },
    { name: 'no hint on the title', patches: ['    lb_ui_draw_hint(56);\n', ''] },
  ]);
};
