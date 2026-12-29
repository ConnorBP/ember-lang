'use strict';
// Button-only Mosskeep campaign bot for scoreboard par calibration (console/tests/scoreboards/pars/calibrate.cjs).
// Reads state via harness field expressions and drives the player purely through real button masks (L/R/U/D/A/B/START).
const Hm = require('./human.cjs');

const L = 1, R = 2, U = 4, D = 8, A = 16, START = 64;
const M_TITLE = 0, M_INTRO = 1, M_PLAY = 2, M_VICTORY = 3, M_OVER = 4;
const T_PORTAL = 12, T_SPIKE_CYC = 18;
const BOSS_DEFEATED = 3;

const PARAMS = {
  ROOM_W: 24, ROOM_H: 18, TILE_PX: 12, CAP_TICKS: 216000,
  ROOM_KEYS: [[12, 2], [14, 2], [20, 14], [19, 14], [20, 14], null],
  ROOM_DOORS: [[21, 8], [21, 8], [21, 8], [21, 8], [21, 8], null],
  ROOM_SWITCH: [[12, 15], null, [2, 15], null, [11, 2], null],
  ROOM_UPG: [null, [15, 14], null, [19, 3], null, null],
  ROOM_BRAZ: [
    [],
    [[19, 3]],
    [[4, 2], [11, 2], [4, 15]],
    [[11, 3], [15, 3], [11, 13], [15, 13]],
    [[13, 6], [13, 11]],
    [[7, 4], [16, 4], [7, 13], [16, 13]],
  ],
  ROOM_PLATES: [
    [[21, 14]],
    [[2, 3], [9, 3]],
    [],
    [[8, 2], [8, 15]],
    [[14, 14]],
    [],
  ],
};

function instrument(src) {
  const head = '@on_tick\nfn tick() {';
  if (src.indexOf(head) < 0 || src.indexOf(head) !== src.lastIndexOf(head)) {
    throw new Error('mosskeep_bot: cannot find unique @on_tick fn tick()');
  }
  const driver = `
fn mkb_dump() {
    let r: i64 = g_room;
    tracen(g_mode); tracen(r); tracen(g_px); tracen(g_py); tracen(g_hp); tracen(g_max_hp);
    tracen(g_keys); tracen(g_has_lance); tracen(g_has_ward); tracen(g_dead ? 1 : 0);
    tracen(g_boss_state); tracen(g_boss_hp); tracen(g_boss_x); tracen(g_boss_y); tracen(g_boss_act);
    tracen(rm_sw_done[r]); tracen(rm_plate_done[r]); tracen(rm_braz_done[r]); tracen(rm_braz_mask[r]);
    tracen(rm_door_open[r]); tracen(rm_key_taken[r]); tracen(rm_upg_taken[r]); tracen(g_score);
    tracen(puzzles_spike_phase());
    for (let mut i: i64 = 0; i < 2; i += 1) { tracen(blocks[i].active); tracen(blocks[i].tx); tracen(blocks[i].ty); }
    for (let mut i: i64 = 0; i < 6; i += 1) { tracen(enemies[i].active); tracen(enemies[i].x); tracen(enemies[i].y); }
    if (load(60 as i64) != 0) {
        for (let mut ty: i64 = 0; ty < 18; ty += 1) {
            for (let mut tx: i64 = 0; tx < 24; tx += 1) {
                let solid: i64 = tm_has_flag(tx, ty, TM_SOLID) ? 256 : 0;
                let haz: i64 = tm_has_flag(tx, ty, TM_HAZARD) ? 512 : 0;
                tracen(tm_get(tx, ty) + solid + haz);
            }
        }
    }
}
@on_tick
fn tick() { mkb_tick_inner(); mkb_dump(); }
`;
  return src.replace(head, 'fn mkb_tick_inner() {') + driver;
}

