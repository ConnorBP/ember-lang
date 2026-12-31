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

  var MAX_RUNS = 20000, MAX_TICKS = 1000000;        // what is kept of the buttons; a longer play is cut (and the report says so)
  var SCREEN = 160 * 144;
  var M = null, version = 0, good = 0, started = false, firstDone = null, stopped = false;
  var rec = null, seedWanted = 1, caps = 0, lastFault = null, sentFor = null;
  var bar = null, text = null, problem = null, send = null;

  // ---- the kit ----
  function api(path, init) {
    init = init || {};
    init.headers = Object.assign({ 'x-ember-live': TOKEN }, init.headers || {});
    init.cache = 'no-store'; init.credentials = 'same-origin'; init.redirect = 'error';
    return fetch(path, init);
  }
  function getState(since) {
    return api('/__live/state' + (since ? '?since=' + since : '')).then(function (r) {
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
    text = document.createElement('span'); text.className = 'live-text'; text.textContent = 'Live: waiting for the game';
    send = document.createElement('button'); send.type = 'button'; send.className = 'live-send'; send.textContent = 'Send to my agent';
    send.addEventListener('click', function () { report('button'); });
    problem = document.createElement('div'); problem.className = 'live-problem'; problem.hidden = true;
    var row = document.createElement('div'); row.className = 'live-row';
    row.appendChild(dot); row.appendChild(text); row.appendChild(send);
    bar.appendChild(row); bar.appendChild(problem);
    place();
    if (window.matchMedia) { var mq = window.matchMedia('(max-width: 599px)'); if (mq.addEventListener) mq.addEventListener('change', place); }
  }
  function place() {   // on a phone the line is over every tab (the editor tab is not on screen while one plays); else it sits over the editor like the other notices
    var phone = window.matchMedia && window.matchMedia('(max-width: 599px)').matches;
    var at = document.getElementById('previewBar');
    if (phone || !at || !at.parentNode) document.body.appendChild(bar); else at.parentNode.insertBefore(bar, at);
  }
  function say(t, kind) {
    build();
    text.textContent = t;
    bar.setAttribute('data-kind', kind || 'ok');
  }
  function oops(list) {   // the compile problems of a version that was not loaded: file:line:col message of the first one
    build();
    if (!list || !list.length) { problem.hidden = true; problem.textContent = ''; bar.classList.remove('has-problem'); return; }
    var e = list[0];
    problem.textContent = String(e.file) + ':' + e.line + ':' + e.col + '  ' + String(e.msg) + (list.length > 1 ? '  (and ' + (list.length - 1) + ' more)' : '');
    problem.hidden = false; bar.classList.add('has-problem');
  }

  // ---- what goes into the module ----
  function newRec() { return { seed: seedWanted, startCaps: caps, capsVary: false, saves: [], ticks: 0, runs: [], swaps: [], cut: false, run: null, faultTick: null, entryFailed: false, version: good }; }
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
        if (cold) { rec = newRec(); rec.saves = before; } else { flush(rec); rec.swaps.push([rec.ticks, good]); }
        rec.entryFailed = rc !== 0 && rc !== 1;
        if (rc === -2 || rc > 0) rec.faultTick = 0;
        return rc;
      };
    });
    wrap('_ec_reset', function (orig) {
      return function () {
        var before = savesNow();
        var rc = orig.apply(M, arguments);
        rec = newRec(); rec.saves = before; rec.entryFailed = rc !== 0 && rc !== 1;
        if (rc === -2 || rc > 0) rec.faultTick = 0;
        return rc;
      };
    });
    wrap('_ec_tick_ex', function (orig) {
      return function (bits, lx, ly, rx, ry) {
        if (rec) note(rec, bits | 0, [lx | 0, ly | 0, rx | 0, ry | 0]);
        var rc = orig.apply(M, arguments);
        if (rc === 1 && rec && rec.faultTick === null) rec.faultTick = rec.ticks;
        return rc;
      };
    });
    wrap('_ec_resume', function (orig) { return function () { if (rec) { rec.resumed = true; rec.faultTick = null; } return orig.apply(M, arguments); }; });
  };

  // ---- reports ----
  function b64(bytes) {
    var s = '';
    for (var i = 0; i < bytes.length; i += 8192) s += String.fromCharCode.apply(null, bytes.subarray(i, Math.min(i + 8192, bytes.length)));
    return btoa(s);
  }
  function picture() {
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
      v: 1, reason: reason, version: rec.version, seed: rec.seed, caps: rec.startCaps, capsVary: rec.capsVary, ticks: rec.ticks, cut: rec.cut,
      runs: rec.runs, swaps: rec.swaps, saves: rec.saves, blobs: blobs, resumed: !!rec.resumed,
      fault: fault, hash: M._ec_stat(3) | 0, fb: pic.fb, pal: pic.pal, plane: pic.plane, backlight: pic.backlight
    };
    return r;
  }
  function report(reason, fault) {
    if (!M || !rec || stopped) { say('Nothing to send yet.', 'warn'); return; }
    var body;
    try { body = JSON.stringify(build_report(reason, fault || null)); } catch (e) { say('Could not make the report: ' + String(e && e.message || e), 'bad'); return; }
    send.disabled = true;
    api('/__live/report', { method: 'POST', headers: { 'content-type': 'application/json' }, body: body }).then(function (r) {
      return r.json().then(function (j) { return { ok: r.ok, j: j }; });
    }).then(function (x) {
      send.disabled = false;
      if (!x.ok) { say('The kit did not take the report: ' + String(x.j && x.j.error || 'refused'), 'bad'); return; }
      sentFor = x.j.id;
      say((reason === 'fault' ? 'The game stopped; sent to your agent' : 'Sent to your agent') + ' (report ' + x.j.id + (x.j.repeats ? ', repeats exactly' : ', see the kit for how well it repeats') + ').', reason === 'fault' ? 'bad' : 'ok');
    }, function (e) {
      send.disabled = false;
      say('Could not reach the kit: ' + String(e && e.message || e), 'bad');
    });
  }
  Live.trap = function (i) {
    if (!rec) return;
    var tick = rec.faultTick !== null ? rec.faultTick : rec.ticks;
    lastFault = { tick: tick, phase: tick === 0 ? 'start' : 'tick' };
    send.classList.add('is-fault');
    report('fault', lastFault);
  };

  // ---- the kit's news ----
  function apply(st) {
    if (st.v <= version && started) return;
    version = st.v;
    if (!st.ok) { oops(st.errors); say('Your agent\'s last save does not compile: the game keeps running as it was.', 'bad'); return; }
    good = st.good | 0;
    oops(null);
    if (!started) {
      started = true;   // (the very first version is started by app.js through first())
    }
    var ok = EP.App && EP.App.liveShow ? EP.App.liveShow({ title: st.title, files: st.files }, st.mode) : false;
    if (ok === false) { say('Version ' + st.good + ' could not be loaded here.', 'bad'); return; }
    send.classList.remove('is-fault');
    say('Version ' + st.good + ' loaded' + (st.mode === 'restart' ? ' (the game started again)' : ' (the game kept going)') + '.', 'ok');
  }
  function poll() {
    if (stopped) return;
    getState(version).then(function (st) {
      if (st.stop) { stopped = true; say('The kit has stopped: this page no longer follows your agent.', 'warn'); return; }
      if (st.v !== undefined && st.v > version) apply(st);
      poll();
    }, function () {
      say('The kit does not answer (is `live` still running?). Trying again.', 'warn');
      setTimeout(poll, 1500);
    });
  }
  Live.first = function () {
    build();
    if (!firstDone) firstDone = getState(0).then(function (st) {
      version = st.v | 0; good = st.good | 0;
      setTimeout(poll, 0);
      if (!st.ok || !st.files) { oops(st.errors); say('Waiting: the game does not compile yet.', 'bad'); started = false; return null; }
      started = true;
      say('Live: version ' + st.good + ' is running. It follows your agent\'s saves by itself.', 'ok');
      return { title: st.title, files: st.files };
    }, function (e) {
      say('Cannot reach the kit: ' + String(e && e.message || e), 'bad');
      return null;
    });
    return firstDone;
  };
})();
