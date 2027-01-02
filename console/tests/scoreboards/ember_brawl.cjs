'use strict';
// Global Scoreboard on EMBER BRAWL (console/carts/ember_brawl/board.ember): two boards, "main" for the WARM ladder and "wild" for the WILD one.
//   The number: 100000 for every fight won and the points of those fights, as on the card (fresh guards count ten a fight at most). A lost try halves the
//   points that go on; the number is the one of the last fight won, so what is lost later never lowers it. A ladder is sent once: when the king falls, when
//   it is left, or when a new one is begun over it. SELECT on the title opens the list, and the name while a ladder waits to be sent.
// Here the fights are decided by the test (the fight itself has its own test), everything round them is the game's, by buttons. The numbers themselves are
// checked against whole climbs of bots in pars/pin.cjs. Every check has controls: a game with one line changed must fail it.
const path = require('path');
const { loadFont, readLine } = require('./best_stays.cjs');
const R = 2, U = 4, D = 8, A = 16, B = 32, START = 64, SELECT = 128;
const M_TITLE = 0, M_PICK = 1, M_NEXT = 2, M_FIGHT = 3, M_POINTS = 4, M_WHY = 5, M_ENDING = 6;
const FIELDS = { mode: 'g_mode', age: 'g_age', anim: 'g_anim', step: 'g_step', heat: 'g_heat', score: 'g_score', sel: 'g_sel', ask: 'g_ask', asel: 'g_asel', top: 'g_btop', tries: 'g_btry', sum: 'sbx_sum', n: 'sbx_n', fs: 'g_fs' };

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  const src = H.readCart(root, 'ember_brawl'), font = loadFont(root);
  const noReq = (c) => c.takeRequest().type === 0;
  // The n-th fight of the run is won where wins[n] is 1 and lost where it is 0, with fresh[n] fresh guards: decided at the third tick after FIGHT!, in one round. sbx_sum:
  // what the card of the last fight won is worth, every row of it. saves: what stands in the save when the console is switched on.
  function load(s0, o) {
    const wins = o.wins || [1, 1, 1, 1, 1], fresh = o.fresh || wins.map(() => 2), n = wins.length;
    const extra = 'global sbx_n: i64 = 0;\nglobal sbx_sum: i64 = 0;\nconst SBX_W: i64[' + n + '] = [' + wins.join(', ') + '];\nconst SBX_F: i64[' + n + '] = [' + fresh.join(', ') + '];\n';
    const inject = 'g_nodraw = 1; if (g_mode == M_FIGHT && g_fs == FS_PLAY && g_ft == 3 && g_pause == 0 && sbx_n < ' + n + ') { let w: i64 = SBX_W[sbx_n]; g_fresh = SBX_F[sbx_n]; sbx_n += 1; g_rw[w == 1 ? 0 : 1] = 1; g_hp[w == 1 ? 1 : 0] = 0; } ' +
      'if (g_mode == M_POINTS) { sbx_sum = pt_v[0] + pt_v[1] + pt_v[2] + pt_v[3] + pt_v[4]; }';
    return H.loadCart(M, { src: s0, online: o.online !== false, seed: o.seed || 9, slug: 'ember_brawl', fields: FIELDS, extra, inject, saves: o.saves || [] });
  }
  const until = (c, want, mask, max) => { let s = c.tick(0); for (let i = 0; i < (max || 1500) && s.mode !== want; i++) s = c.tick(typeof mask === 'function' ? mask(s, i) : (i % 12 === 5 ? mask : 0)); if (s.mode !== want) throw new Error('screen ' + want + ' was not reached (' + s.mode + ')'); return s; };
  // a save with its magic and checksum; the first question was asked (slot 2, bit 1)
  const block = (over) => { const v = new Array(25).fill(0); v[0] = 0x45424C; v[1] = 1; v[2] = 2; Object.assign(v, over || {}); let h = 4421n; for (let i = 0; i < 24; i++) h = ((h ^ BigInt(v[i] & 0x7fffffff)) * 16777619n) & 0x7fffffffn; v[24] = Number(h); return v.map((x, i) => [i, x]); };
  const fromTitle = (c) => { until(c, M_PICK, A); return until(c, M_NEXT, A); };
  const points = (log) => { let p = 0; for (const x of log) p = x.won ? p + x.sum : Math.trunc(p / 2); return p; };
  // plays from the card NEXT: until the fights in `wins` are decided; a lost one is tried again except the last. Returns the log of what the cards said
  function playOn(c, wins) {
    const log = []; let s;
    for (let i = 0; i < wins.length; i++) {
      s = until(c, M_FIGHT, A);
      s = until(c, wins[i] ? M_POINTS : M_WHY, 0, 900);
      s = c.tick(0);
      log.push({ won: wins[i] === 1, sum: s.sum, top: s.top, step: s.step, score: s.score });
      if (i < wins.length - 1) { if (wins[i]) s = until(c, M_NEXT, A); }
    }
    return { log, s };
  }

  // (a) the title: SELECT opens the list of the ladder that is chosen, the game stands still under it, A starts nothing, B closes; offline nothing of it is there
  function chkTitle(s0, say) {
    for (const wild of [0, 1]) {
      const c = load(s0, { saves: block({ 2: 2 | wild | (wild << 4) }) });
      let s = c.run(4, 0);
      s = c.tick(SELECT);
      say(s.lb.open && !s.lb.runMode && s.mode === M_TITLE, 'online, SELECT opens the list');
      const r = c.takeRequest();
      say(r.type === 1 && r.board === (wild ? 'wild' : 'main'), 'it asks for the board of the ' + (wild ? 'WILD' : 'WARM') + ' ladder (' + r.board + ')');
      c.setStatus(2);
      const age = s.age;
      s = c.run(12, 0);
      say(s.age === age, 'the title stands still under the list');
      s = c.tick(A); s = c.tick(0);
      say(s.lb.open && s.mode === M_TITLE && noReq(c), 'A on the list starts nothing and sends nothing');
      s = c.tick(R);
      say(s.lb.board === 1 - wild && c.takeRequest().board === (wild ? 'main' : 'wild'), 'RIGHT shows the other ladder');
      c.setStatus(2); c.tick(0); s = c.tick(B); s = c.run(2, 0);
      say(!s.lb.open && s.mode === M_TITLE && s.age > age, 'B closes it and the title goes on');
    }
    const off = load(s0, { online: false, saves: block() });
    let s = off.run(4, 0); s = off.tick(SELECT);
    say(!s.lb.open && noReq(off), 'offline, SELECT does nothing');
    const foot = (online) => { const c = load(s0, { online, saves: block() }); c.run(100, 0); const a = H.rectHash(c.fb(), 0, 135, 160, 9); c.run(100, 0); return [a, H.rectHash(c.fb(), 0, 135, 160, 9)]; };
    const fo = foot(true), ff = foot(false);
    say(fo[0] === ff[0] && fo[1] !== ff[1] && ff[0] === ff[1], 'the foot of the title names SELECT every other moment online, never offline');
  }
  H.verify(check, 'ember_brawl title: SELECT opens the list of the chosen ladder, offline nothing', chkTitle, src, [
    { name: 'SELECT without looking at the connection', patches: ['if (!btnp(7) || !eb_board_on()) { return false; }', 'if (!btnp(7)) { return false; }'] },
    { name: 'the game going on under the list', patches: ['if (lb_ui_tick()) { lb_ui_draw(); } return; }        // the game stands still under the scoreboard\n', 'if (lb_ui_tick()) { lb_ui_draw(); } }\n'] },
    { name: 'the WILD list for nobody', patches: ['lb_ui_open_browse(g_heat);', 'lb_ui_open_browse(0);'] },
    { name: 'no word at the foot', patches: ['if (eb_board_on() && (g_age / 150) % 2 == 1)', 'if (false)'] },
  ]);

  // (b) the king falls: five fights, one try lost on the way. The number is sent once, to the board of the ladder, from the ending
  function chkKing(s0, say) {
    for (const wild of [0, 1]) {
      const wins = [1, 1, 0, 1, 1, 1], c = load(s0, { wins, saves: block({ 2: 2 | wild | (wild << 4) }) });
      c.run(3, 0); fromTitle(c);
      const { log, s: s1 } = playOn(c, wins);
      say(log.filter((x) => x.won).every((x) => x.sum > 0) && s1.mode === M_POINTS, 'five fights won, one lost');
      say(noReq(c) && !s1.lb.open, 'nothing was asked for on the way');
      const want = 500000 + points(log);
      say(s1.score === want % 100000, 'the score on the card is the points of the number (' + s1.score + ', ' + want + ')');
      say(s1.lb.runOpen && s1.lb.runScore === want && s1.lb.runBoard === wild, 'the number is ' + want + ' on board ' + wild + ' (' + s1.lb.runScore + ', ' + s1.lb.runBoard + ')');
      let s = until(c, M_ENDING, A);
      s = c.run(100, 0);
      say(!s.lb.open, 'the ending can be read before anything opens');
      c.run(70, 0);
      say(readLine(c.fb(), font, 2, 137, 0) === 'A: ON  SELECT: SEND YOUR SCORE', 'its foot says what SELECT does ("' + readLine(c.fb(), font, 2, 137, 0) + '")');
      s = c.tick(SELECT);
      say(s.lb.open && s.lb.runMode, 'SELECT on the ending opens the name');
      let r = c.takeRequest();
      say(r.type === 1 && r.board === (wild ? 'wild' : 'main'), 'with the list of its board');
      c.setStatus(2); c.run(30, 0);
      c.tick(A); r = c.takeRequest();
      say(r.type === 2 && r.score === want && r.board === (wild ? 'wild' : 'main') && r.tag === 'EMB', 'A sends it (' + JSON.stringify(r) + ')');
      c.setStatus(2); c.setMyRank(1); s = c.tick(0);
      for (let i = 0; i < 20; i++) s = c.tick(i % 3 === 0 ? A : 0);
      say(noReq(c) && !s.lb.runOpen, 'A again sends nothing: a ladder is sent once');
      s = c.tick(B); s = c.run(2, 0);
      s = until(c, M_TITLE, A);
      s = c.run(80, 0);
      say(!s.lb.open && noReq(c), 'back on the title nothing opens by itself');
      c.run(1, 0); s = c.tick(SELECT);
      say(s.lb.open && !s.lb.runMode, 'and SELECT shows the list again');
      c.takeRequest(); c.setStatus(2); c.tick(B);
      say(c.saves()[58] === 5 && c.saves()[59] === 13 && c.saves()[60] === 2, 'the name is kept in the save');
    }
  }
  H.verify(check, 'ember_brawl: the king falls, the ladder is sent once to its board', chkKing, src, [
    { name: 'every fight worth nothing', patches: ['g_btop = (g_step + 1) * EB_FIGHT + sv_clampn', 'g_btop = EB_FIGHT + sv_clampn'] },
    { name: 'a lost try that keeps all points', patches: ['return (g_btop % EB_FIGHT) >> sv_clampn(g_btry, 0, 20);', 'return g_btop % EB_FIGHT;'] },
    { name: 'WILD on the board of WARM', patches: ['lb_ui_run_end_best(g_btop, g_heat, best);', 'lb_ui_run_end_best(g_btop, 0, best);'] },
    { name: 'the ending silent about SELECT', patches: ['    if (g_age > 90 && (g_age / 150) % 2 == 1) { foot', '    if (false) { foot'] },
    { name: 'no SELECT on the ending', patches: ['if (eb_board_key() || (g_age >= 240 && lb_ui_auto_tick())) { return; }', 'if (g_age >= 240 && lb_ui_auto_tick()) { return; }'] },
    { name: 'a ladder that can be sent again and again', patches: ['                    g_lb_run_open = false;\n                    g_lb_sub_wait = true;', '                    g_lb_sub_wait = true;'] },
  ]);

  // (c) the ladder is left: after a lost fight, from the pause, or for a new one. It counts as far as it came; a try lost since then takes nothing away
  function chkLeave(s0, say) {
    // two won, two lost, B on the page that says why
    const c = load(s0, { wins: [1, 1, 0, 0], saves: block() });
    c.run(3, 0); fromTitle(c);
    const { log } = playOn(c, [1, 1, 0, 0]);
    const want = 200000 + log[0].sum + log[1].sum;
    let s = until(c, M_TITLE, B);
    say(s.lb.runOpen && s.lb.runScore === want, 'left after two fights: ' + want + ', the lost tries take nothing (' + s.lb.runScore + ')');
    s = c.run(60, 0);
    say(s.lb.open && s.lb.runMode, 'a new best opens the name by itself on the title');
    c.takeRequest(); c.setStatus(2); c.run(30, 0); c.tick(A);
    say(c.takeRequest().score === want, 'and A sends it');
    c.setStatus(2); c.setMyRank(4); c.run(2, 0); c.tick(B); c.run(2, 0);
    // the next ladder, one fight, left from the pause: lower than the best, so nothing opens by itself, but SELECT offers it
    const c2 = load(s0, { wins: [1, 1], saves: block().concat([[25, 400000]]) });
    c2.run(3, 0); fromTitle(c2);
    const one = playOn(c2, [1]).log[0].sum;
    until(c2, M_FIGHT, A); c2.run(20, 0); c2.tick(START); c2.run(2, 0); c2.tick(B); c2.run(2, 0); c2.tick(D); c2.run(2, 0); c2.tick(A);
    s = c2.run(80, 0);
    say(s.mode === M_TITLE && !s.lb.open && s.lb.runOpen && s.lb.runScore === 100000 + one, 'left from the pause: ' + (100000 + one) + ' waits, nothing opens by itself (' + s.lb.runScore + ')');
    s = c2.tick(SELECT);
    say(s.lb.open && s.lb.runMode, 'SELECT on the title opens the name');
    c2.takeRequest(); c2.setStatus(2); c2.run(12, 0); c2.tick(B); c2.run(2, 0);
    until(c2, M_PICK, A); until(c2, M_NEXT, A); s = until(c2, M_FIGHT, A); s = c2.tick(0);
    say(!s.lb.runOpen && noReq(c2), 'the first fight of a new ladder closes the old one');
    // no fight won: nothing to send
    const c3 = load(s0, { wins: [0], saves: block() });
    c3.run(3, 0); fromTitle(c3); playOn(c3, [0]); s = until(c3, M_TITLE, B); s = c3.run(60, 0);
    say(!s.lb.runOpen && !s.lb.open && noReq(c3), 'a ladder without a fight won sends nothing');
    // a new ladder over the one under way: the old one is offered on the card WHO FIGHTS
    const c4 = load(s0, { wins: [1], saves: block({ 4: 3, 5: 1500, 7: 203000 + (1 << 20) }) });
    c4.run(3, 0); c4.tick(B); c4.run(2, 0); c4.tick(D); c4.run(2, 0); c4.tick(A); s = c4.run(2, 0);
    say(s.mode === M_PICK && s.lb.runOpen && s.lb.runScore === 203000, 'a ladder given up for a new one counts as far as it came (' + s.lb.runScore + ')');
    s = c4.run(60, 0);
    say(s.lb.open, 'and is offered at once');
  }
  H.verify(check, 'ember_brawl: a ladder that is left counts as far as it came', chkLeave, src, [
    { name: 'leaving without a number', patches: ['fn leave_ladder() { eb_end(); ', 'fn leave_ladder() { '] },
    { name: 'the number of now, not of the last fight won', patches: ['lb_ui_run_end_best(g_btop, g_heat, best);', 'lb_ui_run_end_best(g_step * EB_FIGHT + eb_points(), g_heat, best);'] },
    { name: 'a new ladder leaving the old one open', patches: ['fn begin_fight() {\n    lb_ui_run_begin();\n', 'fn begin_fight() {\n'] },
    { name: 'the ladder given up for a new one forgotten', patches: ['if (r == 1) { load_ladder(); leave_ladder(); new_ladder(); }', 'if (r == 1) { leave_ladder(); new_ladder(); }'] },
    { name: 'the best of this player never kept', patches: ['let best: bool = g_btop > load(EB_SAV_BEST + g_heat);', 'let best: bool = true;'] },
  ]);

  // (d) fresh guards: ten a fight count, and where the number is another than the score, the ending says so
  function chkFresh(s0, say) {
    const play = (fresh) => { const c = load(s0, { wins: [1, 1, 1, 1, 1], fresh: [fresh, 2, 2, 2, 2], saves: block({ 2: 3 }) }); c.run(3, 0); fromTitle(c); const r = playOn(c, [1, 1, 1, 1, 1]); until(c, M_ENDING, A); c.run(4, 0); return { s: r.s, line: readLine(c.fb(), font, 84, 128, 0) }; };
    const few = play(10), many = play(50);
    say(few.s.lb.runScore % 100000 === few.s.score, 'ten fresh guards: the number has the points of the score');
    say(many.s.score === few.s.score + 2000 && many.s.lb.runScore === few.s.lb.runScore, 'fifty: the score rises by 2000, the number does not (' + many.s.score + ', ' + many.s.lb.runScore + ')');
    // the ladder ended while there was no connection: when it comes back on the ending, nothing is said about a number that nobody kept
    const c = load(s0, { saves: block({ 2: 3 }) }); c.run(3, 0); fromTitle(c); M._ec_lb_set_enabled(0); playOn(c, [1, 1, 1, 1, 1]); until(c, M_ENDING, A); M._ec_lb_set_enabled(1); c.run(4, 0);
    say(!readLine(c.fb(), font, 84, 128, 0).includes('BOARD'), 'a ladder that ended without a connection has no second number');
    say(!few.line.includes('BOARD') && many.line === 'BOARD ' + many.s.lb.runScore % 100000, 'and the ending shows both ("' + many.line + '")');
  }
  H.verify(check, 'ember_brawl: at most ten fresh guards a fight count on the board', chkFresh, src, [
    { name: 'every fresh guard counting', patches: ['const EB_FRESH_MAX: i64 = 10;', 'const EB_FRESH_MAX: i64 = 1000;'] },
    { name: 'the ending silent about it', patches: ['    if ((g_lb_run_open || g_lb_sent) && p != g_score) {', '    if (false) {'] },
    { name: 'a second number where there is none', patches: ['    if ((g_lb_run_open || g_lb_sent) && p != g_score) {', '    if (p != g_score) {'] },
  ]);

  // (e) the words of the list: KING and the points, 3 WON and the points, YOUR BEST STAYS with the better number; and colour 15 (Romi's) nowhere in it
  function chkWords(s0, say) {
    const c = load(s0, { wins: [1, 1, 0], saves: block() });
    c.run(3, 0); fromTitle(c); playOn(c, [1, 1, 0]); until(c, M_TITLE, B);
    c.tick(SELECT); c.takeRequest(); c.setEntries([{ tag: 'ACE', score: 507355 }, { tag: 'EMB', score: 403210 }, { tag: 'ZED', score: 100085 }]); c.setStatus(2); c.run(12, 0);
    const line = (y, x) => readLine(c.fb(), font, x, y, c.fb()[y * 160 + x - 1]);
    say(line(57, 94) === 'KING  07355' && line(67, 94) === '4 WON 03210' && line(77, 94) === '1 WON 00085', 'the list reads ' + [57, 67, 77].map((y) => line(y, 94)).join(' / '));
    // the site's page writes them the same way, from the display that the table of boards names
    const words = (v) => require(path.join(root, 'web/console/cart_market.js')).scoreWords(v, require(path.join(root, 'tools/market/boards.json')).games.ember_brawl.main.show);
    for (const [y, v] of [[57, 507355], [67, 403210], [77, 100085]]) say(line(y, 94).replace(/ +/g, ' ') === words(v), 'the page of the site shows ' + words(v) + ' for ' + line(y, 94));
    c.tick(A); c.takeRequest(); c.setMyRank(2); c.setStatus(2); c.run(2, 0);
    say(line(28, 13) === 'YOUR BEST STAYS 4 WON 03210', 'a lower number: "' + line(28, 13) + '"');
    const fb = c.fb(); let tide = 0; for (let y = 6; y < 138; y++) for (let x = 6; x < 154; x++) if (fb[y * 160 + x] === 15) tide++;
    say(tide === 0, 'colour 15 is nowhere in the board (' + tide + ')');
    c.setEntries([{ tag: 'ACE', score: 507355 }, { tag: 'EMB', score: 150000 }]); c.run(2, 0);
    say(/^POSTED! RANK #2$/.test(line(28, 13)), 'a higher number: "' + line(28, 13) + '"');
  }
  H.verify(check, 'ember_brawl: the list says how far and how well, YOUR BEST STAYS for a lower number', chkWords, src, [
    { name: 'bare numbers', patches: ['if (v >= EB_FIGHT * 5) { text("KING  "); } else { num(v / EB_FIGHT); text(" WON "); }\n    numz(v % EB_FIGHT, 5);', 'num(v);'] },
    { name: 'the lowest number as the best', patches: ['\nconst LB_LOW: bool = false;', '\nconst LB_LOW: bool = true;'] },
    { name: 'colour 15 in the board', patches: ['lb_c(14); rectb(11, 24, 138, 12);', 'lb_c(15); rectb(11, 24, 138, 12);'] },
  ]);

  // (f) the console is switched off at every moment something reaches the save: the ladder goes on with its steps, and its number is never higher than the one of the
  // ladder that was not broken off. A write that fails is the same: the save is the one from before
  function chkKilled(s0, say) {
    const wins = [1, 1, 0, 1, 0, 1, 1], c = load(s0, { wins, saves: block() });
    const shots = []; let last = JSON.stringify(c.saves());
    let honest = 0;                                     // the number of the last fight won, as it stands in the game
    const tick0 = c.tick;
    c.tick = (m) => { const s = tick0(m); if (s.top > 0) honest = s.top; const now = c.saves(), j = JSON.stringify(now); if (j !== last) { last = j; shots.push({ save: now, top: s.top, step: s.step, mode: s.mode, tries: s.tries, pts: Math.trunc((s.top % 100000) / 2 ** s.tries) }); } return s; };
    c.run = (n, mask) => { let s = null; for (let i = 0; i < n; i++) s = c.tick(mask || 0); return s; };
    c.run(3, 0); fromTitle(c); const { log } = playOn(c, wins);
    say(shots.length >= 12, 'the ladder reached the store ' + shots.length + ' times');
    let bad = '', on = 0;
    for (const x of shots) {
      if ((x.save[4] & 7) === 0) continue;              // no ladder under way in this save
      const d = load(s0, { wins: [1], saves: x.save.map((v, i) => [i, v]) });
      d.run(3, 0); let s = until(d, M_NEXT, A); on++;
      const was = s.top, pts = Math.trunc((was % 100000) / 2 ** s.tries);
      if (s.step !== (x.save[4] & 7) - 1 || was !== x.top && !(x.top === 0 && was === 0)) bad = bad || 'step ' + s.step + ' number ' + was + ' after the save of step ' + x.step + ' with ' + x.top;
      if (pts > x.pts) bad = bad || 'the points that go on grew from ' + x.pts + ' to ' + pts;
      if (x.mode === M_FIGHT && x.pts > 1 && pts >= x.pts) bad = bad || 'a fight broken off costs nothing (' + x.pts + ', ' + pts + ')';
    }
    say(on >= 9 && bad === '', on + ' restarts: the same step, the number of the last fight won, a fight broken off is a lost try (' + bad + ')');
    say(honest === 0 || log.length === wins.length, 'the ladder was played to its end');
    // a ladder of an older version has no number in its save: its score is taken
    const o = load(s0, { wins: [0], saves: block({ 4: 4, 5: 2345 }) });
    o.run(3, 0); let s = until(o, M_NEXT, A);
    say(s.top === 302345 && s.score === 2345, 'a ladder begun before the board came goes on with its score (' + s.top + ')');
    // one that an older version played on after this one (its slot 7 is from before): never more than the score
    const p = load(s0, { wins: [0], saves: block({ 4: 4, 5: 100, 7: 309000 }) });
    p.run(3, 0); s = until(p, M_NEXT, A);
    say(s.top === 300100, 'and a number that does not fit the score gives way to it (' + s.top + ')');
  }
  H.verify(check, 'ember_brawl: switched off at every save, the ladder goes on and its number never grows', chkKilled, src, [
    { name: 'a fight broken off that costs nothing', patches: ['save_ladder(g_score / 2, 1);', 'save_ladder(g_score / 2, 0);'] },
    { name: 'the number not saved', patches: ['g_sv[7] = eb_code(lost); sv_setbit', 'sv_setbit'] },
    { name: 'a number taken as it stands', patches: ['if (g_btop / EB_FIGHT != g_step || eb_points() > g_score) {', 'if (false) {'] },
  ]);

  // (g) the connection is gone in the middle, or an answer never comes: the game goes on, and a failed post can be sent again
  function chkNet(s0, say) {
    const c = load(s0, { wins: [1, 0], saves: block() });
    c.run(3, 0); fromTitle(c); playOn(c, [1, 0]); until(c, M_TITLE, B);
    let s = c.tick(SELECT); c.takeRequest(); c.setStatus(1);                         // the list never comes
    s = c.run(40, 0); s = c.tick(B); s = c.run(2, 0);
    say(!s.lb.open && s.mode === M_TITLE, 'B closes the board while it waits for the answer');
    c.setStatus(3); s = c.tick(SELECT); c.takeRequest(); c.setStatus(2); c.run(12, 0); c.tick(A);
    say(c.takeRequest().type === 2, 'the number is sent');
    c.setStatus(3); s = c.run(2, 0);
    say(s.lb.failed && s.lb.runOpen, 'the post failed: it may be sent again');
    c.tick(A); const r = c.takeRequest();
    say(r.type === 2, 'A sends it again');
    M._ec_lb_set_enabled(0); s = c.run(3, 0); s = c.tick(B); s = c.run(2, 0);
    say(!s.lb.open && s.mode === M_TITLE, 'the connection goes: the board closes as before');
    s = until(c, M_PICK, A);
    say(s.mode === M_PICK, 'and the game can be played');
  }
  H.verify(check, 'ember_brawl: no answer, a failed post, no connection: nothing stops the game', chkNet, src, [
    { name: 'the board that stays open', patches: ['    if (btnp(5) && (!g_lb_auto_opened || g_lb_t > 24)) {\n        lb_ui_close();', '    if (btnp(5) && lb_status() == 2) {\n        lb_ui_close();'] },
  ]);

  // (h) with the local server behind it: a fight more beats any points, a worse ladder changes nothing
  const LB = require(path.join(root, 'tools/market/leaderboards.cjs'));
  function chkServer(s0, say) {
    const store = LB.createLeaderboardStore({ rateLimitIpMax: 0, rateLimitTagMax: 0 }), slug = 'ember_brawl';
    store.submitScore('198.18.0.2', slug, { tag: 'ACE', board: 'main', score: 102900 }); store.submitScore('198.18.0.2', slug, { tag: 'ZED', board: 'main', score: 100100 });
    const c = load(s0, { wins: [1, 1, 0, 1, 0], saves: block() }), words = [];
    for (const wins of [[1, 1, 0], [1, 0]]) {
      c.run(3, 0); fromTitle(c); playOn(c, wins); until(c, M_TITLE, B); let s = c.run(50, 0); if (!s.lb.open) s = c.tick(SELECT);
      if (!s.lb.open) throw new Error('the board did not open');
      H.serve(c, store, slug); c.run(30, 0); c.tick(A); const r = H.serve(c, store, slug); c.run(3, 0);
      words.push([r.status, r.score, readLine(c.fb(), font, 13, 28, c.fb()[28 * 160 + 12])]);
      c.tick(B); c.run(3, 0);
    }
    say(words[0][0] === 200 && words[0][2] === 'POSTED! RANK #1', 'two fights won stand before one fight with many points (' + words[0] + ')');
    say(words[1][0] === 200 && words[1][1] < 200000 && words[1][2] === 'YOUR BEST STAYS 2 WON ' + String(words[0][1] % 100000).padStart(5, '0'), 'a worse ladder: ' + words[1]);
    say(store.getEntries(slug, 'main', 20).map((e) => e.tag).join() === 'EMB,ACE,ZED' && store.getEntries(slug, 'main', 20)[0].score === words[0][1], 'the better one stands on the board');
  }
  H.verify(check, 'ember_brawl with the local server: the best ladder of a name stands', chkServer, src, [
    { name: 'points without the fights', patches: ['lb_ui_run_end_best(g_btop, g_heat, best);', 'lb_ui_run_end_best(g_btop % EB_FIGHT, g_heat, best);'] },
  ]);

  require('./pars/pin.cjs').brawl(Object.assign({ src }, ctx));
};
