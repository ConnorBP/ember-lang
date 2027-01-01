#!/usr/bin/env node
// romis_castle_stone_test.cjs <REPO> [module.js]
// ROMI'S CASTLE: Romi is never inside solid stone, however Romi got there (the 2026-12-22 playtest: a bounce back from the Garden Gate thorns and a
// rise through the Foyer's east door both left Romi inside stone until Romi walked out). Three layers, all on the live cart (the tile map is read
// from the running cart with a harness op, so a broken chalk wall is air and no static map can mislead):
//   1. the two playtest cases as fixed replays (input masks recorded from the unfixed cart): no tick of either is inside stone;
//   2. an arrival sweep: every room edge, every perpendicular spot (and a few steps past the edge) that a tick of motion can cross it from, teleported
//      to and flipped on the cart. The arrival must be clear of stone, thorns and veils; an arrival that was clear is left alone; one that overlapped
//      stone moves along the edge only (up or down through a side door, left or right through a floor gap), to the nearest clear spot (so never
//      across a wall), by at most 8 px; and no heart is lost in the 20 ticks after it;
//   3. random play from every foothold of every room (two seeds: Flutter+Glide, and with Dash and Hover), 500 ticks each (300 for the climbers): no tick inside stone, every safe point
//      the cart records (checked at each arrival, bounce and every 32 ticks) is clear, and the run reaches every edge out of its start room and every
//      thorn patch of it (a connected group of thorn tiles; counted by the bounce it causes) at least COVER times, or the test fails on coverage.
// A tile of kind 8 (chalk) is solid until it breaks; the live map knows. ROMI_HUB_PART=a..d runs a quarter (rooms and edges by index mod 4); any
// other value runs it all. ROMI_STONE_BUNDLE=file tests another bundle than the repo's (to show the test failing on the unfixed cart).
// ASCII only. Prints "romis_castle_stone_test: PASS" or the failures.
'use strict';
const fs = require('fs');
const path = require('path');

const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const BOTS = path.join(REPO, 'console', 'tests', 'romis_castle_bots');
const lib = require(path.join(BOTS, 'lib.cjs'));
const HM = require(path.join(BOTS, 'hub_model.cjs'));
const { L, R, U, D, A, B } = lib;
const PART = ['a', 'b', 'c', 'd'].indexOf(process.env.ROMI_HUB_PART || '');
const mine = (i) => PART < 0 || i % 4 === PART;
const DIRN = ['west', 'east', 'up', 'down'];
const COVER = 3;
const TICKS = 500, CLIMB_TICKS = 300;
// edges no run can reach: G0's ceiling gap lies 68 px above its highest footing; a jump (31 px) and a flutter (18 px) fall short (the arrival sweep still covers it)
const UNREACHED = ['G0 up'];
const W = 6, H = 10;
const T_SPIKE = 7, T_INK = 12, T_VEIL = 11, T_GATE = 20;      // ink bounces like a thorn (the model maps it to 7); the Crown Gate is a wall until the crest is held (no save here has it)

const cart = HM.loadCart(REPO);
const NAMES = cart.order, EXITS = cart.exits, NR = cart.nrooms;      // every room of the cart, from its source: a room added later is swept at once (loadCart throws on a room without a name or a literal)
const VEIL_ROOMS = new Set(NAMES.map((n, i) => (cart.rooms[n].kinds.includes(11) ? i : -1)).filter((i) => i >= 0));
const bundlePath = process.env.ROMI_STONE_BUNDLE ? path.resolve(process.env.ROMI_STONE_BUNDLE) : path.join(REPO, 'console', 'carts', 'romis_castle.ember');
const INSTR = lib.instrument(require('./cart_text.cjs').readCartFile(bundlePath));

let failures = 0, checks = 0;
// a failure is printed once per kind (the message with its numbers taken out), with how many there were: a sweep that fails at hundreds of spots stays readable
const failKinds = new Map();
const check = (c, msg) => {
  checks++;
  if (!c) {
    failures++;
    const key = msg.replace(/\([^)]*\)/g, '()').replace(/(?<![A-Z])-?\d+/g, '#');
    const e = failKinds.get(key);
    if (e) e.n++; else { failKinds.set(key, { n: 1, first: msg }); if (failKinds.size <= 60) console.log('FAIL ' + msg); }
  }
  return !!c;
};
const failSummary = () => { for (const [, e] of failKinds) if (e.n > 1) console.log('   ... ' + e.n + ' of: ' + e.first); };
const t0 = Date.now();

