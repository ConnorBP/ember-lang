'use strict';
// showcase_lib.cjs - shared parts of the five showcase games' tests (wyrm_grid, lantern_cross, kiln_stack, drift_rock, prism_break).
//   scoreboardSpec(cfg)  the Global Scoreboard spec of one game (console/tests/scoreboards/<id>.cjs is a one-liner calling it)
//   Game                 a session on a module: load a cart bundle with state fields, tick it with buttons and sticks, read saves
// Pure ASCII. The cart is the bundle console/carts/<id>.ember, patched only by the harness's instrumented tick head.
const fs = require('fs');
const path = require('path');

const BTN = { L: 1, R: 2, U: 4, D: 8, A: 16, B: 32, START: 64, SELECT: 128 };

// ---- the Global Scoreboard spec -------------------------------------------------------------------------------------
// cfg: { id, fields: { st, frozen, score, ... } (the cart's own expressions), isTitle(s), isPlay(s), isPause(s), isOver(s),
//        extra, forceInject (Ember code that ends the run once the cart is playing), overKeys(i) (the mask to press while waiting),
//        score (the score the injected run ends with), titleBoard(s) / overBoard (the board names), moved: { field, what },
//        titleSel / playSel (the field SELECT changes offline on the title / in play; null when it does nothing there),
//        overSel ('title', or the field SELECT changes offline on the run-end screen), startMask, pickBoard, pauseSelect }
function scoreboardSpec(cfg) {
  return async function run(ctx) {
    const { root, M, H, check } = ctx;
    const src = H.readCart(root, cfg.id);
    const fields = Object.assign({}, cfg.fields);
    const extra = 'global sbx_done: bool = false;\nglobal sbx_t: i64 = 0;\n' + (cfg.extra || '');
    const load = (online, force) => H.loadCart(M, { src, online, seed: 11, fields, extra, inject: 'sbx_t += 1; ' + (force ? (cfg.forceInject || '') : '') });
    const noReq = (c) => c.takeRequest().type === 0;
    const press = (c, mask) => { const s = c.tick(mask); c.tick(0); return s; };
    const SCORE = cfg.score;
    // the margin outside the overlay panel (rect 6,6,148,132) must keep what the game drew: a cart that calls shade() keeps
    // its shader pixels on the ticks that draw nothing
    const margin = (fb) => { const o = []; for (let y = 0; y < 144; y++) for (let x = 0; x < 160; x++) if (x < 6 || x >= 154 || y < 6 || y >= 138) o.push(fb[y * 160 + x]); return o.join(','); };

    // reach the run-end screen with the injected score; online or offline
    function toOver(online, board) {
      const c = load(online, true);
      let s = c.run(3, 0);
      if (board !== undefined && cfg.pickBoard) s = cfg.pickBoard(c, board, press);
      s = c.tick(cfg.startMask || BTN.A);
      if (!cfg.isPlay(s)) throw new Error('A did not start a run (state ' + s.st + ')');
      let guard = 0;
      while (!cfg.isOver(s) && guard++ < 3000) s = c.tick(cfg.overKeys ? cfg.overKeys(guard) : 0);
      if (!cfg.isOver(s)) throw new Error('the run never ended (state ' + s.st + ')');
      s = c.run(cfg.overLock || 5, 0);
      if (!cfg.isOver(s)) throw new Error('the over screen did not hold');
      return { c, s };
    }

    console.log('   ' + cfg.id);
    // (a) offline: the title keeps its old SELECT
    {
      const c = load(false);
      let s = c.run(3, 0);
      const before = cfg.titleSel ? s[cfg.titleSel] : null;
      s = c.tick(BTN.SELECT);
      check(!s.lb.open && noReq(c), cfg.id + ' offline, title: SELECT opens no board and queues nothing');
      if (cfg.titleSel) check(s[cfg.titleSel] !== before, cfg.id + ' offline, title: SELECT still does its old job (' + cfg.titleSel + ' ' + before + ' -> ' + s[cfg.titleSel] + ')');
      const m = toOver(false);
      const st0 = m.s.st;
      let t = m.c.tick(BTN.SELECT);
      check(!t.lb.open && noReq(m.c), cfg.id + ' offline, run end: SELECT opens no board and queues nothing');
      if (cfg.overSel === 'title') check(cfg.isTitle(m.c.tick(0)), cfg.id + ' offline, run end: SELECT still leads back to the title');
      else check(t[cfg.overSel] !== m.s[cfg.overSel], cfg.id + ' offline, run end: SELECT still does its old job (' + cfg.overSel + ')');
      check(!m.s.lb.open, cfg.id + ' offline, the run-end screen is not the board');
    }

    // (b) online title: SELECT opens the board, the game freezes, B closes it
    {
      const c = load(true);
      let s = c.run(3, 0);
      if (cfg.pickBoard && cfg.titleBoard) s = cfg.pickBoard(c, 1, press);
      M._ec_shade_host(1);
      const m0 = margin(c.fb());      // the raw picture: the pixels a shader draws are holes (16 and up) in the margin
      const sel0 = cfg.titleSel ? s[cfg.titleSel] : null;
      const f0 = s.frozen;
      s = c.tick(BTN.SELECT);
      check(s.lb.open && !s.lb.runMode, cfg.id + ' online, title: SELECT opens the board in browse mode');
      const r = c.takeRequest();
      check(r.type === 1 && r.board === (cfg.pickBoard ? cfg.titleBoard : 'main'), cfg.id + ' online, title: SELECT queues lb_fetch("' + (cfg.pickBoard ? cfg.titleBoard : 'main') + '") (' + JSON.stringify(r) + ')');
      if (cfg.titleSel) check(s[cfg.titleSel] === sel0, cfg.id + ' online, title: SELECT does not also do its old job');
      c.setStatus(2);
      const f1 = s.frozen;
      s = c.run(12, 0);
      check(s.lb.open && s.frozen === f1, cfg.id + ' the game is frozen while the board is open');
      check(margin(c.fb()) === m0, cfg.id + ' the picture outside the board is the game\'s own, shader pixels included');
      M._ec_shade_host(0);
      s = c.tick(BTN.A);
      check(s.lb.open && cfg.isTitle(s), cfg.id + ' A on the browse board starts nothing');
      s = c.tick(BTN.B);
      check(!s.lb.open && noReq(c), cfg.id + ' B closes the board and queues nothing');
      s = c.tick(0);
      check(cfg.isTitle(s) && s.frozen > f1, cfg.id + ' the title plays on');
      if (cfg.moved) {
        const v = s[cfg.moved.field];
        s = c.tick(BTN.B);
        check(s[cfg.moved.field] !== v, cfg.id + ' online, title: B does the moved job (' + cfg.moved.what + ')');
        s = c.tick(0);
      }
      // SELECT keeps its old job once a run is on
      if (cfg.playSel) {
        s = c.tick(cfg.startMask || BTN.A);
        s = c.run(4, 0);
        check(cfg.isPlay(s), cfg.id + ' a run is on');
        const v = s[cfg.playSel];
        s = c.tick(BTN.SELECT);
        check(s[cfg.playSel] !== v && !s.lb.open, cfg.id + ' online, in play: SELECT still does its old job (' + cfg.playSel + ' ' + v + ' -> ' + s[cfg.playSel] + ')');
      }
      // pause
      if (cfg.pauseSelect) {
        if (!cfg.isPlay(s)) { s = c.tick(cfg.startMask || BTN.A); s = c.run(4, 0); }
        cfg.pauseSelect(c, check, press, load);
      }
    }

    // (c) the run end: the latch, the entry, one post, the retry
    {
      const m = toOver(true, cfg.overBoardIdx);
      const c = m.c;
      let s = m.s;
      check(s.lb.runOpen && s.lb.runScore === SCORE && s.lb.runBoard === (cfg.overBoardIdx || 0), cfg.id + ' the run end opens the latch with the score ' + SCORE + ' on board ' + (cfg.overBoardIdx || 0) + ' (got ' + s.lb.runScore + ' / ' + s.lb.runBoard + ')');
      check(noReq(c), cfg.id + ' the run end queues nothing');
      const f = s.frozen;
      M._ec_shade_host(1);
      const m1 = margin(c.fb());
      s = c.tick(BTN.SELECT);
      check(s.lb.open && s.lb.runMode && s.lb.runOpen, cfg.id + ' SELECT on the run-end screen opens the initials entry');
      let r = c.takeRequest();
      check(r.type === 1 && r.board === (cfg.overBoard || 'main'), cfg.id + ' opening fetches "' + (cfg.overBoard || 'main') + '" (' + JSON.stringify(r) + ')');
      c.setStatus(2); c.run(9, 0);
      check(margin(c.fb()) === m1, cfg.id + ' the picture outside the entry is the game\'s own, shader pixels included');
      M._ec_shade_host(0);
      check(noReq(c), cfg.id + ' nothing is queued while the initials are shown');
      c.tick(BTN.A);
      r = c.takeRequest();
      check(r.type === 2 && r.board === (cfg.overBoard || 'main') && r.score === SCORE && r.tag === 'EMB', cfg.id + ' A posts the score to "' + (cfg.overBoard || 'main') + '" with the tag (' + JSON.stringify(r) + ')');
      check(noReq(c), cfg.id + ' one press, one request');
      c.setMyRank(2); c.setStatus(2);
      s = c.tick(0);
      check(!s.lb.runOpen && !s.lb.subWait, cfg.id + ' a settled post closes the latch');
      c.tick(BTN.A);
      check(noReq(c), cfg.id + ' A after the post queues nothing');
      s = c.tick(BTN.B);
      check(!s.lb.open && cfg.isOver(s), cfg.id + ' B closes the board and the run-end screen is still there');
      s = c.tick(BTN.SELECT);
      check(s.lb.open && !s.lb.runOpen, cfg.id + ' reopening is browse only');
      check(c.takeRequest().type === 1, cfg.id + ' reopening queues a fetch, not a post');
      c.tick(BTN.B); c.tick(0);
      // B on the run-end screen with the board closed
      let v = null;
      if (cfg.moved) { v = c.tick(0)[cfg.moved.field]; s = c.tick(BTN.B); check(s[cfg.moved.field] !== v && cfg.isOver(s), cfg.id + ' online, run end: B does the moved job (' + cfg.moved.what + ')'); c.tick(0); }
      else { s = c.tick(BTN.B); check(cfg.isTitle(c.tick(0)), cfg.id + ' online, run end: B leads back to the title'); }
      // the retry: from the run-end screen (or the title) a new run closes the latch
      s = c.tick(cfg.startMask || BTN.A);
      check(cfg.isPlay(s) && !s.lb.runOpen && !s.lb.sent, cfg.id + ' a new run starts with the latch closed');
    }

    // (d) a failed post is sent again, once
    {
      const m = toOver(true, cfg.overBoardIdx);
      const c = m.c;
      c.tick(BTN.SELECT); c.takeRequest(); c.setStatus(2); c.run(9, 0);
      c.tick(BTN.A);
      let r = c.takeRequest();
      check(r.type === 2 && r.score === SCORE, cfg.id + ' the first post');
      c.setStatus(3);
      let s = c.tick(0);
      check(s.lb.runOpen && s.lb.failed, cfg.id + ' a failed post opens the latch again');
      c.tick(BTN.A);
      r = c.takeRequest();
      check(r.type === 2 && r.score === SCORE, cfg.id + ' A sends the failed score again');
      check(noReq(c), cfg.id + ' the retry is one request');
    }
  };
}


