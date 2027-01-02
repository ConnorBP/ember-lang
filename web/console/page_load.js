// page_load.js - what the page loads, and when (docs/planning/plan_WEB_RUNTIME.md). Nothing here knows the page's layout: app.js calls it.
//   EP.Load.program(loadScript)   the console's program in two halves, as the staged page has it
//   EP.Load.fetch(url, init)      like fetch, but takes the answer to a request the staged page made before any script was there
//   EP.Load.sha256(bytes, own)    the browser's own SHA-256, which works beside the page's thread; own(bytes) where the address is no secure one
//   EP.Load.group(files, load)    a function that loads these files, one after the other, when it is called first, and gives the same promise ever after
// Pure but for what it is given and window; console/tests/page_load_test.cjs plays the cases.
(function (root) {
  'use strict';
  const START = function () { return root.EmberStart || null; };   // (tools/pwa/page_start.js; the page in web/console/ has none)

  // The two halves are the WebAssembly module, which the browser has compiled while it arrived, and the script around it. Each carries the digits of the same build
  // (tools/pwa/stage_program.py); two that differ (a page from just before an update) are never put together: this is then refused, like anything else that fails,
  // and the page takes ember_console.js, one file with everything in it. Resolves to { M, make }: the console, and a function that makes another one of the same program.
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
      return make().then(function (M) { return { M: M, make: make }; });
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

  const api = { program: program, fetch: early, sha256: sha256, group: group };
  if (typeof module !== 'undefined' && module.exports) module.exports = function (r) { root = r; return api; };   // tests give their own window
  else { root.EP = root.EP || {}; root.EP.Load = api; }
})(typeof window !== 'undefined' ? window : globalThis);
