'use strict';
// A deterministic planner that plays UPDRAFT through button masks only. At each landing (and every few ticks in
// the air) it simulates the cart's exact tick (same integer rules as model.cjs / physics.ember, including drifting
// ledges and patrolling bats) for the "hold a direction for s ticks, then release" family, and flies the policy that
// lands on the highest safe ledge. It never reads the generator: only the dumped world (which includes 64 px of off-screen lookahead, a little more than a screen shows).
const FP = 256, W = 160;
const HDR = 26, LG = 12, HZ = 8, PK = 4;
const DUMP_LEN = HDR + 32 * LG + 8 * HZ + 16 * PK;

function parseDump(text) {
  if (text.indexOf('log full') >= 0) throw new Error('log full');
  const v = text.split('\n').filter((s) => s.length).map(Number);
  if (v.length !== DUMP_LEN) throw new Error('bad dump length ' + v.length);
  const s = { mode: v[0], paused: v[1], t: v[2], x: v[3], alt: v[4], vx: v[5], vy: v[6], cam: v[7], height: v[8], score: v[9], boost: v[10], liftT: v[11], liftV: v[12], invul: v[13], shield: v[14], land: v[15], full: v[16], knock: v[17], sparks: v[18], flareCd: v[19], flareT: v[20], tier: v[21], seed: v[22], bestH: v[23], newBest: v[24], rows: v[25], ledges: [], hazards: [], picks: [] };
  let o = HDR;
  for (let i = 0; i < 32; i++, o += LG) s.ledges.push({ i, on: v[o], lx: v[o + 1], alt: v[o + 2], w: v[o + 3], kind: v[o + 4], st: v[o + 5], pad: v[o + 6], amp: v[o + 7], off: v[o + 8], sdir: v[o + 9], spd: v[o + 10], t: v[o + 11] });
  for (let i = 0; i < 8; i++, o += HZ) s.hazards.push({ i, on: v[o], kind: v[o + 1], x: v[o + 2], alt: v[o + 3], x0: v[o + 4], x1: v[o + 5], t: v[o + 6], sdir: v[o + 7] });
  for (let i = 0; i < 16; i++, o += PK) s.picks.push({ i, on: v[o], kind: v[o + 1], x: v[o + 2], alt: v[o + 3] });
  return s;
}

// the Ember appended to the cart that produces exactly DUMP_LEN numbers per tick
const DUMP_EMBER = `
fn ud_b(v: bool) -> i64 { return v ? 1 : 0; }
fn ud_dump() {
    tracen(g_mode); tracen(ud_b(g_paused)); tracen(g_t); tracen(g_x); tracen(g_alt); tracen(g_vx); tracen(g_vy); tracen(g_cam);
    tracen(g_height); tracen(g_score); tracen(g_boost); tracen(g_lift_t); tracen(g_lift_v); tracen(g_invul_t); tracen(ud_b(g_shield));
    tracen(g_land_slot); tracen(g_pool_full); tracen(g_knockouts); tracen(g_sparks); tracen(g_flare_cd); tracen(g_flare_t); tracen(g_tier);
    tracen(g_run_seed); tracen(g_best_h); tracen(ud_b(g_new_best)); tracen(gs_rows);
    for (let mut i: i64 = 0; i < 32; i += 1) {
        tracen(lg_on[i]); tracen(ledge_lx(i)); tracen(lg_alt[i]); tracen(lg_w[i]); tracen(lg_kind[i]); tracen(lg_st[i]); tracen(lg_pad[i]);
        tracen(lg_amp[i]); tracen(lg_off[i]); tracen(lg_sdir[i]); tracen(lg_spd[i]); tracen(lg_t[i]);
    }
    for (let mut i: i64 = 0; i < 8; i += 1) {
        tracen(hz_on[i]); tracen(hz_kind[i]); tracen(hz_x[i]); tracen(hz_alt[i]); tracen(hz_x0[i]); tracen(hz_x1[i]); tracen(hz_t[i]); tracen(hz_sdir[i]);
    }
    for (let mut i: i64 = 0; i < 16; i += 1) { tracen(pk_on[i]); tracen(pk_kind[i]); tracen(pk_x[i]); tracen(pk_alt[i]); }
}
`;

