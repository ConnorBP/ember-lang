'use strict';
// The pins of the measured pars (called from the specs ember_pong.cjs, tidewatch.cjs, mosskeep.cjs, ember_brawl.cjs and wildfire_karts.cjs). Two checks each:
//   1. the par is the measured one (cheap): the constant in the cart equals the par in pars.json, the par recomputed from
//      the committed per-run rows with the committed rule equals it, and the models and parameters that produced the rows
//      are the ones the bots and human.cjs export now
//   2. the recorded runs replay exactly (a few seconds): the shortest practiced win of each tier gives the same ticks
//      and scores, so a change to the game's behaviour shows up here instead of silently moving the pars
// A failure tells you to run pars/calibrate.cjs again, and that a new par rescales every score already posted.
const fs = require('fs');
const path = require('path');
const Hm = require('./human.cjs');

const REDO = (cart) => 'the par no longer matches its measurement: re-run node console/tests/scoreboards/pars/calibrate.cjs <root> <module> ' + cart +
  '; if the boards are live, a new par rescales the scores already posted: decide before committing';
const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);

function load(root, cart) {
  const f = path.join(root, 'console/tests/scoreboards/pars.json');
  const all = JSON.parse(fs.readFileSync(f, 'utf8'));
  if (!all[cart]) throw new Error('pars.json has no entry for ' + cart + ': ' + REDO(cart));
  return all[cart];
}

function pong(ctx) {
  const { root, M, H, check, src } = ctx;
  const bot = require('./pong_bot.cjs');
  const rec = load(root, 'ember_pong');
  const parText = (a) => '[' + a.join(', ') + ']';
  const fromText = parText(rec.par);

  function chkRows(s0, say) {
    const m = /^const LB_TIME_PAR_SECS: i64\[3\] = \[(\d+), (\d+), (\d+)\];/m.exec(s0);
    say(!!m && same(m.slice(1).map(Number), rec.par), 'the constant in the cart is the measured par ' + parText(rec.par) + ' (' + (m ? m[0] : 'not found') + '); ' + REDO('ember_pong'));
    say(same(Hm.parOf('ember_pong', rec.rows, rec.ruleId), rec.par), 'the par recomputed from the ' + rec.rows.length + ' committed rows with rule ' + rec.ruleId + ' is the recorded one; ' + REDO('ember_pong'));
    say(same(rec.PARAMS, JSON.parse(JSON.stringify(bot.PARAMS))) && same(rec.MODELS, JSON.parse(JSON.stringify(Hm.MODELS))), 'the recorded PARAMS and MODELS are the bot\'s and human.cjs\'s now; ' + REDO('ember_pong'));
    const capM = /^const EP_SPEED_CAP: i64 = (\d+);/m.exec(s0);
    const capCart = capM ? +capM[1] : -1;
    for (const t of [0, 1, 2]) {
      const st = Hm.pongTierStats(rec.rows, t);
      say(st.n >= 24, 'tier ' + t + ' has at least 24 recorded wins (' + st.n + ')');
      // the speed term is capped in the cart below the 1000 between two tiers, whatever the fastest win was
      const earn = st.wins.filter((x) => x < rec.par[t]).length, capped = st.wins.filter((x) => 5 * (rec.par[t] - x) > capCart).length;
      say(rec.stats[t].winsEarningBonus === earn && rec.stats[t].winsAtCap === capped, 'tier ' + t + ': ' + earn + ' of ' + st.n + ' recorded wins earn a speed bonus and ' + capped + ' are held to the cap, as recorded (' + rec.stats[t].winsEarningBonus + ', ' + rec.stats[t].winsAtCap + ')');
    }
    say(capCart === rec.speedCap && capCart < 1000, 'the cart caps the speed term at ' + capCart + ' (recorded ' + rec.speedCap + '), below the 1000 between two tiers');
    // the median win score per tier, recomputed from the rows and the par (not read from the recorded medians)
    const med = [0, 1, 2].map((t) => {
      const ws = rec.rows.filter((x) => x[0] === t && x[3] === 1)
        .map((x) => (t + 1) * 1000 + (7 - x[6]) * 150 + Math.min(capCart, 5 * Math.max(0, rec.par[t] - Math.floor(x[4] / 60)))).sort((a, b) => a - b);
      return Hm.nearestRank(ws, 0.5);
    });
    say(same(med, rec.medianWinScore), 'the recorded median win scores are the ones recomputed from the rows and the par (' + med.join(', ') + ')');
    say(med[0] < med[1] && med[1] < med[2], 'the median recorded win score rises strictly with the tier (' + med.join(', ') + ')');
  }
  H.verify(check, 'the Ember Pong pars are the measured ones (per tier, from the committed runs)', chkRows, src, [
    { name: 'a SPARK par off by 5 s', patches: [fromText, parText([rec.par[0] + 5, rec.par[1], rec.par[2]])] },
    { name: 'the speed cap raised to the 1000 between two tiers', patches: ['const EP_SPEED_CAP: i64 = 995;', 'const EP_SPEED_CAP: i64 = 1000;'] },
    { name: 'the speed cap lowered to 900', patches: ['const EP_SPEED_CAP: i64 = 995;', 'const EP_SPEED_CAP: i64 = 900;'] },
    { name: 'an INFERNO par off by 5 s', patches: [fromText, parText([rec.par[0], rec.par[1], rec.par[2] - 5])] },
  ]);

  function chkReplay(s0, say) {
    for (const r of rec.replay) {
      const got = bot.runOne(M, H, s0, { model: 'practiced', tier: r.tier, seed: r.seed });
      say(got.win === 1 && got.ticks === r.ticks && got.s0 === r.s0 && got.s1 === r.s1,
        'the shortest practiced win of tier ' + r.tier + ' (seed ' + r.seed + ') replays exactly: ' + r.ticks + ' ticks, ' + r.s0 + '-' + r.s1 + ' (got ' + got.ticks + ', ' + got.s0 + '-' + got.s1 + '); ' + REDO('ember_pong'));
    }
  }
  H.verify(check, 'the recorded Ember Pong runs replay exactly', chkReplay, src, [
    { name: 'a slower paddle (PAD_SPEED 620 to 600)', patches: ['const PAD_SPEED: i64 = 620;', 'const PAD_SPEED: i64 = 600;'] },
  ]);
}

