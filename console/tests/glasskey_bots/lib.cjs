// lib.cjs - the GLASSKEY HALL test harness. instrument(src) renames the cart's one '@on_tick fn tick() {' to gk_inner() and appends a driver that
// runs it and then emits a compact state dump through the numeric record channel (tracen). Sess wraps one module instance: load/start,
// prefilled saves, tick(mask) -> the dump as an object, units per tick, the audio records of every tick, non-number log lines.
// The chart model (JS) reads the same chart text out of the cart source, so the bots and the lint judge the cart's own data.
'use strict';
const enc = new TextEncoder();
const HEAD = '@on_tick\nfn tick() {';
const L = 1, R = 2, U = 4, D = 8, A = 16, B = 32, ST = 64, SE = 128;
const LANE_MASK = [L, D, B, A];
const FIELDS = ['mode', 'scr', 'scene', 'fade', 'trow', 'ph', 'rt', 'song', 'score', 'combo', 'maxc', 'bright', 'good', 'miss', 'drop', 'tailn', 'stray', 'crack', 'wn', 'wh', 'fail', 'stars', 'acc', 'row', 'svstatus', 'vol', 'swap', 'off', 'scan', 'ink', 'glass', 'tails', 'first', 'nh', 'hold0', 'hold1', 'hold2', 'hold3', 't', 'ld', 'ready', 'sv1', 'sv6', 'need', 'pips', 'pk0', 'pk1', 'pk2', 'pk3', 'nudge'];
const DUMP = `
fn gk_dump() {
    tracen(g_mode); tracen(g_scr); tracen(g_scene); tracen(g_fade_t); tracen(g_title_row); tracen(g_k_ph); tracen(g_k_rt); tracen(g_song);
    tracen(g_k_score); tracen(g_k_combo); tracen(g_k_maxc); tracen(g_k_bright); tracen(g_k_good); tracen(g_k_miss); tracen(g_k_drop);
    tracen(g_k_tailn); tracen(g_k_stray); tracen(g_k_crack); tracen(g_k_wn); tracen(g_k_wh); tracen(g_k_fail); tracen(g_k_stars); tracen(g_k_acc);
    tracen(g_k_row); tracen(g_sv_status); tracen(sv_volume()); tracen(g_swap ? 1 : 0); tracen(g_off); tracen(g_k_scan); tracen(g_k_ink);
    tracen(g_k_glass); tracen(g_k_tails); tracen(g_k_first); tracen(g_k_nh); tracen(g_k_hold[0]); tracen(g_k_hold[1]); tracen(g_k_hold[2]);
    tracen(g_k_hold[3]); tracen(g_t); tracen(g_k_ld); tracen(g_k_ready); tracen(g_sv[1]); tracen(g_sv[6]);
    tracen(kd_need()); tracen(kp_harm_pips()); tracen(g_k_pop_k[0]); tracen(g_k_pop_k[1]); tracen(g_k_pop_k[2]); tracen(g_k_pop_k[3]); tracen(g_k_nudge_t);
}
@on_tick
fn tick() {
    gk_inner();
    gk_dump();
}
`;
function instrument(src) {
  if (src.indexOf(HEAD) < 0 || src.indexOf(HEAD) !== src.lastIndexOf(HEAD)) throw new Error('cannot find a single "@on_tick fn tick() {" in the bundle');
  return src.replace(HEAD, 'fn gk_inner() {') + DUMP;
}
// the JS copy of the cart's save checksum: an FNV-1a style hash of whole slots, 31 bits
function jsChecksum(slots) {
  let h = 18652613;
  for (let i = 0; i < 31; i++) h = Number((BigInt((h ^ (slots[i] & 0x7fffffff)) >>> 0) * 16777619n) & 0x7fffffffn);
  return h;
}
function validBlock(over) {
  const b = new Array(32).fill(0); b[0] = 0x474B4801; b[7] = 12 | (12 << 5);
  Object.keys(over || {}).forEach((k) => { b[+k] = over[k]; });
  b[31] = jsChecksum(b);
  return b.map((v, i) => [i, v | 0]);
}