function spanHits(a0, a1, lx, w) { return (a0 < lx + w && a1 > lx) || (a0 - W < lx + w && a1 - W > lx); }


// One cart tick of the player on a dumped state (before the tick): the model that model-parity is checked against.
// Returns the predicted { x, alt, vx, vy, boost, liftT, liftV, land } after ledges_update and player_update.
function stepPlayer(C, s, dir) {
  const off = s.ledges.map((l) => l.off), sd = s.ledges.map((l) => l.sdir), nom = s.ledges.map((l) => l.lx - (Math.trunc((l.off + l.amp * FP) / FP) - l.amp));
  for (let i = 0; i < 32; i++) {
    const l = s.ledges[i]; if (!l.on || l.kind !== 2) continue;
    const lim = l.amp * FP; off[i] += sd[i] * l.spd;
    if (off[i] >= lim) { off[i] = lim; sd[i] = -1; } else if (off[i] <= -lim) { off[i] = -lim; sd[i] = 1; }
  }
  let { x, vx, alt, vy, liftT, liftV, boost } = s;
  if (dir !== 0) { vx += (vx * dir < 0) ? dir * (C.ACC + C.FRIC) : dir * C.ACC; if (vx > C.VXMAX) vx = C.VXMAX; if (vx < -C.VXMAX) vx = -C.VXMAX; }
  else if (Math.abs(vx) <= C.FRIC) vx = 0; else vx -= Math.sign(vx) * C.FRIC;
  x += vx; if (x < 0) x += W * FP; else if (x >= W * FP) x -= W * FP;
  vy -= C.G;
  if (liftT > 0) { if (vy < liftV) vy = liftV; liftT--; } else if (vy < -C.VFALL) vy = -C.VFALL;
  const prev = alt; alt += vy; let land = -1;
  if (vy < 0) {
    const px = Math.floor(x / FP);
    let bt = -1;
    for (let i = 0; i < 32; i++) {
      const l = s.ledges[i]; if (!l.on || l.st !== 0) continue;
      const top = l.alt * FP;
      if (prev >= top && alt < top && top > bt) {
        const lx = nom[i] + Math.trunc((off[i] + l.amp * FP) / FP) - l.amp;
        if (spanHits(px + 1, px + 7, lx, l.w)) { land = i; bt = top; }
      }
    }
    if (land >= 0) {
      const l = s.ledges[land];
      alt = l.alt * FP; vy = C.VB; boost = 0; liftT = 0;
      if (l.kind === 4) {
        const c = (px + 4) % W, pad = nom[land] + Math.trunc((off[land] + l.amp * FP) / FP) - l.amp + l.pad;
        if (c >= pad && c < pad + 8) { vy = C.VS; boost = 1; }
      } else if (l.kind === 5) { liftT = C.DRAFT_T; liftV = C.V_DRAFT; boost = 2; }
    }
  }
  return { x, alt, vx, vy, boost, liftT, liftV, land };
}

