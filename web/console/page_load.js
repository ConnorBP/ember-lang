// page_load.js - what the page loads, and when (docs/planning/plan_WEB_RUNTIME.md). Nothing here knows the page's layout: app.js calls it.
//   EP.Load.program(loadScript)   the console's program in two halves, as the staged page has it
//   EP.Load.fetch(url, init)      like fetch, but takes the answer to a request the staged page made before any script was there
//   EP.Load.stamp()               the stamp of the published page, '' where there is none
//   EP.Load.sha256(bytes, own)    the browser's own SHA-256, which works beside the page's thread; own(bytes) where the address is no secure one
//   EP.Load.group(files, load)    a function that loads these files, one after the other, when it is called first, and gives the same promise ever after
//   EP.Load.made(build)           the compiled form of games, kept from one visit to the next (console/core/cart_image.hpp)
// Pure but for what it is given and window; console/tests/page_load_test.cjs plays the cases.
(function (root) {
  'use strict';
  const START = function () { return root.EmberStart || null; };   // (tools/pwa/page_start.js; the page in web/console/ has none)

  function stamp() {   // of the published page; '' for the page in web/console/
    const m = root.document && root.document.querySelector ? root.document.querySelector('meta[name="ember-build"]') : null;
    return m ? m.content : '';
  }

  // The two halves are the WebAssembly module, which the browser has compiled while it arrived, and the script around it. Each carries the digits of the same build
  // (tools/pwa/stage_program.py); two that differ (a page from just before an update) are never put together: this is then refused, like anything else that fails,
  // and the page takes ember_console.js, one file with everything in it. Resolves to { M, make, build }: the console, a function that makes another one of the same program, and the digits.
  function program(loadScript) {
    const S = START();
    if (!S || !S.program) return Promise.reject(new Error('the page has no program in two halves'));
    return Promise.all([S.program, loadScript(S.script)]).then(function (r) {
      const mod = r[0], f = root.createEmberConsole, own = WebAssembly.Module.customSections(mod, 'ember.build')[0];
      if (typeof f !== 'function' || !f.wasmBuild || !own || new TextDecoder().decode(own) !== f.wasmBuild) throw new Error('its two halves are of two builds');
      const make = function () {
        return new Promise(function (resolve, reject) {
          f({ instantiateWasm: function (imports, done) { WebAssembly.instantiate(mod, imports).then(done, reject); return {}; } }).then(resolve, reject);
        });
      };
      return make().then(function (M) { return { M: M, make: make, build: f.wasmBuild }; });
    });
  }

  function early(url, init) {
    const S = START(), first = S && S.take ? S.take(String(url)) : null, again = function () { return root.fetch(url, init); };
    return first ? first.then(function (r) { return r && r.ok ? r : again(); }, again) : again();
  }

  function sha256(bytes, own) {
    const c = root.crypto;
    if (!root.isSecureContext || !c || !c.subtle) return Promise.resolve(own(bytes));
    return c.subtle.digest('SHA-256', bytes).then(function (d) {
      return Array.from(new Uint8Array(d)).map(function (b) { return (b < 16 ? '0' : '') + b.toString(16); }).join('');
    }, function () { return own(bytes); });
  }

  function group(files, load) {
    let all = null;
    return function () {
      if (!all) {
        all = files.reduce(function (p, f) { return p.then(function () { return load(f); }); }, Promise.resolve());
        all.catch(function () { all = null; });   // a file that did not come is asked for again at the next use
      }
      return all;
    };
  }

  // ---- the compiled form of a game ----
  // Reading, checking and lowering a game's text is most of a start, and the browser compiles each function of that part of the program when it is called first: a second
  // on a slow phone, every time. So the page keeps what came of it, in a cache of its own (Cache Storage, not the worker's), and offers it to the console just before it
  // loads the same game again. The console takes it only when the text, its switches and every byte fit (ec_image_buffer, console_runtime.cpp) and compiles the text
  // otherwise, so an old, a foreign or a damaged entry costs nothing but its reading. The cache is named for the build of the program; those of other builds go when this
  // one keeps its first. No storage, a full disk, a private window: nothing is kept, and every start is made from the text.
  //   ready(id)          a promise that settles when the entry is here or there is none (never an error, never longer than a second)
  //   offer(M, id)       before a cold load; id null: this game is not kept (a shared cart, a frame)
  //   step(M, ms, room)  beside the running game: makes its entry, a piece at a time; 0: there is more to do, -1: nothing (left). Not before the game has run AFTER ticks (the
  //                      start is the player's), and then only after a picture that left room for it; a game that never leaves any has its turn after ANYWAY ticks
  const AFTER = 600, ANYWAY = 7200;
  const KEEP = 40, PREFIX = 'ember-made-', HOLD = 200000;   // (one of up to HOLD bytes stays at hand for the next time in the same visit: the launcher, above all)
  function made(build) {
    const have = new Map(), name = PREFIX + build;
    let now = null, shelf = null;
    try { shelf = root.top === root.self && root.Response ? root.caches : null; } catch (e) { shelf = null; }   // (a page in a frame keeps nothing; a browser may throw at the mere question)
    let off = !build || !shelf;
    const at = function (id) { return new URL('made/' + encodeURIComponent(id), root.location.origin + root.location.pathname).href; };
    function ready(id) {
      if (off || have.has(id)) return Promise.resolve();
      const read = Promise.resolve().then(function () { return shelf.match(at(id), { cacheName: name }); })
        .then(function (r) { return r ? r.arrayBuffer() : null; }).then(function (b) { if (b && b.byteLength) have.set(id, new Uint8Array(b)); }).catch(function () { /* there is none */ });
      return Promise.race([read, new Promise(function (ok) { root.setTimeout(ok, 1000); })]);
    }
    let engine = null;
    // who leaves before the entry is made: the rest of it at once, for nobody looks at the page now
    if (!off && root.document && root.document.addEventListener) root.document.addEventListener('visibilitychange', function () {
      try { if (root.document.visibilityState === 'hidden' && now && engine && engine._ec_stat(0) > 0) while (work(engine, 1000) === 0) { /* on */ } } catch (e) { now = null; }
    });
    function offer(M, id) {
      now = null; engine = M;
      if (off || id === null || typeof M._ec_image_buffer !== 'function') return;
      now = { id: id, build: -1 };
      const b = have.get(id), p = b ? M._ec_image_buffer(b.length) : 0;
      if (b && b.length > HOLD) have.delete(id);
      if (p) M.HEAPU8.set(b, p);
    }
    function step(M, ms, room) {
      if (off || !now) return -1;
      const ticks = M._ec_stat(0);
      return ticks < AFTER || (!room && ticks < ANYWAY) ? 0 : work(M, ms);
    }
    function work(M, ms) {
      const b = M._ec_stat(10);
      if (now.build < 0) now.build = b;
      if (now.build !== b) { now = null; return -1; }          // its text was changed since: what is edited is not kept
      const n = M._ec_image_step(ms);
      if (n === 0) return 0;
      const id = now.id; now = null;
      if (n > 0) { const p = M._ec_image_made(), bytes = M.HEAPU8.slice(p, p + n); M._ec_image_drop(); if (n > HOLD) have.delete(id); else have.set(id, bytes); keep(id, bytes); }
      return -1;
    }
    function keep(id, bytes) {
      return Promise.resolve().then(function () { return shelf.open(name); }).then(function (c) {
        return c.put(at(id), new root.Response(bytes, { headers: { 'content-type': 'application/octet-stream' } })).then(function () { return c.keys(); })
          .then(function (k) { return Promise.all(k.slice(0, Math.max(0, k.length - KEEP)).map(function (q) { return c.delete(q); })); });
      }).then(function () { return shelf.keys(); }).then(function (k) {
        return Promise.all(k.filter(function (x) { return x.indexOf(PREFIX) === 0 && x !== name; }).map(function (x) { return shelf.delete(x); }));
      }).catch(function () { off = true; });                    // (no room, or no storage here: not tried again in this visit)
    }
    return { ready: ready, offer: offer, step: step, keep: keep };
  }

  const api = { stamp: stamp, program: program, fetch: early, sha256: sha256, group: group, made: made };
  if (typeof module !== 'undefined' && module.exports) module.exports = function (r) { root = r; return api; };   // tests give their own window
  else { root.EP = root.EP || {}; root.EP.Load = api; }
})(typeof window !== 'undefined' ? window : globalThis);
