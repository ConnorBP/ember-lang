'use strict';
// Global Scoreboard on MOSSKEEP (board "main": one-time progress built from state by mk_board_score, never from
// g_score; a sanctum clear adds 1000 + 150 per heart + 5 per play-second under MK_PAR_SECS).
// See console/tests/scoreboards_test.cjs. Every check runs on the real cart and on patched carts (negative controls).
const L = 1, R = 2, U = 4, D = 8, A = 16, B = 32, START = 64, SELECT = 128;
const M_TITLE = 0, M_INTRO = 1, M_PLAY = 2, M_VICTORY = 3, M_OVER = 4;
const MK_PAR_SECS = 840;
const FIELDS = {
  mode: 'g_mode', mt: 'g_mode_t', room: 'g_room', score: 'g_score', hp: 'g_hp', ticks: 'g_play_ticks',
  debug: 'sbx_b(g_debug)', paused: 'sbx_b(g_paused)', won: 'sbx_b(g_won)', dead: 'sbx_b(g_dead)',
  board0: 'mk_board_score(false)', board1: 'mk_board_score(true)',
};
// a command channel through save slots 40..42 (the cart uses 0 and 2 and the tag 58..63):
//   1 = the flame goes out (damage_player kills at 1 hp)
//   2 = the altar is reached: hp = slot 41, play ticks = slot 42, g_won
//   3 = a known state: flags in several chambers (see KNOWN below), the Warden down
//   4 = farm: enter chamber slot 41 six times, killing every enemy each time (kill points and heart drops)
//   5 = light every brazier of chamber slot 41 through the real puzzles_ignite_tile
//   6 = break the first crack of chamber slot 41 through the real puzzles_crack_tile
//   7 = enter chamber slot 41 (takes the chamber-entry snapshot a retry restores)
const S_OP = 40, S_A = 41, S_B = 42;
const INJECT = `let sbx_c: i64 = load(${S_OP});
    if (sbx_c != 0) {
        save(${S_OP}, 0);
        let sbx_a: i64 = load(${S_A});
        let sbx_b2: i64 = load(${S_B});
        if (sbx_c == 1) { g_inv = 0; g_hp = 1; damage_player(g_px / FP, g_py / FP); }
        else if (sbx_c == 2) { g_hp = sbx_a; g_play_ticks = sbx_b2; g_won = true; }
        else if (sbx_c == 3) {
            rm_sw_done[1] = 1; rm_plate_done[1] = 1; rm_braz_done[2] = 1; rm_braz_mask[2] = 7; rm_crack_done[3] = 3;
            rm_key_taken[1] = 1; rm_door_open[1] = 1; rm_upg_taken[1] = 1; rm_rel_mask[0] = 3; rm_rel_mask[4] = 1;
            rm_stele_read[0] = 1; rm_stele_read[2] = 1; g_boss_defeated = 1; rm_braz_mask[5] = 15;
        }
        else if (sbx_c == 4) {
            for (let mut sbx_k: i64 = 0; sbx_k < 6; sbx_k += 1) {
                enter_room(sbx_a, sbx_k & 1);
                for (let mut sbx_i: i64 = 0; sbx_i < MAX_ENEMIES; sbx_i += 1) {
                    if (enemies[sbx_i].active != 0) { damage_enemy(sbx_i, 99); }
                }
            }
        }
        else if (sbx_c == 5) {
            enter_room(sbx_a, 0);
            for (let mut sbx_i: i64 = 0; sbx_i < RM_UBRAZ_CNT[sbx_a]; sbx_i += 1) {
                puzzles_ignite_tile(RM_UBRAZ_TX[sbx_a * 4 + sbx_i], RM_UBRAZ_TY[sbx_a * 4 + sbx_i]);
            }
        }
        else if (sbx_c == 6) { enter_room(sbx_a, 0); puzzles_crack_tile(RM_CRACK1_TX[sbx_a], RM_CRACK1_TY[sbx_a]); }
        else if (sbx_c == 7) { enter_room(sbx_a, 0); }
    }`;
