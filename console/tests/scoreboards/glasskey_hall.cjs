'use strict';
// Global Scoreboard on GLASSKEY HALL (four boards, one per song: "main" is the first song, then "song2", "song3", "song4").
//   The number is the song's score (g_k_score, at most 999,999), final at the moment the song is cleared (kp_finish); a song
//   that falls silent or shatters posts nothing. A new attempt closes the latch; the server keeps the better score of a name.
//   SELECT on the title opens the board in browse mode, SELECT on a cleared song's result card opens the initials entry.
//   The cart's overlay is the shared overlay without the colour 15 (TIDE is Romi's: nothing but Romi's art may use it).
// See console/tests/scoreboards_test.cjs.
const A = 16, B = 32, START = 64, SELECT = 128, DOWN = 8;
const M_TITLE = 0, M_PLAY = 3;
const KP_READY = 1, KP_PLAY = 2, KP_FAIL = 4, KP_CLEAR = 5;
const BOARDS = ['main', 'song2', 'song3', 'song4'];
const FIELDS = { mode: 'g_mode', t: 'g_t', ph: 'g_k_ph', song: 'g_song', score: 'g_k_score', ready: 'g_k_ready', res: 'g_k_res_t', row: 'g_k_row', rt: 'g_k_rt', stars: 'g_k_stars' };

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  const src = H.readCart(root, 'glasskey_hall');
  const extra = 'global sbx_t: i64 = 0;\nglobal sbx_done: bool = false;\n';
  const noReq = (c) => c.takeRequest().type === 0;
  // The inject jumps into a song (the curtain falls, kp_enter runs) and, a few ticks into the judged play, ends it the way the
  // cart's own kp_finish does: with the counters of a good run and the score under test. mode 'fail' ends it in kp_fail instead.
  const inject = (song, score, how) => song < 0 ? '' : 'sbx_t += 1; if (sbx_t == 3) { mode_enter(M_PLAY, ' + song + '); } ' +
    'if (g_mode == M_PLAY && g_k_ph == KP_PLAY && !sbx_done && g_k_rt > 3) { sbx_done = true; ' +
    (how === 'fail' ? 'g_k_score = ' + score + '; kp_fail(1);' : 'g_k_ink = 100; g_k_bright = 90; g_k_good = 8; g_k_crack = 0; g_k_score = ' + score + '; kp_finish();') + ' }';
  const load = (s, online, song, score, how) => H.loadCart(M, { src: s, online, seed: 5, fields: FIELDS, extra, inject: inject(song, score, how) });
  // play the song to its end screen (the clear card, or the fail card)
  function toEnd(s0, o) {
    const c = load(s0, o.online !== false, o.song, o.score, o.how);
    let s = c.tick(0);
    let guard = 0;
    while (s.ph !== KP_READY && guard++ < 600) s = c.tick(0);
    if (s.ph !== KP_READY || s.mode !== M_PLAY) throw new Error('the song did not reach its ready card (mode ' + s.mode + ' ph ' + s.ph + ')');
    guard = 0;
    while (s.ph === KP_READY && guard++ < 600) s = c.tick(s.ready > 30 ? A : 0);
    const want = o.how === 'fail' ? KP_FAIL : KP_CLEAR;
    guard = 0;
    while (s.ph !== want && guard++ < 600) s = c.tick(0);
    if (s.ph !== want) throw new Error('the song did not end (ph ' + s.ph + ')');
    s = c.run(25, 0);
    return { c, s };
  }
  // the colour-15 pixels inside the overlay's panel (rect 6,6,148,132)
  const tide = (c) => { const fb = c.fb(); let n = 0; for (let y = 6; y < 138; y++) for (let x = 6; x < 154; x++) if (fb[y * 160 + x] === 15) n++; return n; };

  // (a) offline: the title and the result card keep their old behaviour, nothing is queued
  function chkOffline(s0, say) {
    const c = load(s0, false, -1, 1);
    let s = c.run(3, 0);
    s = c.tick(SELECT);
    say(!s.lb.open && noReq(c) && s.mode === M_TITLE, 'offline, title: SELECT opens no board and queues nothing');
    const m = toEnd(s0, { online: false, song: 1, score: 54321 });
    say(m.s.ph === KP_CLEAR && m.s.score === 54321, 'offline, the clear card shows the score');
    const t = m.c.tick(SELECT);
    say(!t.lb.open && noReq(m.c) && t.ph === KP_CLEAR, 'offline, clear card: SELECT opens no board and queues nothing');
    m.c.tick(A);
    say(noReq(m.c), 'offline, nothing is ever posted');
  }
  H.verify(check, 'glasskey_hall offline: no board, nothing queued', chkOffline, src, [
    { name: 'the title SELECT ignoring the connection', patches: ['if (in_press(SELECT) && lb_available() != 0) {\n        lb_ui_open_browse(0);', 'if (in_press(SELECT)) {\n        lb_ui_open_browse(0);'] },
  ]);

  // (b) online title: SELECT opens the browse board of "main", the hall stands still, B closes it, the hint is drawn
  function chkTitle(s0, say) {
    const strip = (online) => { const c = load(s0, online, -1, 1); c.run(3, 0); return H.rectHash(c.fb(), 24, 107, 112, 9); };
    say(strip(true) !== strip(false), 'online, the title draws the board hint (offline it does not)');
    const c = load(s0, true, -1, 1);
    let s = c.run(3, 0);
    s = c.tick(SELECT);
    const t0 = s.t;
    say(s.lb.open && !s.lb.runMode && s.mode === M_TITLE, 'online, title: SELECT opens the board in browse mode');
    const r = c.takeRequest();
    say(r.type === 1 && r.board === 'main', 'the fetch is for "main" (' + JSON.stringify(r) + ')');
    c.setStatus(2);
    s = c.run(10, 0);
    say(s.lb.open && s.t === t0, 'the hall stands still while the board is open (g_t ' + s.t + ', before ' + t0 + ')');
    s = c.tick(A);
    say(s.lb.open && s.mode === M_TITLE, 'A on the browse board starts nothing');
    s = c.tick(B);
    say(!s.lb.open && noReq(c), 'B closes the board and queues nothing');
    s = c.run(3, 0);
    say(s.t === t0 + 3 && s.mode === M_TITLE, 'the title plays on (g_t ' + s.t + ')');
  }
  H.verify(check, 'glasskey_hall title: SELECT opens the board, the hall stands still, B closes it', chkTitle, src, [
    { name: 'no title SELECT branch', patches: ['if (in_press(SELECT) && lb_available() != 0) {\n        lb_ui_open_browse(0);', 'if (false) {\n        lb_ui_open_browse(0);'] },
    { name: 'the hall stepping under the board', patches: ['if (lb_ui_tick()) { lb_ui_draw(); }\n        return;\n    }\n    g_t += 1;', 'if (lb_ui_tick()) { lb_ui_draw(); }\n    }\n    g_t += 1;'] },
    { name: 'no title hint', patches: ['    lb_ui_draw_hint(89 + 9 * n);\n', ''] },
  ]);

  // (c) a cleared song: the latch opens with the song's score on the song's board; one request per press; the retry
  function chkClear(s0, say) {
    for (const song of [0, 2, 3]) {
      const score = 12345 + 1000 * song;
      const m = toEnd(s0, { song, score });
      const c = m.c;
      let s = m.s;
      say(s.ph === KP_CLEAR && s.song === song, 'song ' + (song + 1) + ' is cleared');
      say(s.lb.runOpen && s.lb.runScore === score && s.lb.runBoard === song, 'song ' + (song + 1) + ': the latch is open with the score ' + score + ' on board ' + song + ' (' + s.lb.runScore + ' / ' + s.lb.runBoard + ')');
      say(noReq(c), 'the clear queues nothing by itself');
      s = c.tick(SELECT);
      say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'SELECT on the clear card opens the initials entry');
      let r = c.takeRequest();
      say(r.type === 1 && r.board === BOARDS[song], 'opening fetches "' + BOARDS[song] + '" (' + JSON.stringify(r) + ')');
      c.setStatus(2); c.run(9, 0);
      say(noReq(c), 'nothing is queued while the initials are shown');
      c.tick(A);
      r = c.takeRequest();
      say(r.type === 2 && r.board === BOARDS[song] && r.score === score && r.tag === 'EMB', 'A posts ' + score + ' to "' + BOARDS[song] + '" with the tag (' + JSON.stringify(r) + ')');
      say(noReq(c), 'one press, one request');
      c.setMyRank(3); c.setStatus(2);
      s = c.tick(0);
      say(!s.lb.runOpen && !s.lb.subWait, 'a settled post closes the latch');
      c.tick(A);
      say(noReq(c), 'A after the post queues nothing');
      s = c.tick(B);
      say(!s.lb.open && s.ph === KP_CLEAR, 'B closes the board and the clear card is still there');
      // PLAY AGAIN (row 1) starts a new attempt: the latch is closed
      c.run(3, 0);
      s = c.tick(DOWN); s = c.tick(0);
      s = c.tick(A);
      s = c.run(4, 0);
      say(s.ph !== KP_CLEAR && !s.lb.runOpen && !s.lb.sent, 'a new attempt starts with the latch closed (ph ' + s.ph + ')');
    }
    // the hint on the clear card
    const on = toEnd(s0, { song: 0, score: 777 });
    const hOn = H.rectHash(on.c.fb(), 24, 129, 112, 9);
    const off = toEnd(s0, { song: 0, score: 777, online: false });
    say(hOn !== H.rectHash(off.c.fb(), 24, 129, 112, 9), 'online, the clear card draws the board hint (offline it does not)');
  }
  H.verify(check, 'glasskey_hall: a cleared song posts its score to its own board, once', chkClear, src, [
    { name: 'the clear never ending the run', patches: ['    lb_ui_run_end_best(g_k_score, g_song, g_k_newbest);\n', ''] },
    { name: 'every song posting to board 0', patches: ['lb_ui_run_end_best(g_k_score, g_song, g_k_newbest);', 'lb_ui_run_end_best(g_k_score, 0, g_k_newbest);'] },
    { name: 'a new attempt leaving the latch open', patches: ['fn kp_reset_run() {\n    lb_ui_run_begin();\n', 'fn kp_reset_run() {\n'] },
    { name: 'no SELECT on the clear card', patches: ['in_press(SELECT) && lb_available() != 0) {\n        lb_ui_open_run();', 'false) {\n        lb_ui_open_run();'] },
    { name: 'no hint on the clear card', patches: ['    if (clear) { lb_ui_draw_hint(129); }\n', ''] },
    { name: 'song 3 posting to the board of song 2', patches: ['if (i == 2) { return lb_board("song3"); }', 'if (i == 2) { return lb_board("song2"); }'] },
  ]);

  // (d) a song that falls posts nothing, and its card offers no board
  function chkFail(s0, say) {
    const m = toEnd(s0, { song: 1, score: 9999, how: 'fail' });
    const c = m.c;
    let s = m.s;
    say(s.ph === KP_FAIL, 'the song fell');
    say(!s.lb.runOpen && s.lb.runScore === 0, 'a failed song leaves the latch closed with no score (' + s.lb.runScore + ')');
    s = c.tick(SELECT);
    say(!s.lb.open && noReq(c), 'SELECT on the fail card opens no board and queues nothing');
    c.run(30, 0);
    c.tick(A);
    say(noReq(c), 'nothing is posted from the fail card');
  }
  H.verify(check, 'glasskey_hall: a song that falls posts nothing', chkFail, src, [
    { name: 'a fall posting its score', patches: ['    g_k_ph = KP_FAIL;\n', '    g_k_ph = KP_FAIL;\n    lb_ui_run_end(g_k_score, g_song);\n'] },
  ]);

  // (e) the colour 15 is Romi's: no pixel of it in the board panel, with the board browsing, the entry and the posted banner
  function chkNoTide(s0, say) {
    const c = load(s0, true, -1, 1);
    c.run(3, 0);
    c.tick(SELECT); c.takeRequest();
    M._ec_lb_clear_entries();
    const tp = M._ec_market_buffer(16);
    M.HEAPU8.set(Buffer.from('ACE\0'), tp);
    M._ec_lb_add_entry(1, tp, 25000);
    c.setStatus(2); c.setMyRank(1);
    c.run(6, 0);
    say(tide(c) === 0, 'the browse board holds no colour 15 pixel (' + tide(c) + ')');
    const m = toEnd(s0, { song: 0, score: 30000 });
    m.c.tick(SELECT); m.c.takeRequest(); m.c.setStatus(2); m.c.run(9, 0);
    say(tide(m.c) === 0, 'the initials entry holds no colour 15 pixel (' + tide(m.c) + ')');
    m.c.tick(A); m.c.takeRequest();
    M._ec_lb_clear_entries();
    M.HEAPU8.set(Buffer.from('EMB\0'), tp);
    M._ec_lb_add_entry(1, tp, 31000);
    m.c.setMyRank(1); m.c.setStatus(2); m.c.run(9, 0);
    say(tide(m.c) === 0, 'the posted banner, "YOUR BEST STAYS" and the own row hold no colour 15 pixel (' + tide(m.c) + ')');
  }
  const own = fsRead(root);
  H.verify(check, 'glasskey_hall: the board never draws the colour 15 (Romi\'s)', chkNoTide, src, [
    { name: 'the shared overlay (it draws colour 15)', patches: [own.variant, own.canonical] },
  ]);
};

function fsRead(root) {
  const fs = require('fs'), path = require('path');
  const canonical = fs.readFileSync(path.join(root, 'console/carts/last_ember/scoreboard.ember'), 'utf8');
  const variant = fs.readFileSync(path.join(root, 'console/carts/glasskey_hall/scoreboard.ember'), 'utf8');
  return { canonical, variant };
}