// ---- the live map and its tests: stone, lip, brick and chalk are solid, a veil too until Dash is owned (the cart's own solid mask) ----
const solidKind = (k, dash) => k === 1 || k === 2 || k === 3 || k === 8 || k === T_GATE || (k === 11 && !dash);
function boxAny(map, x, y, pred) {
  for (let ty = y >> 3; ty <= (y + H - 1) >> 3; ty++) for (let tx = x >> 3; tx <= (x + W - 1) >> 3; tx++) {
    if (tx < 0 || tx > 19 || ty < 0 || ty > 15) continue;
    if (pred(map[ty * 20 + tx])) return true;
  }
  return false;
}
const inStone = (map, dash, x, y) => boxAny(map, x, y, (k) => solidKind(k, dash));
const clearBox = (map, dash, x, y) => !boxAny(map, x, y, (k) => solidKind(k, dash) || k === T_SPIKE || k === T_INK || k === T_VEIL);

// ---- sessions ----
let M = null;
function boot(S, ab, chalk) {
  // saves: Flutter + Glide (+ Dash), every room visited; a fresh start through the title (as the playtest tools do)
  S.start(INSTR, { saves: lib.validBlock({ 1: (1 << 10) | ab, 2: (3 << 3), 3: 2047, 4: (chalk || 0) << 16 }) });
  for (let i = 0; i < 4; i++) S.tick(0);
  S.tick(A);
  for (let i = 0; i < 70; i++) S.tick(0);
}

// the connected groups of thorn tiles of each room, from the static map (thorns never change): tile index -> patch id
function thornPatches() {
  const out = NAMES.map((n) => {
    const kinds = cart.rooms[n].kinds, id = new Array(320).fill(-1); let cnt = 0;
    for (let i = 0; i < 320; i++) {
      if (!(kinds[i] === T_SPIKE || kinds[i] === T_INK) || id[i] >= 0) continue;
      const st = [i]; id[i] = cnt;
      while (st.length) {
        const c = st.pop(), cx = c % 20, cy = (c / 20) | 0;
        for (const [dx, dy] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) {
          const nx = cx + dx, ny = cy + dy; if (nx < 0 || nx > 19 || ny < 0 || ny > 15) continue;
          const j = ny * 20 + nx; if ((kinds[j] === T_SPIKE || kinds[j] === T_INK) && id[j] < 0) { id[j] = cnt; st.push(j); }
        }
      }
      cnt++;
    }
    return { id, cnt };
  });
  return out;
}

// ---- 1. the playtest cases as fixed replays: [room, x, feet, run-length coded input masks of the unfixed cart's random play up to the first tick inside stone] ----
const REPLAYS = [
  { name: 'Garden Gate thorns bounce', room: 1, x: 8, feet: 120, rle: [[28, 4], [66, 16], [22, 17], [37, 1], [17, 2], [32, 0], [16, 17], [39, 4], [21, 8], [37, 4], [16, 33], [38, 17], [27, 34], [9, 16], [38, 24], [17, 8], [36, 18]] },
  { name: 'Foyer east door rise', room: 3, x: 80, feet: 56, rle: [[28, 16], [77, 2], [58, 18], [71, 33], [29, 1], [33, 8], [13, 18], [39, 0], [11, 18], [13, 33], [18, 4], [31, 33], [44, 34], [29, 8], [8, 24], [17, 18], [14, 0], [33, 18], [6, 1], [29, 16], [21, 1], [19, 18], [7, 33]] },
];
function replays(S) {
  boot(S, 3);
  let n = 0;
  REPLAYS.forEach((rp, i) => {
    if (!mine(i)) return;
    S.tpFresh(rp.room, rp.x, rp.feet);
    let map = S.liveMap(), mapRoom = rp.room, inside = 0, ticks = 0, first = '';
    for (const [cnt, m] of rp.rle) for (let k = 0; k < cnt; k++) {
      const d = S.st(m); ticks++;
      if (d.mode !== 1 || d.pend >= 0) continue;
      if (d.room !== mapRoom) { map = S.liveMap(); mapRoom = d.room; }
      if (inStone(map, false, d.x >> 8, d.y >> 8)) { map = S.liveMap(); if (inStone(map, false, d.x >> 8, d.y >> 8)) { inside++; if (!first) first = 't' + ticks + ' ' + NAMES[d.room] + ' x' + (d.x >> 8) + ' feet' + ((d.y >> 8) + H); } }
    }
    n++;
    check(inside === 0, 'replay "' + rp.name + '": ' + inside + ' ticks inside stone of ' + ticks + ' (first ' + first + ')');
    console.log('   replay "' + rp.name + '": ' + ticks + ' ticks, ' + inside + ' inside stone' + (first ? ', first ' + first : ''));
  });
  return n;
}