// what op 3 is worth, term by term (150 switch, 250 plate gate, 250 brazier gate, 100 a lit brazier, 200 a crack,
// 250 key, 200 door, 400 upgrade, 200 a relic, 75 a stele, 1500 the Warden)
const KNOWN = 150 + 250 + 250 + 3 * 100 + 2 * 200 + 250 + 200 + 400 + 3 * 200 + 2 * 75 + 1500 + 4 * 100;
const won = (base, hp, ticks) => base + 1000 + hp * 150 + 5 * Math.max(0, MK_PAR_SECS - Math.floor(ticks / 60));

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  const pristine = H.readCart(root, 'mosskeep');
  // the board is live (MK_PAR_MEASURED 1, MK_PAR_SECS 840 from pars.json). The gate stays in the cart as a switch:
  // `dark` is the cart with it off (posts nothing, see chkUnmeasured), and GATE turns it on again.
  const GATE = ['const MK_PAR_MEASURED: i64 = 0;', 'const MK_PAR_MEASURED: i64 = 1;'];
  const src = pristine;
  const dark = H.patchSource(pristine, [GATE[1], GATE[0]]);
  const load = (s, online, seed) => H.loadCart(M, { src: s, online, seed: seed || 42, fields: FIELDS, inject: INJECT });
  const noReq = (c) => c.takeRequest().type === 0;
  const cmd = (c, op, a, b) => { c.setSave(S_OP, op); c.setSave(S_A, a || 0); c.setSave(S_B, b || 0); return c.tick(0); };
  // the title, the prologue (A skips it) and the first chamber, by the real inputs
  function startRun(c) {
    c.tick(0);
    let s = c.tick(A);
    if (s.mode !== M_INTRO) throw new Error('A did not start the prologue');
    c.tick(0);
    s = c.tick(A);
    if (s.mode !== M_PLAY) throw new Error('A did not skip the prologue');
    return c.tick(0);
  }
  // the flame goes out, and the over screen waits until it takes input (g_mode_t > 30)
  function toOver(c) { cmd(c, 1); return c.run(32, 0); }
  function toVictory(c, hp, ticks) { cmd(c, 2, hp, ticks); return c.run(32, 0); }

  // (a) offline: SELECT opens nothing and queues nothing; it is the tilemap debug key on every screen
  function chkOffline(s0, say) {
    const c = load(s0, false);
    c.tick(0);
    let s = c.tick(SELECT);
    say(!s.lb.open && s.debug === 1 && noReq(c), 'offline, title: SELECT toggles the debug view and opens no board');
    c.tick(0); s = c.tick(SELECT);
    say(s.debug === 0, 'offline, title: SELECT toggles it back');
    startRun(c);
    s = c.tick(SELECT);
    say(!s.lb.open && s.debug === 1 && s.mode === M_PLAY && noReq(c), 'offline, play: SELECT toggles the debug view');
    c.tick(0); s = c.tick(SELECT);
    cmd(c, 3);
    s = toOver(c);
    say(s.mode === M_OVER && s.mt > 30, 'the over screen is reached and takes input');
    const d0 = s.debug;
    s = c.tick(SELECT);
    say(!s.lb.open && s.debug !== d0 && noReq(c), 'offline, game over: SELECT toggles the debug view and opens no board');
    c.tick(0);
    const c2 = load(s0, false);
    startRun(c2);
    s = toVictory(c2, 3, 3000);
    say(s.mode === M_VICTORY, 'the sanctum screen is reached');
    const d1 = s.debug;
    s = c2.tick(SELECT);
    say(!s.lb.open && s.debug !== d1 && noReq(c2), 'offline, sanctum: SELECT toggles the debug view and opens no board');
  }

  // (b) online, the title: SELECT opens the board in browse mode and queues lb_fetch("main"); B closes it; play goes on;
  // in play SELECT is still the debug key, and on the over screen it opens the board only once it takes input
  function chkBrowse(s0, say) {
    const c = load(s0, true);
    c.tick(0);
    let s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runMode && s.mode === M_TITLE && s.debug === 0, 'title: SELECT opens the board in browse mode and not the debug view');
    const r = c.takeRequest();
    say(r.type === 1 && r.board === 'main', 'title: SELECT queues lb_fetch("main")');
    c.setEntries([{ tag: 'ACE', score: 25000 }]);
    c.setStatus(2);
    const t0 = c.tick(0);
    s = c.run(20, 0);
    say(s.lb.open && s.mt === t0.mt, 'the game is frozen while the board is open');
    s = c.tick(A);
    say(s.lb.open && s.mode === M_TITLE, 'A on a browse board does not start the game');
    c.tick(SELECT);
    say(c.takeRequest().type === 1, 'SELECT on the open board refreshes (queues a fetch)');
    c.setStatus(2);
    s = c.tick(B);
    say(!s.lb.open && s.mode === M_TITLE && noReq(c), 'B closes the board and queues nothing');
    s = c.tick(0);
    say(s.mt > t0.mt && s.mode === M_TITLE, 'the title plays on after the board closes');
    s = c.tick(A);
    say(s.mode === M_INTRO, 'A starts the prologue after the board');
    c.tick(0);
    s = c.tick(A);
    s = c.tick(0);
    say(s.mode === M_PLAY, 'and the run');
    s = c.tick(SELECT);
    say(!s.lb.open && s.debug === 1 && noReq(c), 'play: online SELECT is still the debug key');
    c.tick(0); c.tick(SELECT);
    cmd(c, 3);
    cmd(c, 1);
    s = c.run(5, 0);
    say(s.mode === M_OVER && s.mt < 30, 'the over screen is up but does not take input yet');
    const d0 = s.debug;
    s = c.tick(SELECT);
    say(!s.lb.open && s.debug !== d0 && noReq(c), 'game over before it takes input: SELECT is the debug key, not the board');
    s = c.run(30, 0);
    s = c.tick(SELECT);
    say(s.lb.open && s.lb.runMode, 'game over once it takes input: SELECT opens the board');
  }

  // (c) a play segment queues no submit; one submit when the flame goes out or the sanctum is reached, on "main", with the
  // run's score; reopening queues none; a failed post can be sent again once; a retry and a new run clear the latch
  function chkSubmit(s0, say) {
    // a scripted segment of real play (720 ticks of A, B, d-pad and START) queues no request
    const p = load(s0, true);
    startRun(p);
    let reqs = 0, play = 0, lcg = 4242;
    for (let i = 0; i < 720; i++) {
      lcg = (Math.imul(lcg, 1103515245) + 12345) >>> 0;
      const m = [0, 0, A, B, L, R, U, D, R, D, START, 0][(lcg >>> 16) % 12];
      const s = p.tick(m);
      if (s.mode === M_PLAY) play++;
      if (p.takeRequest().type !== 0) reqs++;
    }
    say(play > 300, 'the play segment is mostly real play (' + play + ' ticks)');
    say(reqs === 0, 'a 720-tick play segment with A, B, START and the d-pad queued no request');

    const c = load(s0, true);
    startRun(c);
    cmd(c, 3);
    let s = toOver(c);
    say(s.mode === M_OVER && s.lb.runOpen, 'the flame going out opens the latch');
    say(s.lb.runScore === KNOWN && s.board0 === KNOWN, 'the run score is the state score, not g_score: ' + KNOWN + ' (got ' + s.lb.runScore + ', g_score ' + s.score + ')');
    say(s.lb.runBoard === 0, 'the run board is board 0');
    say(noReq(c), 'no request is queued by the run end itself');
    s = c.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'SELECT on the over screen opens initials entry');
    let r = c.takeRequest();
    say(r.type === 1 && r.board === 'main', 'opening fetches "main"');
    c.setEntries([{ tag: 'ACE', score: 25000 }]);
    c.setStatus(2);
    c.run(9, 0);
    say(noReq(c), 'nothing is queued while the initials are shown');
    c.tick(A);
    r = c.takeRequest();
    say(r.type === 2 && r.board === 'main' && r.score === KNOWN && r.tag === 'EMB', 'A posts exactly the state score to "main" (' + JSON.stringify(r) + ')');
    say(noReq(c), 'exactly one request for one press');
    s = c.tick(0);
    say(!s.lb.runOpen && s.lb.subWait && s.lb.sent, 'the latch closes when the post is queued');
    c.setMyRank(5); c.setStatus(2);
    s = c.tick(0);
    say(!s.lb.subWait && !s.lb.runOpen, 'a settled post clears the wait and the latch stays closed');
    c.tick(A);
    say(noReq(c), 'pressing A again after the post queues nothing');
    c.tick(B);
    c.run(3, 0);   // the over screen idles a few ticks (a per-tick run end would open the latch again here)
    s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runOpen, 'reopening on the same screen shows browse only');
    say(c.takeRequest().type === 1, 'reopening queues a fetch, not a post');
    c.setStatus(2);
    c.run(10, 0);
    c.tick(A); c.tick(0); c.tick(START);
    say(noReq(c), 'A or START on the reopened board queues nothing (one submit per finished run)');
    c.tick(B);
    // RETRY CHAMBER (A) starts the run again: the latch closes
    s = c.tick(A);
    say(s.mode === M_PLAY && !s.lb.runOpen && !s.lb.sent, 'a retry closes the latch');

    // a sanctum clear: the state score plus the clear bonus; a failed post opens the latch again, A sends it once more
    const HP = 4, TICKS = 60 * 900 + 7;
    s = toVictory(c, HP, TICKS);
    // the retry above put chamber 0 back as it was on entry: its two shards and its stele (2 * 200 + 75) are undone
    const base = KNOWN - 475;
    const want = won(base, HP, s.ticks);
    say(s.ticks === TICKS + 1, 'the clear is at play tick ' + TICKS + ' + 1 (' + s.ticks + ')');
    say(s.mode === M_VICTORY && s.lb.runOpen && s.lb.runScore === want, 'the sanctum opens the latch with the clear score ' + want + ' (got ' + s.lb.runScore + ')');
    c.tick(SELECT); c.takeRequest(); c.setStatus(2); c.run(9, 0);
    c.tick(A);
    r = c.takeRequest();
    say(r.type === 2 && r.score === want && r.board === 'main', 'the sanctum posts its score');
    c.setStatus(3);
    s = c.tick(0);
    say(s.lb.runOpen && s.lb.failed && !s.lb.subWait, 'a failed post opens the latch again');
    c.tick(A);
    r = c.takeRequest();
    say(r.type === 2 && r.score === want && r.board === 'main', 'A sends the failed score again (the retry)');
    say(noReq(c), 'the retry is one request');
    c.setStatus(2);
    c.tick(0); c.tick(A);
    say(noReq(c), 'after the retry is accepted, A queues nothing');
    c.tick(B);
    // PLAY AGAIN (A on the sanctum screen) is a new run: the latch closes
    s = c.tick(A);
    s = c.run(3, 0);
    say(s.mode === M_PLAY && !s.lb.runOpen && !s.lb.sent, 'a new run closes the latch');

    // a flame that goes out with nothing done is worth nothing: the latch stays closed
    const z = load(s0, true);
    startRun(z);
    s = toOver(z);
    say(s.mode === M_OVER && s.board0 === 0 && !s.lb.runOpen, 'a run with no progress leaves the latch closed (score 0)');
    s = z.tick(SELECT);
    z.takeRequest(); z.setStatus(2); z.run(10, 0);
    z.tick(A); z.tick(START);
    say(noReq(z), 'and A never sends anything');
  }

  // (d) the metric
  function chkMetric(s0, say) {
    const c = load(s0, true);
    startRun(c);
    let s = c.tick(0);
    say(s.board0 === 0, 'a fresh run is worth 0 (' + s.board0 + ')');
    s = cmd(c, 3);
    say(s.board0 === KNOWN, 'the known state is worth ' + KNOWN + ' (' + s.board0 + ')');
    say(s.board1 === won(KNOWN, s.hp, s.ticks), 'and a sanctum clear adds 1000 + 150 per heart + 5 per second under par (' + s.board1 + ')');

    // the exact clear bonus, under par, at par and over it
    for (const [hp, ticks] of [[5, 60 * 600], [1, 60 * 840], [6, 60 * 840 - 1], [3, 60 * 4000]]) {
      const d = load(s0, true);
      startRun(d);
      cmd(d, 3);
      const t = toVictory(d, hp, ticks);
      // the clear's own tick counts one play tick
      const w = won(KNOWN, hp, ticks + 1);
      say(t.ticks === ticks + 1 && t.lb.runScore === w, 'clear with ' + hp + ' hearts at play tick ' + (ticks + 1) + ' (' + Math.floor((ticks + 1) / 60) + ' s): ' + w + ' (got ' + t.lb.runScore + ')');
    }

    // walking back and forth farms kill points and heart drops (g_score), and none of it is in the board score
    const f = load(s0, true);
    startRun(f);
    cmd(f, 3);
    const before = f.tick(0);
    s = cmd(f, 4, 1);
    say(s.score > before.score + 400, 'six entries of chamber 1 with every enemy killed raise g_score (' + before.score + ' -> ' + s.score + ')');
    say(s.board0 === before.board0, 'and the state score does not move (' + s.board0 + ')');
    s = cmd(f, 4, 3);
    say(s.board0 === before.board0, 'nor in chamber 3 (' + s.board0 + ')');
    const over = toOver(f);
    say(over.lb.runScore === before.board0, 'the posted score of the farmed run is the same ' + before.board0 + ' (got ' + over.lb.runScore + ', g_score ' + over.score + ')');

    // the real awards and the state score agree: lighting a chamber\'s braziers and breaking a crack are worth what the game pays
    const g = load(s0, true);
    startRun(g);
    let b0 = g.tick(0);
    s = cmd(g, 5, 3);
    say(s.score > b0.score && s.board0 - b0.board0 === s.score - b0.score, 'the four braziers of chamber 3 are worth what the game paid (+' + (s.score - b0.score) + ')');
    b0 = s;
    s = cmd(g, 6, 0);
    say(s.score > b0.score && s.board0 - b0.board0 === s.score - b0.score, 'a cracked wall is worth what the game paid (+' + (s.score - b0.score) + ')');

    // pause and a lore stele cost no play time
    const h = load(s0, true);
    startRun(h);
    s = h.run(30, 0);
    const t0 = s.ticks;
    s = h.tick(START);
    say(s.paused === 1, 'START pauses');
    const tp = s.ticks;
    s = h.run(180, 0);
    say(s.ticks === tp && s.paused === 1, 'a 180-tick pause adds no play time (' + tp + ')');
    s = h.tick(START); s = h.run(10, 0);
    say(s.paused === 0 && s.ticks > tp, 'resuming runs the clock again');

    // a retry restores the chamber\'s flags, so it takes back what was done there, but g_play_ticks keeps rising
    const k = load(s0, true);
    startRun(k);
    cmd(k, 7, 2);
    cmd(k, 3);
    const mid = k.tick(0);
    say(mid.board0 === KNOWN, 'chamber 2 entered, then the known state: ' + KNOWN);
    const o = toOver(k);
    k.tick(A);
    const after = k.run(2, 0);
    const lost = 250 + 3 * 100 + 75;   // chamber 2's brazier gate, three lit braziers and stele go back to how they were on entry
    say(after.mode === M_PLAY && after.board0 === KNOWN - lost, 'a retry restores chamber 2\'s flags: ' + (KNOWN - lost) + ' (got ' + after.board0 + ')');
    say(after.ticks >= o.ticks, 'and does not reset g_play_ticks (' + o.ticks + ' -> ' + after.ticks + ')');
    const later = k.run(60, 0);
    say(later.ticks === after.ticks + 60, 'play time keeps rising after a retry (+' + (later.ticks - after.ticks) + ' in 60 ticks)');
  }

  // (z) the shipped cart: the par is not measured, so a finished run scores 0, opens no latch and posts nothing
  function chkUnmeasured(s0, say) {
    const c = load(s0, true);
    startRun(c);
    cmd(c, 3);
    let s = toVictory(c, 5, 60 * 600);
    say(s.mode === M_VICTORY, 'the sanctum screen is reached');
    say(s.lb.runScore === 0 && !s.lb.runOpen && s.board1 === 0, 'its board score is 0 and the latch stays closed (got ' + s.lb.runScore + ')');
    let posted = 0;
    for (let i = 0; i < 400; i++) {
      s = c.tick([0, SELECT, A, 0, B, A][i % 6]);
      const r = c.takeRequest();
      if (r.type === 2) posted++;
      if (r.type === 1) c.setStatus(2);
    }
    say(posted === 0, 'SELECT and A for 400 ticks post nothing (' + posted + ' posts)');
    const d = load(s0, true);
    startRun(d);
    cmd(d, 3);
    s = toOver(d);
    say(s.mode === M_OVER && s.lb.runScore === 0 && !s.lb.runOpen, 'a lost run scores 0 and opens no latch either');
  }
  // (z2) dark: the title shows no board hint and SELECT opens no board (it is the debug key, as offline); with the gate on
  // both work
  function chkTitleDark(s0, say) {
    const strip = (cs, online) => { const c = load(cs, online); c.run(3, 0); return H.rectHash(c.fb(), 24, 125, 112, 9); };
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
    { name: 'the title SELECT ignoring the gate', patches: ['if (MK_PAR_MEASURED != 0 && lb_available() != 0 && g_mode == M_TITLE) {', 'if (lb_available() != 0 && g_mode == M_TITLE) {'] },
    { name: 'the title hint ignoring the gate', patches: ['if (MK_PAR_MEASURED != 0) { lb_ui_draw_hint(125); }   // dark: no board to open, so no hint', 'lb_ui_draw_hint(125);'] },
  ]);
  // (z3) dark: the over and sanctum screens draw no board hint and SELECT opens no board (it is the debug key, as offline);
  // with the gate on both work
  function chkEndDark(s0, say) {
    const strip = (c) => H.rectHash(c.fb(), 0, 122, 160, 12);
    const lit = H.patchSource(s0, GATE);
    const run = (cs, online) => { const c = load(cs, online); startRun(c); cmd(c, 3); const s = toOver(c); if (s.mode !== M_OVER) throw new Error('no over screen'); return c; };
    // one cart is live at a time (they share the module), so each is read before the next loads
    const off = strip(run(s0, false));
    const dark = run(s0, true);
    const darkStrip = strip(dark);
    const s = dark.tick(SELECT);
    const darkOk = !s.lb.open && noReq(dark);
    const on = run(lit, true);
    const onStrip = strip(on);
    const t = on.tick(SELECT);
    say(darkStrip === off, 'dark and online: the over screen draws no board hint (the offline strip)');
    say(onStrip !== off, 'gate on and online: the over screen draws the hint');
    say(darkOk, 'dark: over-screen SELECT opens no board and queues nothing');
    say(t.lb.open, 'gate on: over-screen SELECT opens the board');
  }
  H.verify(check, 'dark: no end-screen hint and no end-screen board', chkEndDark, dark, [
    { name: 'the end-screen SELECT ignoring the gate', patches: ['if (MK_PAR_MEASURED != 0 && lb_available() != 0 && (g_mode == M_OVER', 'if (lb_available() != 0 && (g_mode == M_OVER'] },
    { name: 'the end-screen hint ignoring the gate', patches: ['if (MK_PAR_MEASURED != 0) { lb_end_hint(124); }   // dark: no board to open, so no hint', 'lb_end_hint(124);'] },
  ]);
  H.verify(check, 'the par is not measured: no score is posted', chkUnmeasured, dark, [
    { name: 'the par gate switched on', patches: GATE },
  ]);
  H.verify(check, 'offline: SELECT never opens the board; it stays the debug key everywhere', chkOffline, src, [
    { name: 'dropping the lb_available() guard on the title SELECT', patches: ['if (MK_PAR_MEASURED != 0 && lb_available() != 0 && g_mode == M_TITLE) {', 'if (MK_PAR_MEASURED != 0 && g_mode == M_TITLE) {'] },
    { name: 'dropping the lb_available() guard on the end-screen SELECT', patches: ['if (MK_PAR_MEASURED != 0 && lb_available() != 0 && (g_mode == M_OVER || g_mode == M_VICTORY) && g_mode_t > 30) {', 'if (MK_PAR_MEASURED != 0 && (g_mode == M_OVER || g_mode == M_VICTORY) && g_mode_t > 30) {'] },
  ]);
  H.verify(check, 'online: SELECT on the title opens the board and fetches main; B closes it', chkBrowse, src, [
    { name: 'removing the title SELECT branch', patches: ['if (MK_PAR_MEASURED != 0 && lb_available() != 0 && g_mode == M_TITLE) {', 'if (false) {'] },
    { name: 'opening the end-screen board before it takes input', patches: ['(g_mode == M_OVER || g_mode == M_VICTORY) && g_mode_t > 30) {', '(g_mode == M_OVER || g_mode == M_VICTORY)) {'] },
    { name: 'letting the game step under the board', patches: ['        if (open_now) { lb_ui_draw(); }\n        return;\n    }\n    g_mode_t += 1;', '        if (open_now) { lb_ui_draw(); }\n    }\n    g_mode_t += 1;'] },
  ]);
  H.verify(check, 'one submit per finished run, at the run end only, with the retry', chkSubmit, src, [
    { name: 'not closing the latch when the post is queued', patches: ['g_lb_run_open = false;\n                    g_lb_sub_wait = true;', 'g_lb_sub_wait = true;'] },
    { name: 'not reopening the latch after a failed post', patches: ['g_lb_run_open = true;\n        g_lb_sent = false;\n        g_lb_failed = true;', 'g_lb_sent = false;\n        g_lb_failed = true;'] },
    { name: 'calling lb_ui_run_end from the per-tick over screen', patches: ['        sparks_update();\n        if (g_mode_t > 30) {', '        sparks_update();\n        if (g_mode == M_OVER) { lb_ui_run_end(mk_board_score(false), 0); }\n        if (g_mode_t > 30) {'] },
    { name: 'removing the retry latch reset', patches: ['fn retry_current_chamber() {\n    lb_ui_run_begin();\n', 'fn retry_current_chamber() {\n'] },
    { name: 'removing the new-run latch reset', patches: ['fn enter_play_from_intro() {\n    lb_ui_run_begin();\n', 'fn enter_play_from_intro() {\n'] },
  ]);
  // (e) the end screen's hint names the board score (not g_score, which the panel shows): two clears with different
  // points draw different hint strips (y = 124..132); the screens differ only in hearts and the play clock
  function chkEndHint(s0, say) {
    // the module is shared by every loaded cart, so a strip is read right after its screen
    const strip = (online, hp, ticks, cs) => {
      const d = load(cs || s0, online);
      startRun(d);
      cmd(d, 3);
      const t = toVictory(d, hp, ticks);
      return { score: t.lb.runScore, h: H.rectHash(d.fb(), 24, 124, 112, 9) };
    };
    const a = strip(true, 5, 60 * 600), b = strip(true, 1, 60 * 840), a2 = strip(true, 5, 60 * 600);
    say(a.score !== b.score && a.score > 0 && b.score > 0, 'two clears with different board scores (' + a.score + ', ' + b.score + ')');
    say(a.h === a2.h, 'the same clear draws the same hint strip');
    say(a.h !== b.h, 'the hint strip carries the board score (it differs between those two clears)');
    say(strip(false, 5, 60 * 600).h !== a.h, 'offline the end screen draws no hint');
    // the number is the formula's (the known state plus the clear bonus; the clear's own tick counts one play tick)
    const wa = won(KNOWN, 5, 60 * 600 + 1), wb = won(KNOWN, 1, 60 * 840 + 1);
    const ra = strip(true, 5, 60 * 600, H.hintRef(src, wa)), rb = strip(true, 1, 60 * 840, H.hintRef(src, wb));
    say(a.h === ra.h && b.h === rb.h, 'the hint prints the formula\'s number (' + wa + ' and ' + wb + ')');
  }

  H.verify(check, 'the end screen\'s hint names the board score', chkEndHint, src, [
    { name: 'the plain hint on the end panel', patches: ['{ lb_end_hint(124); }', '{ lb_ui_draw_hint(124); }'] },
    { name: 'a wrong number in the hint (g_lb_run_score + 1)', patches: ['text("SELECT: SCORE "); num(g_lb_run_score);', 'text("SELECT: SCORE "); num(g_lb_run_score + 1);'] },
  ]);
  H.verify(check, 'the metric: built from state, so farming kills and re-entering chambers changes nothing', chkMetric, src, [
    { name: 'building the score from g_score (the sanctum and the flame going out)', patches: [['lb_ui_run_end(mk_board_score(true), 0);', 'lb_ui_run_end(g_score + g_hp * 150, 0);'], ['lb_ui_run_end(mk_board_score(false), 0);', 'lb_ui_run_end(g_score, 0);']] },
    { name: 'a play clock that runs while paused', patches: ['        if (!g_paused) {\n            entities_update();', '        g_play_ticks += 1;\n        if (!g_paused) {\n            entities_update();'] },
    { name: 'a clear bonus that ignores the par', patches: ['let under: i64 = MK_PAR_SECS - g_play_ticks / 60;', 'let under: i64 = MK_PAR_SECS;'] },
    { name: 'paying a lit brazier twice', patches: ['s += mk_bits4(rm_braz_mask[r]) * 100;', 's += mk_bits4(rm_braz_mask[r]) * 200;'] },
  ]);
  require('./pars/pin.cjs').mosskeep({ root, M, H, check, src });
};