class Bot {
  constructor(C) { this.C = C; this.drop = false; this.hunt = false; this.plan = null; this.lastPlan = -999; this.prevVyPos = true; this.stats = { plans: 0, noSafe: 0, flares: 0 }; }
  // exact one-tick physics on a private copy; returns the landing ledge index or -1 (and sets st.hit)
  sim(s, dir, dirs, maxT) {
    const C = this.C;
    let x = s.x, vx = s.vx, alt = s.alt, vy = s.vy, liftT = s.liftT, liftV = s.liftV, boost = s.boost;
    const off = s.ledges.map((l) => l.off), sd = s.ledges.map((l) => l.sdir);
    const bx = s.hazards.map((h) => h.x), bsd = s.hazards.map((h) => h.sdir), ht = s.hazards.map((h) => h.t);
    const alive = s.hazards.map((h) => h.on === 1);
    const vuln = !(boost !== 0 || s.invul > 0 || s.shield);
    for (let t = 1; t <= maxT; t++) {
      const d = dirs(t);
      for (let i = 0; i < 32; i++) {
        const l = s.ledges[i]; if (!l.on || l.kind !== 2) continue;
        const lim = l.amp * FP; off[i] += sd[i] * l.spd;
        if (off[i] >= lim) { off[i] = lim; sd[i] = -1; } else if (off[i] <= -lim) { off[i] = -lim; sd[i] = 1; }
      }
      if (d !== 0) { vx += (vx * d < 0) ? d * (C.ACC + C.FRIC) : d * C.ACC; if (vx > C.VXMAX) vx = C.VXMAX; if (vx < -C.VXMAX) vx = -C.VXMAX; }
      else if (Math.abs(vx) <= C.FRIC) vx = 0; else vx -= Math.sign(vx) * C.FRIC;
      x += vx; if (x < 0) x += W * FP; else if (x >= W * FP) x -= W * FP;
      vy -= C.G;
      if (liftT > 0) { if (vy < liftV) vy = liftV; liftT--; } else if (vy < -C.VFALL) vy = -C.VFALL;
      const prev = alt; alt += vy;
      const px = Math.floor(x / FP);
      if (vy < 0) {
        let best = -1, bt = -1;
        for (let i = 0; i < 32; i++) {
          const l = s.ledges[i]; if (!l.on || l.st !== 0) continue;
          const top = l.alt * FP;
          if (prev >= top && alt < top && top > bt) {
            const lxn = l.kind === 2 ? (l.nom + Math.trunc((off[i] + l.amp * FP) / FP) - l.amp) : l.lx;
            if (spanHits(px + 1, px + 7, lxn, l.w)) { best = i; bt = top; }
          }
        }
        if (best >= 0) return { land: best, t, hit: false, px };
        // bat stomp counts as contact for planning: avoid
        for (let i = 0; i < 8; i++) { const h = s.hazards[i]; if (alive[i] && h.kind === 1) { const top = (h.alt + 6) * FP; if (prev >= top && alt < top && spanHits(px + 1, px + 7, Math.floor(bx[i] / FP), 8)) return { land: -2, t, hit: false }; } }
      }
      const pa = Math.floor(alt / FP);
      for (let i = 0; i < 8; i++) {
        const h = s.hazards[i]; if (!alive[i]) continue;
        if (h.kind === 1) {
          const x0 = h.x0 * FP, x1 = h.x1 * FP; bx[i] += bsd[i] * 96;
          if (bx[i] >= x1) { bx[i] = x1; bsd[i] = -1; } else if (bx[i] <= x0) { bx[i] = x0; bsd[i] = 1; }
          if (vuln && pa < h.alt + 6 && pa + 7 > h.alt && spanHits(px + 1, px + 7, Math.floor(bx[i] / FP), 8)) return { land: -1, t, hit: true };
        } else {
          if (h.alt >= s.cam - 4 && h.alt <= s.cam + 150) { ht[i]++; if (ht[i] >= 150) ht[i] = 0; }
          if (ht[i] >= 60 && ht[i] < 137) {
            const da = h.alt - 5 - Math.floor(((ht[i] - 60) * 160) / FP);
            if (vuln && pa < da + 5 && pa + 7 > da && spanHits(px + 1, px + 7, h.x0, 4)) return { land: -1, t, hit: true };
          }
        }
      }
      if (alt + 8 * FP < s.cam * FP) return { land: -1, t, hit: false };
    }
    return { land: -1, t: maxT, hit: false };
  }
  choose(s) {
    this.stats.plans++;
    // precompute nominal x for drifting ledges: lx = nom + (off + amp*FP)/FP - amp  =>  nom = lx - ((off+amp*FP)/FP - amp)
    for (const l of s.ledges) if (l.on) l.nom = l.lx - (Math.trunc((l.off + l.amp * FP) / FP) - l.amp);
    let best = null;
    const T = 130;
    const tryPol = (dir, sT) => {
      const r = this.sim(s, dir, (t) => (t <= sT ? dir : 0), T);
      if (r.hit) return;
      if (this.drop) { if (r.land === -1 && r.t < T) { if (!best) best = { dir, s: sT, score: 0, land: -1 }; } return; }
      let score;
      if (r.land >= 0) { const l = s.ledges[r.land]; score = l.alt * 100 - (l.kind === 3 ? 60 : 0) - r.t / 4;
        // a bellows pad hit is worth a few ledges of height; the pad is the l.pad-wide patch of the ledge
        if (l.kind === 4) { const c = (r.px + 4) % W, pad = l.lx + l.pad; if (c >= pad && c < pad + 8) score += 1500; } }
      else if (r.land === -2) score = -1e6;
      else return;
      if (!best || score > best.score) best = { dir, s: sT, score, land: r.land };
    };
    tryPol(0, 0);
    for (let sT = 1; sT <= 70; sT++) { tryPol(1, sT); tryPol(-1, sT); }
    if (!best) { this.stats.noSafe++; best = { dir: 0, s: 0, score: -1e9, land: -1 }; }
    return best;
  }
  act(s) {
    if (s.mode === 3) return 16;
    if (s.mode !== 1 || s.paused) return 0;
    const air = s.vy > 0;
    const flip = this.prevVyPos && !air;
    this.prevVyPos = air;
    const landed = s.land !== -1;
    if (!this.plan || landed || flip || s.t - this.lastPlan >= 9 || s.t < this.lastPlan) {
      const p = this.choose(s); this.plan = { dir: p.dir, s: p.s, t0: s.t }; this.lastPlan = s.t;
    }
    const k = s.t - this.plan.t0;
    let mask = 0;
    const dir = k < this.plan.s ? this.plan.dir : 0;
    if (dir > 0) mask |= 2; else if (dir < 0) mask |= 1;
    // hunting (a test option): while rising, steer under the nearest bat and flare it, so a run proves a real A-press knockout
    if (this.hunt && s.vy > 0) {
      const px = Math.floor(s.x / FP), pa = Math.floor(s.alt / FP);
      let tgt = null, td = 99;
      for (const h of s.hazards) {
        if (!h.on || h.kind !== 1) continue;
        const up = h.alt - pa; if (up < 10 || up > 34) continue;
        let dx = (Math.floor(h.x / FP) + 4) - (px + 4); if (dx > 80) dx -= W; if (dx < -80) dx += W;
        if (Math.abs(dx) < Math.abs(td) && Math.abs(dx) <= 30) { td = dx; tgt = h; }
      }
      if (tgt) {
        mask = Math.abs(td) <= 2 ? 0 : (td > 0 ? 2 : 1);
        if (s.flareCd === 0 && Math.abs(td) <= 3) { mask |= 16; this.stats.flares++; }
        this.plan = null;
        return mask;
      }
    }
    // flare when a bat or a falling drop is in the flame column
    if (s.flareCd === 0) {
      const px = Math.floor(s.x / FP), pa = Math.floor(s.alt / FP);
      for (const h of s.hazards) {
        if (!h.on) continue;
        const hx = h.kind === 1 ? Math.floor(h.x / FP) : h.x0;
        if (spanHits(px + 2, px + 6, hx, h.kind === 1 ? 8 : 4) && h.alt > pa + 4 && h.alt < pa + 40) { mask |= 16; this.stats.flares++; break; }
      }
    }
    return mask;
  }
}

module.exports = { Bot, parseDump, stepPlayer, spanHits, DUMP_EMBER, DUMP_LEN };
