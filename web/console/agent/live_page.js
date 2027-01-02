/* EP.Live: the page's side of `node ember-kit.mjs live`. Only that server hands this file out (the page of the site never has it): it does
 * nothing unless the page carries <meta name="ember-live" content="TOKEN"> (the kit makes the token when it starts and writes it into the page).
 *
 *   first()   the game of the project folder as the kit has it now ({ title, files }), or null; app.js starts it
 *   attach(M) app.js hands over the console module: seed, loads, resets, ticks and pad caps are noted as they go in (what the player pressed,
 *             tick by tick, run-length coded), so that a fault, or the button "Send to my agent", can be sent as something `play` repeats
 *   trap(i)   app.js: the game stopped with a fault
 *
 * Whenever the kit says there is a newer version that compiles, the page swaps to it (EP.App.liveShow: the engine keeps the game's state, or
 * with `live --restart` starts it again; the saves stay). When a version does not compile the old one keeps running and a line says why.
 * Everything that comes from the kit or the game is put on the page with textContent. The only thing sent out is the report, to the kit's own
 * address, with the token in a header. ES5 style like the rest of the page. */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});
  var meta = document.querySelector('meta[name="ember-live"]');
  if (!meta || !/^[0-9a-f]{32,}$/.test(meta.content)) return;
  var TOKEN = meta.content;
  var Live = (EP.Live = { on: true });
  document.documentElement.classList.add('live');   // live_page.css hides what has no use here

  var MAX_RUNS = 100000, MAX_TICKS = 1000000;       // what is kept of the buttons; a longer play is cut (and the report says so)
  var SCREEN = 160 * 144;
  var M = null, version = 0, good = 0, started = false, firstDone = null, stopped = false, runId = null;   // runId: which start of the kit answers (a kit that is started again in the same folder keeps this page)
  var rec = null, seedWanted = 1, caps = 0, stands = false, chip = false, hostCall = null;   // stands: the game stands still with a fault, and the line says so; chip: a graphics chip draws the shaders
  var bar = null, text = null, problem = null, send = null, said = null, away = false;

  // ---- the kit ----
  function api(path, init, limit) {   // limit: ms after which the answer is not waited for any more (a computer that slept may leave a request that never ends)
    init = init || {};
    if (limit && window.AbortController) { var stop = new AbortController(), t = setTimeout(function () { stop.abort(); }, limit); init.signal = stop.signal; void t; }
    init.headers = Object.assign({ 'x-ember-live': TOKEN }, init.headers || {});
    init.cache = 'no-store'; init.credentials = 'same-origin'; init.redirect = 'error';
    return fetch(path, init);
  }
  function getState(since) {
    return api('/__live/state?since=' + (since || 0) + (away ? '&now=1' : ''), null, 40000)   // (after an outage the first answer is wanted at once, not with the next news)
      .then(function (r) {
      if (r.status === 403) { var e = new Error('another kit'); e.other = true; throw e; }   // the token is not known: `live` was started again on this port
      if (!r.ok) throw new Error('the kit answered ' + r.status);
      return r.json();
    });
  }

  // ---- the line on the page ----
  function build() {
    if (bar) return;
    bar = document.createElement('div');
    bar.id = 'liveBar'; bar.className = 'live-bar'; bar.setAttribute('role', 'status');
    var dot = document.createElement('span'); dot.className = 'live-dot'; dot.setAttribute('aria-hidden', 'true');
    text = document.createElement('span'); text.className = 'live-text'; text.textContent = 'Waiting for the game ...';
    send = document.createElement('button'); send.type = 'button'; send.className = 'live-send'; send.textContent = 'Send to my agent';
    send.addEventListener('click', function () { report('button'); });
    problem = document.createElement('div'); problem.className = 'live-problem'; problem.hidden = true;
    var row = document.createElement('div'); row.className = 'live-row';
    row.appendChild(dot); row.appendChild(text); row.appendChild(send);
    bar.appendChild(row); bar.appendChild(problem);
    place();
    if (window.matchMedia) { var mq = window.matchMedia('(min-width: 980px)'); if (mq.addEventListener) mq.addEventListener('change', place); }
    if (window.MutationObserver) new MutationObserver(place).observe(document.documentElement, { attributes: true, attributeFilter: ['class'] });
  }
  // It must be on screen while one plays: beside the console it stands over the editor like the other notices; in a narrow window (the console
  // above the editor: a browser beside a terminal) over the console; on a phone (html.ph) over every tab.
  function place() {
    var wide = !window.matchMedia || window.matchMedia('(min-width: 980px)').matches, phone = document.documentElement.classList.contains('ph');
    var next = phone ? null : document.getElementById(wide ? 'previewBar' : 'grid'), parent = next && next.parentNode || document.body;
    if (bar.parentNode === parent && (!next || bar.nextSibling === next)) return;
    parent.insertBefore(bar, next && next.parentNode ? next : null);
  }
  function show(t, kind) {
    build();
    text.textContent = t;
    bar.setAttribute('data-kind', kind || 'ok');
  }
  function say(t, kind) { said = [t, kind]; if (!away) show(t, kind); }   // while the kit does not answer that stays on the page, and what was to be said comes after it
  function oops(list) {   // the compile problems of a version that was not loaded: file:line:col message of the first one
    build();
    if (!list || !list.length) { problem.hidden = true; problem.textContent = ''; bar.classList.remove('has-problem'); return; }
    var e = list[0];
    problem.textContent = String(e.file) + (e.line > 0 ? ':' + e.line + ':' + e.col : '') + '  ' + String(e.msg) + (list.length > 1 ? '  (and ' + (list.length - 1) + ' more)' : '');
    problem.hidden = false; bar.classList.add('has-problem');
  }

  // ---- what goes into the module ----
  function newRec() { return { seed: seedWanted, startCaps: caps, capsVary: false, saves: [], ticks: 0, runs: [], swaps: [], cut: false, run: null, faultTick: null, faultLine: 0, faultPhase: 'tick', entryFailed: false, start: good, version: good }; }   // start: the version the play began with; swaps: [tick, version] of each hot swap after it
  function stopped_at(phase) { rec.faultTick = rec.ticks; rec.faultPhase = phase; rec.faultLine = Math.max(0, M._ec_stat(11) | 0); }   // the line is that of the joined text: the kit looks up the file
  function goesOn() {   // started again, resumed or swapped after a fault: the line must not go on saying that the game has stopped
    if (!stands) return;
    stands = false;
    send.classList.remove('is-fault');
    say('The game runs again. The report is kept for your agent.', 'ok');
  }
  function stick(v) { return Math.max(-127, Math.min(127, v | 0)); }   // as the engine takes it
  function flush(r) { if (r.run) { var q = r.run, a = [q.m, q.n]; if (q.x[0] || q.x[1] || q.x[2] || q.x[3]) a.push(q.x[0], q.x[1], q.x[2], q.x[3]); r.runs.push(a); r.run = null; } }
  function note(r, bits, x) {
    r.ticks++;
    if (r.cut) return;
    if (r.ticks > MAX_TICKS) { r.cut = true; return; }
    var q = r.run;
    if (q && q.m === bits && q.x[0] === x[0] && q.x[1] === x[1] && q.x[2] === x[2] && q.x[3] === x[3]) { q.n++; return; }
    flush(r);
    if (r.runs.length >= MAX_RUNS) { r.cut = true; return; }
    r.run = { m: bits, n: 1, x: x };
  }
  function savesNow() {
    try { var n = M._ec_save_count(), p = M._ec_saves() >> 2; return Array.prototype.slice.call(M.HEAP32.subarray(p, p + n)); } catch (e) { return []; }
  }
  Live.attach = function (mod) {
    M = mod;
    var wrap = function (name, make) { if (typeof M[name] === 'function') { var orig = M[name]; M[name] = make(orig); } };
    wrap('_ec_set_seed', function (orig) { return function (s) { seedWanted = s | 0; return orig.apply(M, arguments); }; });
    wrap('_ec_set_pad_caps', function (orig) { return function (c) { caps = c | 0; if (rec && rec.ticks > 0 && caps !== rec.startCaps) rec.capsVary = true; return orig.apply(M, arguments); }; });
    wrap('_ec_load', function (orig) {
      return function (len, flags) {
        var cold = (flags & 1) !== 0 || !rec || rec.entryFailed;
        var before = cold ? savesNow() : null;
        var rc = orig.apply(M, arguments);
        if (rc === -1) return rc;                 // it did not compile: the old program, its state and its record stay as they were
        goesOn();
        if (cold) { rec = newRec(); rec.saves = before; rec.entryFailed = rc === -2; if (rc === -2) stopped_at('start'); return rc; }
        // a hot swap (the engine answers 1): the ticks go on, the game is the new version now, and a fault from before is over
        flush(rec);
        if (rec.faultTick !== null) rec.resumed = true;
        rec.faultTick = null; rec.version = good;
        if (rec.swaps.length < 64) rec.swaps.push([rec.ticks, good]); else rec.swaps[63] = [rec.ticks, good];
        if (rc === -2) stopped_at('reload');
        return rc;
      };
    });
    wrap('_ec_begin', function (orig) {   // the @entry of a game that waited for its saves (ec_hold_start)
      return function () {
        var rc = orig.apply(M, arguments);
        if (rc === -2 && rec) { rec.entryFailed = true; stopped_at('start'); }
        return rc;
      };
    });
    wrap('_ec_reset', function (orig) {
      return function () {
        var before = savesNow();
        var rc = orig.apply(M, arguments);
        goesOn();
        rec = newRec(); rec.saves = before; rec.entryFailed = rc === -2;
        if (rc === -2) stopped_at('start');
        return rc;
      };
    });
    wrap('_ec_tick_ex', function (orig) {
      return function (bits, lx, ly, rx, ry) {
        var rc = orig.apply(M, arguments);
        if (rec && (rc === 0 || rc === 1) && rec.faultTick === null) {   // (a game that has stopped or has no @on_tick takes no tick)
          note(rec, bits & 0xfffff, [stick(lx), stick(ly), stick(rx), stick(ry)]);
          if (rc === 1) stopped_at('tick');
        }
        return rc;
      };
    });
    chip = false;
    wrap('_ec_shade_host', function (orig) { hostCall = orig; return function (on) { chip = !!on; return orig.apply(M, arguments); }; });
    wrap('_ec_resume', function (orig) { return function () { goesOn(); if (rec) { rec.resumed = true; rec.faultTick = null; } return orig.apply(M, arguments); }; });
  };

  // ---- reports ----
  function b64(bytes) {
    var s = '';
    for (var i = 0; i < bytes.length; i += 8192) s += String.fromCharCode.apply(null, bytes.subarray(i, Math.min(i + 8192, bytes.length)));
    return btoa(s);
  }
  function picture() {   // the whole picture: where a graphics chip draws the shaders the engine leaves holes in its own, so it is asked to work them out itself for this once
    if (chip) hostCall(0);
    try { return pictureNow(); } finally { if (chip) hostCall(1); }
  }
  function pictureNow() {
    var fb = M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + SCREEN);
    var pal = M.HEAPU8.slice(M._ec_palette_rgba(), M._ec_palette_rgba() + 64);
    var d = typeof M._ec_display === 'function' ? M.HEAPU8.slice(M._ec_display(), M._ec_display() + 16) : null;
    var plane = d && d[2] === 1 && typeof M._ec_light_plane === 'function' ? M.HEAPU8.slice(M._ec_light_plane(), M._ec_light_plane() + SCREEN) : null;
    return { fb: b64(fb), pal: b64(pal), plane: plane ? b64(plane) : '', backlight: d ? d[1] : 100 };
  }
  function build_report(reason, fault) {
    flush(rec);
    var pic = picture();
    var blobs = false;
    try { blobs = typeof M._ec_blob_used === 'function' && !!M._ec_blob_used(); } catch (e) { blobs = false; }
    var r = {
      v: 1, reason: reason, start: rec.start, version: rec.version, seed: rec.seed, caps: rec.startCaps, capsVary: rec.capsVary, ticks: rec.ticks, cut: rec.cut,
      runs: rec.runs, swaps: rec.swaps, saves: rec.saves, blobs: blobs, resumed: !!rec.resumed,
      fault: fault, fb: pic.fb, pal: pic.pal, plane: pic.plane, backlight: pic.backlight
    };
    return r;
  }
  function report(reason) {
    if (!M || !rec) { say('There is no game to send yet.', 'warn'); return; }
    if (stopped) { show('The kit has stopped, so nothing can be sent. Ask your agent to open the live page again.', 'warn'); return; }
    var body, fault = rec.faultTick === null ? null : { tick: rec.faultTick, phase: rec.faultPhase, line: rec.faultLine };
    try { body = JSON.stringify(build_report(reason, fault)); } catch (e) { say('Could not make the report: ' + String(e && e.message || e), 'bad'); return; }
    var of = rec;
    send.disabled = true;
    say(fault ? 'The game has stopped: there is a mistake in it. Sending the report ...' : 'Sending ...', fault ? 'bad' : 'ok');
    api('/__live/report', { method: 'POST', headers: { 'content-type': 'application/json' }, body: body }, 120000).then(function (r) {
      return r.json().then(function (j) { return { ok: r.ok, j: j }; });
    }).then(function (x) {
      send.disabled = false;
      if (!x.ok) { say('The report was not taken: ' + String(x.j && x.j.error || 'refused') + '.', 'bad'); return; }
      var still = fault && stands && of === rec;     // (or it was started again in the meantime)
      say((still ? 'The game has stopped: there is a mistake in it. ' : '') + 'Report ' + x.j.id + ' is ready for your agent' +
        (x.j.repeats ? ' and repeats exactly what you did.' : '; it may not repeat exactly what you did.') +
        (fault ? ' Tell your agent: "it crashed".' : ' Tell your agent what is wrong.'), still ? 'bad' : 'ok');
    }, function () {
      send.disabled = false;
      say('The report could not be sent: the kit on your computer does not answer.', 'bad');
    });
  }
  Live.trap = function () {
    if (!rec) return;
    if (rec.faultTick === null) stopped_at('tick');
    stands = true;
    send.classList.add('is-fault');
    report('fault');
  };

  // ---- the kit's news ----
  function apply(st, again) {
    version = st.v;
    if (!st.ok) { oops(st.errors); say('Your agent saved something that does not work yet.' + (started ? ' You keep playing the version before it.' : ' The game starts as soon as it does.'), 'bad'); return; }
    oops(null);
    var before = good;
    good = st.good | 0; started = true;
    if (!EP.App || !EP.App.liveShow || EP.App.liveShow({ title: st.title, files: st.files }, st.mode) === false) { good = before; say('Version ' + st.good + ' could not be opened here. Reload this page.', 'bad'); return; }
    if (rec && rec.faultTick !== null) return;       // it stopped at once: the report says so
    if (again) { say('Your agent\'s kit was started again and this page found it: version ' + st.good + ' of the game. It starts from the beginning; your saves stay.', 'ok'); return; }
    say('New: version ' + st.good + ' of the game. ' + (st.mode === 'restart' || !before ? 'It starts from the beginning.' : 'You go on where you were; Restart starts it anew.'), 'ok');
  }
  // the same address answers with another start of the kit: its versions are numbered anew and what this page recorded belongs to the old ones, so the game
  // starts again from the newest version (the saves of the game are kept by the page, at this address)
  function reconnect(run) {
    runId = run; version = 0;
    getState(0).then(function (st) {
      if (st.run) runId = st.run;
      if (st.ok === undefined || st.stop) { setTimeout(poll, 1500); return; }
      if (st.ok) apply(Object.assign({}, st, { mode: 'restart' }), true);
      else { version = st.v | 0; oops(st.errors); say('Your agent\'s kit was started again and this page found it, but the game there does not work yet. You keep playing the version before it.', 'bad'); }
      setTimeout(poll, 0);
    }, function () { away = true; setTimeout(poll, 1500); });
  }
  function poll() {
    getState(version).then(function (st) {
      if (st.stop) {   // ended on purpose: no news now. The page keeps looking for it, so that a kit started again in the same folder (the same address) is found
        stopped = true; away = true;
        show('Your agent\'s kit has stopped, so no new versions come here. If it is started again in the same folder, this page finds it by itself; if not, ask your agent for the live page again.', 'warn');
        setTimeout(poll, 3000);
        return;
      }
      stopped = false;
      if (away) { away = false; if (said) show(said[0], said[1]); }   // it answers again (the computer slept, or the kit was busy): the line says what it said before
      if (st.run && runId && st.run !== runId) { reconnect(st.run); return; }
      if (st.run && !runId) runId = st.run;
      if (st.v !== undefined && st.v > version) apply(st);
      setTimeout(poll, st.pause > 0 ? Math.min(60000, st.pause) : 0);
    }, function (e) {
      if (e && e.other) { stopped = true; away = false; say('The kit does not know this page any more (it was started with another session). Ask your agent for the live page address again.', 'warn'); return; }
      if (stopped) { away = true; setTimeout(poll, 3000); return; }   // (it ended on purpose and said so: that line stays while the page keeps looking for a new start)
      away = true;
      show('The kit on your computer does not answer, so no new versions come for now. If this stays, ask your agent for the live page again.', 'warn');
      setTimeout(poll, 1500);
    });
  }
  Live.first = function () {
    build();
    if (!firstDone) firstDone = getState(0).then(function (st) {
      version = st.v | 0; runId = st.run || null;
      setTimeout(poll, 0);
      var g = st.ok ? st : st.last;                  // (the last save may not compile: then the last version that did)
      if (!st.ok) oops(st.errors);
      if (!g || !g.files) { say('Your agent\'s game does not work yet. It starts here as soon as it does.', 'bad'); return null; }
      good = st.good | 0; started = true;
      if (st.ok) say('Your agent\'s game, version ' + st.good + '. New versions come in by themselves.', 'ok');
      else say('Your agent saved something that does not work yet. This is version ' + st.good + ', the one before it.', 'bad');
      return { title: g.title, files: g.files };
    }, function () {
      show('The kit on your computer does not answer. Reload this page, or ask your agent for the live page again.', 'warn');
      return null;
    });
    return firstDone;
  };
})();
