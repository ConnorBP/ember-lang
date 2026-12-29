'use strict';
// Button-only Tidewatch campaign bot for scoreboard par calibration (console/tests/scoreboards/pars/calibrate.cjs).
// Plays through harbour/drydock upgrades, sonar pylons, O2 domes, zone portals, and the Pelagic Warden using real buttons only.
const Hm = require('./human.cjs');

const L = 1, R = 2, U = 4, D = 8, A = 16, B = 32, START = 64;
const MODE_TITLE = 0, MODE_HARBOUR = 1, MODE_DIVE = 2, MODE_SUMMARY = 3, MODE_VICTORY = 4;
const TAB_DIVE = 0, TAB_DRYDOCK = 1;
const T_ROCK = 1, T_MASONRY = 3, T_CRYSTAL = 4, T_GATE = 5, T_CRACKED = 6, T_O2_DOME = 11, T_PYLON = 12, T_BELL = 13, T_PORTAL_UP = 14, T_PORTAL_DN = 15;
const UPG_COST = [25, 60, 120, 999999];

const PARAMS = {
  MAP_W: 32, MAP_H: 24, TILE_SZ: 10, FP: 16, CAP_TICKS: +(process.env.TWB_CAP || 216000), O2_LOW: 350,
};

function instrument(src) {
  const head = '@on_tick\nfn tick() {';
  if (src.indexOf(head) < 0 || src.indexOf(head) !== src.lastIndexOf(head)) {
    throw new Error('tidewatch_bot: cannot find unique @on_tick fn tick()');
  }
  const driver = `
fn twb_dump() {
    tracen(g_mode); tracen(g_zone); tracen(g_zone_unlock); tracen(g_harb_tab); tracen(g_harb_cur);
    tracen(p_x); tracen(p_y); tracen(p_hp); tracen(p_max_hp); tracen(p_o2); tracen(p_max_o2);
    tracen(g_pearls); tracen(g_dive_pearls); tracen(g_dive_warden ? 1 : 0);
    tracen(g_lv_hull); tracen(g_lv_o2); tracen(g_lv_thrust); tracen(g_lv_sonar);
    tracen(g_sonar_cd); tracen(g_grap_st); tracen(g_pylon_n); tracen(g_pylon_lit);
    tracen(g_boss_state); tracen(g_boss_hp); tracen(g_boss_weak_t); tracen(g_camp_ticks); tracen(g_dive_score);
    let wn: i64 = boss_weak_seg();
    tracen(g_boss_x[0]); tracen(g_boss_y[0]); tracen(g_boss_x[wn]); tracen(g_boss_y[wn]);
    for (let mut i: i64 = 0; i < 4; i += 1) { tracen(g_pylon_tx[i]); tracen(g_pylon_ty[i]); tracen(g_pylon_on[i]); }
    tracen(g_pk_n);
    for (let mut i: i64 = 0; i < 16; i += 1) { tracen(pk_kind[i]); tracen(pk_x[i]); tracen(pk_y[i]); }
    if (load(60 as i64) != 0) {
        for (let mut i: i64 = 0; i < 768; i += 1) { tracen(g_map[i] as i64); }
    }
}
@on_tick
fn tick() { twb_tick_inner(); twb_dump(); }
`;
  return src.replace(head, 'fn twb_tick_inner() {') + driver;
}

