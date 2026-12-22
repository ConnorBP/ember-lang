'use strict';
// Global Scoreboard on STAR HOPPER (market cart, board "main": the run score sc, final in die()).
// See console/tests/scoreboards_test.cjs. Every check runs on the real cart and on patched carts (negative controls).
const L = 1, R = 2, U = 4, D = 8, A = 16, B = 32, START = 64, SELECT = 128;
const M_TITLE = 0, M_PLAY = 1, M_OVER = 2;
const FIELDS = { m: 'm', tk: 'tk', sc: 'sc', hi: 'hi', pau: 'pau', lv: 'lv', hy: 'hy', ds: 'ds', cb: 'cb' };
// the world scrolls by itself, so an idle hopper falls off: it must be dead within this many ticks of the run start
// (measured on seeds 1..8, see the report line at the end of the spec)
const IDLE_DEATH_BOUND = 100;

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  const src = H.readCart(root, 'star_hopper');
  const load = (s, online, seed) => H.loadCart(M, { src: s, online, seed: seed || 42, fields: FIELDS, slug: 'star_hopper' });
  const noReq = (c) => c.takeRequest().type === 0;

  // from the title to a run: tick 1 idle, then A
  function startRun(c) { c.run(2, 0); const s = c.press(A, 1); const t = c.tick(0); if (t.m !== M_PLAY) throw new Error('A did not start a run (m=' + t.m + ')'); return t; }
  // idle until the hopper is dead and the over screen accepts input (tk > 45); returns the state there
  function idleToOver(c, limit) {
    let s = null;
    for (let i = 0; i < (limit || 3000); i++) {
      s = c.tick(0);
      if (s.m === M_OVER && s.tk > 46) return s;
    }
    throw new Error('the hopper never died');
  }

  // (a) offline: SELECT opens nothing and queues nothing; no hint is drawn
  function chkOffline(s0, say) {
    const off = load(s0, false);
    off.run(5, 0);
    let s = off.tick(SELECT);
    say(!s.lb.open && s.m === M_TITLE, 'offline, title: SELECT opens no board');
    say(noReq(off), 'offline, title: SELECT queues no request');
    off.run(40, 0);
    const fo = off.fb();
    startRun(off);
    s = idleToOver(off);
    s = off.tick(SELECT);
    say(!s.lb.open && s.m === M_OVER, 'offline, over screen: SELECT opens no board');
    say(noReq(off), 'offline, over screen: SELECT queues no request');
    off.press(A, 2);
    say(noReq(off) && off.tick(0).m === M_PLAY, 'offline: A on the over screen still starts a new run');
    const on = load(s0, true);
    on.run(45, 0);
    const fn = on.fb();
    const rows = new Set();
    for (let i = 0; i < fo.length; i++) if (fo[i] !== fn[i]) rows.add(Math.floor(i / 160));
    const list = [...rows];
    say(list.length > 0 && list.every((y) => y >= 131 && y <= 139), 'the title hint is drawn online only, on rows 131..139 (rows ' + list.join(',') + ')');
    say(on.takeRequest().type === 0, 'drawing the hint queues nothing');
  }

  // (b) online, the title: SELECT opens the board (browse) and queues lb_fetch("main"); B closes it; play goes on
  function chkBrowse(s0, say) {
    const c = load(s0, true);
    c.run(5, 0);
    let s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runMode, 'title: SELECT opens the board in browse mode');
    const r = c.takeRequest();
    say(r.type === 1 && r.board === 'main', 'title: SELECT queues lb_fetch("main") (' + JSON.stringify(r) + ')');
    const t0 = s.tk;
    c.setEntries([{ tag: 'ACE', score: 4200 }]);
    c.setStatus(2);
    s = c.run(20, 0);
    say(s.lb.open && s.tk === t0, 'the game is frozen while the board is open');
    s = c.tick(START);
    say(s.lb.open && s.m === M_TITLE, 'START on a browse board does not start a run');
    s = c.tick(A);
    say(s.lb.open && s.m === M_TITLE && noReq(c), 'A on a browse board queues nothing and does not start a run');
    c.tick(0);
    c.tick(SELECT);
    say(c.takeRequest().type === 1, 'SELECT on the open board refreshes (queues a fetch)');
    c.setStatus(2);
    s = c.tick(B);
    say(!s.lb.open, 'B closes the board');
    say(noReq(c), 'closing queues nothing');
    s = c.tick(0);
    say(s.tk > t0 && s.m === M_TITLE && !s.lb.open, 'the title plays on after the board closes');
    s = c.press(A, 1);
    s = c.tick(0);
    say(s.m === M_PLAY, 'A starts a run after the board');
  }

  // (c) a play segment queues no submit; one submit at the run end, on the right board, with the run's score;
  // reopening queues none; a failed post can be sent again once; a new run clears the latch
  function chkSubmit(s0, say) {
    // a scripted play segment of 700+ play ticks (steering, A hops, START pauses and resumes, several runs)
    {
      const c = load(s0, true);
      c.run(3, 0);
      let reqs = 0, playTicks = 0, runOpenInPlay = 0, deaths = 0, prev = M_TITLE;
      for (let i = 0; i < 2400 && playTicks < 720; i++) {
        let mask = (i % 3 === 0 ? R : 0) | (i % 17 === 0 ? A : 0) | (i % 29 === 0 ? U : 0);
        if (i === 90 || i === 100) mask = START;
        const st = c.tick(mask);
        if (c.takeRequest().type !== 0) reqs++;
        if (st.m === M_PLAY) { playTicks++; if (st.lb.runOpen) runOpenInPlay++; }
        if (st.m === M_OVER && prev !== M_OVER) deaths++;
        prev = st.m;
      }
      say(playTicks >= 720 && deaths >= 1, 'the play segment had ' + playTicks + ' play ticks and ' + deaths + ' run end(s)');
      say(reqs === 0, 'a play segment with A, START and steering presses queued no request (' + reqs + ')');
      say(runOpenInPlay === 0, 'the submit latch stays closed while a run is being played');
    }
    const c = load(s0, true);
    let s = startRun(c);
    say(!s.lb.runOpen, 'in play: the latch is closed');
    s = idleToOver(c);
    say(s.lb.runOpen && s.lb.runScore === s.sc && s.sc > 0, 'at the run end the latch is open with the run score (' + s.sc + ')');
    say(s.lb.runBoard === 0, 'the run board is board 0');
    say(noReq(c), 'no request is queued by the run end itself, nor by waiting on the over screen');
    const score1 = s.sc;
    s = c.tick(SELECT);
    say(s.lb.open && s.lb.runMode && s.lb.runOpen, 'SELECT on the over screen opens initials entry');
    let r = c.takeRequest();
    say(r.type === 1 && r.board === 'main', 'opening fetches "main"');
    const tk0 = s.tk;
    c.setEntries([{ tag: 'ACE', score: 4200 }]);
    c.setStatus(2);
    s = c.run(9, 0);
    say(s.tk === tk0 && noReq(c), 'the game is frozen and nothing is queued while the initials are shown');
    s = c.tick(A);
    r = c.takeRequest();
    say(r.type === 2 && r.board === 'main' && r.score === score1 && r.tag === 'EMB', 'A posts exactly the run score to "main" (' + JSON.stringify(r) + ')');
    say(noReq(c), 'exactly one request for one press');
    say(!s.lb.runOpen && s.lb.subWait && s.lb.sent, 'the latch closes when the post is queued');
    c.setMyRank(4); c.setStatus(2);
    s = c.tick(0);
    say(!s.lb.subWait && !s.lb.runOpen, 'a settled post clears the wait and the latch stays closed');
    c.tick(A);
    say(noReq(c), 'pressing A again after the post queues nothing');
    c.tick(B);
    s = c.tick(SELECT);
    say(s.lb.open && !s.lb.runOpen, 'reopening on the same over screen shows browse only');
    r = c.takeRequest();
    say(r.type === 1, 'reopening queues a fetch, not a post');
    c.setStatus(2);
    c.run(10, 0);
    c.tick(A); c.tick(0); c.tick(START);
    say(noReq(c), 'A or START on the reopened board queues nothing (one submit per finished run)');
    c.tick(B);
    // a new run clears the latch; its own end opens it again
    s = c.press(A, 1);
    s = c.tick(0);
    say(s.m === M_PLAY && !s.lb.runOpen && !s.lb.sent, 'a new run closes the latch');
    s = idleToOver(c);
    const score2 = s.sc;
    say(s.lb.runOpen && s.lb.runScore === score2, 'the second run end opens the latch with its own score (' + score2 + ')');
    c.tick(SELECT); c.takeRequest(); c.setStatus(2); c.run(9, 0);
    c.tick(A);
    r = c.takeRequest();
    say(r.type === 2 && r.score === score2, 'the second run posts its own score');
    c.setStatus(3);
    s = c.tick(0);
    say(s.lb.runOpen && s.lb.failed && !s.lb.subWait, 'a failed post opens the latch again');
    c.tick(A);
    r = c.takeRequest();
    say(r.type === 2 && r.score === score2 && r.board === 'main', 'A sends the failed score again (the retry)');
    say(noReq(c), 'the retry is one request');
    c.setStatus(2);
    c.tick(0); c.tick(A);
    say(noReq(c), 'after the retry is accepted, A queues nothing');
  }

  // (d) the metric: sc at die(); idling cannot farm (the world scrolls, so an idle hopper falls off); pause adds 0
  function chkMetric(s0, say) {
    let worst = 0, best = 1e9;
    for (let seed = 1; seed <= 8; seed++) {
      const c = load(s0, true, seed);
      startRun(c);
      let died = -1, last = null;
      for (let i = 1; i <= IDLE_DEATH_BOUND + 50; i++) {
        const s = c.tick(0);
        if (s.m === M_OVER) { died = i; last = s; break; }
      }
      say(died > 0 && died <= IDLE_DEATH_BOUND, 'seed ' + seed + ': an idle hopper is dead within ' + IDLE_DEATH_BOUND + ' ticks (' + died + ')');
      if (last) say(last.lb.runScore === last.sc, 'seed ' + seed + ': the idle run posts its sc (' + last.sc + ')');
      worst = Math.max(worst, died); best = Math.min(best, died);
    }
    ctx.idle = { worst, best };
    // pause adds no score and no distance
    const c = load(s0, true);
    startRun(c);
    let s = c.run(20, 0);
    s = c.press(START, 0);
    say(s.pau === 1, 'START pauses');
    const frozen = { sc: s.sc, ds: s.ds, tk: s.tk, hy: s.hy };
    s = c.run(300, 0);
    say(s.sc === frozen.sc && s.ds === frozen.ds && s.hy === frozen.hy && s.m === M_PLAY, 'a 300-tick pause adds no score and no distance');
    // a played run scores through stars and pads only: the run score at the end equals sc, which grows by 1 per 12 play ticks
    // plus 10 x combo and 5 per bounce pad; no other path: replay a hopping run and compare sc at the end with the dump
    const c2 = load(s0, true);
    startRun(c2);
    let top = 0, end = null;
    for (let i = 0; i < 2400; i++) {
      const st = c2.tick((i % 3 === 0 ? R : 0) | (i % 9 === 0 ? A : 0));
      top = Math.max(top, st.sc);
      if (st.m === M_OVER) { end = st; break; }
    }
    say(end !== null && end.lb.runScore === end.sc && end.sc === top, 'a hopping run ends with the run score equal to its sc (' + (end && end.sc) + ')');
  }

  H.verify(check, 'offline: SELECT never opens the board, and no hint is drawn', chkOffline, src, [
    { name: 'dropping the lb_available() guard on the title SELECT', patches: ['if(btnp(7)&&lb_available()!=0){lb_ui_open_browse(0);return;}', 'if(btnp(7)){lb_ui_open_browse(0);return;}'] },
    { name: 'dropping the lb_available() guard on the over-screen SELECT', patches: ['if(btnp(7)&&lb_available()!=0){lb_ui_open_run();return;}', 'if(btnp(7)){lb_ui_open_run();return;}'] },
  ]);
  H.verify(check, 'online: SELECT on the title opens the board and fetches main; B closes it', chkBrowse, src, [
    { name: 'removing the title SELECT branch', patches: ['if(btnp(7)&&lb_available()!=0){lb_ui_open_browse(0);return;}', 'if(false){lb_ui_open_browse(0);return;}'] },
    { name: 'letting the game step under the board', patches: ['if(open_now){lb_ui_draw();}return;}', 'if(open_now){lb_ui_draw();}}'] },
  ]);
  H.verify(check, 'one submit per finished run, at the run end only, with the retry', chkSubmit, src, [
    { name: 'not closing the latch when the post is queued', patches: ['g_lb_run_open = false;\n                    g_lb_sub_wait = true;', 'g_lb_sub_wait = true;'] },
    { name: 'not reopening the latch after a failed post', patches: ['g_lb_run_open = true;\n        g_lb_sent = false;\n        g_lb_failed = true;', 'g_lb_sent = false;\n        g_lb_failed = true;'] },
    { name: 'calling lb_ui_run_end from the per-tick over branch', patches: ['draw_over();if(m==2&&tk>45){', 'draw_over();lb_ui_run_end(sc,0);if(m==2&&tk>45){'] },
    { name: 'submitting the best score instead of the run score', patches: ['lb_ui_run_end(sc,0);\n}', 'lb_ui_run_end(hi+1,0);\n}'] },
    { name: 'removing the new-run latch reset', patches: ['lb_ui_run_begin();m=1;', 'm=1;'] },
  ]);
  H.verify(check, 'the metric: sc at die(); an idle run dies soon; pause adds nothing', chkMetric, src, [
    { name: 'a hopper that never dies (no death)', patches: ['fn die(){\nm=2;', 'fn die(){\nm=1;'] },
    { name: 'score that grows while paused', patches: ['if(pau==0){step();}', 'if(pau==0){step();}else{sc+=1;}'] },
  ]);
  console.log('   idle hopper: run start to death on seeds 1..8: ' + ctx.idle.best + '..' + ctx.idle.worst + ' ticks (bound ' + IDLE_DEATH_BOUND + ')');
};
