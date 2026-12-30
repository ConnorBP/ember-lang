'use strict';
// The pins of the measured pars (called from the specs ember_pong.cjs, tidewatch.cjs and mosskeep.cjs). Two checks each:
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

const tidewatch = (ctx) => campaign('tidewatch', 'TW_PAR_SECS', './tidewatch_bot.cjs', ctx);
const mosskeep = (ctx) => campaign('mosskeep', 'MK_PAR_SECS', './mosskeep_bot.cjs', ctx);

module.exports = { pong, tidewatch, mosskeep, load, REDO, same };