function campaign(cart, constName, botFile, ctx) {
  const { root, H, check, src } = ctx;
  const bot = require(botFile);
  const rec = load(root, cart);
  const re = new RegExp('^const ' + constName + ': i64 = (\\d+);', 'm');

  function chkRows(s0, say) {
    const m = re.exec(s0);
    say(!!m && +m[1] === rec.par, 'the constant ' + constName + ' in the cart is the measured par ' + rec.par + ' (' + (m ? m[0] : 'not found') + '); ' + REDO(cart));
    say(Hm.parOf(cart, rec.rows) === rec.par, 'the par recomputed from the ' + rec.rows.length + ' committed rows is ' + rec.par + '; ' + REDO(cart));
    say(same(rec.PARAMS, JSON.parse(JSON.stringify(bot.PARAMS))) && same(rec.MODELS, JSON.parse(JSON.stringify(Hm.MODELS))), 'the recorded PARAMS and MODELS are the bot\'s and human.cjs\'s now; ' + REDO(cart));
    say(rec.rows.length >= 12 && rec.rows.every((r) => r[1] === 1), 'all ' + rec.rows.length + ' recorded runs completed');
  }
  H.verify(check, 'the ' + cart + ' par is the measured one (from the committed runs)', chkRows, src, [
    { name: constName + ' off by 60 s', patches: ['const ' + constName + ': i64 = ' + rec.par + ';', 'const ' + constName + ': i64 = ' + (rec.par + 60) + ';'] },
  ]);
}

