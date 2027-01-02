'use strict';
// Global Scoreboard on TIDEWATCH (board "main": the campaign time to the Warden, scored as
// 1000 + 10 * max(0, TW_PAR_SECS - camp_secs) + 250 * relics, final when the Warden's dive ends). The score is saved in
// slot 10 until a post of it is accepted, and the clock in slot 9 is saved once a second of a dive.
// See console/tests/scoreboards_test.cjs. Every check runs on the real cart and on patched carts (negative controls).
const L = 1, R = 2, U = 4, D = 8, A = 16, B = 32, START = 64, SELECT = 128;
const M_TITLE = 0, M_HARBOUR = 1, M_DIVE = 2, M_SUMMARY = 3, M_VICTORY = 4;
const TW_PAR_SECS = 240;
const SAVE_MAGIC_VAL = 1414095921;
const FIELDS = {
  mode: 'g_mode', mt: 'g_mode_t', tick: 'g_tick', camp: 'g_camp_ticks', timed: 'sbx_b(g_camp_timed)',
  warden: 'sbx_b(g_dive_warden)', zone: 'g_zone', paused: 'sbx_b(g_paused)', minimap: 'sbx_b(g_minimap)',
  relics: 'g_relic_mask', board: 'tw_board_score()', dscore: 'g_dive_score', dpearls: 'g_dive_pearls',
  boss: 'g_boss_state', unlock: 'g_zone_unlock', tab: 'g_harb_tab', wdpost: 'g_wd_post', wdwait: 'sbx_b(g_wd_wait)', newask: 'sbx_b(g_new_ask)', newyes: 'sbx_b(g_new_yes)',
};
// a command channel through save slots 40..42 (the cart uses 0..14 and the tag 58..63): the injected code runs
//   (the Warden is fought once per save, so 1 and 3 clear its "fallen" bit first, as a fresh save would have it)
//   1 = the Warden's dive ends: camp ticks = slot 41, relic mask = slot 42; the Warden falls in zone 3, then the dive is
//       extracted (MODE_VICTORY)
//   2 = an ordinary dive ends (extracted in zone 0)
//   3 = the Warden falls, the bathysphere climbs to zone 2 and the dive is extracted (the summary, not the victory)
//   4 = zone hopping: 8 zone entries with every pearl collected each time
//   5 = load_progress()
//   6 = the Warden falls (camp ticks = slot 41, relic mask = slot 42) and the dive goes on: no dive_finish
//   7 = the relic mask becomes slot 42, then the dive is extracted (the end of a dive in which op 6 ran)
//   8 = save_progress() in the middle of a dive (what a relic pickup, a gate or a cracked wall does)
const S_OP = 40, S_A = 41, S_B = 42;
const INJECT = `let sbx_c: i64 = load(${S_OP});
    if (sbx_c != 0) {
        save(${S_OP}, 0);
        let sbx_a: i64 = load(${S_A});
        let sbx_m: i64 = load(${S_B});
        if (sbx_c == 1) {
            g_camp_ticks = sbx_a; g_relic_mask = sbx_m;
            g_zone_unlock = g_zone_unlock & 15; zone_enter(3, false); g_boss_hp = 1; g_boss_hurt_t = 0; boss_take_hit();
            dive_finish(true);
        } else if (sbx_c == 2) {
            g_camp_ticks = sbx_a; g_relic_mask = sbx_m;
            dive_finish(true);
        } else if (sbx_c == 3) {
            g_camp_ticks = sbx_a; g_relic_mask = sbx_m;
            g_zone_unlock = g_zone_unlock & 15; zone_enter(3, false); g_boss_hp = 1; g_boss_hurt_t = 0; boss_take_hit();
            zone_enter(2, true);
            dive_finish(true);
        } else if (sbx_c == 4) {
            for (let mut sbx_i: i64 = 0; sbx_i < 8; sbx_i += 1) {
                zone_enter(sbx_i & 1, false);
                for (let mut sbx_k: i64 = 0; sbx_k < g_pk_n; sbx_k += 1) {
                    if (pk_kind[sbx_k] == PK_PEARL) { player_collect_pickup(sbx_k); }
                }
            }
            zone_enter(0, false);
        } else if (sbx_c == 5) { load_progress();
        } else if (sbx_c == 6) {
            g_camp_ticks = sbx_a; g_relic_mask = sbx_m;
            g_zone_unlock = g_zone_unlock & 15; zone_enter(3, false); g_boss_hp = 1; g_boss_hurt_t = 0; boss_take_hit();
        } else if (sbx_c == 7) { g_relic_mask = sbx_m; dive_finish(true);
        } else if (sbx_c == 8) { save_progress(); }
    }`;

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  const pristine = H.readCart(root, 'tidewatch');
  // the board is live (TW_PAR_MEASURED 1, TW_PAR_SECS 240 from pars.json). The gate stays in the cart as a switch:
  // `dark` is the cart with it off (posts nothing, see chkUnmeasured), and GATE turns it on again.
  const GATE = ['const TW_PAR_MEASURED: i64 = 0;', 'const TW_PAR_MEASURED: i64 = 1;'];
  const src = pristine;
  const dark = H.patchSource(pristine, [GATE[1], GATE[0]]);
  const load = (s, online, seed) => H.loadCart(M, { src: s, online, seed: seed || 42, fields: FIELDS, inject: INJECT });
  const noReq = (c) => c.takeRequest().type === 0;
  const cmd = (c, op, a, b) => { c.setSave(S_OP, op); c.setSave(S_A, a || 0); c.setSave(S_B, b || 0); return c.tick(0); };
  const bits = (m) => { let n = 0; for (let i = 0; i < 16; i++) n += (m >> i) & 1; return n; };
  const expected = (ticks, mask) => 1000 + 10 * Math.max(0, TW_PAR_SECS - Math.floor(ticks / 60)) + 250 * bits(mask & 65535);
  // from the title into a dive in zone 0, by the real inputs: A to the harbour, A on the DIVE tab
  function toDive(c) {
    c.tick(0);
    let s = c.tick(A);
    if (s.mode !== M_HARBOUR) throw new Error('A did not reach the harbour');
    c.tick(0);
    s = c.tick(A);
    if (s.mode !== M_DIVE) throw new Error('A did not start a dive');
    return c.tick(0);
  }
  // the Warden's dive ends; returns the state on the victory screen once it takes input (g_mode_t > 24)
  function toVictory(c, ticks, mask) { cmd(c, 1, ticks, mask); return c.run(26, 0); }

  // (a) offline: SELECT opens nothing on the title or the summaries and queues nothing; in a dive it is still the minimap
  function chkOffline(s0, say) {
    const c = load(s0, false);
    c.tick(0);
    let s = c.tick(SELECT);
    say(!s.lb.open && s.mode === M_TITLE && noReq(c), 'offline, title: SELECT opens no board and queues nothing');
    toDive(c);
    s = c.tick(SELECT);
    say(s.minimap === 1 && !s.lb.open && noReq(c), 'offline, dive: SELECT still opens the minimap');
    s = c.tick(0); s = c.tick(SELECT);
    say(s.minimap === 0, 'offline, dive: SELECT closes the minimap');
    s = toVictory(c, 60 * 100, 7);
    say(s.mode === M_VICTORY && s.mt > 24, 'a victory screen is reached');
    s = c.tick(SELECT);
    say(!s.lb.open && s.mode === M_VICTORY && noReq(c), 'offline, victory: SELECT opens no board and queues nothing');
    s = c.tick(A);
    s = c.tick(0);
    say(s.mode === M_HARBOUR, 'A leaves the victory screen for the harbour');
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
    const t0 = c.tick(0);
    s = c.run(20, 0);
    say(s.lb.open && s.tick === t0.tick && s.mt === t0.mt, 'nothing advances while the board is open (g_tick and g_mode_t are frozen)');
    s = c.tick(A);
    say(s.lb.open && s.mode === M_TITLE, 'A on a browse board does not leave the title');
    c.tick(SELECT);
    say(c.takeRequest().type === 1, 'SELECT on the open board refreshes (queues a fetch)');
    c.setStatus(2);
    s = c.tick(B);
    say(!s.lb.open && noReq(c), 'B closes the board and queues nothing');
    s = c.tick(0);
    say(s.tick > t0.tick && s.mode === M_TITLE, 'the title plays on after the board closes');
    s = c.tick(A);
    say(s.mode === M_HARBOUR, 'A reaches the harbour after the board');
    // a dive: online SELECT is still the minimap
    c.tick(0); c.tick(A); c.tick(0);
    s = c.tick(SELECT);
    say(s.mode === M_DIVE && s.minimap === 1 && !s.lb.open && noReq(c), 'dive: online SELECT is still the minimap key');
    // an ordinary summary (no Warden) opens no board
    c.tick(SELECT); c.tick(0);
    cmd(c, 2, 600, 0);
    s = c.run(26, 0);
    say(s.mode === M_SUMMARY && !s.warden && !s.lb.runOpen, 'an ordinary dive end leaves the latch closed');
    s = c.tick(SELECT);
    say(!s.lb.open && s.mode === M_SUMMARY && noReq(c), 'SELECT on an ordinary summary opens nothing');
  }

  // (c) a play segment queues no submit; one submit when the Warden's dive ends, on "main", with the time score;
  // reopening queues none; a failed post can be sent again once; a new dive clears the latch
  function chkSubmit(s0, say) {
    // a scripted segment of real play (700 ticks of A, B, d-pad and START through title, harbour and dives)
    const p = load(s0, true);
    p.tick(0); p.tick(A); p.tick(0); p.tick(A);
    let reqs = 0, dive = 0, lcg = 777;
    for (let i = 0; i < 720; i++) {
      lcg = (Math.imul(lcg, 1103515245) + 12345) >>> 0;
      const m = [0, 0, A, A, B, L, R, U, D, START, 0, 0][(lcg >>> 16) % 12];
      const s = p.tick(m);
      if (s.mode === M_DIVE) dive++;
      if (p.takeRequest().type !== 0) reqs++;
    }
    say(dive > 100, 'the play segment includes real diving (' + dive + ' ticks)');
    say(reqs === 0, 'a 720-tick play segment with A, B, START and the d-pad queued no request');

    const c = load(s0, true);
    toDive(c);
    const T = 60 * 1234 + 17, MASK = 0x1f0f;
    let s = toVictory(c, T, MASK);
    say(s.mode === M_VICTORY && s.warden === 1 && s.lb.runOpen, 'the Warden\'s dive opens the latch');
    const want = expected(T, MASK);
    say(s.lb.runScore === want && s.board === want, 'the run score is the formula: ' + want + ' (got ' + s.lb.runScore + ')');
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
    say(r.type === 2 && r.board === 'main' && r.score === want && r.tag === 'EMB', 'A posts exactly the score to "main" (' + JSON.stringify(r) + ')');
    say(noReq(c), 'exactly one request for one press');
    s = c.tick(0);
    say(!s.lb.runOpen && s.lb.subWait && s.lb.sent, 'the latch closes when the post is queued');
    c.setMyRank(2); c.setStatus(2);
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
    // a new dive closes the latch (A leaves the summary for the drydock, START starts a dive)
    c.tick(A); c.tick(0);
    s = c.tick(START);
    say(s.mode === M_DIVE && !s.lb.runOpen && !s.lb.sent, 'a new dive closes the latch');

    // the Warden is fought once per save: an ordinary dive after it (a real new dive, ended as an ordinary one) posts
    // nothing, however late the clock is and however many relics the save holds
    cmd(c, 2, 60 * 3000, 0xffff);
    s = c.run(26, 0);
    say(s.mode === M_SUMMARY && !s.warden && !s.lb.runOpen && s.lb.runScore === 0, 'an ordinary dive after the Warden leaves the latch closed with score 0 (warden flag ' + s.warden + ', latch ' + s.lb.runOpen + ', score ' + s.lb.runScore + ')');
    s = c.tick(SELECT);
    say(!s.lb.open && s.mode === M_SUMMARY && noReq(c), 'SELECT on that summary opens nothing');
    c.tick(A); c.tick(0); c.tick(START);

    // a failed post opens the latch again and A sends the same score once more
    const T2 = 60 * 200, MASK2 = 0x00ff;
    cmd(c, 1, T2, MASK2);
    s = c.run(26, 0);
    const want2 = expected(T2, MASK2);
    say(s.lb.runOpen && s.lb.runScore === want2, 'the next Warden dive opens the latch with its own score (' + want2 + ')');
    c.tick(SELECT); c.takeRequest(); c.setStatus(2); c.run(9, 0);
    c.tick(A);
    r = c.takeRequest();
    say(r.type === 2 && r.score === want2, 'it posts its own score');
    c.setStatus(3);
    s = c.tick(0);
    say(s.lb.runOpen && s.lb.failed && !s.lb.subWait, 'a failed post opens the latch again');
    c.tick(A);
    r = c.takeRequest();
    say(r.type === 2 && r.score === want2 && r.board === 'main', 'A sends the failed score again (the retry)');
    say(noReq(c), 'the retry is one request');
    c.setStatus(2);
    c.tick(0); c.tick(A);
    say(noReq(c), 'after the retry is accepted, A queues nothing');
  }

  // (d) the metric
  function chkMetric(s0, say) {
    // the formula, under and over par
    const c = load(s0, true);
    toDive(c);
    let s = toVictory(c, 60 * 100 + 59, 0);
    say(s.lb.runScore === expected(60 * 100 + 59, 0) && s.lb.runScore === 1000 + 10 * 140, 'no relics, 100 s: 1000 + 10 * 140 = 2400 (' + s.lb.runScore + ')');
    const c2 = load(s0, true);
    toDive(c2);
    s = toVictory(c2, 60 * 5000, 0xffff);
    say(s.lb.runScore === 1000 + 250 * 16, 'over par the time bonus is 0: 1000 + 250 * 16 = 5000 (' + s.lb.runScore + ')');

    // pause and the minimap cost no campaign time; the clock runs one per steered dive tick
    const e = load(s0, true);
    s = e.run(30, 0);
    say(s.camp === 0, 'the title and the harbour do not run the clock');
    toDive(e);
    s = e.run(40, 0);
    say(s.mode === M_DIVE && s.camp >= 38 && s.camp <= 42, 'a dive runs the clock one per tick (' + s.camp + ' after about 40 ticks)');
    const c0 = s.camp;
    s = e.tick(START);
    say(s.paused === 1, 'START pauses the dive');
    const cp = s.camp;
    s = e.run(120, 0);
    say(s.camp === cp && s.paused === 1, 'a 120-tick pause adds no campaign time (' + cp + ')');
    s = e.tick(START);
    s = e.tick(0);
    say(s.paused === 0, 'START resumes');
    s = e.tick(SELECT);
    say(s.minimap === 1, 'SELECT opens the minimap');
    const cm = s.camp;
    s = e.run(120, 0);
    say(s.camp === cm && s.minimap === 1, 'a 120-tick minimap adds no campaign time (' + cm + ')');
    s = e.tick(SELECT); s = e.tick(0);
    say(s.minimap === 0 && s.camp > cm, 'closing the minimap runs the clock again');

    // zone hopping inside a dive farms pearls and the dive score, and none of it reaches the posted score
    const f = load(s0, true);
    toDive(f);
    const base = toVictory(f, 60 * 900, 0x0007);
    const g = load(s0, true);
    toDive(g);
    s = cmd(g, 4);
    say(s.dpearls > 0 && s.dscore > 0, 'zone hopping banks pearls and dive score (' + s.dpearls + ' pearls, ' + s.dscore + ' points)');
    const hopped = toVictory(g, 60 * 900, 0x0007);
    say(hopped.dscore > base.dscore, 'the hopper\'s dive score is higher (' + hopped.dscore + ' vs ' + base.dscore + ')');
    say(hopped.lb.runScore === base.lb.runScore && base.lb.runScore === expected(60 * 900, 7), 'and the posted score is the same (' + hopped.lb.runScore + ')');

    // an ordinary dive posts nothing and a Warden kill followed by a climb to the shallows still counts
    const h = load(s0, true);
    toDive(h);
    s = cmd(h, 2, 60 * 300, 0xf);
    s = h.run(26, 0);
    say(s.mode === M_SUMMARY && !s.lb.runOpen && s.lb.runScore === 0, 'an ordinary dive end leaves the latch closed with score 0');
    const k = load(s0, true);
    toDive(k);
    cmd(k, 3, 60 * 700, 0x3);
    s = k.run(26, 0);
    say(s.mode === M_SUMMARY && s.warden === 1 && s.lb.runOpen && s.lb.runScore === expected(60 * 700, 3), 'the Warden felled and the dive extracted from zone 2 still posts (' + s.lb.runScore + ')');
    s = k.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'SELECT on that summary opens initials entry');

    // the clock survives a save and a reload through slot 9 (ticks + 1)
    const m = load(s0, true);
    toDive(m);
    cmd(m, 1, 60 * 4321 + 5, 0x1);
    const sv = m.saves();
    say(sv[9] === 60 * 4321 + 5 + 1, 'save_progress writes the campaign ticks + 1 to slot 9 (' + sv[9] + ')');
    const n = load(s0, true);
    n.tick(0);
    for (let i = 0; i < 40; i++) n.setSave(i, sv[i]);
    s = cmd(n, 5);
    say(s.camp === 60 * 4321 + 5 && s.timed === 1, 'a reload restores the campaign ticks (' + s.camp + ')');

    // a save from before the clock existed (progress, slot 9 empty) has no campaign time: it posts nothing
    const o = load(s0, true);
    o.tick(0);
    o.setSave(1, SAVE_MAGIC_VAL); o.setSave(0, 500); o.setSave(7, 12);
    s = cmd(o, 5);
    say(s.timed === 0 && s.camp === 0, 'an old save is loaded as untimed');
    toDive(o);
    s = toVictory(o, 60 * 100, 0xffff);
    say(s.mode === M_VICTORY && !s.lb.runOpen && s.lb.runScore === 0 && s.board === 0, 'an untimed save\'s Warden dive posts nothing (latch closed, score 0)');
    s = o.tick(SELECT);
    say(s.lb.open && !s.lb.runOpen, 'SELECT still opens the board there, in browse mode');
    o.takeRequest(); o.setStatus(2); o.run(10, 0);
    o.tick(A); o.tick(START);
    say(noReq(o), 'and A never sends anything');
  }

  // boot the cart from a set of saved slots (the command channel 40..42 is left alone), as a page reload does
  function reboot(c, sv) {
    sv.forEach((v, i) => { if (i < 40 || i > 42) c.setSave(i, v); });
    M._ec_reset();
    return c.tick(0);
  }

  // (e) the Warden's post is kept in the save (slot 10) until the board accepts it: leaving the victory screen, being
  // offline there or a failed post does not lose it, and the title offers it again on the next boot
  function chkPending(s0, say) {
    const T = 60 * 1500 + 3, MASK = 0x0f0f;
    const want = expected(T, MASK);
    // the Warden's dive ends offline and the player leaves the victory screen (A) without ever posting
    const c = load(s0, false);
    toDive(c);
    let s = toVictory(c, T, MASK);
    say(s.lb.runOpen && s.lb.runScore === want, 'the Warden\'s dive ends with its score ' + want);
    const wsave = c.saves()[10];
    say(wsave === want, 'the score is saved in slot 10 even offline (' + wsave + ')');
    c.tick(A);
    s = c.tick(0);
    say(s.mode === M_HARBOUR, 'the player leaves the victory screen for the harbour');
    const sv = c.saves();
    // an ordinary dive leaves slot 10 alone
    const o = load(s0, false);
    toDive(o);
    cmd(o, 2, 600, 0xf);
    o.run(26, 0);
    say(o.saves()[10] === 0, 'an ordinary dive end writes nothing to slot 10');

    // a later boot, online: the title offers the saved score, SELECT opens initials entry, A posts it
    const n = load(s0, true);
    n.tick(0);
    s = reboot(n, sv);
    say(s.mode === M_TITLE && s.lb.runOpen && s.lb.runScore === want && s.lb.runBoard === 0, 'a reload boots to the title with the saved score waiting (latch open, score ' + s.lb.runScore + ')');
    s = n.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'title SELECT opens initials entry for it');
    let r = n.takeRequest();
    say(r.type === 1 && r.board === 'main', 'opening fetches "main"');
    n.setEntries([{ tag: 'ACE', score: 25000 }]);
    n.setStatus(2); n.run(9, 0);
    n.tick(A);
    r = n.takeRequest();
    say(r.type === 2 && r.board === 'main' && r.score === want && r.tag === 'EMB', 'A posts exactly the saved score to "main" (' + JSON.stringify(r) + ')');
    s = n.tick(0);
    say(n.saves()[10] === want, 'while the post is queued the score stays saved');
    n.setMyRank(2); n.setStatus(2);
    s = n.tick(0);
    say(n.saves()[10] === 0, 'an accepted post clears slot 10 (' + n.saves()[10] + ')');
    const done = n.saves();
    const m = load(s0, true);
    m.tick(0);
    s = reboot(m, done);
    say(!s.lb.runOpen && s.lb.runScore === 0, 'after an accepted post a reload has nothing waiting');
    s = m.tick(SELECT);
    say(s.lb.open && !s.lb.runMode && !s.lb.runOpen, 'title SELECT is browse only again');
    say(m.takeRequest().type === 1, 'and it fetches');

    // a failed post keeps it: reload, post, the board answers an error, reload again and it is still on offer
    const f = load(s0, true);
    f.tick(0);
    s = reboot(f, sv);
    f.tick(SELECT); f.takeRequest(); f.setStatus(2); f.run(9, 0);
    f.tick(A);
    r = f.takeRequest();
    say(r.type === 2 && r.score === want, 'the retry run posts the saved score');
    f.setStatus(3);
    s = f.tick(0);
    say(s.lb.runOpen && s.lb.failed && f.saves()[10] === want, 'a failed post keeps the score saved and the latch open');
    const afterFail = f.saves();
    const g = load(s0, true);
    g.tick(0);
    s = reboot(g, afterFail);
    s = g.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'a reload after the failed post offers initials entry again');

    // the board is closed (B) before the answer comes: the post settles in the background and still clears slot 10
    const q = load(s0, true);
    q.tick(0);
    reboot(q, sv);
    q.tick(SELECT); q.takeRequest(); q.setStatus(2); q.run(9, 0);
    q.tick(A);
    r = q.takeRequest();
    say(r.type === 2 && r.score === want, 'the closed-board run posts the saved score');
    q.setStatus(1);
    s = q.tick(B);
    say(!s.lb.open && s.lb.subWait && q.saves()[10] === want, 'B while the post is loading closes the board with the post still waiting');
    q.setMyRank(2); q.setStatus(2);
    s = q.run(5, 0);
    say(!s.lb.subWait && q.saves()[10] === 0, 'the post settles with the board closed and clears slot 10 (' + q.saves()[10] + ')');

    // the title is reachable without a reload (B on the harbour's dive tab): after a dive the saved score is offered again
    const w = load(s0, true);
    toDive(w);
    s = toVictory(w, T, MASK);
    s = w.tick(A);
    if (s.lb.open) { w.run(25, 0); w.tick(B); w.tick(A); }
    w.tick(0);
    s = w.tick(START);
    say(s.mode === M_DIVE && !s.lb.runOpen, 'a new dive closes the latch');
    cmd(w, 2, 600, 0xf);
    w.run(26, 0);
    w.tick(A); s = w.tick(0);
    say(s.mode === M_HARBOUR, 'back in the harbour');
    for (let i = 0; i < 3 && s.tab !== 0; i++) { w.tick(L); s = w.tick(0); }
    say(s.tab === 0, 'on the dive tab');
    s = w.tick(B);
    say(s.mode === M_TITLE && s.lb.runOpen && s.lb.runScore === want, 'B to the title re-opens the latch for the saved score (' + s.lb.runScore + ')');
    s = w.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'title SELECT offers initials entry for it without a reload');
  }

  // (e2) a post that is still in flight when the player dives again (lb_ui_run_begin clears the overlay's wait, and a
  // dive's end and a title re-arm call lb_ui_run_end) is still followed by the cart: an accepted answer clears slot 10,
  // an error keeps it and the title offers it again, and the title is not re-armed while the answer is awaited
  function chkInFlight(s0, say) {
    const T = 60 * 1500 + 3, MASK = 0x0f0f;
    const want = expected(T, MASK);
    // the post is queued and its answer is not in yet; B closes the board, A leaves the victory screen
    const inFlight = (c) => {
      toDive(c);
      let s = toVictory(c, T, MASK);
      c.tick(SELECT); c.takeRequest(); c.setEntries([{ tag: 'ACE', score: 25000 }]); c.setStatus(2); c.run(9, 0);
      c.tick(A);
      const r = c.takeRequest();
      if (!(r.type === 2 && r.score === want)) throw new Error('the post was not queued: ' + JSON.stringify(r));
      c.setStatus(1);
      s = c.tick(B);
      if (s.lb.open) throw new Error('B did not close the board');
      c.tick(A);
      return c.tick(0);
    };
    const toTitle = (c) => {      // the harbour's dive tab, then B
      let s = c.tick(0);
      for (let i = 0; i < 3 && s.tab !== 0; i++) { c.tick(L); s = c.tick(0); }
      return c.tick(B);
    };

    // (1) a new dive starts while the post is in flight, then the board accepts it
    const a = load(s0, true);
    let s = inFlight(a);
    say(s.mode === M_HARBOUR && s.wdwait === 1, 'the post is waiting and the player is in the harbour (wait ' + s.wdwait + ')');
    s = a.tick(START);
    say(s.mode === M_DIVE && !s.lb.subWait, 'a new dive starts and clears the overlay\'s own wait');
    say(s.wdwait === 1 && a.saves()[10] === want, 'the cart still waits for the post and keeps the score saved');
    a.setMyRank(2); a.setStatus(2);
    s = a.run(5, 0);
    say(s.wdpost === 0 && a.saves()[10] === 0 && s.wdwait === 0, 'the accepted post clears slot 10 in the new dive (' + a.saves()[10] + ')');

    // (2) the new dive ends before the answer comes, the title is entered, and then the answer comes
    const b = load(s0, true);
    inFlight(b);
    b.tick(START);
    cmd(b, 2, 600, 0xf);
    s = b.run(26, 0);
    say(s.mode === M_SUMMARY && s.wdwait === 1 && b.saves()[10] === want, 'a dive that ends before the answer keeps waiting for it');
    b.tick(A); b.tick(0);
    s = toTitle(b);
    say(s.mode === M_TITLE && !s.lb.runOpen && s.wdwait === 1, 'the title is not re-armed while the post is awaited (latch ' + s.lb.runOpen + ')');
    b.setMyRank(2); b.setStatus(2);
    s = b.run(3, 0);
    say(b.saves()[10] === 0 && s.wdpost === 0, 'the answer arrives on the title and clears slot 10');

    // (3) an error arrives during the new dive: the score stays saved, and the title offers it again
    const f = load(s0, true);
    inFlight(f);
    f.tick(START);
    f.setStatus(3);
    s = f.run(5, 0);
    say(s.wdwait === 0 && f.saves()[10] === want, 'an error during the dive keeps the score saved and ends the wait');
    cmd(f, 2, 600, 0xf);
    f.run(26, 0);
    f.tick(A); f.tick(0);
    s = toTitle(f);
    say(s.mode === M_TITLE && s.lb.runOpen && s.lb.runScore === want, 'the title offers the score again after the error (latch ' + s.lb.runOpen + ')');
    s = f.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'and SELECT opens initials entry for it');

    // (4) the title is entered while the post is awaited (nothing re-armed it) and the error arrives there: the score is
    // offered again at once, not only after the title is entered again
    const g = load(s0, true);
    inFlight(g);
    g.tick(START);
    cmd(g, 2, 600, 0xf);
    g.run(26, 0);
    g.tick(A); g.tick(0);
    s = toTitle(g);
    say(s.mode === M_TITLE && !s.lb.runOpen && s.wdwait === 1, 'on the title with the post still awaited');
    g.setStatus(3);
    s = g.run(3, 0);
    say(s.wdwait === 0 && g.saves()[10] === want && s.lb.runOpen && s.lb.runScore === want, 'an error that arrives on the title keeps the score and offers it again (latch ' + s.lb.runOpen + ')');
    s = g.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'and SELECT opens initials entry for it');
    // the title's hint is the plain one while the post is awaited, even though the run's score is still the posted one:
    // the title is entered straight from the harbour with the post in flight (a reference fresh boot is loaded last,
    // because the module is shared by every loaded cart)
    const h = load(s0, true);
    inFlight(h);
    s = toTitle(h);
    s = h.run(3, 0);
    const awaited = H.rectHash(h.fb(), 24, 38, 112, 9), awaitedScore = s.lb.runScore, awaitedWait = s.wdwait, awaitedSaved = s.wdpost;
    const fresh = load(s0, true);
    fresh.tick(0); fresh.run(3, 0);
    say(s.mode === M_TITLE && awaitedSaved === want && awaitedScore === want && awaitedWait === 1 && awaited === H.rectHash(fresh.fb(), 24, 38, 112, 9),
      'with the post awaited the title shows the plain hint, not the score (wait ' + awaitedWait + ', saved ' + awaitedSaved + ', run score ' + awaitedScore + ')');
  }

  // (f) the campaign clock is saved during a dive, charged ahead, so a reload can cost time and never refunds it:
  // on every dive tick the saved clock (slot 9 minus 1) is at least the live one and at most 1,200 ticks ahead of it;
  // it is written about every 1,200 ticks (one fsync'd file write each on the handheld), not every second; the end of a
  // dive writes the exact clock
  function chkClock(s0, say) {
    const N = 1200;
    const c = load(s0, true);
    toDive(c);
    let s = c.tick(0), behind = 0, ahead = 0, writes = 0, last = c.saves()[9], firstBehind = -1;
    for (let i = 0; i < 1900; i++) {
      s = c.tick(0);
      const v = c.saves()[9];
      if (v - 1 < s.camp) { behind++; if (firstBehind < 0) firstBehind = s.camp; }
      if (v - 1 - s.camp > N) ahead++;
      if (v !== last) { writes++; last = v; }
    }
    say(s.mode === M_DIVE && s.camp >= 1890, 'a dive has run about 1,900 ticks (' + s.camp + ' campaign ticks)');
    say(behind === 0, 'on no dive tick is the saved clock behind the live one (behind on ' + behind + ' ticks, first at clock ' + firstBehind + ')');
    say(ahead === 0, 'and it is never more than ' + N + ' ticks ahead');
    say(writes >= 1 && writes <= 2, 'the clock is written about every ' + N + ' ticks of a dive (' + writes + ' writes in 1,900 ticks)');
    // a reload in the middle of the dive costs time (at most N ticks) and never refunds it
    const camp = s.camp, sv = c.saves();
    const n = load(s0, true);
    n.tick(0);
    s = reboot(n, sv);
    say(s.mode === M_TITLE && s.camp >= camp && s.camp <= camp + N, 'a reload in the middle of a dive keeps its time or charges up to 20 s more (' + camp + ' -> ' + s.camp + ')');
    // a save in the middle of a dive (a relic, a gate, a cracked wall) is charged like the periodic one
    const d = load(s0, true);
    toDive(d);
    d.run(50, 0);
    s = cmd(d, 8);
    const mid = d.saves()[9] - 1;
    say(mid >= s.camp && mid - s.camp <= N, 'save_progress in the middle of a dive writes a clock that is not behind the live one (' + mid + ' vs ' + s.camp + ')');
    // the end of a dive writes the exact clock: a finished dive costs nothing extra
    const e = load(s0, true);
    toDive(e);
    e.run(50, 0);
    cmd(e, 2, 4321, 0);
    say(e.saves()[9] === 4321 + 1, 'the end of a dive saves the exact clock (' + e.saves()[9] + ' for 4,321 ticks)');
    // and so does a harbour save after it (an upgrade is bought with the dive over)
    e.run(26, 0);
    cmd(e, 8);
    say(e.saves()[9] === 4321 + 1, 'a save made after the dive keeps the exact clock (' + e.saves()[9] + ')');
  }

  // (h) the Warden's score is saved at the kill, before the dive ends: a reload, a crash or a power-off in between
  // still offers it on the title; the end of the dive makes it final (relics picked up after the kill count)
  function chkKill(s0, say) {
    const T = 60 * 170 + 11, MASK = 0x00f3;
    const c = load(s0, true);
    toDive(c);
    let s = cmd(c, 6, T, MASK);
    say(s.boss === 2 && s.mode === M_DIVE && s.warden === 1, 'the Warden has fallen and the dive goes on');
    const want = expected(T, MASK);
    say(s.wdpost === want && c.saves()[10] === want, 'the kill saved the score in slot 10 (' + c.saves()[10] + ', want ' + want + ')');
    const sv = c.saves();
    // the dive goes on for four seconds after the kill: no more relics, and the time spent never lowers the score
    s = c.run(240, 0);
    say(s.mode === M_DIVE && s.camp >= T + 235, 'the dive goes on for 240 ticks after the kill (clock ' + s.camp + ')');
    say(expected(s.camp, MASK) < want, 'the live board score has dropped meanwhile (' + expected(s.camp, MASK) + ' < ' + want + ')');
    cmd(c, 7, 0, MASK);
    s = c.run(26, 0);
    say(s.lb.runScore === want && c.saves()[10] === want, 'extracting after those four seconds posts the kill-time score, as quitting at the kill would (' + s.lb.runScore + ', slot 10 ' + c.saves()[10] + ', want ' + want + ')');
    // relics picked up after the kill raise it: the end of the dive's value is final when it is higher
    const MASK2 = 0x0ff3;
    const c3 = load(s0, true);
    toDive(c3);
    cmd(c3, 6, T, MASK);
    c3.run(60, 0);
    cmd(c3, 7, 0, MASK2);
    s = c3.run(26, 0);
    const want2 = expected(T + 62, MASK2);
    say(want2 > want && s.lb.runScore === want2 && c3.saves()[10] === want2, 'the end of the dive saves the final score when relics raised it (' + c3.saves()[10] + ', want ' + want2 + ')');
    // reload before the dive ends: the title offers it
    const n = load(s0, true);
    n.tick(0);
    s = reboot(n, sv);
    say(s.mode === M_TITLE && s.lb.runOpen && s.lb.runScore === want && s.wdpost === want, 'a reload at the kill boots to the title with the score waiting (' + s.lb.runScore + ')');
    s = n.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'and title SELECT opens initials entry for it');
    n.takeRequest(); n.setStatus(2); n.run(9, 0);
    n.tick(A);
    const r = n.takeRequest();
    say(r.type === 2 && r.score === want && r.board === 'main', 'A posts it');
    // an untimed save (made before the clock) has no campaign time: the kill saves nothing
    const o = load(s0, true);
    o.tick(0);
    o.setSave(1, SAVE_MAGIC_VAL); o.setSave(0, 500); o.setSave(7, 12);
    cmd(o, 5);
    toDive(o);
    s = cmd(o, 6, T, MASK);
    say(s.timed === 0 && s.wdpost === 0 && o.saves()[10] === 0, 'an untimed save saves no score at the kill');
  }

  // (g) the hint names the board score: the Warden's summary and, with a saved score waiting, the title; the number is the
  // formula's (a reference cart prints the expected number at the same cursor and the strips are compared), two scores
  // draw different strips (y = 101..109 on the summary, y = 38..46 on the title); offline neither is drawn; once the
  // score was posted and accepted, the title is back to the plain hint
  function chkEndHint(s0, say) {
    // the module is shared by every loaded cart, so a strip is read right after its screen. The reference is built from
    // the pristine source (src), whatever patch s0 carries
    const end = (cs, online, T, MASK) => {
      const c = load(cs, online);
      toDive(c);
      const s = toVictory(c, T, MASK);
      return { score: s.lb.runScore, h: H.rectHash(c.fb(), 24, 101, 112, 9), sv: c.saves() };
    };
    const a = end(s0, true, 60 * 100, 7), b = end(s0, true, 60 * 2000, 0x1f), a2 = end(s0, true, 60 * 100, 7);
    say(a.score !== b.score && a.score > 0 && b.score > 0, 'two Warden dives with different board scores (' + a.score + ', ' + b.score + ')');
    say(a.h === a2.h, 'the same victory draws the same hint strip');
    say(a.h !== b.h, 'the summary\'s hint strip carries the board score (it differs between those two)');
    say(end(s0, false, 60 * 100, 7).h !== a.h, 'offline the victory screen draws no hint');
    const refA = end(H.hintRef(src, expected(60 * 100, 7)), true, 60 * 100, 7);
    const refB = end(H.hintRef(src, expected(60 * 2000, 0x1f)), true, 60 * 2000, 0x1f);
    say(a.h === refA.h && b.h === refB.h, 'the summary\'s hint prints the formula\'s number (' + expected(60 * 100, 7) + ' and ' + expected(60 * 2000, 0x1f) + ')');
    const title = (cs, online, sv) => {
      const n = load(cs, online);
      n.tick(0);
      reboot(n, sv);
      n.run(3, 0);
      return H.rectHash(n.fb(), 24, 38, 112, 9);
    };
    const t1 = title(s0, true, a.sv), t2 = title(s0, true, b.sv), t1b = title(s0, true, a.sv);
    say(t1 === t1b, 'the same saved score draws the same title strip');
    say(t1 !== t2, 'with a saved Warden score waiting the title\'s hint carries it');
    say(title(s0, false, a.sv) !== t1, 'offline the title draws no hint');
    say(t1 === title(H.hintRef(src, expected(60 * 100, 7)), true, a.sv), 'the title\'s hint prints the saved score (' + expected(60 * 100, 7) + ')');
    // the plain hint of a fresh boot
    const plain = title(s0, true, new Array(64).fill(0));
    say(plain !== t1, 'a fresh boot shows the plain hint, not a score');
    // the score is posted and accepted, the harbour is left by B: the title shows the plain hint again, and SELECT browses
    const c = load(s0, true);
    toDive(c);
    toVictory(c, 60 * 100, 7);
    c.tick(SELECT); c.takeRequest(); c.setStatus(2); c.run(9, 0);
    c.tick(A);
    c.takeRequest();
    c.setMyRank(2); c.setStatus(2);
    c.run(3, 0);
    c.tick(B);
    c.tick(A); let s = c.tick(0);
    for (let i = 0; i < 3 && s.tab !== 0; i++) { c.tick(L); s = c.tick(0); }
    s = c.tick(B);
    c.run(3, 0);
    say(s.mode === M_TITLE && !s.lb.runOpen && s.wdpost === 0 && c.saves()[10] === 0, 'the posted score is cleared and the title is reached without a reload');
    say(H.rectHash(c.fb(), 24, 38, 112, 9) === plain, 'after an accepted post the title shows the plain hint again, as a fresh boot does');
    s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runMode, 'and its SELECT is browse only');
  }

  // (z) the shipped cart: the par is not measured, so the Warden's dive scores 0, opens no latch and posts nothing
  function chkUnmeasured(s0, say) {
    const c = load(s0, true);
    toDive(c);
    let s = toVictory(c, 60 * 1234 + 17, 0x1f0f);
    say(s.mode === M_VICTORY && s.warden === 1, 'the Warden\'s dive ends');
    say(s.lb.runScore === 0 && !s.lb.runOpen && s.board === 0, 'its board score is 0 and the latch stays closed (got ' + s.lb.runScore + ')');
    let posted = 0;
    for (let i = 0; i < 400; i++) {
      s = c.tick([0, SELECT, A, 0, B, A][i % 6]);
      const r = c.takeRequest();
      if (r.type === 2) posted++;
      if (r.type === 1) c.setStatus(2);
    }
    say(posted === 0, 'SELECT and A for 400 ticks post nothing (' + posted + ' posts)');
    say(c.saves()[10] === 0, 'no Warden post is saved in slot 10');
  }
  // (z2) while the par is unmeasured the Warden's kill still saves its clock (slot 11) and its relics (slot 12), the end of
  // its dive the clock and relics then (13, 14); nothing is posted or offered, and a build with the flag on makes the score
  // from those, never from the relics held later, and posts it as a flag-on build would have
  function chkMarker(s0, say) {
    const T = 60 * 170 + 11, MASK = 0x00f3, MASK2 = 0x0ff3;
    const c = load(s0, true);
    toDive(c);
    let s = cmd(c, 6, T, MASK);
    say(s.boss === 2 && s.warden === 1, 'the Warden has fallen');
    say(c.saves()[11] === T + 1, 'a dark kill saves the kill-time clock in slot 11 (' + c.saves()[11] + ', want ' + (T + 1) + ')');
    say(c.saves()[12] === MASK + 1, 'and the relics held at the kill in slot 12 (' + c.saves()[12] + ', want ' + (MASK + 1) + ')');
    say(s.wdpost === 0 && c.saves()[10] === 0, 'and no score in slot 10');
    s = c.run(240, 0);
    cmd(c, 7, 0, MASK2);
    s = c.run(26, 0);
    say(s.mode === M_VICTORY && !s.lb.runOpen && s.lb.runScore === 0 && c.saves()[11] === T + 1 && c.saves()[12] === MASK + 1, 'the dive ends with nothing offered and the kill marker kept (the kill-time clock and relics, not the later ones)');
    const eT = c.saves()[13] - 1;
    say(eT >= T && c.saves()[14] === MASK2 + 1, 'the dive end saves its own clock and relics in slots 13, 14 (' + eT + ', ' + (c.saves()[14] - 1).toString(16) + ')');
    const sv = c.saves();
    // what a flag-on build keeps for the same kill and dive end: the larger of the kill's score and the dive end's
    const want = Math.max(expected(T, MASK), expected(eT, MASK2));
    say(want === expected(eT, MASK2) && want > expected(T, MASK), 'the dive end scores higher than the kill here (' + want + ' > ' + expected(T, MASK) + ')');
    {
      const lit = load(H.patchSource(s0, GATE), true);
      toDive(lit);
      cmd(lit, 6, T, MASK);
      lit.run(240, 0);
      cmd(lit, 7, 0, MASK2);
      lit.run(26, 0);
      say(lit.saves()[10] === want, 'a flag-on build with the same kill and dive end keeps ' + want + ' (' + lit.saves()[10] + ')');
    }
    // a dark boot with a stale score in slot 10 (a dev build's, at the guessed par) offers and posts nothing
    const d = load(s0, true);
    d.tick(0);
    const sd = sv.slice(); sd[10] = 5555;
    s = reboot(d, sd);
    say(s.mode === M_TITLE && !s.lb.runOpen && s.wdpost === 0, 'a dark boot arms no latch and offers no saved score (' + s.wdpost + ')');
    let posted = 0;
    for (let i = 0; i < 300; i++) {
      d.tick([0, SELECT, A, 0, B, A][i % 6]);
      const r = d.takeRequest();
      if (r.type === 2) posted++;
      if (r.type === 1) d.setStatus(2);
    }
    say(posted === 0, 'a dark title posts nothing in 300 ticks (' + posted + ' posts)');
    // the flag flipped: the same save posts the score the kill-time clock and the saved relics make
    // later dives collect every relic and run the clock on: the score does not follow them
    const later = load(s0, true);
    later.tick(0);
    reboot(later, sv);
    toDive(later);
    cmd(later, 2, 300000, 0xffff);
    later.run(26, 0);
    say(later.saves()[11] === T + 1 && later.saves()[12] === MASK + 1 && later.saves()[13] === eT + 1 && later.saves()[14] === MASK2 + 1, 'a later dark dive leaves the four marker slots alone');
    const svLater = later.saves();
    const flip = (sv2) => { const x = load(H.patchSource(s0, GATE), true); x.tick(0); const st = reboot(x, sv2); return { x, st }; };
    {
      const r2 = flip(svLater);
      say(r2.st.lb.runScore === want && r2.x.saves()[10] === want, 'the flag flipped after a later dive that held every relic: the score is still ' + want + ' (' + r2.st.lb.runScore + ')');
      const sd2 = sv.slice(); sd2[10] = 5555;
      const r3 = flip(sd2);
      say(r3.st.lb.runScore === want && r3.x.saves()[10] === want, 'a stale slot 10 never wins over the marker once the flag is on (' + r3.st.lb.runScore + ')');
    }
    const f = load(H.patchSource(s0, GATE), true);
    f.tick(0);
    s = reboot(f, sv);
    say(s.mode === M_TITLE && s.lb.runOpen && s.lb.runScore === want && s.wdpost === want && f.saves()[10] === want, 'a measured-par boot makes the score from the marker (' + s.lb.runScore + ', want ' + want + ')');
    s = f.tick(SELECT);
    say(s.lb.open && s.lb.runMode, 'title SELECT opens initials entry for it');
    f.takeRequest(); f.setStatus(2); f.run(9, 0);
    f.tick(A);
    const r = f.takeRequest();
    say(r.type === 2 && r.score === want && r.board === 'main', 'A posts it');
    f.setMyRank(2); f.setStatus(2);
    f.run(3, 0);
    say(f.saves()[10] === 0 && f.saves().slice(11, 15).every((v) => v === 0), 'an accepted post clears the score and the marker slots (' + f.saves().slice(10, 15).join(',') + ')');
    const g = load(H.patchSource(s0, GATE), true);
    g.tick(0);
    s = reboot(g, f.saves());
    say(s.mode === M_TITLE && !s.lb.runOpen && s.wdpost === 0, 'and the next boot offers nothing');
    // an untimed save has no clock to keep
    const o = load(s0, true);
    o.tick(0);
    o.setSave(1, SAVE_MAGIC_VAL); o.setSave(0, 500); o.setSave(7, 12);
    cmd(o, 5);
    toDive(o);
    cmd(o, 6, T, MASK);
    say(o.saves()[11] === 0, 'an untimed save keeps no kill marker');
  }
  H.verify(check, 'the Warden\'s kill saves its clock while the par is unmeasured, and a measured par posts it', chkMarker, dark, [
    { name: 'no kill marker', patches: ['        tw_wd_mark();                   // the kill-time clock, saved even while the par is unmeasured\n', ''] },
    { name: 'the marker saved only when the par is measured', patches: ['fn tw_wd_mark() {\n    if (!g_camp_timed) { return; }', 'fn tw_wd_mark() {\n    if (!g_camp_timed || TW_PAR_MEASURED == 0) { return; }'] },
    { name: 'a dark boot that loads a stale slot 10', patches: ['g_wd_post = TW_PAR_MEASURED != 0 ? iclamp(load(SAV_WARDEN_POST), 0, 2000000000) : 0;', 'g_wd_post = iclamp(load(SAV_WARDEN_POST), 0, 2000000000);'] },
    { name: 'a measured boot that does not make the score from the marker', patches: ['        tw_wd_resolve();\n', ''] },
    { name: 'the marker kept after an accepted post', patches: ['        g_wd_ticks = 0;\n        save(SAV_WARDEN_TICKS, 0);\n', ''] },
    { name: 'a score made from the relics held at the flag-on boot', patches: ['tw_score_at(g_wd_ticks - 1, g_wd_mask - 1)', 'tw_score_at(g_wd_ticks - 1, g_relic_mask)'] },
    { name: 'a score that ignores the dive end\'s pair', patches: ['if (g_wd_eticks > 0 && g_wd_emask > 0) {', 'if (false) {'] },
    { name: 'a stale slot 10 that wins over the marker', patches: ['    g_wd_post = 0;\n    tw_wd_keep(sc);', '    if (g_wd_post > 0) { return; }\n    tw_wd_keep(sc);'] },
    { name: 'no dive-end pair saved', patches: ['    if (g_dive_warden) { tw_wd_mark_end(); }\n', ''] },
    { name: 'the kill\'s relics not saved', patches: ['    save(SAV_WARDEN_MASK, g_wd_mask);\n', ''] },
    { name: 'the dive-end relics kept after an accepted post', patches: ['        g_wd_emask = 0;\n        save(SAV_WARDEN_EMASK, 0);\n', ''] },
    { name: 'a marker made from the later clock', patches: ['    g_wd_ticks = g_camp_ticks + 1;', '    g_wd_ticks = g_camp_ticks + 1 + 240;'] },
  ]);
  H.verify(check, 'the par is not measured: no score is posted', chkUnmeasured, dark, [
    { name: 'the par gate switched on', patches: GATE },
  ]);
  // (z3) dark: the title shows no board hint and SELECT opens no board; with the flag on both work
  function chkTitleDark(s0, say) {
    const hint = (cs) => { const c = load(cs, true); c.run(3, 0); return H.rectHash(c.fb(), 24, 38, 112, 9); };
    const lit = H.patchSource(s0, GATE);
    const dark = s0;
    const off = (() => { const c = load(dark, false); c.run(3, 0); return H.rectHash(c.fb(), 24, 38, 112, 9); })();
    say(hint(dark) === off, 'dark and online: the title draws no board hint (the offline strip)');
    say(hint(lit) !== off, 'flag on and online: the title draws the hint');
    const c = load(dark, true);
    c.tick(0);
    let s = c.tick(SELECT);
    say(!s.lb.open && s.mode === M_TITLE && noReq(c), 'dark: title SELECT opens no board and queues nothing');
    const l = load(lit, true);
    l.tick(0);
    s = l.tick(SELECT);
    say(s.lb.open && l.takeRequest().type === 1, 'flag on: title SELECT opens the board');
  }
  H.verify(check, 'dark: no title hint and no title board', chkTitleDark, dark, [
    { name: 'the title SELECT ignoring the flag', patches: ['if (btnp(SELECT) && TW_PAR_MEASURED != 0 && lb_available() != 0) {', 'if (btnp(SELECT) && lb_available() != 0) {'] },
    { name: 'the title hint ignoring the flag', patches: ['    if (TW_PAR_MEASURED == 0) { return; }   // dark: no board to open, so no hint\n', ''] },
  ]);
  // (z4) dark: the Warden's victory screen draws no board hint and SELECT opens no board; with the flag on both work
  function chkEndDark(s0, say) {
    const strip = (c) => H.rectHash(c.fb(), 0, 99, 160, 12);
    const run = (cs, online) => { const c = load(cs, online); toDive(c); toVictory(c, 60 * 100, 7); return c; };
    // one cart is live at a time (they share the module), so each is read before the next loads
    const off = strip(run(s0, false));
    const dark = run(s0, true);
    const darkStrip = strip(dark);
    const s = dark.tick(SELECT);
    const darkOk = !s.lb.open && s.mode === M_VICTORY && noReq(dark);
    const on = run(H.patchSource(s0, GATE), true);
    const onStrip = strip(on);
    const t = on.tick(SELECT);
    say(darkStrip === off, 'dark and online: the victory screen draws no board hint (the offline strip)');
    say(onStrip !== off, 'flag on and online: the victory screen draws the hint');
    say(darkOk, 'dark: victory SELECT opens no board and queues nothing');
    say(t.lb.open && t.lb.runMode, 'flag on: victory SELECT opens initials entry');
  }
  H.verify(check, 'dark: no victory-screen hint and no victory-screen board', chkEndDark, dark, [
    { name: 'the victory SELECT ignoring the flag', patches: ['g_dive_warden && btnp(SELECT) && TW_PAR_MEASURED != 0 && lb_available() != 0) {', 'g_dive_warden && btnp(SELECT) && lb_available() != 0) {'] },
    { name: 'the victory hint ignoring the flag', patches: ['g_dive_warden && g_mode_t > 24 && TW_PAR_MEASURED != 0) { lb_end_hint(101); }', 'g_dive_warden && g_mode_t > 24) { lb_end_hint(101); }'] },
  ]);
  H.verify(check, 'offline: SELECT never opens the board; the dive minimap key is kept', chkOffline, src, [
    { name: 'dropping the lb_available() guard on the title SELECT', patches: ['if (btnp(SELECT) && TW_PAR_MEASURED != 0 && lb_available() != 0) {\n        // initials entry', 'if (btnp(SELECT) && TW_PAR_MEASURED != 0) {\n        // initials entry'] },
    { name: 'dropping the lb_available() guard on the victory SELECT', patches: ['g_dive_warden && btnp(SELECT) && TW_PAR_MEASURED != 0 && lb_available() != 0) {', 'g_dive_warden && btnp(SELECT) && TW_PAR_MEASURED != 0) {'] },
  ]);
  H.verify(check, 'online: SELECT on the title opens the board and fetches main; B closes it', chkBrowse, src, [
    { name: 'removing the title SELECT branch', patches: ['if (btnp(SELECT) && TW_PAR_MEASURED != 0 && lb_available() != 0) {\n        // initials entry', 'if (false) {\n        // initials entry'] },
    { name: 'letting the game step under the board', patches: ['        if (open_now) { lb_ui_draw(); }\n        return;\n    }\n    g_tick += 1;', '        if (open_now) { lb_ui_draw(); }\n    }\n    g_tick += 1;'] },
  ]);
  H.verify(check, 'one submit per Warden dive, at the run end only, with the retry', chkSubmit, src, [
    { name: 'not closing the latch when the post is queued', patches: ['g_lb_run_open = false;\n                    g_lb_sub_wait = true;', 'g_lb_sub_wait = true;'] },
    { name: 'not reopening the latch after a failed post', patches: ['g_lb_run_open = true;\n        g_lb_sent = false;\n        g_lb_failed = true;', 'g_lb_sent = false;\n        g_lb_failed = true;'] },
    { name: 'calling lb_ui_run_end from the per-tick summary', patches: ['fn tick_summary() {\n', 'fn tick_summary() {\n    lb_ui_run_end(tw_board_score(), 0);\n'] },
    { name: 'removing the new-dive latch reset', patches: ['fn start_dive(zone_id: i64) {\n    lb_ui_run_begin();\n', 'fn start_dive(zone_id: i64) {\n'] },
    { name: 'a new dive that keeps the Warden flag (g_dive_warden = false removed)', patches: ['    g_clock_pad = TW_CLOCK_SAVE_TICKS;\n    g_dive_warden = false;', '    g_clock_pad = TW_CLOCK_SAVE_TICKS;'] },
  ]);
  H.verify(check, 'the metric: campaign time and relics, pause and zone hopping change nothing', chkMetric, src, [
    { name: 'an ordinary dive that submits a score', patches: ['let mut wd_score: i64 = g_dive_warden ? tw_board_score() : 0;', 'let mut wd_score: i64 = tw_board_score();'] },
    { name: 'using the dive score as the metric', patches: ['let mut wd_score: i64 = g_dive_warden ? tw_board_score() : 0;', 'let mut wd_score: i64 = g_dive_warden ? g_dive_score + 1000 : 0;'] },
    { name: 'counting every tick of a dive, paused or not', patches: ['    g_tick += 1;\n    g_mode_t += 1;\n    if (g_shake > 0)', '    g_tick += 1;\n    g_mode_t += 1;\n    if (g_mode == MODE_DIVE) { g_camp_ticks += 1; }\n    if (g_shake > 0)'] },
    { name: 'not saving the campaign ticks', patches: ['    save(SAV_CAMP_TICKS, tw_clock_val());\n}', '}'] },
    { name: 'timing a save that has no campaign time', patches: ['g_camp_timed = ct > 0;', 'g_camp_timed = true;'] },
    { name: 'forgetting that the Warden fell once the dive leaves zone 3', patches: ['        g_dive_warden = true;\n', ''] },
    { name: 'a clock that ignores the par', patches: ['let under: i64 = TW_PAR_SECS - secs;', 'let under: i64 = TW_PAR_SECS;'] },
  ]);
  H.verify(check, 'the Warden\'s post is saved until the board accepts it, and the title offers it again', chkPending, src, [
    { name: 'not saving the Warden score in slot 10', patches: ['    save(SAV_WARDEN_POST, score);\n', ''] },
    { name: 'never clearing slot 10 after an accepted post', patches: ['        g_wd_post = 0;\n        save(SAV_WARDEN_POST, 0);\n', ''] },
    { name: 'clearing slot 10 as soon as the post is queued', patches: ['    if (!g_wd_wait) { return; }\n    let st: i64 = lb_status();\n    if (st == 2) {', '    if (!g_wd_wait) { return; }\n    let st: i64 = lb_status();\n    if (st == 2 || g_lb_sub_wait) {'] },
    { name: 'a boot that does not offer the saved score', patches: ['    tw_arm_wd();\n    g_mode = MODE_TITLE;', '    g_mode = MODE_TITLE;'] },
    { name: 'settling a queued post only while the board is open', patches: ['fn tick() {\n    tw_wd_sync();', 'fn tick() {\n    if (g_lb_open) { tw_wd_sync(); }'] },
    { name: 'no re-arm when the title is entered from the harbour', patches: ['sfx_cursor(); tw_arm_wd(); }', 'sfx_cursor(); }'] },
    { name: 'a title SELECT that is always browse only', patches: ['if (g_wd_post > 0) { lb_ui_open_run(); } else { lb_ui_open_browse(0); }', 'lb_ui_open_browse(0);'] },
    { name: 'not loading the saved score at boot', patches: [['        g_wd_post = TW_PAR_MEASURED != 0 ? iclamp(load(SAV_WARDEN_POST), 0, 2000000000) : 0;\n', ''], ['        tw_wd_resolve();\n', '']] },
  ]);
  H.verify(check, 'the Warden\'s post is followed by the cart while a new dive starts, ends or fails', chkInFlight, src, [
    { name: 'the cart not noticing a queued post (no wait flag)', patches: ['    if (g_lb_sub_wait && g_lb_run_score == g_wd_post) { g_wd_wait = true; }\n', ''] },
    { name: 'the score hint on the title while the post is awaited (the !g_wd_wait half of the condition removed)', patches: ['if (g_wd_post > 0 && !g_wd_wait) { lb_end_hint(38); } else { lb_ui_draw_hint(38); }', 'if (g_wd_post > 0) { lb_end_hint(38); } else { lb_ui_draw_hint(38); }'] },
    { name: 'a title re-arm while the post is awaited (guard removed)', patches: ['if (g_wd_post > 0 && !g_wd_wait) { lb_ui_run_end(g_wd_post, 0); }', 'if (g_wd_post > 0) { lb_ui_run_end(g_wd_post, 0); }'] },
    { name: 'an error that leaves the wait set', patches: ['        g_wd_wait = false;\n        if (g_mode == MODE_TITLE && !g_lb_run_open) { tw_arm_wd(); }\n    }\n}', '    }\n}'] },
    { name: 'an error on the title that does not offer the score again (no re-arm)', patches: ['        if (g_mode == MODE_TITLE && !g_lb_run_open) { tw_arm_wd(); }\n', ''] },
    { name: 'never clearing slot 10 once the overlay\'s wait is gone', patches: ['    if (!g_wd_wait) { return; }\n    let st: i64 = lb_status();', '    if (!g_wd_wait || !g_lb_sub_wait) { return; }\n    let st: i64 = lb_status();'] },
  ]);
  H.verify(check, 'the campaign clock is saved during a dive, charged ahead: a reload can cost time and never refunds it', chkClock, src, [
    { name: 'no periodic save of the clock', patches: ['    if (g_camp_timed && g_camp_ticks % TW_CLOCK_SAVE_TICKS == 0) { save(SAV_CAMP_TICKS, tw_clock_val()); }\n', ''] },
    { name: 'saving the clock only every 4,096 ticks', patches: ['g_camp_ticks % TW_CLOCK_SAVE_TICKS == 0', 'g_camp_ticks % 4096 == 0'] },
    { name: 'saving the clock every second (one file write a second on the handheld)', patches: ['g_camp_ticks % TW_CLOCK_SAVE_TICKS == 0', 'g_camp_ticks % 60 == 0'] },
    { name: 'a periodic save of the exact clock (it refunds the ticks since)', patches: ['{ save(SAV_CAMP_TICKS, tw_clock_val()); }', '{ save(SAV_CAMP_TICKS, g_camp_ticks + 1); }'] },
    { name: 'a dive that starts with the exact clock (the first 20 s are refundable)', patches: ['    g_clock_pad = TW_CLOCK_SAVE_TICKS;\n    g_dive_warden = false;', '    g_dive_warden = false;'] },
    { name: 'a save in the middle of a dive that writes the exact clock', patches: ['    save(SAV_CAMP_TICKS, tw_clock_val());\n}', '    save(SAV_CAMP_TICKS, g_camp_timed ? g_camp_ticks + 1 : 0);\n}'] },
    { name: 'a dive end that keeps the charge', patches: ['fn dive_finish(extracted: bool) {\n    g_clock_pad = 0;\n', 'fn dive_finish(extracted: bool) {\n'] },
  ]);
  H.verify(check, 'the Warden\'s score is saved at the kill and made final when the dive ends', chkKill, src, [
    { name: 'no save at the kill', patches: ['        tw_wd_keep(tw_board_score());   // durable at the kill: a reload before the dive ends still offers it\n', ''] },
    { name: 'the end of the dive keeping the kill-time value', patches: ['    lb_ui_run_end_best(wd_score, 0, g_dive_warden && g_wd_own && wd_score > 0 && !g_wd_wait);\n    tw_wd_keep(wd_score);\n', '    lb_ui_run_end_best(wd_score, 0, g_dive_warden && g_wd_own && wd_score > 0 && !g_wd_wait);\n    if (g_wd_post <= 0) { tw_wd_keep(wd_score); }\n'] },
    { name: 'a dive end that overwrites the kill-time score with the later, lower one', patches: ['    if (g_dive_warden && g_wd_post > wd_score) { wd_score = g_wd_post; }\n', ''] },
    { name: 'saving the Warden score before the relics are counted', patches: ['        tw_wd_keep(tw_board_score());   // durable at the kill: a reload before the dive ends still offers it\n', '        tw_wd_keep(1000);\n'] },
  ]);
  H.verify(check, 'the hint names the board score on the Warden summary and on the title', chkEndHint, src, [
    { name: 'the plain hint on the summary', patches: ['{ lb_end_hint(101); }', '{ lb_ui_draw_hint(101); }'] },
    { name: 'the plain hint on the title', patches: ['if (g_wd_post > 0 && !g_wd_wait) { lb_end_hint(38); } else { lb_ui_draw_hint(38); }', 'lb_ui_draw_hint(38);'] },
    { name: 'a wrong number in the hint (g_lb_run_score + 1)', patches: ['text("SELECT: SCORE "); num(g_lb_run_score);', 'text("SELECT: SCORE "); num(g_lb_run_score + 1);'] },
    { name: 'the score hint on the title after the post was accepted', patches: ['if (g_wd_post > 0 && !g_wd_wait) { lb_end_hint(38); } else { lb_ui_draw_hint(38); }', 'lb_end_hint(38);'] },
  ]);

  // (n) NEW GAME on the title: B on a title that has a campaign asks first, NO is chosen first, and YES starts a new timed campaign
  // that keeps the best score and a Warden score still waiting to be sent
  function chkNewGame(s0, say) {
    const WAIT = expected(5000, 7);   // the waiting score is made from its kill markers at boot (slot 11 = ticks + 1, slot 12 = mask + 1)
    const SAVE = { 0: 9000, 1: SAVE_MAGIC_VAL, 2: 120, 3: 0x1112, 4: 7, 5: 3, 6: 40, 7: 5, 8: 5, 9: 12001, 10: WAIT, 11: 5001, 12: 8 };
    const boot = (over) => {
      const c = load(s0, false);
      c.tick(0);
      const sv = c.saves();
      Object.keys(over).forEach((k) => { sv[k] = over[k]; });
      sv.forEach((v, i) => { if (i < 40 || i > 42) c.setSave(i, v); });
      M._ec_reset();
      const t = c.tick(0);
      return { c, t };
    };
    // a fresh save has no campaign to start over: B does nothing, and the title draws no NEW GAME line
    const fresh = load(s0, false);
    fresh.run(3, 0);
    const fogInk = (cart) => { const f = cart.fb(); let n = 0; for (let y = 111; y < 121; y++) for (let x = 40; x < 120; x++) if (f[y * 160 + x] === 5) n++; return n; };
    const hintFresh = fogInk(fresh);
    let s = fresh.tick(B);
    say(s.mode === M_TITLE && s.newask === 0, 'a fresh save: B asks nothing');
    const { c, t } = boot(SAVE);
    c.run(2, 0);
    say(t.mode === M_TITLE && fogInk(c) > hintFresh + 20, 'a title with a campaign draws the B : NEW GAME line');
    s = c.tick(B);
    say(s.mode === M_TITLE && s.newask === 1 && s.newyes === 0, 'B on the title asks, with NO chosen first');
    s = c.tick(0); s = c.tick(A);
    say(s.newask === 0 && s.mode === M_TITLE && c.saves()[2] === 120 && c.saves()[4] === 7 && c.saves()[7] === 5, 'A on the first choice (NO) changes nothing');
    s = c.tick(0); s = c.tick(B); s = c.tick(0); s = c.tick(R); s = c.tick(0);
    say(s.newask === 1 && s.newyes === 1, 'RIGHT moves to YES');
    s = c.tick(B);
    say(s.newask === 0 && s.newyes === 0 && c.saves()[2] === 120, 'B is NO: it closes the question and changes nothing');
    s = c.tick(0); s = c.tick(B); s = c.tick(0); s = c.tick(B);
    s = c.tick(0); s = c.tick(B);
    s = c.tick(0); s = c.tick(0);
    say(s.newyes === 0, 'the question opens on NO again every time');
    s = c.tick(0); s = c.tick(R); s = c.tick(0); s = c.tick(A);
    const sv = c.saves();
    say(s.mode === M_TITLE && s.newask === 0, 'YES closes the question and stays on the title');
    say(sv[0] === 9000, 'NEW GAME keeps the best score (' + sv[0] + ')');
    say(sv[10] === WAIT && sv[11] === 5001 && sv[12] === 8 && s.wdpost === WAIT, 'NEW GAME keeps the Warden score waiting to be sent, with its markers (' + sv[10] + ', ' + sv[11] + ', ' + sv[12] + ')');
    say(sv[2] === 0 && sv[4] === 0 && sv[5] === 1 && sv[6] === 0 && sv[7] === 0 && sv[8] === 0 && sv[3] === 0x1111, 'NEW GAME clears pearls, relics, zones, depth, dives, gates and upgrades (' + [sv[2], sv[4], sv[5], sv[6], sv[7], sv[8], sv[3]].join(',') + ')');
    say(sv[9] === 1 && s.camp === 0 && s.timed === 1, 'it starts a new timed campaign at zero (slot 9 = ' + sv[9] + ')');
    say(sv[1] === SAVE_MAGIC_VAL, 'the save keeps its magic');
    // the title no longer offers it, and a later Warden kill that earns less does not lower the waiting score
    s = c.run(2, 0);
    say(fogInk(c) === hintFresh, 'after NEW GAME the title shows no NEW GAME line');
    toDive(c);
    cmd(c, 6, 60 * 4000, 0);
    say(c.saves()[10] === WAIT, 'a lower score from the new campaign\'s Warden does not lower the waiting one (' + c.saves()[10] + ')');
    say(c.saves()[11] === 5001 && c.saves()[12] === 8, 'the kill markers of the waiting score are not overwritten by the lower kill (' + c.saves()[11] + ', ' + c.saves()[12] + ')');
    const rb = reboot(c, c.saves());
    say(rb.wdpost === WAIT && c.saves()[10] === WAIT, 'after a reload the waiting score is still the earlier one (' + rb.wdpost + ')');
    // a waiting score whose dive-end pair (slots 13, 14: a relic picked up after the kill) is its better half: a lower kill in the
    // new campaign and the end of that dive leave both pairs alone, so a reload makes the same score again
    const END = expected(5400, 15);
    const e1 = boot({ ...SAVE, 10: END, 13: 5401, 14: 16 });
    say(END > WAIT && e1.t.wdpost === END, 'a waiting score made from its dive-end pair loads as that (' + e1.t.wdpost + ')');
    e1.c.tick(B); e1.c.tick(0); e1.c.tick(R); e1.c.tick(0); e1.c.tick(A); e1.c.run(2, 0);
    toDive(e1.c);
    cmd(e1.c, 6, 60 * 4000, 0);
    cmd(e1.c, 7, 0, 0);
    let ev = e1.c.saves();
    say(ev[10] === END && ev[11] === 5001 && ev[12] === 8 && ev[13] === 5401 && ev[14] === 16, 'the end of a lower Warden dive leaves the waiting score and both its marker pairs alone (' + [ev[10], ev[11], ev[12], ev[13], ev[14]].join(', ') + ')');
    let er = reboot(e1.c, e1.c.saves());
    say(er.wdpost === END && e1.c.saves()[10] === END, 'after a reload the waiting score is still the one its dive end made (' + er.wdpost + ')');
    // the other way round: the new campaign's kill earns less than the waiting score, but its dive ends above it (relics picked up
    // after the kill): the higher score waits, and a reload makes it again
    const e2 = boot({ ...SAVE, 10: END, 13: 5401, 14: 16 });
    e2.c.tick(B); e2.c.tick(0); e2.c.tick(R); e2.c.tick(0); e2.c.tick(A); e2.c.run(2, 0);
    toDive(e2.c);
    cmd(e2.c, 6, 5400, 7);
    cmd(e2.c, 7, 0, 31);
    const UP = expected(5400, 31);
    say(UP > END && e2.c.saves()[10] === UP, 'a dive end above the waiting score replaces it (' + e2.c.saves()[10] + ')');
    er = reboot(e2.c, e2.c.saves());
    say(er.wdpost === UP && e2.c.saves()[10] === UP, 'after a reload the higher score still waits (' + er.wdpost + ')');
    // an old untimed save becomes a timed campaign
    const o = boot({ ...SAVE, 9: 0 });
    say(o.t.timed === 0, 'the old save was untimed');
    o.c.tick(B); o.c.tick(0); o.c.tick(R); o.c.tick(0);
    s = o.c.tick(A);
    say(s.timed === 1 && o.c.saves()[9] === 1, 'a legacy untimed save starts a timed campaign after NEW GAME');
  }
  H.verify(check, 'NEW GAME on the title: a confirm with NO first, a new timed campaign, the best score and the waiting score kept', chkNewGame, src, [
    { name: 'NEW GAME that wipes the best score', patches: ['fn tw_new_campaign() {\n    g_pearls = 0;', 'fn tw_new_campaign() {\n    g_best_score = 0;\n    g_pearls = 0;'] },
    { name: 'NEW GAME that drops the waiting Warden score', patches: ['fn tw_new_campaign() {\n    g_pearls = 0;', 'fn tw_new_campaign() {\n    g_wd_post = 0;\n    save(SAV_WARDEN_POST, 0);\n    g_pearls = 0;'] },
    { name: 'a question that opens on YES', patches: ['{ g_new_ask = true; g_new_yes = false; sfx_cursor(); return; }', '{ g_new_ask = true; g_new_yes = true; sfx_cursor(); return; }'] },
    { name: 'B that starts over without asking', patches: ['{ g_new_ask = true; g_new_yes = false; sfx_cursor(); return; }', '{ tw_new_campaign(); return; }'] },
    { name: 'NEW GAME that keeps the relics', patches: ['    g_relic_mask = 0;\n    g_zone_unlock = 1;\n    g_best_depth = 0;', '    g_zone_unlock = 1;\n    g_best_depth = 0;'] },
    { name: 'NEW GAME that leaves the campaign untimed', patches: ['    g_camp_timed = true;\n    g_camp_ticks = 0;\n    g_clock_pad = 0;', '    g_camp_ticks = 0;\n    g_clock_pad = 0;'] },
    { name: 'a kill that lowers the waiting score', patches: ['    if (score < g_wd_post) { return; }   // a score still waiting from an earlier campaign is not lowered by a later kill\n', ''] },
    { name: 'a lower kill that overwrites the waiting score\'s markers', patches: ['    if (tw_wd_pair_score() >= tw_score_at(g_camp_ticks, g_relic_mask)) { return; }\n', ''] },
    { name: 'a dive end that overwrites the waiting score\'s dive-end pair', patches: ['    if (!g_wd_own) { tw_wd_mark(); return; }\n', ''] },
    { name: 'a dive end above the waiting score that is not kept in the markers', patches: ['    if (!g_wd_own) { tw_wd_mark(); return; }', '    if (!g_wd_own) { return; }'] },
    { name: 'a question shown on a fresh save', patches: ['if (btnp(BTN_B) && tw_has_campaign()) {', 'if (btnp(BTN_B)) {'] },
  ]);
  require('./pars/pin.cjs').tidewatch({ root, M, H, check, src });
};