// ---- 2. the arrival sweep ----
// the spots a tick of motion (at most 5 px a tick on either axis, with a nudge) can carry Romi across the edge from, as source-room boxes past the edge
function crossingSpots(r, d, dash) {
  const m = new HM.Model(cart, cart.rooms[NAMES[r]].kinds, dash ? 7 : 3), seen = new Map(), MV = 5;
  for (let px = -3; px <= 157; px++) for (let py = -5; py <= 123; py++) {
    const cx = px + 3, cy = py + 5;
    if (cx < 0 || cx >= 160 || cy < 0 || cy >= 128 || m.hitSolid(px, py, W, H) || m.hitKind(px, py, W, H, T_SPIKE)) continue;      // a box on thorns or ink never gets as far as the edge: it has been bounced
    for (let mx = -MV; mx <= MV; mx++) for (let my = -MV; my <= MV; my++) {
      const nx = px + mx, ny = py + my, ncx = nx + 3, ncy = ny + 5;
      const dd = ncx < 0 ? 0 : ncx >= 160 ? 1 : ncy < 0 ? 2 : ncy >= 128 ? 3 : -1;
      if (dd === d && !m.hitSolid(nx, ny, W, H)) seen.set(nx + ',' + ny, [nx, ny]);      // a move into stone is stopped, so the spot itself is clear
    }
  }
  return [...seen.values()];
}
function sweep(S) {
  const edges = [];
  for (let r = 0; r < NR; r++) for (let d = 0; d < 4; d++) if (EXITS[r * 4 + d] >= 0) edges.push([r, d, EXITS[r * 4 + d]]);
  let spots = 0, overlapped = 0, moved = 0, maxShift = 0, ambiguous = 0, badArr = 0;
  for (const dash of [false, true]) {
    boot(S, dash ? 7 : 3);
    edges.forEach(([r, d, to], ei) => {
      if (!mine(ei)) return;
      if (dash && !VEIL_ROOMS.has(r) && !VEIL_ROOMS.has(to)) return;           // a veil's room is the only place Dash changes what is solid
      const all = crossingSpots(r, d, dash);
      // the live map of the destination, once (a fresh cart: no chalk is broken)
      S.tpFresh(to, 80, 120); const dmap = S.liveMap();
      let n = 0;
      for (const [nx, ny] of all) {
        const ax = nx + (d === 0 ? 160 : d === 1 ? -160 : 0), ay = ny + (d === 2 ? 128 : d === 3 ? -128 : 0);
        const bad = inStone(dmap, dash, ax, ay);
        if (!bad && (n++ % 6) !== 0) continue;           // every arrival that overlaps stone, a sixth of the clear ones
        S.tpFresh(r, nx, ny + H);
        let d0 = null, ticks = 0;
        for (; ticks < 20; ticks++) { d0 = S.st(0); if (d0.mode !== 1 || d0.pend >= 0) break; }
        if (!check(d0 && d0.mode === 1 && d0.pend === to, 'edge ' + NAMES[r] + ' ' + DIRN[d] + ' from (' + nx + ',' + ny + '): the flip to ' + NAMES[to] + ' did not start')) continue;
        const hp0 = d0.hp, ox = (d0.x >> 8) + (d === 0 ? 160 : d === 1 ? -160 : 0), oy = (d0.y >> 8) + (d === 2 ? 128 : d === 3 ? -128 : 0);
        let e = d0; for (let k = 0; k < 12 && (e.pend >= 0 || e.room !== to); k++) e = S.st(0);
        spots++;
        const rx = e.x >> 8, ry = e.y >> 8, tag = NAMES[r] + ' ' + DIRN[d] + ' -> ' + NAMES[to] + ' from (' + nx + ',' + ny + ') arrival (' + ox + ',' + oy + ') -> (' + rx + ',' + ry + ')';
        if (!check(e.room === to, tag + ': arrived in room ' + e.room)) continue;
        // the oracle: clear arrivals stay; an arrival in stone moves along the edge to the nearest clear spot, at most 8 px
        const along = (s) => (d < 2 ? [ox, oy + s] : [ox + s, oy]);
        const ok = (s) => { const [x, y] = along(s); return x >= -3 && x <= 157 && y >= -5 && y <= 123 && clearBox(dmap, dash, x, y); };
        if (!inStone(dmap, dash, ox, oy)) {
          check(rx === ox && ry === oy, tag + ': a clear arrival was moved');
        } else {
          overlapped++;
          let best = 0; for (let s = 1; s <= 8 && !best; s++) if (ok(s) || ok(-s)) best = s;
          if (ok(best) && ok(-best)) ambiguous++;
          const want = best ? [ok(best) ? along(best) : null, ok(-best) ? along(-best) : null].filter((v) => v) : [];
          if (check(best > 0, tag + ': no clear spot within 8 px (the test and the cart would both fail)')) {
            moved++; maxShift = Math.max(maxShift, best);
            check(want.some((w) => w[0] === rx && w[1] === ry), tag + ': not the nearest clear spot along the edge (' + best + ' px: ' + JSON.stringify(want) + ')');
          }
        }
        if (!check(clearBox(dmap, dash, rx, ry), tag + ': the arrival overlaps stone, thorns or a veil')) badArr++;
        // 20 ticks on: no heart lost, never inside stone
        let hpLost = 0, inside = 0, map = dmap;
        for (let k = 0; k < 20; k++) {
          const f = S.st(0); if (f.mode !== 1 || f.pend >= 0) break;
          if (f.hp < hp0) hpLost++;
          if (f.room === to && inStone(map, dash, f.x >> 8, f.y >> 8)) inside++;
        }
        check(hpLost === 0 && inside === 0, tag + ': ' + hpLost + ' ticks with a heart lost, ' + inside + ' ticks inside stone in the 20 after the arrival');
      }
    });
  }
  console.log('   arrival sweep: ' + spots + ' crossings flipped on the cart, ' + overlapped + ' arrivals that overlapped stone and needed a move (at most ' + maxShift + ' px, ' + moved + ' with a clear spot in reach), ' + badArr + ' arrivals left in stone, thorns or a veil, ' + ambiguous + ' with a clear spot both ways at the same distance');
  check(ambiguous === 0, 'an arrival has a clear spot on both sides at the same distance: the side Romi came from is not decided');
  return spots;
}