// Ember Brawl: no par is in the formula. The record shows that the number of the board is fair, and the rows are climbs that can be made again at any time.
function brawl(ctx) {
  const { root, M, H, check, src } = ctx;
  const bot = require('./brawl_bot.cjs'), lib = require('../../ember_brawl_bots/lib.cjs');
  const rec = load(root, 'ember_brawl');
  const capOf = (s) => { const m = /^const EB_FRESH_MAX: i64 = (\d+);/m.exec(s); return m ? +m[1] : -1; };
  const median = (rows, heat, kind, of) => Hm.nearestRank(rows.filter((r) => r.heat === heat && r.kind === kind).map(of).sort((a, b) => a - b), 0.5);

  function chkRows(s0, say) {
    const cap = capOf(s0);
    say(/^const EB_PAR_MEASURED: i64 = 1;/m.test(s0), 'the board is open');
    say(cap === rec.freshMax, 'the cart counts as many fresh guards a fight as the record (' + cap + ', ' + rec.freshMax + '); ' + REDO('ember_brawl'));
    say(same(rec.PARAMS, JSON.parse(JSON.stringify(bot.PARAMS))), 'the recorded players are the bot\'s now; ' + REDO('ember_brawl'));
    const rows = rec.rows.map((r) => { const v = r.split(' '); return { heat: +v[0], kind: v[1], f: +v[2], seed: +v[3], value: +v[4], score: +v[5] }; });
    say(rows.length === 2 * Object.keys(rec.PARAMS.kinds).length * 4 * rec.PARAMS.seeds, 'every climb is recorded (' + rows.length + ')');
    let off = 0, n = 0;
    const made = [];
    for (const r of rows) {
      if (r.seed > 5) continue;
      n++;
      const c = bot.climb({ f: r.f, heat: r.heat, kind: r.kind, seed: r.seed, tries: 0, freshMax: cap });
      made.push({ heat: r.heat, kind: r.kind, value: c.value });
      if (c.value !== r.value || c.score !== r.score) off++;
    }
    say(off === 0, n + ' recorded climbs come out again as they were (' + off + ' differ); ' + REDO('ember_brawl'));
    // who plays better stands higher, on both ladders
    const med = (heat, kind) => median(made, heat, kind, (r) => r.value);
    say(med(0, 'first') < med(0, 'reader') && med(0, 'reader') < med(0, 'good'), 'WARM: the first evening, who reads the signs, who guards and strikes back: ' + ['first', 'reader', 'good'].map((k) => med(0, k)).join(' < '));
    say(med(1, 'first') < med(1, 'reader') && med(1, 'reader') < med(1, 'good'), 'WILD: the same: ' + ['first', 'reader', 'good'].map((k) => med(1, k)).join(' < '));
    // who taps the guard until the time is over has no higher value than the same player who fights: compared where both beat the king
    const points = (kind) => made.filter((r) => r.heat === 0 && r.kind === kind && r.value >= 5 * bot.FIGHT).map((r) => r.value % bot.FIGHT).sort((a, b) => a - b);
    const g = points('good'), t = points('tapper');
    say(t.length >= 3 && Hm.nearestRank(t, 0.5) < Hm.nearestRank(g, 0.5) * 1.25, 'tapping the guard until the time is over does not pay: ' + Hm.nearestRank(t, 0.5) + ' points against ' + Hm.nearestRank(g, 0.5) + ' of the same player who fights');
  }
  {   // the control of that last line by itself: with every fresh guard counted the same climbs of the tapper are worth far more than good play
    const points = (kind) => { const v = []; for (let f = 0; f < 4; f++) for (let seed = 1; seed <= 5; seed++) { const c = bot.climb({ f, heat: 0, kind, seed, tries: 0, freshMax: 1000 }); if (c.step === 5) v.push(c.score); } return Hm.nearestRank(v.sort((a, b) => a - b), 0.5); };
    const t = points('tapper'), g = points('good');
    check(t >= g * 1.25, 'control: with every fresh guard counted, tapping would be worth ' + t + ' points against ' + g);
  }
  H.verify(check, 'the Ember Brawl board is the measured one (players, climbs, fairness)', chkRows, src, [
    { name: 'every fresh guard counting', patches: ['const EB_FRESH_MAX: i64 = ' + rec.freshMax + ';', 'const EB_FRESH_MAX: i64 = 1000;'] },
    { name: 'the board switched off', patches: ['const EB_PAR_MEASURED: i64 = 1;', 'const EB_PAR_MEASURED: i64 = 0;'] },
  ]);

  // a climb in the cart, button for button: every fight ends as in the model, with the same score on the card and the same value in the save
  function chkReplay(s0, say) {
    const S = new lib.Sess(M);
    S.start(lib.instrument(s0), { saves: [], seed: 41 }); S.noDraw(true);
    const r = bot.replay(S, { f: 0, heat: 0, kind: 'first', seed: 3, tries: 1, freshMax: rec.freshMax });
    say(r.bad.length === 0 && r.end.fights.length >= 3, 'the cart plays the climb of the model: ' + r.end.fights.map((x) => (x.won ? 'W' : 'L')).join('') + ', value ' + r.end.value + ' (' + r.bad.slice(0, 2).join('; ') + ')');
  }
  H.verify(check, 'an Ember Brawl climb by the model is the climb in the cart', chkReplay, src, [
    { name: 'a lost try that does not halve the points of the board', patches: ['g_score = g_score / 2; g_btry += 1; begin_fight();', 'g_score = g_score / 2; begin_fight();'] },
  ]);
}