const BASE_N = 31 + 12 + 1 + 48;
function parseDump(text) {
  const v = text.split('\n').filter((x) => x.length).map(Number);
  if (v.length !== BASE_N && v.length !== BASE_N + 768) {
    throw new Error('tidewatch_bot: bad dump length ' + v.length);
  }
  const s = {
    mode: v[0], zone: v[1], zoneUnlock: v[2], tab: v[3], cur: v[4],
    px: Math.floor(v[5] / 16), py: Math.floor(v[6] / 16), hp: v[7], maxHp: v[8], o2: v[9], maxO2: v[10],
    pearls: v[11], divePearls: v[12], wardenDone: v[13] !== 0,
    lvHull: v[14], lvO2: v[15], lvThrust: v[16], lvSonar: v[17],
    sonarCd: v[18], grapSt: v[19], pylonN: v[20], pylonLit: v[21],
    bossState: v[22], bossHp: v[23], bossWeakT: v[24], campTicks: v[25], diveScore: v[26],
    bx0: Math.floor(v[27] / 16), by0: Math.floor(v[28] / 16),
    bwx: Math.floor(v[29] / 16), bwy: Math.floor(v[30] / 16),
    pylons: [], pickups: [],
  };
  for (let i = 0; i < 4; i++) {
    const o = 31 + i * 3;
    if (i < s.pylonN) s.pylons.push({ tx: v[o], ty: v[o + 1], on: v[o + 2] !== 0 });
  }
  const pkN = v[43];
  for (let i = 0; i < Math.min(pkN, 16); i++) {
    const o = 44 + i * 3;
    if (v[o] > 0) s.pickups.push({ kind: v[o], x: v[o + 1], y: v[o + 2] });
  }
  if (v.length > BASE_N) s.map = v.slice(BASE_N);
  return s;
}

const isSolid = (t) => t === T_ROCK || t === T_MASONRY || t === T_CRYSTAL || t === T_GATE || t === T_CRACKED || t === T_PYLON;

function bfs(map, start, goal, allowCrystal = false) {
  const blocked = (x, y) => {
    if (x < 0 || y < 0 || x >= 32 || y >= 24) return true;
    if (x === goal[0] && y === goal[1]) return false;
    const t = map[y * 32 + x];
    if (allowCrystal && t === T_CRYSTAL) return false;
    return isSolid(t);
  };
  const key = (x, y) => y * 32 + x;
  const prev = new Int32Array(768).fill(-2);
  const startK = key(start[0], start[1]);
  const goalK = key(goal[0], goal[1]);
  prev[startK] = -1;
  const qx = [start[0]], qy = [start[1]];
  let qi = 0;
  while (qi < qx.length) {
    const x = qx[qi], y = qy[qi++];
    const ck = key(x, y);
    if (ck === goalK) {
      const p = [];
      for (let k = ck; k !== -1; k = prev[k]) p.unshift([k % 32, (k / 32) | 0]);
      return p;
    }
    if (x < 31 && prev[ck + 1] === -2 && !blocked(x + 1, y)) { prev[ck + 1] = ck; qx.push(x + 1); qy.push(y); }
    if (x > 0 && prev[ck - 1] === -2 && !blocked(x - 1, y)) { prev[ck - 1] = ck; qx.push(x - 1); qy.push(y); }
    if (y < 23 && prev[ck + 32] === -2 && !blocked(x, y + 1)) { prev[ck + 32] = ck; qx.push(x); qy.push(y + 1); }
    if (y > 0 && prev[ck - 32] === -2 && !blocked(x, y - 1)) { prev[ck - 32] = ck; qx.push(x); qy.push(y - 1); }
  }
  return null;
}

function findTiles(map, tid) {
  const out = [];
  for (let y = 0; y < 24; y++) for (let x = 0; x < 32; x++) if (map[y * 32 + x] === tid) out.push([x, y]);
  return out;
}

