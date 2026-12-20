'use strict';
// Global Scoreboard on TIDEWATCH (board "main": the campaign time to the Warden, scored as
// 1000 + 10 * max(0, TW_PAR_SECS - camp_secs) + 250 * relics, final when the Warden's dive ends).
// See console/tests/scoreboards_test.cjs. Every check runs on the real cart and on patched carts (negative controls).
const L = 1, R = 2, U = 4, D = 8, A = 16, B = 32, START = 64, SELECT = 128;
const M_TITLE = 0, M_HARBOUR = 1, M_DIVE = 2, M_SUMMARY = 3, M_VICTORY = 4;
const TW_PAR_SECS = 3600;
const SAVE_MAGIC_VAL = 1414095921;
const FIELDS = {
  mode: 'g_mode', mt: 'g_mode_t', tick: 'g_tick', camp: 'g_camp_ticks', timed: 'sbx_b(g_camp_timed)',
  warden: 'sbx_b(g_dive_warden)', zone: 'g_zone', paused: 'sbx_b(g_paused)', minimap: 'sbx_b(g_minimap)',
  relics: 'g_relic_mask', board: 'tw_board_score()', dscore: 'g_dive_score', dpearls: 'g_dive_pearls',
  boss: 'g_boss_state', unlock: 'g_zone_unlock',
};
// a command channel through save slots 40..42 (the cart uses 0..9 and the tag 58..63): the injected code runs
//   (the Warden is fought once per save, so 1 and 3 clear its "fallen" bit first, as a fresh save would have it)
//   1 = the Warden's dive ends: camp ticks = slot 41, relic mask = slot 42; the Warden falls in zone 3, then the dive is
//       extracted (MODE_VICTORY)
//   2 = an ordinary dive ends (extracted in zone 0)
//   3 = the Warden falls, the bathysphere climbs to zone 2 and the dive is extracted (the summary, not the victory)
//   4 = zone hopping: 8 zone entries with every pearl collected each time
//   5 = load_progress()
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
        } else if (sbx_c == 5) { load_progress(); }
    }`;

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  const src = H.readCart(root, 'tidewatch');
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

    // a failed post opens the latch again and A sends the same score once more
    const T2 = 60 * 2000, MASK2 = 0x00ff;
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
    say(s.lb.runScore === expected(60 * 100 + 59, 0) && s.lb.runScore === 1000 + 10 * 3500, 'no relics, 100 s: 1000 + 10 * 3500 = 36000 (' + s.lb.runScore + ')');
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

  H.verify(check, 'offline: SELECT never opens the board; the dive minimap key is kept', chkOffline, src, [
    { name: 'dropping the lb_available() guard on the title SELECT', patches: ['if (btnp(SELECT) && lb_available() != 0) {\n        lb_ui_open_browse(0);', 'if (btnp(SELECT)) {\n        lb_ui_open_browse(0);'] },
    { name: 'dropping the lb_available() guard on the victory SELECT', patches: ['g_dive_warden && btnp(SELECT) && lb_available() != 0) {', 'g_dive_warden && btnp(SELECT)) {'] },
  ]);
  H.verify(check, 'online: SELECT on the title opens the board and fetches main; B closes it', chkBrowse, src, [
    { name: 'removing the title SELECT branch', patches: ['if (btnp(SELECT) && lb_available() != 0) {\n        lb_ui_open_browse(0);', 'if (false) {\n        lb_ui_open_browse(0);'] },
    { name: 'letting the game step under the board', patches: ['        if (open_now) { lb_ui_draw(); }\n        return;\n    }\n    g_tick += 1;', '        if (open_now) { lb_ui_draw(); }\n    }\n    g_tick += 1;'] },
  ]);
  H.verify(check, 'one submit per Warden dive, at the run end only, with the retry', chkSubmit, src, [
    { name: 'not closing the latch when the post is queued', patches: ['g_lb_run_open = false;\n                    g_lb_sub_wait = true;', 'g_lb_sub_wait = true;'] },
    { name: 'not reopening the latch after a failed post', patches: ['g_lb_run_open = true;\n        g_lb_sent = false;\n        g_lb_failed = true;', 'g_lb_sent = false;\n        g_lb_failed = true;'] },
    { name: 'calling lb_ui_run_end from the per-tick summary', patches: ['fn tick_summary() {\n', 'fn tick_summary() {\n    lb_ui_run_end(tw_board_score(), 0);\n'] },
    { name: 'removing the new-dive latch reset', patches: ['fn start_dive(zone_id: i64) {\n    lb_ui_run_begin();\n', 'fn start_dive(zone_id: i64) {\n'] },
  ]);
  H.verify(check, 'the metric: campaign time and relics, pause and zone hopping change nothing', chkMetric, src, [
    { name: 'an ordinary dive that submits a score', patches: ['lb_ui_run_end(g_dive_warden ? tw_board_score() : 0, 0);', 'lb_ui_run_end(tw_board_score(), 0);'] },
    { name: 'using the dive score as the metric', patches: ['lb_ui_run_end(g_dive_warden ? tw_board_score() : 0, 0);', 'lb_ui_run_end(g_dive_warden ? g_dive_score + 1000 : 0, 0);'] },
    { name: 'counting every tick of a dive, paused or not', patches: ['    g_tick += 1;\n    g_mode_t += 1;\n    if (g_shake > 0)', '    g_tick += 1;\n    g_mode_t += 1;\n    if (g_mode == MODE_DIVE) { g_camp_ticks += 1; }\n    if (g_shake > 0)'] },
    { name: 'not saving the campaign ticks', patches: ['    save(SAV_CAMP_TICKS, g_camp_timed ? g_camp_ticks + 1 : 0);\n', ''] },
    { name: 'timing a save that has no campaign time', patches: ['g_camp_timed = ct > 0;', 'g_camp_timed = true;'] },
    { name: 'forgetting that the Warden fell once the dive leaves zone 3', patches: ['        g_dive_warden = true;\n', ''] },
    { name: 'a clock that ignores the par', patches: ['let under: i64 = TW_PAR_SECS - secs;', 'let under: i64 = TW_PAR_SECS;'] },
  ]);
};
