'use strict';
// repairs.cjs - what was wrong in the first minute of a game and is right now. Read by first_minute_test.cjs.
//   { game: { 'what': { play(M, src) -> true or a word about what is missing, control: [[old text, new text], ...] } } }
// play() is played with buttons on the game's own text; control takes the repair out of that text and must fail. ASCII only.
const { openWords } = require('./words.cjs');
const G = require('./general.cjs');
const ENDINGS = require('./endings.cjs');
const { BTN, keys } = G;

const play = (M, src, k, o) => { const g = openWords(M, Object.assign({ src }, o)); const m = keys(k); g.run(m.length, (i) => m[i]); return g; };
const more = (g, k, every) => { const m = keys(k); return g.run(m.length, (i) => m[i], every); };
const shown = (g) => g.lines().map((l) => l.s).join(' | ');
// every one of these lines can be read now
const reads = (g, ...list) => { const no = list.filter((re) => !g.reads(re)); return no.length ? 'nobody reads ' + no.join(', ') + ' in: ' + shown(g) : true; };
// every one of these lines can be read at some time while the keys are played
function within(g, k, ...list) {
  const left = new Set(list);
  more(g, k, () => { if (g.t % 4 === 0) for (const re of [...left]) if (g.reads(re)) left.delete(re); return false; });
  return left.size ? 'nobody reads ' + [...left].join(', ') + ' in: ' + shown(g) : true;
}
const all = (...r) => r.find((x) => x !== true) || true;
const lost = (id, control) => ({ play: (M, src) => { const r = G.ending(M, src, ENDINGS[id]); return r.ok || r.why; }, control });
const count = (fb, x0, y0, x1, y1, c) => { let n = 0; for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) if (fb[y * 160 + x] === c) n++; return n; };

// CINDER RUN played by somebody who does what the sign says, a fifth of a second after it says so
function cinderReader(M, src, seed) {
  const g = openWords(M, { src, seed });
  more(g, 'wait 30, a 2, wait 10');
  let due = -1, what = 0, last = '', best = 0;
  for (let i = 0; i < 2400; i++) {
    let m = 0;
    if (i === due || i === due + 1) m = what;
    g.tick(m);
    if (g.reads(/RUN AGAIN/)) break;
    const d = g.reads(/^(\d+)M$/); if (d) best = Math.max(best, parseInt(d.s, 10));
    const l = g.reads(/JUMP: UP|SLIDE: DOWN|PRESS LEFT|PRESS RIGHT|TURN LEFT|TURN RIGHT|TURN L\/R/), s = l ? l.s : '';
    if (s !== last) {
      last = s;
      if (s) { due = i + 12; what = /JUMP/.test(s) ? BTN.a : /SLIDE/.test(s) ? BTN.b : /LEFT|L\/R/.test(s) ? BTN.l : BTN.r; }
    }
  }
  return best;
}

// RIDGE RUN played with the gas held down all the way, and UP while the sign asks for it (a fifth of a second late): the metres driven
function ridgeReader(M, src, seed) {
  const g = openWords(M, { src, seed });
  more(g, 'wait 60, a 2, wait 40');
  let far = 0, was = false, turned = -99;
  for (let i = 0; i < 3600; i++) {
    const s = !!g.reads(/STEEP/);
    if (s !== was) { was = s; turned = i; }
    g.tick(BTN.a | ((i - turned >= 12 ? s : !s) && turned >= 0 ? BTN.u : 0));
    if (g.t % 5) continue;
    const d = g.reads(/(\d+)M\b/);
    if (d) far = Math.max(far, parseInt(/(\d+)M/.exec(d.s)[1], 10));
    if (g.reads(/GARAGE & SHOP/)) break;
  }
  return far;
}

const CASTLE_IN = 'wait 60, a 2, wait 60, a 2, wait 60, a 2, wait 200';
const SUNWARD_IN = 'wait 60, a 2, wait 60, a 2, wait 60';
const WALL_IN = 'wait 60, a 2, wait 60, a 2, wait 400, start 2, wait 60, a 2, wait 60, a 2, wait 60';
const SPIRE_IN = 'wait 60, a 2, wait 60, start 2, wait 60, a 2, wait 60';