// Wildfire Karts: the number is the time. The record shows that it follows the driving, and that nobody comes near the time the server takes as impossible.
function karts(ctx) {
  const { root, M, H, check, src } = ctx;
  const bot = require('./karts_bot.cjs');
  const rec = load(root, 'wildfire_karts');
  const table = require(path.join(root, 'tools/market/boards.json')).games.wildfire_karts;
  const rows = rec.rows.map((r) => { const v = r.split(' '); return { board: v[0] === '1' ? (v[1] === '1' ? 'wild' : 'main') : 'track' + (+v[1] + 1), cup: +v[0], at: +v[1], kind: v[2], seed: +v[3], ticks: +v[5] }; });
  const med = (board, kind) => Hm.nearestRank(rows.filter((r) => r.board === board && r.kind === kind).map((r) => r.ticks).sort((a, b) => a - b), 0.5);
  const plain = JSON.parse(JSON.stringify(bot.PARAMS, (k, v) => (v instanceof Set ? [...v] : v)));
  check(same(rec.PARAMS, plain) && rows.length === Object.keys(plain.kinds).length * (4 * plain.races + 2 * plain.cups), 'the recorded karts players are the bot\'s now, every run is there (' + rows.length + '); ' + REDO('wildfire_karts'));
  for (const b of Object.keys(table)) {
    const t = rows.filter((r) => r.board === b).map((r) => r.ticks), lo = Math.min(...t), hi = Math.max(...t);
    check(med(b, 'good') < med(b, 'careful') && med(b, 'careful') < med(b, 'first'), b + ': who reads the boards is faster than who only brakes, and he than who does neither (' + ['good', 'careful', 'first'].map((k) => (med(b, k) / 60).toFixed(1)).join(' < ') + ' s)');
    check(lo > table[b].min * 1.1 && hi < table[b].max, b + ': the fastest run (' + lo + ') is well above the least time of the table (' + table[b].min + '), the slowest (' + hi + ') below the longest (' + table[b].max + ')');
  }
  // one recorded race comes out again in the cart to the tick
  const again = rows.filter((r) => r.cup === 0 && r.at === 0 && r.kind === 'good' && r.seed === 1)[0];
  function chkReplay(s0, say) {
    const mod = Object.create(M); mod.wkSess = null; mod.wkSrc = null;
    const got = bot.runOne(mod, H, s0, { kind: again.kind, track: again.at, seed: again.seed }).row;
    say(got[5] === again.ticks, 'the recorded race of the good driver on the first track takes ' + again.ticks + ' ticks again (' + got[5] + '); ' + REDO('wildfire_karts'));
  }
  H.verify(check, 'a recorded race of Wildfire Karts replays exactly', chkReplay, src, [
    { name: 'a weaker push after a drift', patches: ['const BOOST_T: i64[4] = [0, 32, 58, 92];', 'const BOOST_T: i64[4] = [0, 30, 54, 88];'] },
  ]);
}

const tidewatch = (ctx) => campaign('tidewatch', 'TW_PAR_SECS', './tidewatch_bot.cjs', ctx);
const mosskeep = (ctx) => campaign('mosskeep', 'MK_PAR_SECS', './mosskeep_bot.cjs', ctx);

module.exports = { pong, tidewatch, mosskeep, brawl, karts, load, REDO, same };