// ---- a game session: the cart with state fields, ticks with buttons and sticks, saves, the music -----------------------------
// openGame(M, H, { id, fields, extra, inject, online, seed, saves: [[slot, value]...], src }) -> g
//   (bootloader: true for the launcher, which may list the carts)
//   g.tick(mask, axes) -> state { name: value }   g.run(n, mask, axes)   g.fb() g.slot(i) g.setSlot(i, v) g.slots()
//   g.notes()  the number of music records the last tick queued (0 while the music is paused, muted or silent)
//   g.audio()  the number of sound-effect records of the last tick
function openGame(M, H, o) {
  const src = o.src || H.readCart(o.root, o.id);
  const ins = H.instrument(src, o.fields || {}, o.inject || '', false, o.extra || '');
  const enc = new TextEncoder();
  const sp = M._ec_saves() >> 2;
  for (let i = 0; i < M._ec_save_count(); i++) M.HEAP32[sp + i] = 0;
  for (const [i, v] of (o.saves || [])) M.HEAP32[sp + i] = v;
  M._ec_saves_dirty();
  M._ec_set_bootloader_mode(o.bootloader ? 1 : 0);
  M._ec_lb_reset(); M._ec_lb_clear_cart(); M._ec_lb_set_enabled(0);
  M._ec_shade_host(0);
  if (o.backend !== undefined && M._ec_set_backend) M._ec_set_backend(o.backend);
  M._ec_set_limits(o.real ? 1000000 : 50000000, o.real ? 10000000 : 50000000, 256);
  M._ec_set_seed(o.seed === undefined ? 1 : o.seed);
  M._ec_log_clear();
  const bytes = enc.encode(ins.text);
  const p = M._ec_src_buffer(bytes.length);
  M.HEAPU8.set(bytes, p);
  const rc = M._ec_load(bytes.length, 1);
  const diag = M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len());
  if (rc !== 0) throw new Error('load failed rc ' + rc + ': ' + diag);
  const errs = diag.split('\n').filter((r) => r && !r.startsWith('warn'));
  if (errs.length) throw new Error('diag records: ' + errs.join(' | '));
  M._ec_log_clear();
  let n = 0;
  const g = {
    M, names: ins.names, ticks: 0, maxUnits: 0, other: [],
    tick(mask, axes) {
      const a = axes || [0, 0, 0, 0];
      const rc2 = M._ec_tick_ex(mask || 0, a[0], a[1], a[2], a[3]);
      if (rc2 !== 0) throw new Error('tick rc ' + rc2 + ' after ' + g.ticks + ' ticks: ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
      g.ticks++;
      const u = M._ec_stat(1); if (u > g.maxUnits) g.maxUnits = u;
      const text = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len());
      M._ec_log_clear();
      const v = [];
      for (const l of text.split('\n')) { if (!l) continue; if (/^-?\d+$/.test(l)) v.push(+l); else g.other.push(l); }
      if (v.length !== ins.names.length) throw new Error('bad dump length ' + v.length + ' want ' + ins.names.length);
      const s = {};
      ins.names.forEach((k, i) => { s[k] = v[i]; });
      s.t = g.ticks;
      g.last = s;
      return s;
    },
    run(k, mask, axes) { let s = null; for (let i = 0; i < k; i++) s = g.tick(typeof mask === 'function' ? mask(i) : (mask || 0), typeof axes === 'function' ? axes(i) : axes); return s; },
    press(mask, gap) { const s = g.tick(mask); g.run(gap === undefined ? 1 : gap, 0); return s; },
    fb() { const q = M._ec_framebuffer(); return M.HEAPU8.slice(q, q + 160 * 144); },
    hash() { return M._ec_stat(3); },
    slot(i) { return M.HEAP32[(M._ec_saves() >> 2) + i]; },
    setSlot(i, v) { M.HEAP32[(M._ec_saves() >> 2) + i] = v; },
    slots() { const r = []; for (let i = 0; i < 64; i++) r.push(g.slot(i)); return r; },
    notes() { return M._ec_audio_count() - M._ec_audio_music(); },
    audio() { return M._ec_audio_music(); },
  };
  return g;
}

module.exports = { scoreboardSpec, openGame, BTN };