class Sess {
  constructor(M) { this.M = M; this.other = []; this.units = []; this.audio = []; this.recAudio = false; }
  load(src, cold) {
    const b = enc.encode(src), p = this.M._ec_src_buffer(b.length);
    this.M.HEAPU8.set(b, p);
    const rc = this.M._ec_load(b.length, cold);
    return { rc, diag: this.M.UTF8ToString(this.M._ec_diag_ptr(), this.M._ec_diag_len()) };
  }
  clearSaves() { const p = this.M._ec_saves() >> 2; for (let i = 0; i < this.M._ec_save_count(); i++) this.M.HEAP32[p + i] = 0; this.M._ec_saves_dirty(); }
  slot(i) { return this.M.HEAP32[(this.M._ec_saves() >> 2) + i]; }
  setSlot(i, v) { this.M.HEAP32[(this.M._ec_saves() >> 2) + i] = v; }
  slots() { const o = []; for (let i = 0; i < 64; i++) o.push(this.slot(i)); return o; }
  // a cold boot of src (saves: [[slot, value], ...]); opts.real = the real limits, opts.audio = keep the music records of every tick
  start(src, opts) {
    const o = opts || {};
    this.clearSaves();
    (o.saves || []).forEach(([i, v]) => this.setSlot(i, v));
    if (o.real) this.M._ec_set_limits(1000000, 10000000, 256); else this.M._ec_set_limits(50000000, 50000000, 256);
    this.M._ec_set_seed(o.seed === undefined ? 1 : o.seed);
    this.M._ec_log_clear();
    const r = this.load(src, 1);
    if (r.rc !== 0) throw new Error('load rc ' + r.rc + ' ' + r.diag);
    if (r.diag.trim() !== '') throw new Error('diag records: ' + r.diag);
    this.entryUnits = this.M._ec_stat(13);
    this.M._ec_log_clear();
    this.other = []; this.units = []; this.audio = []; this.recAudio = !!o.audio; this.n = 0;
    return r;
  }
  tick(mask) {
    const M = this.M;
    const rc = M._ec_tick(mask); this.n++;
    if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
    this.units.push(M._ec_stat(1));
    if (this.recAudio) {
      const p = M._ec_audio_ptr() >> 2, n = M._ec_audio_count(), c = typeof M._ec_audio_music === 'function' ? Math.min(M._ec_audio_music(), n) : 0;
      const recs = [];
      for (let i = c; i < n; i++) recs.push(Array.from(M.HEAP32.slice(p + i * 5, p + i * 5 + 5)));
      this.audio.push(recs);
    }
    const text = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len());
    M._ec_log_clear();
    const nums = [];
    for (const l of text.split('\n')) { if (!l) continue; if (/^-?\d+$/.test(l)) nums.push(+l); else this.other.push(l); }
    const o = {};
    if (nums.length >= FIELDS.length) FIELDS.forEach((k, i) => { o[k] = nums[i]; });
    return o;
  }
}

