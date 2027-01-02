/* The first thing the staged page runs (tools/pwa/stage_program.py puts it into the head, before the first stylesheet; the page in web/console/ has none
 * of it): it asks for what every start needs while the scripts are still on their way, and has the browser compile the program while it arrives.
 *   EmberStart.program   a promise of the WebAssembly.Module (PROGRAM[1]); app.js gives it to the script PROGRAM[0] when both are of one build
 *   EmberStart.script()  runs that script when it is here; a promise. It comes as text and not as a script of the page: the browser reads a script file on a thread of its pool
 *                        for which the page may have to wait, and app.js has one of those already (tools/pwa/join_scripts.py)
 *   EmberStart.take(u)   the answer to a request made here, once, for the first who asks for the same address (cart_fetch.js, by way of app.js)
 * The page works the same without it, only later: then it loads ember_console.js, which holds the whole program. Names and hashes come from the staging. */
(function () {
  'use strict';
  const PROGRAM = [];
  const GAMES = {};
  try {
    const q = new URLSearchParams(location.search), build = document.querySelector('meta[name="ember-build"]');
    if (PROGRAM.length !== 2 || /^#(js|mock)/.test(location.hash) || q.get('js') === '1' || typeof WebAssembly !== 'object') return;
    // the program uses WebAssembly's exceptions: a browser without them (a function with try and catch_all is refused) gets the JavaScript form from app.js
    if (!WebAssembly.validate(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, 1, 4, 1, 96, 0, 0, 3, 2, 1, 0, 10, 8, 1, 6, 0, 6, 64, 25, 11, 11]))) return;
    const asked = new Map();
    const ask = function (url, init) { const p = fetch(url, init); p.catch(function () { /* whoever takes it sees it */ }); asked.set(url, p); };
    const program = fetch(PROGRAM[1]).then(function (r) {
      if (!r.ok) throw new Error('the server answered ' + r.status + ' for the program');
      if (WebAssembly.compileStreaming && /^application\/wasm\b/i.test(r.headers.get('content-type') || '')) return WebAssembly.compileStreaming(r);
      return r.arrayBuffer().then(function (b) { return WebAssembly.compile(b); });
    });
    program.catch(function () { /* app.js sees it */ });
    const around = fetch(PROGRAM[0]).then(function (r) {
      if (!r.ok) throw new Error('the server answered ' + r.status + ' for the script around the program');
      return r.text();
    });
    around.catch(function () { /* app.js sees it */ });
    const run = function () {
      return around.then(function (text) {
        if (text.indexOf('var createEmberConsole=') !== 0) throw new Error('the server gave something else for the script around the program');
        const s = document.createElement('script');
        s.textContent = text + '//# sourceURL=' + PROGRAM[0] + '\n';
        document.head.appendChild(s);
      });
    };
    window.EmberStart = { script: run, program: program, take: function (url) { const p = asked.get(url); asked.delete(url); return p || null; } };
    ask('carts/index.json' + (build ? '?v=' + build.content : ''), { cache: 'no-cache' });   // (as cart_fetch.js asks for it)
    const game = (q.get('cart') || '').toLowerCase();
    if (Object.prototype.hasOwnProperty.call(GAMES, game)) ask('carts/' + game + '.ember?v=' + GAMES[game]);
  } catch (e) { /* the page starts without it */ }
})();
