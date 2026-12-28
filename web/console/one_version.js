// one_version.js - a page older than the games it fetches. The site is published as a whole (tools/stage_console_site.sh stamps the page with
// <meta name="ember-build">), but a page that was loaded just before an update, or is still open from before it, may get the new list of games
// (carts/index.json, always asked for fresh) with a game that uses a word this old program does not know. When a shipped game then does not
// compile, check() asks once for the page itself, past every cache, and reads its build:
//   the same build, no network, no answer in 3 s, an answer that is no page: nothing happens (the error is shown as before);
//   another build: the page is reloaded once (a mark in sessionStorage holds the pair of builds, so there is never a loop), but only after
//     prepare() has made everything unsaved safe; if that cannot be done, or the storage refuses the mark, a line with a button is shown instead.
// Pure but for what it is given (fetch, storage, reload, prepare, announce, timers); console/tests/one_version_test.cjs plays the cases.
(function (root) {
  'use strict';
  const MARK = 'ember-one-version';
  const LINE = 'A newer version of this page is out.';
  const WAIT = 'Something is not saved yet. Reload when it is.';
  function buildOf(html) {
    const m = /<meta\s+name="ember-build"\s+content="([0-9a-f]{6,64})"/i.exec(String(html));
    return m ? m[1] : '';
  }
  // Only a game the site ships, whose text the visitor has not changed, can be the victim of an old program.
  // g = { listed: in carts/index.json, user, market, preview, example, changed }
  function eligible(g) {
    return !!g && g.listed === true && !g.user && !g.market && !g.preview && !g.example && !g.changed;
  }
  // o = { build: this page's ember-build ('' where the page has none), fetch(url, init) -> Promise<Response>, pageUrl: the page's own address
  //   without query or hash, controlled: a service worker answers for this page, storage() -> Storage (may throw), reload(), prepare() -> true
  //   when everything unsaved is safe, announce({ text, button, click }), timeoutMs (3000), setTimeout, clearTimeout, nonce(), AbortController }
  function create(o) {
    const setT = o.setTimeout || setTimeout, clearT = o.clearTimeout || clearTimeout, limit = o.timeoutMs || 3000;
    let asked = null;
    function ask() {
      return new Promise(function (resolve) {
        let done = false, ctl = null, timer = 0;
        const end = function (v) { if (done) return; done = true; clearT(timer); resolve(v); };
        try { ctl = o.AbortController ? new o.AbortController() : null; } catch (e) { ctl = null; }
        timer = setT(function () { try { if (ctl) ctl.abort(); } catch (e) { /* ignore */ } end(''); }, limit);
        // a page held by a service worker would be answered from the worker's cache: another address (the worker keeps the page under its own only)
        const url = o.controlled ? o.pageUrl + '?build-check=' + encodeURIComponent(String(o.nonce ? o.nonce() : Date.now())) : o.pageUrl;
        const init = { cache: 'no-store' };
        if (ctl) init.signal = ctl.signal;
        let p;
        try { p = Promise.resolve(o.fetch(url, init)); } catch (e) { end(''); return; }
        p.then(function (r) { return r && r.ok ? r.text() : ''; }).then(function (t) { end(buildOf(t)); }, function () { end(''); });
      });
    }
    function line() {
      const click = function () {
        let safe = false;
        try { safe = o.prepare() === true; } catch (e) { safe = false; }
        if (safe) o.reload(); else o.announce({ text: WAIT, button: 'Reload', click: click });
      };
      o.announce({ text: LINE, button: 'Reload', click: click });
    }
    function check() {
      if (asked) return asked;
      if (!o.build) return (asked = Promise.resolve({ action: 'none', why: 'no-meta' }));
      asked = ask().then(function (theirs) {
        if (!theirs) return { action: 'none', why: 'no-answer' };
        if (theirs === o.build) return { action: 'none', why: 'same' };
        const pair = o.build + '>' + theirs;
        let s = null;
        try { s = o.storage(); if (!s || s.getItem(MARK) === pair) { line(); return { action: 'line', why: s ? 'twice' : 'no-storage', theirs: theirs }; } }
        catch (e) { line(); return { action: 'line', why: 'no-storage', theirs: theirs }; }
        let safe = false;
        try { safe = o.prepare() === true; } catch (e) { safe = false; }
        if (!safe) { line(); return { action: 'line', why: 'unsafe', theirs: theirs }; }
        try { s.setItem(MARK, pair); if (s.getItem(MARK) !== pair) throw new Error('not kept'); }
        catch (e) { line(); return { action: 'line', why: 'no-storage', theirs: theirs }; }
        o.reload();
        return { action: 'reload', why: 'other', theirs: theirs };
      }).then(function (r) { if (r.action === 'none') asked = null; return r; });   // the site may move on later: the next game that fails asks again
      return asked;
    }
    return { check: check };
  }
  const api = { create: create, eligible: eligible, buildOf: buildOf, MARK: MARK, LINE: LINE };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.EmberOneVersion = api;
})(typeof window !== 'undefined' ? window : this);