const BASE_N = 24 + 6 + 18;
function parseDump(text) {
  const v = text.split('\n').filter((x) => x.length).map(Number);
  if (v.length !== BASE_N && v.length !== BASE_N + 432) {
    throw new Error('mosskeep_bot: bad dump length ' + v.length);
  }
  const s = {
    mode: v[0], room: v[1], px: Math.floor(v[2] / 256), py: Math.floor(v[3] / 256),
    hp: v[4], maxHp: v[5], keys: v[6], lance: v[7], ward: v[8], dead: v[9] !== 0,
    bossState: v[10], bossHp: v[11], bx: Math.floor(v[12] / 256), by: Math.floor(v[13] / 256),
    bossAct: v[14],
    swDone: v[15], plateDone: v[16], brazDone: v[17], brazMask: v[18],
    doorOpen: v[19], keyTaken: v[20], upgTaken: v[21], score: v[22],
    spikePhase: v[23],
    blocks: [
      { active: v[24], tx: v[25], ty: v[26] },
      { active: v[27], tx: v[28], ty: v[29] },
    ],
    enemies: [],
  };
  for (let i = 0; i < 6; i++) {
    const o = 30 + i * 3;
    if (v[o]) s.enemies.push({ x: Math.floor(v[o + 1] / 256), y: Math.floor(v[o + 2] / 256) });
  }
  if (v.length > BASE_N) s.tiles = v.slice(BASE_N);
  return s;
}

function tileOf(px, py) { return [Math.floor((px + 4) / 12), Math.floor((py + 4) / 12)]; }
function insideTile(s, t) { return s.px >= t[0] * 12 && s.px <= t[0] * 12 + 4 && s.py >= t[1] * 12 && s.py <= t[1] * 12 + 4; }
function towards(v, lo, hi, minus, plus) { return v < lo ? plus : (v > hi ? minus : 0); }

function bfsPath(tiles, blocks, start, goal, allowGoalBlocked = true) {
  const blocked = (x, y) => {
    if (x < 0 || y < 0 || x >= 24 || y >= 18) return true;
    if (allowGoalBlocked && x === goal[0] && y === goal[1]) return false;
    const v = tiles[y * 24 + x];
    const t = v & 255;
    if ((v & 256) || (v & 512) || t === T_PORTAL) return true;
    return blocks.some((b) => b.active && b.tx === x && b.ty === y);
  };
  const key = (x, y) => y * 24 + x;
  const prev = new Map([[key(start[0], start[1]), null]]);
  const q = [start];
  while (q.length) {
    const [x, y] = q.shift();
    if (x === goal[0] && y === goal[1]) {
      const p = [];
      for (let k = key(x, y); k !== null; k = prev.get(k)) p.unshift([k % 24, Math.floor(k / 24)]);
      return p;
    }
    for (const [dx, dy] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) {
      const nx = x + dx, ny = y + dy;
      if (!blocked(nx, ny) && !prev.has(key(nx, ny))) {
        prev.set(key(nx, ny), key(x, y));
        q.push([nx, ny]);
      }
    }
  }
  return null;
}

// Find a walkable tile with clear cardinal line-of-sight to target (tx, ty) for firing the Solar Lance.
function findBrazierStand(tiles, blocks, start, target) {
  const dirs = [[0, 1], [0, -1], [1, 0], [-1, 0]];
  let best = null;
  for (const [dx, dy] of dirs) {
    for (let dist = 1; dist <= 12; dist++) {
      const x = target[0] + dx * dist, y = target[1] + dy * dist;
      if (x < 0 || y < 0 || x >= 24 || y >= 18) break;
      const v = tiles[y * 24 + x];
      if (v & 256) break; // solid stops lance bolt
      if ((v & 512) || (v & 255) === T_PORTAL || (v & 255) === T_SPIKE_CYC) continue;
      if (blocks.some((b) => b.active && b.tx === x && b.ty === y)) break;
      const p = bfsPath(tiles, blocks, start, [x, y], false);
      if (p) {
        if (!best || p.length < best.path.length) {
          const faceMask = dx === 0 ? (dy > 0 ? U : D) : (dx > 0 ? L : R);
          best = { pos: [x, y], path: p, faceMask };
        }
        break;
      }
    }
  }
  return best;
}

