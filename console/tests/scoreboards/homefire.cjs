'use strict';
// Global Scoreboard on HOMEFIRE: four boards, one per dream game. Board 0 "main" = the stars, 1 "sheep",
// 2 "fireflies", 3 "pillows"; each board takes the dream's points (dr_pts) for one round, final when the dream ends
// (dream_end). The tag lives in slots 57..62, because slot 63 is the save's checksum.
// See console/tests/scoreboards_test.cjs. Every check runs on the real cart and on patched carts (negative controls).
const A = 16, B = 32, START = 64, SELECT = 128, L = 1, R = 2;
const BOARDS = ['main', 'sheep', 'fireflies', 'pillows'];
const FIELDS = {
  mode: 'g_mode', panel: 'g_panel', ph: 'dr_ph', pts: 'dr_pts', game: 'dr_game', drT: 'dr_t', left: 'dr_left',
  hasSave: 'g_has_save', tick: 'g_tick', slip: 'dr_last', xp: 'dr_xp', ev: 'g_ev',
};

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  const src = H.readCart(root, 'homefire');
  const load = (s, online, inject, seed) => H.loadCart(M, { src: s, online, seed: seed || 9, fields: FIELDS, inject: inject || '', slug: 'homefire' });
  const noReq = (c) => c.takeRequest().type === 0;
  const banner = (c) => c.fb()[24 * 160 + 11] === 15;

  // a dream of game g that ends with exactly `pts` points: START makes a new home at tick 3, the dream opens at frame
  // 100 (its title card arrives about frame 125), A at tick 160 starts the round, and frame 200 leaves 3 ticks of it
  const dreamAt = (g, frame) => `if (frame() == ${frame}) { g_mode = 1; g_panel = 0; dr_pn = dream_night(); dr_game = ${g}; dream_open(); }`;
  const endAt = (pts, frame) => `if (frame() == ${frame}) { dr_pts = ${pts}; dr_left = 3; }`;
  const dream = (g, pts) => dreamAt(g, 100) + '\n' + endAt(pts, 200);
  // run to the result card (ph 4) with dr_t > 31 (the card accepts input after 30 ticks)
  function toCard(c) {
    let s = null;
    for (let t = 1; t <= 400; t++) {
      s = c.tick(t === 3 ? START : (t === 160 ? A : 0));
      if (s.ph === 4 && s.drT > 31) return s;
    }
    throw new Error('the dream never reached its result card');
  }

  // (a) offline: SELECT opens nothing and queues nothing, on the title, on the result card and in LIVE and DESIGN
  function chkOffline(s0, say) {
    const c = load(s0, false, dream(1, 9));
    c.tick(0);
    let s = c.tick(SELECT);
    say(!s.lb.open && s.mode === 0 && noReq(c), 'offline, title: SELECT opens no board and queues no request');
    s = toCard(c);
    say(s.lb.runOpen === true && s.lb.runScore === 9, 'offline the dream end still sets the overlay latch (no effect)');
    s = c.tick(SELECT);
    say(!s.lb.open && s.ph === 4 && noReq(c), 'offline, result card: SELECT opens no board and queues no request');
    s = c.tick(A);
    say(s.ph === 5, 'offline, result card: A still closes the card');
    // SELECT is still DESIGN in LIVE and back in DESIGN (a new home with no dream)
    const d = load(s0, false, '');
    d.tick(0); d.tick(0);
    let t = d.tick(START);
    say(t.mode === 1, 'offline: START on the title makes a new home (LIVE)');
    d.run(5, 0);
    t = d.tick(SELECT);
    say(t.mode === 2 && !t.lb.open, 'offline: SELECT in LIVE switches to DESIGN');
    d.run(3, 0);
    t = d.tick(SELECT);
    say(t.mode === 1 && !t.lb.open && noReq(d), 'offline: SELECT in DESIGN goes back to LIVE');
    // the tag slots are never touched offline
    const sv = d.saves();
    say(sv.slice(57, 63).every((v) => v === 0), 'offline: the tag slots 57..62 stay empty');
  }

  // (b) online, the title: SELECT opens the board (browse) and fetches main; LEFT and RIGHT pick the four boards;
  // B closes it and the title plays on; the game does not step under the board
  function chkBrowse(s0, say) {
    const c = load(s0, true, '');
    c.tick(0);
    const titleFb = c.fbHash();
    let s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runMode && s.lb.board === 0, 'title: SELECT opens the board in browse mode on board 0');
    c.tick(0);
    say(c.fbHash() !== titleFb, 'the board is drawn over the title');
    let r = c.takeRequest();
    say(r.type === 1 && r.board === 'main', 'title: SELECT queues lb_fetch("main")');
    c.setEntries([{ tag: 'ACE', score: 90 }]);
    c.setStatus(2);
    // RIGHT walks main -> sheep -> fireflies -> pillows -> main, each a fetch of that board
    const seen = [];
    for (let i = 0; i < 4; i++) {
      c.run(2, 0);
      s = c.tick(R);
      r = c.takeRequest();
      seen.push(r.type === 1 ? r.board : '(none ' + r.type + ')');
      c.setStatus(2);
    }
    say(seen.join(',') === 'sheep,fireflies,pillows,main', 'RIGHT cycles the four boards: ' + seen.join(','));
    c.run(2, 0);
    s = c.tick(L);
    r = c.takeRequest();
    say(r.type === 1 && r.board === 'pillows' && s.lb.board === 3, 'LEFT from main goes to pillows');
    c.setStatus(2);
    // LEFT and RIGHT are ignored while a fetch is loading
    c.run(2, 0);
    s = c.tick(R);
    r = c.takeRequest();
    c.setStatus(1);
    const before = s.lb.board;
    s = c.tick(R);
    say(s.lb.board === before && noReq(c), 'LEFT and RIGHT are ignored while the board is loading');
    c.setStatus(2);
    s = c.tick(A);
    say(s.lb.open && s.mode === 0 && s.hasSave === 0, 'A on a browse board does not start the game under it');
    s = c.tick(START);
    say(s.lb.open && s.mode === 0 && noReq(c), 'START on a browse board does nothing (no submit, no new home)');
    s = c.tick(SELECT);
    r = c.takeRequest();
    say(r.type === 1 && r.board === BOARDS[s.lb.board], 'SELECT on the open board refreshes the board on screen');
    c.setStatus(2);
    s = c.tick(B);
    say(!s.lb.open && noReq(c), 'B closes the board and queues nothing');
    s = c.tick(0);
    say(!s.lb.open && s.mode === 0, 'the title plays on after the board closes');
    s = c.tick(A);
    say(s.mode === 1, 'A makes the new home after the board closes');
  }

  // (c) one dream per board: the play queues nothing; the dream end opens the latch with dr_pts on board dr_game;
  // SELECT on the result card fetches that board; A posts once; reopening queues nothing; a failed post retries
  // once; a new dream clears the latch; the tag lives in slots 57..62 and the save still loads
  function chkSubmit(s0, say) {
    for (let g = 0; g < 4; g++) {
      const pts = 11 + g * 5;
      const c = load(s0, true, dream(g, pts));
      let reqs = 0;
      let s = null;
      for (let t = 1; t <= 400; t++) {
        s = c.tick(t === 3 ? START : (t === 160 ? A : 0));
        if (c.takeRequest().type !== 0) reqs++;
        if (s.ph === 4 && s.drT > 31) break;
      }
      const tag = 'game ' + g + ' (' + BOARDS[g] + '): ';
      say(reqs === 0, tag + 'the dream, from its start to its result card, queued no request');
      say(s.ph === 4 && s.game === g && s.pts === pts, tag + 'the round ended with ' + pts + ' points (' + s.pts + ')');
      say(s.lb.runOpen && s.lb.runScore === pts && s.lb.runBoard === g, tag + 'the latch is open with dr_pts on board ' + g);
      const slot63 = c.saves()[63];
      const hadSave = slot63 !== 0;
      say(hadSave, tag + 'the dream end saved the home (slot 63 holds its checksum)');

      s = c.tick(SELECT);
      say(s.lb.open && s.lb.runMode && s.lb.runOpen, tag + 'SELECT on the result card opens initials entry');
      let r = c.takeRequest();
      say(r.type === 1 && r.board === BOARDS[g], tag + 'opening fetches the dream\'s own board');
      c.setEntries([{ tag: 'ACE', score: 500 }]);
      c.setStatus(2);
      const dt = s.drT;
      s = c.run(400, 0);
      say(s.lb.open && s.ph === 4 && s.drT === dt, tag + 'the card does not tick or close behind the open board');
      say(noReq(c), tag + 'nothing is queued while the initials are shown');
      s = c.tick(A);
      r = c.takeRequest();
      say(r.type === 2 && r.board === BOARDS[g] && r.score === pts && r.tag === 'EMB', tag + 'A posts exactly dr_pts to its board (' + JSON.stringify(r) + ')');
      say(noReq(c), tag + 'exactly one request for one press');
      say(!s.lb.runOpen && s.lb.subWait && s.lb.sent, tag + 'the latch closes when the post is queued');
      const sv = c.saves();
      say(sv[57] === 5 && sv[58] === 13 && sv[59] === 2, tag + 'the tag EMB is saved in slots 57..59 (' + sv.slice(57, 63) + ')');
      say(sv[63] === slot63, tag + 'slot 63 (the checksum) is untouched by the tag');
      c.setMyRank(2); c.setStatus(2);
      s = c.tick(0);
      // the POSTED banner belongs to the board the score went to: its frame has a bright border corner at (11, 24)
      // (a list row or the plain panel is there on any other board); browsing away and back shows it again
      say(banner(c), tag + 'the POSTED banner shows on its own board');
      c.tick(R); c.takeRequest(); c.setStatus(2); c.tick(0);
      say(!banner(c), tag + 'RIGHT to another board: the banner is gone');
      c.tick(L); c.takeRequest(); c.setStatus(2); c.tick(0);
      say(banner(c), tag + 'back on the posted board the banner shows again');
      c.tick(A);
      say(noReq(c), tag + 'pressing A again after the post queues nothing');
      c.tick(B);
      s = c.tick(SELECT);
      say(s.lb.open && !s.lb.runOpen, tag + 'reopening on the same card shows browse only');
      r = c.takeRequest();
      say(r.type === 1 && r.board === BOARDS[g], tag + 'reopening queues a fetch, not a post');
      c.setStatus(2);
      c.run(10, 0);
      c.tick(A); c.tick(0); c.tick(START);
      say(noReq(c), tag + 'A or START on the reopened board queues nothing (one submit per finished dream)');
      c.tick(B);

      // the home still loads: a reset boots from the saved slots
      M._ec_reset();
      s = c.tick(0);
      say(s.hasSave === 1, tag + 'the save still loads after the tag was written (g_has_save)');
      // that boot left the cart on the title: a new dream (frame 700 of the same run is far behind, so redo it)
    }

    // the retry, on one more run (game 2)
    const c2 = load(s0, true, dreamAt(2, 100) + '\n' + endAt(23, 200));
    let s = toCard(c2);
    c2.tick(SELECT); c2.takeRequest(); c2.setStatus(2); c2.run(9, 0);
    c2.tick(A);
    let r = c2.takeRequest();
    say(r.type === 2 && r.score === 23 && r.board === 'fireflies', 'retry run: the first post is fireflies, 23');
    c2.setStatus(3);
    s = c2.tick(0);
    say(s.lb.runOpen && s.lb.failed && !s.lb.subWait, 'a failed post opens the latch again');
    c2.tick(A);
    r = c2.takeRequest();
    say(r.type === 2 && r.score === 23 && r.board === 'fireflies', 'A sends the failed score again to the same board');
    say(noReq(c2), 'the retry is one request');
    c2.setStatus(2);
    c2.tick(0); c2.tick(A);
    say(noReq(c2), 'after the retry is accepted, A queues nothing');

    // a new dream clears the latch: the first dream's score is left unposted (the latch stays open), the card is
    // closed, and a second dream (game 1) opens at frame 700; its own end opens the latch with its own score and board
    const c3 = load(s0, true, dreamAt(2, 100) + '\n' + endAt(23, 200) + '\n' + dreamAt(1, 700) + '\n' + endAt(31, 800));
    s = toCard(c3);
    say(s.lb.runOpen && s.lb.runScore === 23, 'the first dream leaves the latch open while it is not posted');
    let submits3 = 0, openT3 = 0;
    for (let t = 0; t < 800 && s.frame < 699; t++) {
      let btn = 0;
      if (s.lb.open) { openT3++; if (openT3 > 25) { btn = B; openT3 = 0; } }
      else { openT3 = 0; if (s.ph === 4) btn = A; }
      s = c3.tick(btn);
      if (c3.takeRequest().type === 2) submits3++;
    }
    s = c3.tick(0);
    say(s.frame === 700 && s.game === 1 && s.panel === 10 && !s.lb.runOpen, 'a new dream clears the latch');
    for (let t = 0; t < 300; t++) {
      s = c3.tick(s.ph === 2 && s.drT > 31 ? A : 0);
      if (c3.takeRequest().type === 2) submits3++;
      if (s.ph === 4 && s.drT > 31) break;
    }
    say(s.lb.runOpen && s.lb.runScore === 31 && s.lb.runBoard === 1, 'its own end opens the latch with its own score on its own board');
    say(submits3 === 0, 'the unposted dream and the next one queued no submit');
  }

  // (d) the metric: a slip (an early B with nothing caught) gives the night back and never submits; a played round
  // submits what the dream counted
  function chkMetric(s0, say) {
    // a slip: A starts the round at tick 160, B at tick 190 with no points
    const c = load(s0, true, dreamAt(0, 100));
    let s = null;
    for (let t = 1; t <= 400; t++) {
      s = c.tick(t === 3 ? START : (t === 160 ? A : (t === 190 ? B : 0)));
      if (s.ph === 4 && s.drT > 31) break;
    }
    say(s.ph === 4 && s.pts === 0, 'a slip ends the round with 0 points');
    say(s.lb.runOpen === false && s.lb.runScore === 0, 'a slip leaves the latch closed');
    s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runOpen, 'SELECT after a slip opens browse only (no initials)');
    c.takeRequest(); c.setStatus(2);
    c.run(12, 0);
    c.tick(A); c.tick(0); c.tick(START);
    say(noReq(c), 'a slip never submits');

    // real play: mash A and walk, 600+ ticks of a round for every game; nothing is queued, and the latch opens only
    // for a round that scored, with exactly the round's points
    for (let g = 0; g < 4; g++) {
      const p = load(s0, true, dreamAt(g, 100));
      let reqs = 0, last = null, nplay = 0;
      for (let t = 1; t <= 2200; t++) {
        const m = t === 3 ? START : (t === 160 ? A : (t > 170 ? ((t % 24 === 0 ? A : 0) | (t % 120 < 60 ? R : L)) : 0));
        last = p.tick(m);
        if (last.ph === 3) nplay++;
        if (p.takeRequest().type !== 0) reqs++;
        if (last.ph === 4) break;
      }
      say(nplay >= 600, 'game ' + g + ': a played round of ' + nplay + ' ticks (at least 600)');
      say(reqs === 0, 'game ' + g + ': the played round queued no request');
      say(last.ph === 4 && last.lb.runBoard === g && last.lb.runScore === last.pts && last.lb.runOpen === (last.pts > 0),
        'game ' + g + ': the round ended on board ' + g + ' with its own points (' + last.pts + '), the latch open only if they are above 0');
    }
  }

  // (e) the hint: online the title and the result card show it, offline neither does
  function chkHint(s0, say) {
    const shots = (online) => {
      const c = load(s0, online, dream(0, 5));
      c.tick(0);
      const title = c.fbHash();
      let s = null;
      for (let t = 2; t <= 400; t++) {
        s = c.tick(t === 3 ? START : (t === 160 ? A : 0));
        if (s.ph === 4 && s.drT === 31) break;
      }
      if (s.ph !== 4) throw new Error('no result card');
      return [title, c.fbHash()];
    };
    const on = shots(true), off = shots(false);
    say(on[0] !== off[0], 'online the title shows the SEL: GLOBAL SCORES hint (its frame differs from the offline one)');
    say(on[1] !== off[1], 'online the result card shows the hint (its frame differs from the offline one)');
  }

  // (f) the result card waits for SELECT while a score can still be posted (online); offline, and once the score is
  // posted or was 0, it closes by itself after 300 ticks as before
  function chkCardHold(s0, say) {
    const off = load(s0, false, dream(0, 5));
    let s = toCard(off);
    s = off.run(700, 0);
    say(s.ph !== 4, 'offline: an idle result card closes by itself (5 s)');
    const on = load(s0, true, dream(0, 5));
    s = toCard(on);
    say(s.lb.runOpen, 'online: the dream scored, the latch is open');
    s = on.run(50, 0);
    say(s.ph === 4 && s.lb.open && s.lb.runOpen, 'online with a new best: the submit overlay auto-opens');
    on.tick(B);
    on.takeRequest();
    s = on.run(1050, 0);
    say(s.ph === 4 && !s.lb.open, 'after dismissing the prompt, the card is still up after 1,100 idle ticks');
    s = on.run(200, 0);
    say(s.ph !== 4, 'and it still closes by itself in the end (20 s)');
    const zero = load(s0, true, dream(0, 0));
    s = toCard(zero);
    say(!s.lb.runOpen, 'online, a 0-point dream: the latch is closed');
    s = zero.run(700, 0);
    say(s.ph !== 4, 'online, nothing to post: the card closes after 5 s');
    const posted = load(s0, true, dream(0, 5));
    toCard(posted);
    posted.tick(SELECT); posted.takeRequest(); posted.setStatus(2); posted.run(9, 0);
    posted.tick(A); posted.takeRequest(); posted.setMyRank(1); posted.setStatus(2); posted.tick(0);
    posted.tick(B);
    s = posted.run(700, 0);
    say(s.ph !== 4, 'online, once the score is posted: the card closes after its 5 s');
  }

  H.verify(check, 'offline: SELECT never opens the board, LIVE and DESIGN keep it', chkOffline, src, [
    { name: 'dropping the lb_available() guard on the title SELECT', patches: ['if (btnp(SELECT) && lb_available() != 0) { lb_ui_open_browse(0); return; }', 'if (btnp(SELECT)) { lb_ui_open_browse(0); return; }'] },
    { name: 'dropping the lb_available() guard on the result card SELECT', patches: ['if (dr_t > 30 && btnp(SELECT) && lb_available() != 0) { lb_ui_open_run(); return; }', 'if (dr_t > 30 && btnp(SELECT)) { lb_ui_open_run(); return; }'] },
  ]);
  H.verify(check, 'online: SELECT on the title opens the board; LEFT and RIGHT pick one of four; B closes it', chkBrowse, src, [
    { name: 'removing the title SELECT branch', patches: ['if (btnp(SELECT) && lb_available() != 0) { lb_ui_open_browse(0); return; }', 'if (false) { lb_ui_open_browse(0); return; }'] },
    { name: 'letting the game step under the board', patches: ['if (open_now) { lb_ui_draw(); }\n    return;\n  }', 'if (open_now) { lb_ui_draw(); }\n  }'] },
    { name: 'a single board (LB_BOARDS = 1)', patches: ['const LB_BOARDS: i64 = 4;', 'const LB_BOARDS: i64 = 1;'] },
  ]);
  H.verify(check, 'each dream game posts its own points to its own board, once, at the dream end only', chkSubmit, src, [
    { name: 'not closing the latch when the post is queued', patches: ['g_lb_run_open = false;\n                    g_lb_sub_wait = true;', 'g_lb_sub_wait = true;'] },
    { name: 'not reopening the latch after a failed post', patches: ['g_lb_run_open = true;\n        g_lb_sent = false;\n        g_lb_failed = true;', 'g_lb_sent = false;\n        g_lb_failed = true;'] },
    { name: 'calling lb_ui_run_end from the per-tick result card branch', patches: ['  if (dr_t > 30 && btnp(SELECT) && lb_available() != 0) { lb_ui_open_run(); return; }', '  lb_ui_run_end(dr_pts, dr_game);\n  if (dr_t > 30 && btnp(SELECT) && lb_available() != 0) { lb_ui_open_run(); return; }'] },
    { name: 'every dream posting to board 0', patches: ['lb_ui_run_end_best(p, dr_game, is_new_best);', 'lb_ui_run_end_best(p, 0, is_new_best);'] },
    { name: 'the POSTED banner on every board', patches: ['!entry && g_lb_board == g_lb_run_board;', '!entry;'] },
    { name: 'the tag in slots 58..63 (slot 63 is the checksum)', patches: ['const LB_SAV_TAG0: i64 = 57;', 'const LB_SAV_TAG0: i64 = 58;'] },
    { name: 'removing the new-dream latch reset', patches: ['  lb_ui_run_begin();\n  for (let mut i: i64 = 0; i < 8; i += 1) { st_v[i] = 0; }', '  for (let mut i: i64 = 0; i < 8; i += 1) { st_v[i] = 0; }'] },
    { name: 'letting the card close behind the open board (no freeze)', patches: ['if (open_now) { lb_ui_draw(); }\n    return;\n  }', 'if (open_now) { lb_ui_draw(); }\n  }'] },
  ]);
  H.verify(check, 'a slip never submits; a played round posts what the dream counted', chkMetric, src, [
    { name: 'a slip that counts as a run (points + 1)', patches: ['lb_ui_run_end_best(p, dr_game, is_new_best);', 'lb_ui_run_end_best(p + 1, dr_game, is_new_best);'] },
    { name: 'posting the best instead of the round', patches: ['lb_ui_run_end_best(p, dr_game, is_new_best);', 'lb_ui_run_end_best(p > 0 ? dr_best + 9 : 0, dr_game, is_new_best);'] },
  ]);
  // (d2) a double-reward night (STARFALL, g_ev & 2) doubles the beads and the XP of a dream and nothing on the board: the
  // round's points are posted as counted
  function chkDoubleNight(s0, say) {
    const run = (ev) => {
      const c = load(s0, true, dreamAt(1, 100) + '\n' + endAt(23, 200) + '\nif (frame() == 150) { g_ev = ' + ev + '; }');
      const s = toCard(c);
      return { c, s };
    };
    const plain = run(0);
    const star = run(2);
    say(plain.s.ev === 0 && star.s.ev === 2, 'the two nights differ only in the event (events ' + plain.s.ev + ' and ' + star.s.ev + ')');
    say(star.s.xp > plain.s.xp, 'the double-reward night pays more XP (' + plain.s.xp + ' -> ' + star.s.xp + ')');
    say(plain.s.lb.runScore === 23 && star.s.lb.runScore === 23 && star.s.pts === 23, 'both end the round with 23 points and the latch holds 23 (' + star.s.lb.runScore + ')');
    const c = star.c;
    c.tick(SELECT); c.takeRequest(); c.setStatus(2); c.run(9, 0);
    c.tick(A);
    const r = c.takeRequest();
    say(r.type === 2 && r.score === 23 && r.board === 'sheep', 'A posts the points as counted, not doubled (' + JSON.stringify(r) + ')');
  }

  H.verify(check, 'the result card waits for SELECT while a score can be posted (online only)', chkCardHold, src, [
    { name: 'the old 300-tick card for everyone', patches: ['(g_lb_run_open && lb_available() != 0) ? 1200 : 300', '300'] },
    { name: 'holding the card for everyone, offline too', patches: ['(g_lb_run_open && lb_available() != 0) ? 1200 : 300', '1200'] },
    { name: 'holding it even after the post', patches: ['(g_lb_run_open && lb_available() != 0) ? 1200 : 300', 'lb_available() != 0 ? 1200 : 300'] },
  ]);
  H.verify(check, 'a double-reward night posts the dream\'s points as counted', chkDoubleNight, src, [
    { name: 'posting the points doubled on a double-reward night', patches: ['  lb_ui_run_end_best(p, dr_game, is_new_best);\n  let x2: i64 = (g_ev & 2) != 0 ? 2 : 1;', '  let x2: i64 = (g_ev & 2) != 0 ? 2 : 1;\n  lb_ui_run_end_best(p * x2, dr_game, is_new_best);'] },
  ]);
  H.verify(check, 'the hint shows online on the title and the result card, never offline', chkHint, src, [
    { name: 'no hint on the result card', patches: ['  if (dr_ph == 4 && dr_t > 30) { lb_ui_draw_hint(30); }\n', ''] },
    { name: 'no hint on the title', patches: ['  lb_ui_draw_hint(106);\n', ''] },
  ]);
};