// ---- the chart model: the cart's own text, parsed in JS ----
function parseTunes(audioSrc) {
  const out = {};
  for (const m of audioSrc.matchAll(/fn tune_(\w+)\(\) \{\n    music\(r"""([\s\S]*?)"""\);/g)) out[m[1]] = m[2];
  return out;
}
// the chart blocks: { song: [ { pos, sec, rows: [4 strings of steps without bars] } ] }
function parseCharts(dataSrc) {
  const songs = [];
  for (const fm of dataSrc.matchAll(/fn chart_s(\d)\(pos: i64, lane: i64, base: i64\) -> i64 \{([\s\S]*?)\n\}/g)) {
    const blocks = [];
    const body = fm[2];
    for (const hm of body.matchAll(/\/\/ chart (\d+) (\w+)\n((?:    if \(pos == \d+ && lane == \d\) \{ return chart_row\(\d, base, "[^"]*"\); \}\n?){4})/g)) {
      const rows = [...hm[3].matchAll(/pos == (\d+) && lane == (\d)\) \{ return chart_row\((\d), base, "([^"]*)"/g)].map((r) => {
        if (+r[1] !== +hm[1] || +r[2] !== +r[3]) throw new Error('chart row mismatch in block ' + hm[1]);
        return r[4].replace(/\|/g, '');
      });
      blocks.push({ pos: blocks.length, hpos: +hm[1], sec: hm[2], rows });
    }
    songs[+fm[1] - 1] = blocks;
  }
  return songs;
}
// the timeline of a song: per step per lane 0 empty, 1 ink, 2 glass, 3 continuation; plus the keys list { s, lane, kind, tail }
function timeline(blocks) {
  const cells = [];
  for (const b of blocks) {
    const n = b.rows[0].length;
    for (let i = 0; i < n; i++) cells.push([0, 1, 2, 3].map((l) => { const c = b.rows[l][i]; return c === 'x' || c === 'h' ? 1 : c === 'o' ? 2 : c === '=' ? 3 : 0; }));
  }
  const keys = [];
  cells.forEach((row, s) => row.forEach((c, l) => {
    if (c === 1 || c === 2) {
      let tail = 0;
      if (c === 1) while (s + tail + 1 < cells.length && cells[s + tail + 1][l] === 3) tail++;
      keys.push({ s, lane: l, kind: c === 1 ? 'ink' : 'glass', tail });
    }
  }));
  return { cells, keys };
}

// ---- the tune model: the lead onsets, kick and snare hits of each order entry, as the sequencer plays them ----
function parseTune(text) {
  const tune = { main: {}, secs: {}, order: [], tps: 0, lead: { wave: 0, vol: 0 }, header: '' };
  let cur = tune.main;
  for (const l of text.split('\n').map((x) => x.trimEnd()).filter((x) => x.trim())) {
    const w = l.trim().split(/\s+/);
    if (w[0] === 'tune') { tune.header = l.trim(); tune.tps = +w[w.indexOf('tps') + 1]; const i = w.indexOf('lead'); tune.lead = { wave: w[i + 1], vol: +w[i + 2] }; }
    else if (w[0] === 'section') { cur = {}; tune.secs[w[1]] = cur; }
    else if (w[0] === 'order') tune.order = w.slice(1).map((e) => { const [n, b] = e.split(':'); return { sec: n, bars: +b }; });
    else if (['lead', 'bass', 'arp', 'drums', 'chords'].includes(w[0])) cur[w[0]] = l.trim().slice(w[0].length).trim();
  }
  return tune;
}
// per order entry: { pos, sec, bars, base, steps: [{ lead, drum }] }; total steps
function flatten(tune) {
  const entries = []; let base = 0;
  tune.order.forEach((e, pos) => {
    const sec = e.sec === 'main' ? tune.main : tune.secs[e.sec];
    const get = (lane) => (sec[lane] !== undefined ? sec[lane] : tune.main[lane]);
    const lead = get('lead').split('|'), drums = (get('drums') || '').split('|');
    const steps = [];
    for (let b = 0; b < e.bars; b++) {
      const lr = lead[b % lead.length], dr = drums[b % drums.length] || '';
      for (let i = 0; i < 16; i++) steps.push({ lead: lr[i], drum: /\d/.test(dr[i] || '') ? +dr[i] : 0 });
    }
    entries.push({ pos, sec: e.sec, bars: e.bars, base, steps });
    base += e.bars * 16;
  });
  return { entries, total: base };
}

module.exports = { parseTune, flatten, instrument, jsChecksum, validBlock, Sess, parseTunes, parseCharts, timeline, LANE_MASK, L, R, U, D, A, B, ST, SE };