function runOne(M, H, rawSrc, task) {
  const model = task.model || 'first';
  const seed = task.seed || 1;
  const r = Hm.rng(Hm.seedOf('mosskeep', model, 0, seed));
  const m = Hm.MODELS[model];
  const enc = new TextEncoder();
  const saves = () => M._ec_saves() >> 2;
  const p = saves();
  for (let i = 0; i < M._ec_save_count(); i++) M.HEAP32[p + i] = 0;
  M._ec_set_limits(50000000, 50000000, 256);
  M._ec_set_seed(seed);
  M._ec_log_clear();
  const bytes = enc.encode(instrument(rawSrc));
  const bp = M._ec_src_buffer(bytes.length);
  if (!bp) throw new Error('mosskeep_bot: source too large');
  M.HEAPU8.set(bytes, bp);
  const rc = M._ec_load(bytes.length, 1);
  if (rc !== 0) throw new Error('mosskeep_bot: load failed rc ' + rc + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
  M._ec_log_clear();

  let tiles = null;
  let s = null;
  let ticks = 0;
  let deaths = 0;
  let lastRoom = -1;
  const splits = [];
  let pauseT = 0;

  const step = (mask, wantTiles = false) => {
    M.HEAP32[saves() + 60] = wantTiles ? 1 : 0;
    const trc = M._ec_tick(mask);
    M.HEAP32[saves() + 60] = 0;
    if (trc !== 0) throw new Error('mosskeep_bot: tick trap ' + trc + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
    const txt = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len());
    M._ec_log_clear();
    s = parseDump(txt);
    if (wantTiles && s.tiles) tiles = s.tiles;
    ticks++;
    return s;
  };

  const pause = (lo, hi) => {
    if (hi <= 0) return;
    const n = Hm.uniform(r, lo, hi);
    for (let i = 0; i < n && ticks < PARAMS.CAP_TICKS && s.mode === M_PLAY; i++) step(0);
  };

  const walkPath = (path, maxPerTile = 180) => {
    for (let i = 1; i < path.length && ticks < PARAMS.CAP_TICKS && s.mode === M_PLAY && !s.dead; i++) {
      const from = path[i - 1], to = path[i];
      // Wait for cycling spikes to retract before stepping onto them.
      if (tiles && (tiles[to[1] * 24 + to[0]] & 255) === T_SPIKE_CYC) {
        let w = 0;
        while (s.spikePhase !== 0 && w++ < 120 && ticks < PARAMS.CAP_TICKS && s.mode === M_PLAY && !s.dead) step(0);
      }
      let n = 0;
      while (!insideTile(s, to) && ticks < PARAMS.CAP_TICKS && s.mode === M_PLAY && !s.dead) {
        if (++n > maxPerTile) return false;
        const near = s.enemies.some((e) => Math.abs(e.x - s.px) < 16 && Math.abs(e.y - s.py) < 16);
        let mask;
        if (to[0] !== from[0]) mask = towards(s.py, from[1] * 12 + 1, from[1] * 12 + 3, U, D) || (to[0] > from[0] ? R : L);
        else mask = towards(s.px, from[0] * 12 + 1, from[0] * 12 + 3, L, R) || (to[1] > from[1] ? D : U);
        step(mask | (near && (n % 10 === 0) ? A : 0));
      }
    }
    return s.mode === M_PLAY && !s.dead;
  };

  const pushBlockTo = (bi, plate) => {
    let tries = 0;
    while (tries++ < 24 && ticks < PARAMS.CAP_TICKS && s.mode === M_PLAY) {
      step(0, true);
      const b = s.blocks[bi];
      if (!b || !b.active || (b.tx === plate[0] && b.ty === plate[1])) return true;
      const dx = Math.sign(plate[0] - b.tx);
      const dy = Math.sign(plate[1] - b.ty);
      const candidates = [];
      if (dx !== 0) candidates.push([dx, 0]);
      if (dy !== 0) candidates.push([0, dy]);
      let pushed = false;
      for (const [px, py] of candidates) {
        const pushFrom = [b.tx - px, b.ty - py];
        const dest = [b.tx + px, b.ty + py];
        if (dest[0] < 0 || dest[1] < 0 || dest[0] >= 24 || dest[1] >= 18) continue;
        if (tiles[dest[1] * 24 + dest[0]] & 256) continue;
        const path = bfsPath(tiles, s.blocks, tileOf(s.px, s.py), pushFrom, false);
        if (!path) continue;
        walkPath(path);
        const mask = px > 0 ? R : (px < 0 ? L : (py > 0 ? D : U));
        const ox = b.tx, oy = b.ty;
        for (let k = 0; k < 50 && ticks < PARAMS.CAP_TICKS && s.mode === M_PLAY; k++) {
          step(mask);
          if (s.blocks[bi].tx !== ox || s.blocks[bi].ty !== oy) { pushed = true; break; }
        }
        if (pushed) break;
      }
      if (!pushed) return false;
    }
    return false;
  };

  // Start game from title
  step(0, true);
  for (let i = 0; i < 60 && s.mode === M_TITLE; i++) step(i === 10 ? START : 0);
  for (let i = 0; i < 120 && s.mode === M_INTRO; i++) step(i % 20 === 0 ? A : 0);

  let stuckCount = 0;
  while (ticks < PARAMS.CAP_TICKS && deaths < 100) {
    if (s.mode === M_VICTORY) break;
    if (s.mode === M_OVER) {
      deaths++;
      if (process.env.MKB_DEBUG) console.log('DEATH #' + deaths + ' room=' + s.room + ' t=' + ticks);
      for (let i = 0; i < 45; i++) step(0);
      step(A); step(0);
      stuckCount = 0;
      continue;
    }
    if (s.room !== lastRoom) {
      if (process.env.MKB_DEBUG) console.log('ENTER room=' + s.room + ' t=' + ticks + ' hp=' + s.hp + ' deaths=' + deaths);
      if (lastRoom >= 0 && s.room > lastRoom) splits.push(ticks);
      lastRoom = s.room;
      stuckCount = 0;
      if (s.room < 5) pause(m.puzzleLo, m.puzzleHi);
    }
    if (s.dead) { step(0); continue; }

    step(0, true);
    const room = s.room;
    const start = tileOf(s.px, s.py);

    // Room 5: Warden Vael - light the 4 Sanctum braziers to trigger the hearth beam (2 dmg + stagger),
    // hit Vael while staggered (bossAct == 4), and walk east after defeat.
    if (room === 5) {
      if (s.bossState === BOSS_DEFEATED) {
        const pe = bfsPath(tiles, s.blocks, start, [20, 8], true);
        if (pe) walkPath(pe);
        for (let k = 0; k < 80 && s.mode === M_PLAY; k++) step(R);
        continue;
      }
      if (s.bossState === 0 && start[0] < 7) {
        const pw = bfsPath(tiles, s.blocks, start, [8, 8], true);
        if (pw) walkPath(pw);
        continue;
      }
      if (s.bossAct === 4) {
        const bdx = (s.bx + 4) - s.px;
        const bdy = (s.by + 4) - s.py;
        const alignMask = Math.abs(bdx) <= Math.abs(bdy)
          ? (Math.abs(bdx) > 6 ? (bdx > 0 ? R : L) : (bdy > 0 ? D : U))
          : (Math.abs(bdy) > 6 ? (bdy > 0 ? D : U) : (bdx > 0 ? R : L));
        if (Math.abs(bdx) <= 6 || Math.abs(bdy) <= 6) {
          step(alignMask); step(0);
          for (let k = 0; k < 22 && s.bossAct === 4 && s.mode === M_PLAY && !s.dead; k++) step(0);
          step(A);
        } else {
          step(alignMask);
        }
        continue;
      }
      const braz5 = PARAMS.ROOM_BRAZ[5];
      let litOne = false;
      for (let bi = 0; bi < braz5.length; bi++) {
        if (s.brazMask & (1 << bi)) continue;
        const stand = findBrazierStand(tiles, s.blocks, start, braz5[bi]);
        if (!stand) continue;
        if (process.env.MKB_DEBUG) console.log('R5 BRAZ ' + bi + ' hp=' + s.hp + ' bossHp=' + s.bossHp + ' mask=' + s.brazMask);
        walkPath(stand.path);
        if (s.mode !== M_PLAY || s.dead) break;
        step(stand.faceMask); step(0);
        for (let k = 0; k < 26 && s.mode === M_PLAY && !s.dead; k++) step(0);
        step(A);
        for (let k = 0; k < 45 && !(s.brazMask & (1 << bi)) && s.bossAct !== 4 && s.mode === M_PLAY && !s.dead; k++) step(0);
        litOne = true;
        break;
      }
      if (!litOne) step(ticks % 16 < 8 ? U : D);
      continue;
    }

    let acted = false;

    // 1. Grab Solar Lance / upgrade if reachable
    const upg = PARAMS.ROOM_UPG[room];
    if (upg && !s.upgTaken) {
      const pUp = bfsPath(tiles, s.blocks, start, upg, true);
      if (pUp) { walkPath(pUp); for (let i = 0; i < 10 && !s.upgTaken; i++) step(0); acted = true; }
    }

    // 2. Hit switch if undone
    const sw = PARAMS.ROOM_SWITCH[room];
    if (!acted && sw && !s.swDone) {
      const pSw = bfsPath(tiles, s.blocks, start, sw, true);
      if (pSw) {
        walkPath(pSw);
        for (let i = 0; i < 20 && !s.swDone && s.mode === M_PLAY; i++) step(i % 6 === 0 ? A : 0);
        acted = true;
      }
    }

    // 3. Push blocks onto plates if undone
    const plates = PARAMS.ROOM_PLATES[room] || [];
    if (!acted && plates.length > 0 && !s.plateDone) {
      for (let bi = 0; bi < plates.length; bi++) {
        if (s.blocks[bi] && s.blocks[bi].active && (s.blocks[bi].tx !== plates[bi][0] || s.blocks[bi].ty !== plates[bi][1])) {
          if (pushBlockTo(bi, plates[bi])) { acted = true; break; }
        }
      }
    }

    // 4. Light unlit braziers if we have the Solar Lance
    const brazs = PARAMS.ROOM_BRAZ[room] || [];
    if (!acted && brazs.length > 0 && !s.brazDone && s.lance) {
      for (let bi = 0; bi < brazs.length; bi++) {
        if (s.brazMask & (1 << bi)) continue;
        const stand = findBrazierStand(tiles, s.blocks, start, brazs[bi]);
        if (!stand) continue;
        walkPath(stand.path);
        step(stand.faceMask); step(0);
        for (let k = 0; k < 26; k++) step(0);
        step(A);
        for (let k = 0; k < 60 && !(s.brazMask & (1 << bi)) && s.mode === M_PLAY; k++) step(0);
        acted = true;
        break;
      }
    }

    // 5. Pick up key if reachable
    const kt = PARAMS.ROOM_KEYS[room];
    if (!acted && kt && !s.keyTaken) {
      const pk = bfsPath(tiles, s.blocks, start, kt, true);
      if (pk) {
        walkPath(pk);
        for (let k = 0; k < 10 && !s.keyTaken && s.mode === M_PLAY; k++) step(0);
        acted = true;
      }
    }

    // 6. Open east door and exit
    const dr = PARAMS.ROOM_DOORS[room];
    if (!acted && dr && (s.keyTaken || s.doorOpen || s.keys > 0)) {
      const pd = bfsPath(tiles, s.blocks, start, [dr[0] - 1, dr[1]], true);
      if (pd) {
        walkPath(pd);
        for (let k = 0; k < 160 && s.room === room && s.mode === M_PLAY; k++) step(R);
        acted = true;
      }
    }

    if (!acted) {
      stuckCount++;
      if (process.env.MKB_DEBUG && stuckCount === 1) {
        console.log('STUCK room=' + room + ' pos=' + start + ' hp=' + s.hp + ' lance=' + s.lance + ' sw=' + s.swDone + ' pl=' + s.plateDone + ' br=' + s.brazDone + '/' + s.brazMask + ' key=' + s.keyTaken + '/' + s.keys + ' door=' + s.doorOpen + ' blk=' + JSON.stringify(s.blocks));
      }
      step(A);
      if (stuckCount > 80) break;
    } else {
      stuckCount = 0;
      pause(m.pauseLo, m.pauseHi);
    }
  }

  const done = s.mode === M_VICTORY ? 1 : 0;
  return { row: [seed, done, Math.floor(ticks / 60), ticks, 0, deaths, splits] };
}

module.exports = { PARAMS, runOne };