// ---- 3. random play ----
function randomPlay(S) {
  const patches = thornPatches();
  const rooms = []; for (let r = 0; r < NR; r++) if (mine(r)) rooms.push(r);
  const crossed = new Map(), thorn = new Map();
  let ticks = 0, inside = 0, incidents = 0, safeChecks = 0, safeBad = 0, runs = 0; const ex = [];
  for (const seed of [1, 2]) {
    const dash = seed === 2;
    for (const r of rooms) {
      boot(S, dash ? 15 : 3, r >= 11 ? 1 : 0);      // the Undercroft is entered through the Foyer's cellar door, so its chalk 0 is broken in every state a player can be in there
      const m = new HM.Model(cart, cart.rooms[NAMES[r]].kinds, dash ? 15 : 3), feet = [];
      for (let x = 0; x <= 152; x += 8) for (let f = 16; f <= 120; f += 8) if (!m.hitSolid(x, f - H, W, H) && m.floorRow(x, f, W) !== 0 && !m.hitKind(x, f - H, W, H, T_SPIKE) && !m.hitKind(x, f - H, W, H, T_VEIL)) feet.push([x, f]);      // stone floors and planks
      // the room's ceiling gap (the middle of the air tiles of its top row), for the climbing runs of a room with an up exit
      const topAir = []; for (let c = 0; c < 20; c++) if (cart.rooms[NAMES[r]].kinds[c] === 0) topAir.push(c);
      const gapX = topAir.length && EXITS[r * 4 + 2] >= 0 ? topAir[topAir.length >> 1] : -1;
      // the room's floor gap (air or planks in its bottom row), for the dropping runs of a room with a down exit: a plank gap needs DOWN and a fresh A, the way random play rarely does it
      const botAir = []; for (let c = 0; c < 20; c++) if ([0, 6].includes(cart.rooms[NAMES[r]].kinds[300 + c])) botAir.push(c);
      const dropX = botAir.length && EXITS[r * 4 + 3] >= 0 ? botAir[0] + (botAir[botAir.length - 1] - botAir[0] + 1) / 2 - 0.5 : -1;      // the middle of the gap
      // the thorn patches of the room (their centre columns), for the seeking runs: a patch in a floor line is reached only by walking at it
      const pcols = []; { const { id, cnt } = patches[r]; for (let p = 0; p < cnt; p++) { let a = 99, b = -1; for (let i = 0; i < 320; i++) if (id[i] === p) { a = Math.min(a, i % 20); b = Math.max(b, i % 20); } pcols.push((a + b + 1) * 4); } }
      const plankGap = botAir.some((c) => cart.rooms[NAMES[r]].kinds[300 + c] === 6);
      const modes = [0]; if (gapX >= 0) modes.push(1); if (dropX >= 0) modes.push(2); pcols.forEach((_, p) => modes.push(3 + p));      // 0 random, 1 climb, 2 drop, 3.. seek patch 0, 1, ...
      for (let k = 0; k < feet.length * modes.length; k++) {
        const kind = modes[(k / feet.length) | 0];
        const climb = kind === 1, drop = kind === 2, seek = kind >= 3;
        const fk = feet[k % feet.length];
        S.tpFresh(r, fk[0], fk[1]); runs++;
        const hist = [];
        let s = (r + 1) * 7919 + (k % feet.length) * 131 + seed * 17, mask = 0, hold = 0, run = 0, px0 = fk[0], py0 = fk[1] - H, room0 = r;
        let map = S.liveMap(), mapRoom = r;
        const rnd = () => { s = (Math.imul(s, 1103515245) + 12345) >>> 0; return s >>> 16; };
        let hpPrev = -1, vxPrev = 0;
        for (let t = 0; t < (climb || drop || seek ? CLIMB_TICKS : TICKS); t++) {
          if (seek) {
            const cx = px0 + 3, gx = pcols[kind - 3];
            mask = (cx < gx - 2 ? R : cx > gx + 2 ? L : 0) | ((t % 40) < 1 ? A : 0);      // walks at it (a patch in a floor line is crossed on foot), one hop in forty ticks
          } else if (drop) {
            // steers by where Romi will be in 6 ticks (the speed carries it past a 16-px gap otherwise); a plank gap needs a fresh A with DOWN held, an air gap none (A on stone is a jump)
            const cx = px0 + 3 + (vxPrev / 256) * 6, gx = Math.round(dropX * 8 + 4);
            mask = (cx < gx - 1 ? R : cx > gx + 1 ? L : 0) | D | (plankGap && (t % 24) < 2 ? A : 0);
          } else if (climb) {
            // a climber: steer under the room's ceiling gap and jump (A pressed anew every 24 ticks), the way the random steer rarely reaches
            const cx = px0 + 3, gx = gapX * 8 + 4;
            mask = (cx < gx - 3 ? R : cx > gx + 3 ? L : 0) | ((t % 24) < 20 ? A : 0) | (dash ? U : 0);
          } else if (hold-- <= 0) { hold = 4 + rnd() % 40; mask = [L, R, L | A, R | A, A, D, U, R | B, L | B, D | A, 0][rnd() % 11]; }
          const d = S.st(mask);
          if (d.mode !== 1) break;
          if (d.pend >= 0) continue;
          ticks++;
          const px = d.x >> 8, py = d.y >> 8;
          hist.push(NAMES[d.room] + ' m' + mask + ' (' + px + ',' + (py + H) + ') v' + (d.vx >> 4) + ',' + (d.vy >> 4)); if (hist.length > 6) hist.shift();
          let wantSafe = false;
          if (d.room !== mapRoom) { map = S.liveMap(); mapRoom = d.room; wantSafe = true; if (d.room !== room0) { const key = NAMES[room0] + '>' + NAMES[d.room]; crossed.set(key, (crossed.get(key) || 0) + 1); } }
          else if (Math.abs(px - px0) > 7 || Math.abs(py - py0) > 7 || (hpPrev >= 0 && d.hp < hpPrev)) {
            // a bounce back to the safe point (or a heart lost beside thorns): count the thorn patch it came from
            wantSafe = true;
            const { id } = patches[d.room];
            for (let ty = Math.max(0, (py0 - 4) >> 3); ty <= Math.min(15, (py0 + H + 3) >> 3); ty++) for (let tx = Math.max(0, (px0 - 4) >> 3); tx <= Math.min(19, (px0 + W + 3) >> 3); tx++) {
              if (id[ty * 20 + tx] >= 0) { const key = NAMES[d.room] + '#' + id[ty * 20 + tx]; thorn.set(key, (thorn.get(key) || 0) + 1); }
            }
          }
          if (inStone(map, dash, px, py)) {
            map = S.liveMap();
            if (inStone(map, dash, px, py)) {
              inside++;
              if (++run === 1) { incidents++; if (ex.length < 8) ex.push('[' + hist.join(' | ') + '] ' + NAMES[d.room] + ' (' + px + ',' + (py + H) + ') from ' + NAMES[r] + '[' + fk + '] seed ' + seed + ' t' + t); }
            } else run = 0;
          } else run = 0;
          if (wantSafe || (t & 31) === 31) {
            const sp = S.safePoint(); safeChecks++;
            if (!clearBox(map, dash, sp[0], sp[1])) {
              safeBad++; if (ex.length < 8) ex.push('safe point (' + sp[0] + ',' + (sp[1] + H) + ') in ' + NAMES[d.room] + ' from ' + NAMES[r] + '[' + fk + '] seed ' + seed + ' t' + t);
            }
          }
          px0 = px; py0 = py; room0 = d.room; hpPrev = d.hp; vxPrev = d.vx;
        }
      }
    }
  }
  console.log('   random play: ' + runs + ' runs, ' + ticks + ' ticks checked, ' + inside + ' ticks inside stone in ' + incidents + ' incidents, ' + safeChecks + ' safe points checked, ' + safeBad + ' inside stone, thorns or a veil' + (ex.length ? '\n     ' + ex.join('\n     ') : ''));
  check(inside === 0, 'random play: ' + inside + ' ticks inside stone (' + incidents + ' incidents)');
  check(safeBad === 0, 'random play: ' + safeBad + ' safe points inside stone, thorns or a veil');
  // coverage: every edge out of a start room, every thorn patch of a start room
  let edgeMiss = [], patchMiss = [], edgeTot = 0, patchTot = 0;
  for (const r of rooms) {
    for (let d = 0; d < 4; d++) { const to = EXITS[r * 4 + d]; if (to < 0) continue; if (UNREACHED.includes(NAMES[r] + ' ' + DIRN[d])) continue; edgeTot++; if ((crossed.get(NAMES[r] + '>' + NAMES[to]) || 0) < COVER) edgeMiss.push(NAMES[r] + ' ' + DIRN[d]); }
    for (let p = 0; p < patches[r].cnt; p++) { patchTot++; if ((thorn.get(NAMES[r] + '#' + p) || 0) < COVER) patchMiss.push(NAMES[r] + '#' + p); }
  }
  console.log('   coverage: ' + (edgeTot - edgeMiss.length) + ' of ' + edgeTot + ' edges crossed ' + COVER + '+ times, ' + (patchTot - patchMiss.length) + ' of ' + patchTot + ' thorn patches bounced ' + COVER + '+ times');
  check(edgeMiss.length === 0, 'coverage: edges never crossed ' + COVER + ' times: ' + edgeMiss.join(', '));
  check(patchMiss.length === 0, 'coverage: thorn patches never bounced ' + COVER + ' times: ' + patchMiss.join(', '));
  return ticks;
}

(async () => {
  M = await require(MODULE)();
  const S = new lib.Sess(M);
  console.log('romis_castle_stone_test: ' + path.basename(bundlePath) + (PART >= 0 ? ' part ' + 'abcd'[PART] : ''));
  const ONLY = process.env.ROMI_STONE_ONLY || '';      // replay | sweep | play: one layer only (a debugging aid; the gate runs all three)
  if (!ONLY || ONLY === 'replay') replays(S);
  if (!ONLY || ONLY === 'sweep') sweep(S);
  if (!ONLY || ONLY === 'play') randomPlay(S);
  console.log('   ' + checks + ' checks in ' + ((Date.now() - t0) / 1000).toFixed(1) + ' s');
  failSummary();
  if (failures) { console.log('romis_castle_stone_test: FAIL (' + failures + ' failed checks)'); process.exit(1); }
  console.log('romis_castle_stone_test: PASS');
})().catch((e) => { console.error(e.stack || e); process.exit(1); });