function runOne(M, H, rawSrc, task) {
  const model = task.model || 'first';
  const seed = task.seed || 1;
  const r = Hm.rng(Hm.seedOf('tidewatch', model, 0, seed));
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
  if (!bp) throw new Error('tidewatch_bot: source too large');
  M.HEAPU8.set(bytes, bp);
  const rc = M._ec_load(bytes.length, 1);
  if (rc !== 0) throw new Error('tidewatch_bot: load failed rc ' + rc + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
  M._ec_log_clear();

  let s = null;
  let map = null;
  let ticks = 0;
  let deaths = 0;
  let lastZone = -1;
  let lastDbg = 0;
  let harbTicks = 0;
  let triedPk = new Set();
  const seenZones = new Set();
  let seenBoss = false;
  const splits = [];

  const step = (mask, wantMap = false) => {
    M.HEAP32[saves() + 60] = wantMap ? 1 : 0;
    const trc = M._ec_tick(mask);
    M.HEAP32[saves() + 60] = 0;
    if (trc !== 0) throw new Error('tidewatch_bot: tick trap ' + trc + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
    const txt = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len());
    M._ec_log_clear();
    s = parseDump(txt);
    if (wantMap && s.map) map = s.map;
    ticks++;
    if (process.env.TWB_DEBUG && ticks - lastDbg >= 1000) {
      lastDbg = ticks;
      console.log('DBG t=' + ticks + ' mode=' + s.mode + ' z=' + s.zone + ' pos=' + s.px + ',' + s.py +
        ' hp=' + s.hp + ' o2=' + s.o2 + ' p=' + s.pearls + '/' + s.divePearls +
        ' lv=' + s.lvHull + '/' + s.lvO2 + '/' + s.lvThrust + '/' + s.lvSonar +
        ' py=' + s.pylonLit + '/' + s.pylonN + ' b=' + s.bossState + ':' + s.bossHp + ':' + s.bossWeakT + ' d=' + deaths);
    }
    return s;
  };

  const pause = (lo, hi) => {
    if (hi <= 0) return;
    const n = Hm.uniform(r, lo, hi);
    for (let i = 0; i < n && ticks < PARAMS.CAP_TICKS && s.mode === MODE_DIVE && s.o2 > PARAMS.O2_LOW + 120; i++) step(0);
  };

  const swimTo = (goal, maxTicks = 280, exact = false) => {
    step(0, true);
    const start = [Math.floor((s.px + 5) / 10), Math.floor((s.py + 4) / 10)];
    const path = bfs(map, start, goal, true);
    if (!path) return false;
    let idx = 1;
    let t = 0;
    let lastPos = s.px + ',' + s.py, stall = 0;
    while (idx < path.length && t++ < maxTicks && ticks < PARAMS.CAP_TICKS && s.mode === MODE_DIVE) {
      const prevZ = s.zone;
      const to = path[idx];
      const prev = idx > 0 ? path[idx - 1] : to;
      // Player hitbox is (p_x+1, p_y+1, 9, 7); p_x=tx*10 (x in [tx*10+1,tx*10+9]) and p_y=ty*10 (y in [ty*10+1,ty*10+7])
      // fit cleanly through every 1-tile corridor and doorway with zero corner clipping.
      const targetX = to[0] * 10;
      const targetY = to[1] * 10;
      const dx = targetX - s.px, dy = targetY - s.py;
      const tol = (exact && idx === path.length - 1) ? 1 : 2;
      if (Math.abs(dx) <= tol && Math.abs(dy) <= tol) { idx++; continue; }
      let mask = 0;
      if (to[0] !== prev[0]) {
        // Horizontal step: align y tightly before sliding sideways past ceilings/floors.
        if (Math.abs(dy) > 0) mask |= dy > 0 ? D : U;
        if (Math.abs(dy) <= 1 && Math.abs(dx) > 0) mask |= dx > 0 ? R : L;
      } else {
        // Vertical step: align x tightly before sliding through 1-tile doorways.
        if (Math.abs(dx) > 0) mask |= dx > 0 ? R : L;
        if (Math.abs(dx) <= 1 && Math.abs(dy) > 0) mask |= dy > 0 ? D : U;
      }
      if (mask === 0) {
        if (dx !== 0) mask |= dx > 0 ? R : L;
        if (dy !== 0) mask |= dy > 0 ? D : U;
      }
      const ahead = map[to[1] * 32 + to[0]];
      if (ahead === T_CRYSTAL && s.grapSt === 0) mask |= A;
      step(mask);
      if (s.zone !== prevZ) return s.mode === MODE_DIVE;
      const curPos = s.px + ',' + s.py;
      if (curPos === lastPos) { stall++; if (stall > 24) break; } else { stall = 0; lastPos = curPos; }
    }
    return s.mode === MODE_DIVE;
  };

  // Start from title
  step(0, true);
  for (let i = 0; i < 60 && s.mode === MODE_TITLE; i++) step(i === 10 ? START : 0);

  while (ticks < PARAMS.CAP_TICKS) {
    if (s.wardenDone || s.mode === MODE_VICTORY) break;
    if (s.mode === MODE_SUMMARY) {
      if (!s.wardenDone) deaths++;
      for (let i = 0; i < 40; i++) step(0);
      step(A); step(0);
      continue;
    }
    if (s.mode === MODE_HARBOUR) {
      harbTicks++;
      if (harbTicks > 40) { harbTicks = 0; step(START); step(0); continue; }
      // Visit Drydock to buy HULL (crush depth!) first, then O2/THRUST/SONAR once Hull is maxed.
      const lvs = [s.lvHull, s.lvO2, s.lvThrust, s.lvSonar];
      let buyBay = -1;
      if (lvs[0] < 4) {
        if (s.pearls >= UPG_COST[lvs[0] - 1]) buyBay = 0;
      } else {
        for (let bay = 1; bay < 4; bay++) {
          if (lvs[bay] < 4 && s.pearls >= UPG_COST[lvs[bay] - 1]) { buyBay = bay; break; }
        }
      }
      if (s.tab === TAB_DRYDOCK) {
        if (buyBay >= 0) {
          if (s.cur !== buyBay) step(s.cur < buyBay ? D : U);
          else { step(A); step(0); }
        } else {
          step(L);
        }
        continue;
      }
      if (s.tab === TAB_DIVE) {
        if (buyBay >= 0) {
          step(R); // open Drydock tab
        } else {
          // Drop into the deepest unlocked zone safe for our Hull
          let targetZ = 0;
          const maxSafe = Math.min(3, s.lvHull - 1);
          for (let z = maxSafe; z >= 0; z--) {
            if (((s.zoneUnlock >> z) & 1) !== 0) { targetZ = z; break; }
          }
          if (s.cur !== targetZ) step(s.cur < targetZ ? D : U);
          else { step(A); step(0); }
        }
      } else {
        step(L);
      }
      continue;
    }
    if (s.mode !== MODE_DIVE) { step(A); continue; }
    harbTicks = 0;

    if (s.zone !== lastZone) {
      if (process.env.TWB_DEBUG) console.log('ZONE ' + s.zone + ' t=' + ticks + ' camp=' + s.campTicks + ' hp=' + s.hp + ' lvH=' + s.lvHull + ' o2=' + s.o2 + ' pearls=' + s.pearls + '/' + s.divePearls);
      if (s.zone > lastZone && lastZone >= 0) splits.push(s.campTicks);
      lastZone = s.zone;
      triedPk = new Set();
      if (!seenZones.has(s.zone)) {
        seenZones.add(s.zone);
        pause(m.puzzleLo, m.puzzleHi);
      } else {
        pause(m.pauseLo, m.pauseHi);
      }
      if (s.mode !== MODE_DIVE) continue;
    }

    step(0, true);
    const curT = [Math.floor((s.px + 5) / 10), Math.floor((s.py + 4) / 10)];

    // 1. Recharge O2 if low (stay until nearly full so we don't ping-pong)
    if (s.o2 < PARAMS.O2_LOW) {
      const domes = findTiles(map, T_O2_DOME).concat(findTiles(map, T_BELL));
      if (domes.length) {
        domes.sort((a, b) => (Math.abs(a[0] - curT[0]) + Math.abs(a[1] - curT[1])) - (Math.abs(b[0] - curT[0]) + Math.abs(b[1] - curT[1])));
        swimTo(domes[0], 320, true);
        let waitT = 0;
        while (s.mode === MODE_DIVE && s.o2 < s.maxO2 - 30 && waitT++ < 150 && ticks < PARAMS.CAP_TICKS) {
          step(0);
        }
        continue;
      }
    }

    // 2. Boss fight in Zone 3
    if (s.zone === 3 && s.bossState === 1) {
      if (!seenBoss) { seenBoss = true; pause(m.pauseLo, m.pauseHi); if (s.mode !== MODE_DIVE) continue; }
      const dhx = s.bx0 - s.px, dhy = s.by0 - s.py;
      if (s.bossWeakT <= 0 && s.sonarCd <= 0 && dhx * dhx + dhy * dhy <= 56 * 56) {
        step(B);
        continue;
      }
      if (s.bossWeakT > 0) {
        const dx = s.bwx - s.px, dy = s.bwy - s.py;
        let mask = 0;
        if (Math.abs(dx) > 4) mask |= dx > 0 ? R : L;
        if (Math.abs(dy) > 4) mask |= dy > 0 ? D : U;
        if (dx * dx + dy * dy <= 34 * 34 && s.grapSt === 0) mask |= A;
        step(mask);
      } else {
        let mask = 0;
        if (Math.abs(dhx) > 18) mask |= dhx > 0 ? R : L;
        if (Math.abs(dhy) > 18) mask |= dhy > 0 ? D : U;
        step(mask | (s.sonarCd <= 0 ? B : 0));
      }
      continue;
    }

    // 3. Light unlit pylons via sonar (B)
    const unlit = s.pylons.find((pl) => !pl.on);
    if (unlit) {
      const dx = unlit.tx * 10 + 5 - (s.px + 5), dy = unlit.ty * 10 + 5 - (s.py + 4);
      if (dx * dx + dy * dy <= 52 * 52 && s.sonarCd <= 0) {
        step(B);
      } else {
        swimTo([unlit.tx, unlit.ty]);
      }
      continue;
    }

    // 4. Collect reachable pearls/relics before diving deeper if Hull isn't maxed yet
    if (s.lvHull < 4 && s.pickups.length > 0 && s.o2 > PARAMS.O2_LOW + 120) {
      let bestPk = null, bestKey = null, bestDist = 1e9;
      for (const pk of s.pickups) {
        const pt = [Math.floor(pk.x / 10), Math.floor(pk.y / 10)];
        if (pt[0] < 0 || pt[1] < 0 || pt[0] >= 32 || pt[1] >= 24) continue;
        const pkKey = pt[0] + ',' + pt[1];
        if (triedPk.has(pkKey) || isSolid(map[pt[1] * 32 + pt[0]])) continue;
        const d = Math.abs(pt[0] - curT[0]) + Math.abs(pt[1] - curT[1]);
        if (d < bestDist && bfs(map, curT, pt, false)) { bestDist = d; bestPk = pt; bestKey = pkKey; }
      }
      if (bestPk) {
        triedPk.add(bestKey);
        swimTo(bestPk, 160);
        if (s.mode === MODE_DIVE && s.grapSt === 0) { step(A); }
        continue;
      }
    }

    // 4b. If we can already afford the next Hull upgrade (or we're at our safe depth cap with no pearls left), ascend to bank 100%!
    const needHull = s.lvHull < 4 && (s.pearls + s.divePearls >= UPG_COST[s.lvHull - 1] || s.zone >= s.lvHull - 1);
    if (needHull) {
      const ups = findTiles(map, T_PORTAL_UP);
      if (ups.length) {
        const prevZ = s.zone;
        const prevMode = s.mode;
        swimTo(ups[0], 320);
        if (s.zone !== prevZ || s.mode !== prevMode) continue;
      }
    }

    // 5. Descend portal when unlocked
    const portals = findTiles(map, T_PORTAL_DN);
    if (portals.length) {
      swimTo(portals[0]);
      continue;
    }

    step(s.sonarCd <= 0 ? B : R);
  }

  const done = s.wardenDone ? 1 : 0;
  return { row: [seed, done, Math.floor(s.campTicks / 60), s.campTicks, 0, deaths, splits] };
}

module.exports = { PARAMS, runOne };
