'use strict';
// Global Scoreboard on WILDFIRE KARTS (console/carts/wildfire_karts/board.ember): six boards of times, the lowest first: "main" and "wild" for the whole cup,
// "track1" to "track4" for ONE RACE on each track. The value is the time on the clock in ticks.
//   One race sends its own time from its result; a race of a cup sends nothing; the cup sends the four times together, with every tick of a race that was broken
//   off, from the podium on. A race that LAST CALL ended has no time, and its cup none either, also after a restart.
//   The time is honest: nothing moves a kart back over the line, past the walls or further in a tick than the table of boards allows; the clock stands only where the
//   karts stand; a console switched off in a race of a cup never gives ticks back.
// Here the test ends the races (the driving has its own test), everything round them is the game's, by buttons. Every check has controls: a game with one line
// changed must fail it.
const path = require('path');
const { loadFont, readLine } = require('./best_stays.cjs');
const Bot = require('./pars/karts_bot.cjs');
const L = 1, R = 2, D = 8, A = 16, B = 32, START = 64, SELECT = 128;
const M_TITLE = 0, M_DRIVER = 1, M_NEXT = 2, M_RACE = 3, M_RESULT = 4, M_CUP = 6, M_PODIUM = 7, M_WHY = 8;
const RS_RUN = 1, RS_PAUSE = 3;
const BOARDS = ['main', 'wild', 'track1', 'track2', 'track3', 'track4'];
const FIELDS = { mode: 'g_mode', show: 'g_show', gt: 'g_t', sel: 'g_sel', heat: 'g_heat', trk: 'g_trk', race: 'g_cup_race', rs: 'g_rs', t: 'g_race_t', me: 'g_me', x: 'g_k[g_pk].x', z: 'g_k[g_pk].z', lap: 'g_k[g_pk].lap', fin: 'g_k[g_pk].fin',
  ctime: 'g_ctime[g_me]', stime: 'g_s_time', carry: 'g_carry', others: 'sbx_others()', len: 'g_len', fl: 'g_sv[36 + g_trk]' };

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  const src = H.readCart(root, 'wildfire_karts'), font = loadFont(root);
  const T = require(path.join(root, 'tools/market/board_table.cjs'));
  const noReq = (c) => c.takeRequest().type === 0;
  // times[n]: the n-th race of the run is over at that tick (the player crosses the line); 0: LAST CALL ends it at once, below 0: at that tick, with a
  // best lap of 2300. free: the races run as they are
  function load(s0, o) {
    const times = o.times || [4500], n = times.length;
    const extra = 'global sbx_n: i64 = 0;\nconst SBX_T: i64[' + n + '] = [' + times.join(', ') + '];\nfn sbx_others() -> i64 { let mut h: i64 = 0; for (let mut i: i64 = 0; i < 8; i += 1) { h = (h * 31 + g_k[i].z + g_k[i].x * 7) & 0xFFFFFFF; } return h; }\n';
    const inject = o.free ? 'g_fast = 1; if (g_mode == M_RACE && g_rs == RS_LAMPS && g_pre < 170) { g_pre = 170; }' :
      'g_fast = 1; if (g_mode == M_RACE && g_rs == RS_LAMPS && g_pre < 170) { g_pre = 170; } if (g_mode == M_RACE && g_rs == RS_FINISH && g_fin_t < 149) { g_fin_t = 149; } ' +
      'if (g_mode == M_RACE && g_rs == RS_RUN && g_race_t == 5 && sbx_n < ' + n + ') { if (SBX_T[sbx_n] <= 0) { for (let mut q: i64 = 0; q < 8; q += 1) { if (q != g_pk) { g_k[q].fin = 1 + q; } } g_nfin = 7; g_count = 1199; if (SBX_T[sbx_n] < 0) { g_race_t = 0 - SBX_T[sbx_n] - 1; g_lap_best = 2300; } } else { g_race_t = SBX_T[sbx_n] - 1; g_k[g_pk].lap = LAPS - 1; g_k[g_pk].z = g_len * 256 - 1; g_k[g_pk].spd = 3000; } sbx_n += 1; }';
    return H.loadCart(M, { src: s0, online: o.online !== false, seed: o.seed || 9, slug: 'wildfire_karts', fields: FIELDS, extra, inject, saves: o.saves || Bot.openSave() });
  }
  const until = (c, want, mask, max) => { let s = c.tick(0); for (let i = 0; i < (max || 1500) && s.mode !== want; i++) s = c.tick(typeof mask === 'function' ? mask(s, i) : (i % 12 === 5 ? mask : 0)); if (s.mode !== want) throw new Error('screen ' + want + ' was not reached (' + s.mode + ')'); return s; };
  const tap = (c, m) => { c.tick(m); return c.run(3, 0); };
  // from the title to the card of one race on track t, or to the card of the first race of a cup
  function oneRace(c, t) { c.run(3, 0); tap(c, D); until(c, M_NEXT, A); let s = c.run(2, 0); for (let i = 0; i < t; i++) s = tap(c, R); return s; }
  function cup(c, wild) { c.run(3, 0); if (wild) tap(c, R); return until(c, M_NEXT, A); }
  // drives the races of a cup from the card of the next one on, up to the podium. Returns the last tick
  function cupOn(c, say) { let s = null; for (let i = 0; i < 4; i++) { s = until(c, M_RESULT, A); s = c.run(60, 0); s = c.tick(SELECT); s = c.run(2, 0); say(!s.lb.open && noReq(c), 'the result of a race of the cup offers no board'); if (i < 3) say(!s.lb.runOpen, 'and its time waits for none'); s = until(c, M_CUP, A); if (s.race >= 3) break; until(c, M_NEXT, A); } return until(c, M_PODIUM, A); }

  // (a) the title: SELECT opens the list of the cup that is chosen, or of the tracks on ONE RACE; LEFT and RIGHT go round the six; offline nothing of it is there
  function chkTitle(s0, say) {
    for (const wild of [0, 1]) {
      const c = load(s0, {});
      c.run(4, 0); if (wild) tap(c, R);
      let s = c.tick(SELECT), r = c.takeRequest();
      say(s.lb.open && !s.lb.runMode && r.type === 1 && r.board === (wild ? 'wild' : 'main'), 'SELECT opens the list of the ' + (wild ? 'WILD' : 'WARM') + ' cup (' + r.board + ')');
      c.setStatus(2); const g = s.gt; s = c.run(12, 0);
      say(s.gt === g, 'the title stands still under it');
      const order = [];
      for (let i = 0; i < 6; i++) { c.tick(R); order.push(c.takeRequest().board); c.setStatus(2); c.tick(0); }
      say(order.join() === BOARDS.slice(wild + 1).concat(BOARDS.slice(0, wild + 1)).join(), 'RIGHT goes round all six (' + order.join(' ') + ')');
      s = c.tick(A); s = c.run(2, 0); say(s.lb.open && s.mode === M_TITLE && noReq(c), 'A starts nothing and sends nothing');
      c.tick(B); s = c.run(3, 0); say(!s.lb.open && s.mode === M_TITLE && s.gt > g, 'B closes it');
    }
    const c = load(s0, {}); c.run(4, 0); tap(c, D); c.tick(SELECT);
    say(c.takeRequest().board === 'track1', 'on ONE RACE the list is the one of the first track');
    const n = load(s0, {}); oneRace(n, 2); let s = n.tick(SELECT);
    say(s.lb.open && n.takeRequest().board === 'track3', 'on the card of one race it is the one of the track that is shown');
    const off = load(s0, { online: false }); off.run(4, 0); s = off.tick(SELECT);
    say(!s.lb.open && noReq(off), 'offline, SELECT does nothing');
    const foot = (online) => { const k = load(s0, { online }); k.run(100, 0); const a = H.rectHash(k.fb(), 0, 135, 160, 9); k.run(100, 0); return [a, H.rectHash(k.fb(), 0, 135, 160, 9)]; };
    const fo = foot(true), ff = foot(false);
    say(fo[0] === ff[0] && fo[1] !== ff[1] && ff[0] === ff[1], 'the foot of the title names SELECT every other moment online, never offline');
  }
  H.verify(check, 'wildfire_karts title: SELECT opens the lists, six of them, offline nothing', chkTitle, src, [
    { name: 'SELECT without looking at the connection', patches: ['if (!btnp(7) || !bd_on()) { return false; }', 'if (!btnp(7)) { return false; }'] },
    { name: 'the title going on under the list', patches: ['if (lb_ui_tick()) { lb_ui_draw(); } return; }        // the game stands still under the scoreboard\n', 'if (lb_ui_tick()) { lb_ui_draw(); } }\n'] },
    { name: 'a track on the board of another', patches: ['if (i == 4) { return lb_board("track3"); }', 'if (i == 4) { return lb_board("track2"); }'] },
    { name: 'always the list of the WARM cup', patches: ['bd_key(g_sel == 1 ? BD_TRACK : g_heat)', 'bd_key(0)'] },
  ]);

  // (b) one race: its time goes to the board of its track, once, from the result; the next race closes it
  function chkRace(s0, say) {
    for (const [trk, ticks] of [[0, 4444], [3, 5821]]) {
      const c = load(s0, { times: [ticks, 4300] }); oneRace(c, trk);
      let s = until(c, M_RESULT, A); s = c.tick(0);
      say(s.stime === ticks && s.lb.runOpen && s.lb.runScore === ticks && s.lb.runBoard === 2 + trk, 'track ' + (trk + 1) + ': ' + ticks + ' ticks wait for its board (' + s.stime + ', ' + s.lb.runScore + ', ' + s.lb.runBoard + ')');
      s = c.run(110, 0);
      say(s.lb.open && s.lb.runMode, 'a new best opens the name when the rows are in');
      let r = c.takeRequest(); say(r.type === 1 && r.board === BOARDS[2 + trk], 'with the list of the track');
      c.setStatus(2); c.run(30, 0); c.tick(A); r = c.takeRequest();
      say(r.type === 2 && r.board === BOARDS[2 + trk] && r.score === ticks && r.tag === 'EMB', 'A sends the time (' + JSON.stringify(r) + ')');
      c.setStatus(2); c.setMyRank(1); for (let i = 0; i < 20; i++) s = c.tick(i % 3 === 0 ? A : 0);
      say(noReq(c) && !s.lb.runOpen, 'once');
      c.tick(B); c.run(2, 0); s = until(c, M_TITLE, A); s = c.run(80, 0);
      say(!s.lb.open && noReq(c), 'on the title nothing opens by itself');
    }
    // not a new best: nothing opens by itself, SELECT on the result and later on the title offers it, the next race closes it
    const c = load(s0, { times: [4600, 4500], saves: Bot.openSave({ 28: 4400, 32: 1400 }) }); oneRace(c, 0);
    let s = until(c, M_RESULT, A); s = c.run(120, 0);
    say(!s.lb.open && s.lb.runOpen, 'a slower time waits, nothing opens by itself');
    s = c.tick(SELECT); say(s.lb.open && s.lb.runMode, 'SELECT on the result opens the name');
    c.takeRequest(); c.setStatus(2); c.run(12, 0); c.tick(B); c.run(2, 0);
    until(c, M_TITLE, A); c.run(3, 0); s = c.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runScore === 4600, 'and so does SELECT on the title');
    c.takeRequest(); c.setStatus(2); c.run(12, 0); c.tick(B); c.run(2, 0);
    until(c, M_NEXT, A); until(c, M_RACE, A); s = c.tick(0);
    say(!s.lb.runOpen && noReq(c), 'the next race closes it');
    const off = load(s0, { online: false, times: [4444] }); oneRace(off, 0); until(off, M_RESULT, A); off.run(110, 0); s = off.tick(SELECT); s = off.run(3, 0);
    say(!s.lb.open && !s.lb.runOpen && noReq(off), 'offline the result is as it was');
  }
  H.verify(check, 'wildfire_karts: one race sends its time to the board of its track, once', chkRace, src, [
    { name: 'no time handed on', patches: ['    bd_race(g_s_time, best);\n', ''] },
    { name: 'every track on the first board', patches: ['lb_ui_run_end_best(ticks, BD_TRACK + g_trk, best);', 'lb_ui_run_end_best(ticks, BD_TRACK, best);'] },
    { name: 'the next race leaving the old time open', patches: ['    lb_ui_run_begin(); g_lastcall = false;\n', '    g_lastcall = false;\n'] },
    { name: 'every time a new best', patches: ['lb_ui_run_end_best(ticks, BD_TRACK + g_trk, best);', 'lb_ui_run_end_best(ticks, BD_TRACK + g_trk, true);'] },
  ]);

  // (c) the cup: its races send nothing, the podium sends the four times together to the board of its heat
  function chkCup(s0, say) {
    for (const wild of [0, 1]) {
      const times = [4500, 5600, 5400, 6001], sum = times.reduce((a, b) => a + b, 0), c = load(s0, { times });
      cup(c, wild); let s = cupOn(c, say); s = c.tick(0);
      say(s.ctime === sum && s.lb.runOpen && s.lb.runScore === sum && s.lb.runBoard === wild, 'the cup took ' + sum + ' ticks, they wait for its board (' + s.ctime + ', ' + s.lb.runScore + ', ' + s.lb.runBoard + ')');
      s = c.tick(SELECT); say(s.lb.open && s.lb.runMode, 'SELECT on the podium opens the name');
      c.takeRequest(); c.setStatus(2); c.run(30, 0); c.tick(A); const r = c.takeRequest();
      say(r.type === 2 && r.board === BOARDS[wild] && r.score === sum, 'A sends it (' + JSON.stringify(r) + ')');
      c.setStatus(2); c.setMyRank(2); c.run(3, 0); c.tick(B); c.run(3, 0); s = until(c, M_WHY, A); s = c.run(3, 0); s = c.tick(SELECT);
      say(s.lb.open && !s.lb.runOpen, 'on the page that says why SELECT shows the list');
      c.takeRequest(); c.setStatus(2); c.run(30, 0); c.tick(A); say(noReq(c), 'and the cup is not sent again');
    }
  }
  H.verify(check, 'wildfire_karts: the cup sends its whole time once, its races nothing', chkCup, src, [
    { name: 'the races of a cup on the boards of the tracks', patches: ['if (g_cup || g_lastcall || ticks >= SV_TIME || !bd_on()) { return; }', 'if (g_lastcall || ticks >= SV_TIME || !bd_on()) { return; }'] },
    { name: 'the cup never handed on', patches: ['    bd_cup(g_ctime[g_me], best);\n', ''] },
    { name: 'WILD on the board of WARM', patches: ['lb_ui_run_end_best(ticks, g_heat, best);', 'lb_ui_run_end_best(ticks, 0, best);'] },
  ]);

  // (d) LAST CALL: a race that was not finished has no time; neither has its cup, also when the console was switched off in between, nor a cup begun before the
  // board came. The next cup counts again
  function chkLast(s0, say) {
    const c = load(s0, { times: [0] }); oneRace(c, 1);
    let s = until(c, M_RESULT, A); s = c.run(110, 0);
    say(s.stime > 0 && !s.lb.runOpen && !s.lb.open, 'one race ended by LAST CALL: no time to send (the table says ' + s.stime + ')');
    s = c.tick(SELECT); say(s.lb.open && !s.lb.runMode, 'SELECT shows the list only');
    const d = load(s0, { times: [4500, 0, 5400, 6000] }); cup(d, 0);
    until(d, M_RESULT, A); until(d, M_CUP, A); until(d, M_NEXT, A); until(d, M_RESULT, A); until(d, M_CUP, A); until(d, M_NEXT, A);
    const keep = d.saves().map((v, i) => [i, v]);
    s = cupOn(d, () => {}); s = d.run(200, 0);
    say(!s.lb.runOpen && !s.lb.open && noReq(d), 'a cup with such a race has no time either');
    const e = load(s0, { times: [5400, 6000], saves: keep }); e.run(3, 0); until(e, M_NEXT, A); s = cupOn(e, () => {}); s = e.run(200, 0);
    say(s.race === 3 && !s.lb.runOpen && !s.lb.open, 'nor after the console was switched off before its third race');
    const old = load(s0, { times: [4500, 5500, 5400, 6000], saves: Bot.openSave({ 5: 1 }) }); old.run(3, 0); until(old, M_NEXT, A); s = cupOn(old, () => {}); s = old.run(200, 0);
    say(!s.lb.runOpen, 'nor a cup that was begun before the board came');
    const again = load(s0, { times: [4500, 5500, 5400, 6000], saves: old.saves().map((v, i) => [i, v]) }); cup(again, 0); s = cupOn(again, () => {}); s = again.tick(0);
    say(s.lb.runOpen, 'the next cup counts');
  }
  H.verify(check, 'wildfire_karts: a race that LAST CALL ended has no time, nor has its cup', chkLast, src, [
    { name: 'LAST CALL as a finish', patches: ['g_nfin += 1; g_lastcall = true; }', 'g_nfin += 1; }'] },
    { name: 'the cup that forgets it', patches: ['if (g_cup && g_lastcall) { sv_setbit(BIT_CUP_CALLED); }', ''] },
    { name: 'the save that forgets it', patches: ['g_sv[4] = g_sv[4] & 0x7FFFF;', 'g_sv[4] = g_sv[4] & 0x7BFFF;'] },
  ]);

  // (d2) the records: a race that LAST CALL ended is no best race and its cup no best cup, though the track is open afterwards and its laps count. What an older game
  // saved as a best race after LAST CALL goes when it is loaded: a race is its three laps, so one under three best laps was never finished. A real one never goes
  const rec = (c) => c.saves();
  function chkRecords(s0, say) {
    const none = { 28: 0, 29: 0, 30: 0, 31: 0, 32: 0, 33: 0, 34: 0, 35: 0 };
    const a = load(s0, { times: [-6700], saves: Bot.openSave(none) }); oneRace(a, 0); until(a, M_RESULT, A); let v = rec(a);
    say(v[28] === 0 && v[32] === 2300, 'one race ended by LAST CALL leaves no best race, but its best lap (' + v[28] + ', ' + v[32] + ')');
    say(v[36] === 0, 'and no flame, though it was never in the grass (' + v[36] + ')');
    until(a, M_TITLE, A); a.run(3, 0); tap(a, D); let s = until(a, 10, A); a.run(3, 0);
    const line = (x, y) => readLine(a.fb(), font, x, y, 0).split('  ')[0];          // (the flames stand in the same row)
    say(line(56, 29) === '-:--.-' && line(92, 29) === '0:38.3' && line(56, 51) === 'NOT DRIVEN YET', 'RECORDS: "' + line(56, 29) + '" with the lap ' + line(92, 29) + ', and "' + line(56, 51) + '" for the next track');
    const b = load(s0, { times: [4500, -7000, 5400, 6000], saves: Bot.openSave(none) }); cup(b, 0); s = cupOn(b, () => {}); v = rec(b);
    say(v[28] === 4500 && v[29] === 0 && v[30] === 5400 && v[40] === 0 && v[42] >= 1, 'a cup with such a race: the finished races are records, that one is none, nor is the cup; its place is (' + [v[28], v[29], v[30], v[40], v[42]] + ')');
    say((v[36] & 4) === 4 && v[37] === 0, 'a race without grass that crossed the line has the CLEAN flame, the one LAST CALL ended has none (' + v[36] + ', ' + v[37] + ')');
    const c = load(s0, { times: [-4300], saves: Bot.openSave({ 28: 4400, 32: 1400 }) }); oneRace(c, 0); until(c, M_RESULT, A);
    say(rec(c)[28] === 4400, 'a best race that is there stays (' + rec(c)[28] + ')');
    // saves of the game before: [best race, best lap, what is left] of the last track, which opens by having been driven
    for (const [race, lap, left] of [[6700, 2300, 0], [6700, 0, 0], [6899, 2300, 0], [6900, 2300, 6900], [4398, 1440, 4398], [99999, 33333, 99999]]) {
      const o = load(s0, { saves: Bot.openSave({ 31: race, 35: lap, 39: 4 }) }); s = oneRace(o, 3);
      say(s.fl === (lap ? 4 : 0), 'and its CLEAN flame ' + (lap ? 'stays: laps were driven, nobody can say how' : 'goes: not one lap was ever driven') + ' (' + s.fl + ')');
      o.run(40, 0); const shown = readLine(o.fb(), font, 116, 72, 0), want = left ? Math.floor(left / 3600) + ':' + String(Math.floor(left / 60) % 60).padStart(2, '0') + '.' + Math.floor((left % 60) / 6) : '-:--.-';
      say(s.trk === 3 && shown === want, 'saved ' + race + ' with a best lap of ' + lap + ': YOUR BEST ' + shown + ', and the track is open (' + (s.trk + 1) + ')');
    }
    // and its best cup: [the four races], [the four laps], cup, what is left
    for (const [r, l, t, left] of [[[4500, 5600, 5400, 6000], [1450, 1800, 1750, 1950], 21500, 21500], [[4500, 5600, 5400, 7000], [1450, 1800, 1750, 2400], 22500, 0], [[4500, 5600, 5400, 7000], [1450, 1800, 1750, 2400], 22700, 22700], [[4500, 5600, 5400, 7000], [1450, 1800, 1750, 0], 22500, 0], [[99998, 99998, 99998, 99998], [33332, 33332, 33332, 33332], 99999, 99999]]) {
      const o = load(s0, { saves: Bot.openSave({ 28: r[0], 29: r[1], 30: r[2], 31: r[3], 32: l[0], 33: l[1], 34: l[2], 35: l[3], 40: t, 42: 5 }) }); o.run(3, 0); tap(o, D); tap(o, D); until(o, 10, A); o.run(3, 0);
      const shown = readLine(o.fb(), font, 92, 110, 1);
      say((shown === '-:--.-') === (left === 0), 'a best cup of ' + t + ' over the races ' + r + ' with the laps ' + l + ': ' + shown);
    }
  }
  H.verify(check, 'wildfire_karts: LAST CALL is no record, and an old one goes', chkRecords, src, [
    { name: 'LAST CALL as a best race', patches: ['let best: bool = !g_lastcall && (g_sv[28', 'let best: bool = (g_sv[28'] },
    { name: 'the CLEAN flame for standing still', patches: ['if (!g_lastcall && g_s_grass < 60) { nf |= 4; }', 'if (g_s_grass < 60) { nf |= 4; }'] },
    { name: 'an old flame won without a lap', patches: ['laps = false; g_sv[36 + t] = 0; }', 'laps = false; }'] },
    { name: 'its cup as a best cup', patches: ['let best: bool = !sv_bit(BIT_CUP_CALLED) && (g_sv[40', 'let best: bool = (g_sv[40'] },
    { name: 'the old times left where they are', patches: ['    sv_clamp();\n    sv_mend();\n', '    sv_clamp();\n'] },
    { name: 'a rule that takes a real time', patches: ['g_sv[28 + t] < three)', 'g_sv[28 + t] <= three)'] },
    { name: 'a track that closes with its time', patches: ['if (g_sv[28 + t] > 0 || three > 0) { sv_setbit(BIT_DRIVEN + t); }', 'if (g_sv[28 + t] > three) { sv_setbit(BIT_DRIVEN + t); }'] },
  ]);

  // (e) the clock of a cup: a race broken off, started again or cut off by the switch costs at least its ticks. Looked at after every single tick of a race that
  // really runs, because the store may be all that is left at any of them
  function chkClock(s0, say) {
    const c = load(s0, { free: true, saves: Bot.openSave({ 28: 0, 29: 0, 30: 0, 31: 0 }) }); cup(c, 0); let s = until(c, M_RACE, A);
    let bad = '', most = 0, writes = 0, last = JSON.stringify(c.saves()), kept = null;
    for (let i = 0; i < 2900; i++) {
      s = c.tick(i % 400 < 300 ? 0 : B | R);
      if (s.rs !== RS_RUN) continue;
      const v = c.saves(), have = v[23], j = JSON.stringify(v);
      if (j !== last) { writes++; last = j; }
      if (have < s.carry + s.t) bad = bad || 'after ' + s.t + ' ticks the save holds ' + have;
      most = Math.max(most, have - s.carry - s.t);
      if (s.t === 1500) kept = v.map((x, k) => [k, x]);
    }
    say(bad === '' && s.t > 2500, 'at every tick the save holds at least the ticks that were driven (' + bad + ')');
    say(most <= 1200, 'and at most 20 seconds more (' + most + ')');
    say(writes <= 8, 'the race reached the store ' + writes + ' times in ' + s.t + ' ticks');
    // switched off at tick 1500: the cup goes on, and its time has those ticks
    const d = load(s0, { times: [4500], saves: kept }); d.run(3, 0); s = until(d, M_NEXT, A); s = until(d, M_RESULT, A); s = d.tick(0);
    say(s.stime === 4500 && s.ctime >= 4500 + 1500 && s.ctime <= 4500 + 1500 + 1200, 'switched off at tick 1500: the race is its own 4500, the cup ' + s.ctime);
    // START AGAIN after 700 ticks: to the tick
    const e = load(s0, { free: true }); cup(e, 0); until(e, M_RACE, A); s = e.tick(0); while (s.t < 700) s = e.tick(0);
    e.tick(START); e.run(2, 0); tap(e, D); const t7 = e.tick(0).t; e.tick(A); s = e.run(2, 0);
    say(s.carry === t7 && s.t === 0 && s.rs !== RS_PAUSE, 'START AGAIN takes the ' + t7 + ' ticks along (' + s.carry + ')');
    // one race: START AGAIN begins at 0, and takes nothing along
    const f = load(s0, { free: true }); oneRace(f, 0); until(f, M_RACE, A); s = f.tick(0); while (s.t < 300) s = f.tick(0);
    f.tick(START); f.run(2, 0); tap(f, D); f.tick(A); s = f.run(2, 0);
    say(s.carry === 0 && s.t === 0 && s.lap === -1, 'in one race it is a new race from the grid');
  }
  H.verify(check, 'wildfire_karts: a cup\'s clock never loses a tick, however a race ends', chkClock, src, [
    { name: 'the clock saved at the line only', patches: ['    if (g_race_t % AHEAD == 1) { carry_ahead(); }\n', ''] },
    { name: 'the clock saved as it is', patches: ['g_sv[23] = sv_time(g_carry + g_race_t + AHEAD);', 'g_sv[23] = sv_time(g_carry + g_race_t);'] },
    { name: 'START AGAIN for nothing', patches: ['if (g_cup) { g_carry = sv_time(g_carry + g_race_t);', 'if (g_cup) { g_carry = sv_time(g_carry);'] },
  ]);

  // (f) the pause: the clock stands, and so does every kart; no board opens in a race
  function chkPause(s0, say) {
    const c = load(s0, { free: true }); oneRace(c, 0); until(c, M_RACE, A); let s = c.tick(0); while (s.t < 200) s = c.tick(0);
    c.tick(START); s = c.tick(0); const t = s.t, o = s.others; say(s.rs === RS_PAUSE, 'START pauses');
    s = c.run(300, 0);
    say(s.t === t && s.others === o, 'for 300 ticks neither the clock nor a kart moves (' + (s.t - t) + ')');
    s = c.tick(SELECT); s = c.run(2, 0); say(!s.lb.open && noReq(c), 'SELECT opens nothing in the pause');
    c.tick(START); s = c.run(50, 0);
    say(s.t > t + 45 && s.others !== o, 'then both go on');
    s = c.tick(SELECT); s = c.run(2, 0); say(!s.lb.open && s.mode === M_RACE, 'nor in the race');
  }
  H.verify(check, 'wildfire_karts: in the pause the karts stand when the clock stands', chkPause, src, [
    { name: 'a pause in which the karts drive on', patches: ['    if (g_rs == RS_PAUSE) { return; }\n    race_tick();\n', '    if (g_rs == RS_PAUSE) { let t: i64 = g_race_t; race_tick(); g_race_t = t; return; }\n    race_tick();\n'] },
  ]);

  // (g) no way round the road: whatever is pressed, a kart never goes back, never leaves the walls and never gets further in a tick than the table allows,
  // so the least time of the table holds
  function chkRoad(s0, say) {
    const k = T.constantsOf(src); let back = 0, far = 0, wall = 0, most = 0, ticks = 0;
    for (const trk of [0, 3]) {
      const c = load(s0, { free: true, seed: 20 + trk }); oneRace(c, trk); let s = until(c, M_RACE, A), x = 77 + trk, mask = 0, hold = 0, was = null;
      const rn = () => { x = (Math.imul(x, 1103515245) + 12345) >>> 0; return x >>> 8; }, limit = T.kartsStep(k, trk);
      for (let i = 0; i < 1300; i++) {
        if (hold-- <= 0) { hold = 4 + rn() % 40; mask = [0, L, R, L | B, R | B, D, D | L, B][rn() % 8] | (rn() % 3 ? 0 : A); if (i < 120) mask = D; }      // the brake first: who stands must not roll back
        s = c.tick(mask); const at = s.lap * s.len * 256 + s.z;
        if (was !== null) { if (at < was) back++; if (at - was > limit) far++; most = Math.max(most, at - was); ticks++; }
        if (Math.abs(s.x) > 1700) wall++;
        was = at;
      }
    }
    say(back === 0, 'never back over the line or anywhere (' + back + ' of ' + ticks + ' ticks)');
    say(far === 0 && most > 3000, 'never further in a tick than the table of boards says (the most was ' + most + ')');
    say(wall === 0, 'never past a wall (' + wall + ')');
  }
  H.verify(check, 'wildfire_karts: no way back over the line, through a wall or ahead of the least time', chkRoad, src, [
    { name: 'a brake that drives backwards', patches: ['    if (g_k[i].spd < 0) { g_k[i].spd = 0; }\n', '    if (g_k[i].spd < 0 - 900) { g_k[i].spd = 0 - 900; }\n'] },
    { name: 'a push faster than the table knows', patches: ['const BOOST_PCT: i64 = 124;', 'const BOOST_PCT: i64 = 160;'] },
    { name: 'a road without walls', patches: ['g_k[i].x = clamp_i64(g_k[i].x + lat, 0 - WALL, WALL);', 'g_k[i].x = g_k[i].x + lat;'] },
  ]);

  // (h) the words of the list: a time as on the clock with hundredths, YOUR BEST STAYS with the lower one; no colour 15 (Romi's)
  function chkWords(s0, say) {
    const c = load(s0, { times: [4575], saves: Bot.openSave({ 28: 4400, 32: 1400 }) }); oneRace(c, 0); until(c, M_RESULT, A); c.run(60, 0);
    c.tick(SELECT); c.takeRequest(); c.setEntries([{ tag: 'ACE', score: 4321 }, { tag: 'EMB', score: 4400 }, { tag: 'ZED', score: 36061 }]); c.setStatus(2); c.run(12, 0);
    const line = (y, x) => readLine(c.fb(), font, x, y, c.fb()[y * 160 + x - 1]);
    say(line(57, 94) === '1:12.01' && line(67, 94) === '1:13.33' && line(77, 94) === '10:01.01', 'the list reads ' + [57, 67, 77].map((y) => line(y, 94)).join(' / '));
    // the site's page writes them the same way, from the display that the table of boards names
    const words = (v) => require(path.join(root, 'web/console/cart_market.js')).scoreWords(v, require(path.join(root, 'tools/market/boards.json')).games.wildfire_karts.main.show);
    for (const [y, v] of [[57, 4321], [67, 4400], [77, 36061]]) say(line(y, 94).replace(/ +/g, ' ') === words(v), 'the page of the site shows ' + words(v) + ' for ' + line(y, 94));
    say(line(41, 13).startsWith('TIME 1:16.25'), 'the name stands over the time: "' + line(41, 13) + '"');
    c.tick(A); c.takeRequest(); c.setMyRank(2); c.setStatus(2); c.run(2, 0);
    say(line(28, 13) === 'YOUR BEST STAYS 1:13.33', 'a slower time: "' + line(28, 13) + '"');
    const fb = c.fb(); let tide = 0; for (let y = 6; y < 138; y++) for (let x = 6; x < 154; x++) if (fb[y * 160 + x] === 15) tide++;
    say(tide === 0, 'colour 15 is nowhere in the board (' + tide + ')');
    c.setEntries([{ tag: 'ACE', score: 4321 }, { tag: 'EMB', score: 4575 }]); c.run(2, 0);
    say(/^POSTED! RANK #2$/.test(line(28, 13)), 'a new best: "' + line(28, 13) + '"');
  }
  H.verify(check, 'wildfire_karts: the list shows times, YOUR BEST STAYS for a slower one', chkWords, src, [
    { name: 'the highest time as the best', patches: ['\nconst LB_LOW: bool = true;', '\nconst LB_LOW: bool = false;'] },
    { name: 'bare ticks', patches: ['    num(v / 3600); text(":"); numz((v / 60) % 60, 2); text("."); numz(((v % 60) * 100) / 60, 2);', '    num(v);'] },
  ]);

  // (i) no answer, a failed post, no connection: the game goes on
  function chkNet(s0, say) {
    const c = load(s0, { times: [4444, 4300] }); oneRace(c, 0); until(c, M_RESULT, A); c.run(60, 0); c.tick(SELECT); c.takeRequest(); c.setStatus(1); let s = c.run(40, 0);
    s = c.tick(B); s = c.run(2, 0); say(!s.lb.open && s.mode === M_RESULT, 'B closes the board while it waits');
    c.setStatus(3); c.tick(SELECT); c.takeRequest(); c.setStatus(2); c.run(30, 0); c.tick(A); say(c.takeRequest().type === 2, 'the time is sent');
    c.setStatus(3); s = c.run(2, 0); say(s.lb.failed && s.lb.runOpen, 'the post failed: it may be sent again');
    c.tick(A); say(c.takeRequest().score === 4444, 'A sends it again');
    M._ec_lb_set_enabled(0); c.run(3, 0); c.tick(B); c.run(2, 0); s = until(c, M_TITLE, A); s = until(c, M_RACE, A);
    say(s.mode === M_RACE, 'the connection goes, and the next race starts as before');
  }
  H.verify(check, 'wildfire_karts: no answer, a failed post, no connection: nothing stops the game', chkNet, src, [
    { name: 'a failed post that is gone', patches: ['        g_lb_sub_wait = false;\n        g_lb_run_open = true;\n', '        g_lb_sub_wait = false;\n'] },
  ]);

  // (j) with the local server behind it: the faster time of a name stands, a slower one changes nothing, the lists are fastest first, and a time nobody can drive is refused
  const LB = require(path.join(root, 'tools/market/leaderboards.cjs'));
  function chkServer(s0, say) {
    const store = LB.createLeaderboardStore({ rateLimitIpMax: 0, rateLimitTagMax: 0 }), slug = 'wildfire_karts', words = [];
    store.submitScore('198.18.0.2', slug, { tag: 'ACE', board: 'track1', score: 4398 }); store.submitScore('198.18.0.2', slug, { tag: 'ZED', board: 'track1', score: 4801 });
    const c = load(s0, { times: [4575, 4450, 4700, 3200] });
    for (let i = 0; i < 4; i++) {
      if (i === 0) oneRace(c, 0); else until(c, M_NEXT, (s, k) => (k % 12 === 5 ? A : 0));
      until(c, M_RESULT, A); let s = c.run(48, 0); if (!s.lb.open) s = c.tick(SELECT);
      if (!s.lb.open) throw new Error('the board did not open');
      H.serve(c, store, slug); c.run(30, 0); c.tick(A); const r = H.serve(c, store, slug); c.run(3, 0);
      words.push([r.status, readLine(c.fb(), font, 13, 28, c.fb()[28 * 160 + 12])]);
      c.tick(B); c.run(3, 0); until(c, M_TITLE, A); c.run(3, 0);
    }
    say(words[0][1] === 'POSTED! RANK #2' && words[1][1] === 'POSTED! RANK #2', 'the first time and a faster one are posted (' + words[0] + ', ' + words[1] + ')');
    say(words[2][0] === 200 && words[2][1] === 'YOUR BEST STAYS 1:14.16', 'a slower one: ' + words[2]);
    say(words[3][0] === 400, 'a time below the least one is refused (' + words[3][0] + ')');
    say(store.getEntries(slug, 'track1', 20).map((e) => e.rank + e.tag + e.score).join() === '1ACE4398,2EMB4450,3ZED4801', 'the board at the end: ' + store.getEntries(slug, 'track1', 20).map((e) => e.tag + ' ' + e.score).join(', '));
  }
  H.verify(check, 'wildfire_karts with the local server: the fastest time of a name stands', chkServer, src, [
    { name: 'the time turned round (a high number for a fast race)', patches: ['lb_ui_run_end_best(ticks, BD_TRACK + g_trk, best);', 'lb_ui_run_end_best(SV_TIME - ticks, BD_TRACK + g_trk, best);'] },
  ]);

  require('./pars/pin.cjs').karts(Object.assign({ src }, ctx));
};