module.exports = {
  sunward: {
    'the goal is on the board until a button is pressed, and every step names the next one': {
      play(M, src) {
        const g = play(M, src, SUNWARD_IN);
        const a = reads(g, /KEEP THE LAMPS ALIGHT/, /FOR FIVE TURNS/, /A:USE THIS FIGHTER/);
        more(g, 'a 2, wait 10');
        const b = reads(g, /A:STAY HERE/), gone = g.reads(/KEEP THE LAMPS/) ? 'the goal stays over the board' : true;
        more(g, 'a 2, wait 10');
        const c = reads(g, /POINT AT A RED ONE/);
        more(g, 'r 2, wait 10, a 2, wait 40');
        return all(a, b, gone, c, reads(g, /GO TO A BLUE FIGHTER/));
      },
      control: [['    g_goal_card = sw_new();', '    g_goal_card = false;']],
    },
    'a field one cannot reach says so': {
      play(M, src) { const g = play(M, src, SUNWARD_IN + ', a 2, wait 10, r 2, wait 4, r 2, wait 4, r 2, wait 4, r 2, wait 10'); return reads(g, /NOT THERE/); },
      control: [['let can: bool = g_reach[map_idx(g_cx, g_cy)] != 0 && (occ < 0 || occ == g_sel_u);', 'let can: bool = true;']],
    },
    'who has won a battle sees the short lines': {
      play(M, src) { const g = play(M, src, SUNWARD_IN, { inject: 'g_stat_wins = 1;' }); return g.reads(/KEEP THE LAMPS/) ? 'the goal comes again' : reads(g, /A:ACT START:MENU/); },
      control: [['fn sw_new() -> bool { return g_stat_wins == 0; }', 'fn sw_new() -> bool { return true; }']],
    },
  },
  cinder_run: {
    'who does what the signs say runs on, past the first turns too': {
      play(M, src) { const d = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10].map((s) => cinderReader(M, src, s)), n = d.filter((x) => x >= 300).length; return n >= 9 || 'only ' + n + ' of 10 runs reach 300 metres: ' + d.join(' '); },
      control: [['    draw_first_hint();\n', '']],
    },
    'the sign of a turn asks for the button only when the press counts': {
      play(M, src) { const d = [1, 2, 3, 4].map((s) => cinderReader(M, src, s)), n = d.filter((x) => x >= 150).length; return n >= 3 || 'only ' + n + ' of 4 runs pass the first turn: ' + d.join(' '); },
      control: [['            } else if (tz > TURN_EARLY) {', '            } else if (false) {']],
    },
    'the end says what to do better': lost('cinder_run', [['    if (g_dist_m < 300) { draw_advice(44); }\n    else {', '    {']]),
  },
  tidewatch: {
    'a first dive says what it is for, which buttons help, and when the air is low': {
      play(M, src) {
        const g = play(M, src, 'wait 60, a 2, wait 40, a 2');
        const a = within(g, 'wait 800', /FIND THE GOLD RELICS/, /B: SONAR SHOWS/, /A: THE HOOK/);
        const h = play(M, src, 'wait 60, a 2, wait 40, a 2, wait 30, r 60, wait 10', { inject: 'if (fmw_t > 150 && p_o2 > 200) { p_o2 = 200; }' });
        return all(a, reads(h, /AIR IS LOW! TO A DOME OR THE BELL/));
      },
      control: [['    draw_coach();\n', '']],
    },
    'an early end says why': lost('tidewatch', [['    if (g_dive_why == 1) {', '    if (false) {'], ['    else if (g_dive_why == 2) {', '    else if (false) {']]),
  },
  spire_flight: {
    'the first card waits to be read': {
      play(M, src) { const g = play(M, src, SPIRE_IN + ', wait 200'); return reads(g, /GOAL: BREAK THE WEATHERCOCK/, /HOLD A: FIRE/); },
      control: [['(fl_first_night() ? 360 : 90)', '90']],
    },
    'who does not fire is told how, and who holds A is left in peace': {
      play(M, src) {
        const g = play(M, src, SPIRE_IN + ', a 2, wait 30');
        const a = within(g, 'wait 200', /^HOLD A: FIRE$/);
        more(g, 'a 60, wait 90');
        const b = within(g, 'wait 400', /^HOLD A: FIRE$/);
        return a !== true ? a : b === true ? 'the line comes back after A was held' : true;
      },
      control: [['if (g_quiet >= 120 && g_pk_t <= 0)', 'if (g_quiet >= 99999 && g_pk_t <= 0)']],
    },
  },
  lantern_wall: {
    'the first evening says where towers stand, and then how the night begins': {
      play(M, src) {
        const g = play(M, src, WALL_IN);
        const a = reads(g, /FLY TO A RING/);
        more(g, 'a 2, wait 10');
        const b = reads(g, /RINGS: TOWERS/);
        more(g, 'wait 120, u 2, wait 10, a 2, wait 20, a 2, wait 30');
        return all(a, b, reads(g, /START: BEGIN NIGHT/));
      },
      control: [['    if (g_w_ph == PH_DUSK && g_w_night == 0) {', '    if (false) {']],
    },
  },
  glasskey_hall: {
    'the line of the wrong keys stays inside its frame': {
      play(M, src) {
        const g = openWords(M, { src }); let l = null;
        g.run(5400, (i) => G.NEWCOMER[i % G.NEWCOMER.length], () => { l = g.t % 10 === 0 && g.reads(/THE HALL FELL SILENT/) ? g.reads(/^WRONG /) : null; return !!l; });
        return !!l && l.x >= 21 && l.x2 <= 138 || 'the line goes from ' + (l && l.x) + ' to ' + (l && l.x2);
      },
      control: [['kd_num_row("WRONG KEYS ", g_k_stray, 28, 91', 'kd_num_row("WRONG PRESSES ", g_k_stray, 21, 91']],
    },
  },
  ember_pinball: {
    'the sign names the button, and who follows it launches the ball': {
      play(M, src) {
        const g = play(M, src, 'wait 60, a 2, wait 120');
        const a = within(g, 'wait 64', /^HOLD A$/);
        let full = false;
        g.run(200, () => (full ? 0 : BTN.a), () => { full = full || !!g.reads(/^LET GO$/); return full; });
        if (!full) return 'nobody reads LET GO while A is held';
        g.run(90, 0);
        return all(a, within(g, 'wait 60', /^HOLD A$/) === true ? 'the ball lies in the lane again' : true);
      },
      control: [['text(full ? "LET GO" : "HOLD A");', 'text("HOLD");']],
    },
  },
  warmlings: {
    'away from the marked pair the first lesson says the way back': {
      play(M, src) {
        const g = play(M, src, 'wait 60, a 2, wait 90, a 2, wait 60, a 2, wait 150');
        const a = reads(g, /PRESS A TO LIFT/);
        more(g, 'r 2, wait 4, r 2, wait 4, d 2, wait 6');
        return all(a, reads(g, /GO TO THE TWO IN ORANGE CORNERS/));
      },
      control: [['    if (g_cap == 0 && g_ptr >= 0 && g_phase == P_IDLE &&', '    if (false && g_cap == 0 && g_ptr >= 0 && g_phase == P_IDLE &&']],
    },
    'a lost house is tried again with two presses': lost('warmlings', [['    if (btnp(START) && !g_r_won && g_r_t >= RESULTS_A_GUARD) {', '    if (false) {']]),
  },
  steamworks: {
    'the first lesson points at the plug until it is cut': {
      play(M, src) {
        const g = play(M, src, 'wait 60, a 2, wait 60');
        // the arrow: a white head and shaft right of the plug, in a place where there is only wall
        const before = [0, 1, 2].map(() => { more(g, 'wait 12'); return count(g.fb(), 84, 60, 102, 72, 14); }).reduce((a, b) => Math.max(a, b));
        more(g, 'a 2, wait 10');
        const a = reads(g, /MOVE TO THE RED PLUG/);
        return before >= 20 ? a : 'no arrow beside the plug (' + before + ' pixels)';
      },
      control: [['    draw_first_arrow();\n', '']],
    },
    'the title can be read over the pipes': {
      play(M, src) {
        const g = play(M, src, 'wait 300'), l = g.reads(/^19 PUZZLES \+ SANDBOX$/);
        if (!l) return 'the line is not there';
        const dark = count(g.fb(), l.x - 2, l.y - 1, l.x2 + 2, l.y + 6, 0), area = (l.x2 + 4 - l.x) * 7;
        return dark > area * 0.5 || 'the ground behind it is not one dark colour (' + dark + ' of ' + area + ')';
      },
      control: [['    color(VOID);\n    rect(36, 100, 88, 9);      // the works run behind this line\n', '']],
    },
  },
  iron_crater: {
    'the first shots are explained': {
      play(M, src) {
        const g = play(M, src, 'wait 60, a 2, wait 30');
        const a = reads(g, /DESTROY EVERY RED TANK/);
        more(g, 'a 2, wait 20');
        const b = reads(g, /UP DOWN: AIM HOLD A: POWER/);
        more(g, 'a 12');
        const c = reads(g, /LET GO OF A TO FIRE/);
        const d = within(g, 'wait 900', /TOO SHORT\? HOLD A LONGER/);
        return all(a, b, c, d);
      },
      control: [['    if (!g_paused) { draw_first_shots(); }\n', '']],
    },
  },
  kiln_stack: {
    'the kiln says what it wants, and when the stack is too high': {
      play(M, src) {
        const g = play(M, src, 'wait 60, a 2, wait 60');
        const a = reads(g, /^FILL A$/, /^ROW!$/);
        return all(a, within(g, Array(16).fill('u 2, wait 24').join(', '), /^TOO HIGH$/));
      },
      control: [['    } else if (g_lines == 0) {', '    } else if (false) {']],
    },
  },
  mosskeep: {
    'the first chamber names the stone, then the key': {
      play(M, src) {
        const g = play(M, src, 'wait 60, a 2, wait 300');
        const p = reads(g, /DESCEND, BRAM/);
        more(g, 'a 2, wait 180');
        const a = reads(g, /GO TO THE BLUE STONE: B READS/);
        more(g, 'r 30, wait 4, b 2, wait 30');
        const b = reads(g, /THE OUTER WATCH/);
        more(g, 'a 2, wait 20');
        return all(p, a, b, within(g, 'wait 400', /FIND THE KEY TO THE RED DOOR/));
      },
      control: [['g_stele_open < 0 && !g_paused && g_play_ticks % 720 < 420', 'false']],
    },
    'a fall says what hurt': lost('mosskeep', [['if (g_hurt_why == 1) { center_text(', 'if (false) { center_text('], ['else if (g_hurt_why == 2) { center_text(', 'else if (false) { center_text('], ['else if (g_hurt_why == 3) { center_text(', 'else if (false) { center_text(']]),
  },
  last_ember: {
    'the title says what to eat and what to jump': {
      play: (M, src) => reads(play(M, src, 'wait 30'), /EAT KINDLING/, /JUMP WATER AND ICE/),
      control: [['"EAT KINDLING  JUMP WATER AND ICE"', '"DOWN DROP   START PAUSE"']],
    },
    'the end names what snuffed the flame': lost('last_ember', [['        draw_why(52);\n', '']]),
  },
  homefire: {
    'the first carving says when to cut': {
      play: (M, src) => within(play(M, src, 'wait 60, a 2, wait 60, a 2, wait 60, a 2'), 'wait 90', /A WHEN THE LINE IS IN THE ORANGE/),
      control: [['"A WHEN THE LINE IS IN THE ORANGE"', '"A IN THE GRAIN ZONE TO CUT"']],
    },
  },
  room_404: {
    'the first room says the way out, and it leads out': {
      play(M, src) {
        const g = play(M, src, 'wait 60, a 2, wait 60, a 2, wait 60, a 2, wait 60, a 2, wait 60, a 2, wait 60');
        const a = reads(g, /NEXT LEAVE BY THE DOOR/);
        more(g, 'r 40, wait 10, u 30, wait 30, r 10, wait 20, r 10, wait 30, r 10, wait 30, a 3, wait 120');
        return all(a, reads(g, /NEXT ASK 402/));
      },
      control: [['"Leave by the door. Ask floor 4."', '"A knock at night. Ask on floor 4."']],
    },
  },
  romis_castle: {
    'the garden names the two buttons, the way and where the goal is written': {
      play: (M, src) => within(play(M, src, CASTLE_IN), 'wait 660', /A JUMP B CAST/, /< TO THE HALL/, /START: GOAL/),
      control: [['    } else if (g_hub_room == 0 && !hub_ability(AB_FLUTTER)) {', '    } else if (false) {']],
    },
  },
  ridge_run: {
    'the first steep hill says how it is climbed (gas alone stops at 54 metres)': {
      play(M, src) { const d = [1, 2, 3].map((n) => ridgeReader(M, src, n)); return d.every((x) => x >= 120) || 'the drivers come ' + d.join(', ') + ' metres far'; },
      control: [['    if (new_here && g_steep_t > 0 && !hangs_on_slope()) {', '    if (false) {']],
    },
    'who hangs on it, and who ran dry there, reads what was missing': {
      play(M, src) {
        const g = play(M, src, 'wait 60, a 2, wait 40');
        return all(within(g, 'a 420', /TOO SLOW: NITRO BEFORE THE HILL/), within(g, 'a 500', /UP BEFORE A HILL: NITRO/));
      },
      control: [['    } else if (new_here && hangs_on_slope()) {', '    } else if (false) {']],
    },
  },
  lantern_cross: { 'the end names what took the last life': lost('lantern_cross', [['    draw_last_why(60);\n', '']]) },
  blaze_maze: {
    'the first maze says what to do in it': {
      play: (M, src) => reads(play(M, src, 'wait 60, a 2, wait 20'), /EAT EVERY DOT!/),
      control: [['(g_stage == 1 && g_best_stage <= 1) ? "EAT EVERY DOT!" : "READY!"', '"READY!"']],
    },
  },
  hello: {
    'the spark stays in the picture': {
      play(M, src) {
        for (const k of ['l 300', 'r 300', 'u 300', 'd 300']) {
          const g = play(M, src, k), fb = g.fb();
          const n = [11, 12, 13, 14].reduce((s, c) => s + count(fb, 0, 18, 160, 128, c), 0);
          if (n < 20) return 'after ' + k + ' it is gone (' + n + ' pixels)';
        }
        return true;
      },
      control: [['if (btn(1) && x < 154) { x += 1; }', 'if (btn(1)) { x += 1; }']],
    },
  },
  ember_spark: {
    'the title says what to catch and what to dodge': {
      play: (M, src) => reads(play(M, src, 'wait 30'), /CATCH/, /DODGE/),
      control: [['text("DODGE");', 'text("ASH");']],
    },
  },
};
