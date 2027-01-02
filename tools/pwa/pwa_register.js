/* Registers the service worker of the staged site. tools/pwa/stage_pwa.py inlines this file at the end of the staged index.html; the page
 * in web/console/ never has it, so a dev server, the page checks and the artifact mirror never meet a worker. Not for an embed, not in a
 * frame, and only where browsers allow workers (https or localhost). The page works the same without a worker. */
(function () {
  'use strict';
  try {
    if (!('serviceWorker' in navigator)) return;
    const localhost = /^(localhost|127\.0\.0\.1|\[::1\])$/.test(location.hostname);
    if (location.protocol !== 'https:' && !(location.protocol === 'http:' && localhost)) return;
    if (window.top !== window.self) return;
    if (window.EP && EP.Embed && EP.Embed.parse(location.search)) return;
    // Not before the first picture of the game (app.js says 'ember-shown'): the worker fetches 4 MB, which took the line from the program and the game the player
    // waits for. A page whose console never shows anything registers it all the same, half a minute after it was loaded.
    let done = false;
    // A visitor who has a worker from before: it is asked for a newer one now. The browser does that by itself as well, but some time after the page, and not at all when the page is
    // left before: somebody who looks in for a few seconds each time would stay on the old version's files. It costs one small request, which the server mostly answers with "unchanged".
    const register = function () {
      if (done) return;
      done = true;
      navigator.serviceWorker.register('sw.js').then(function (r) { if (r.active && !r.installing && !r.waiting) return r.update(); }).catch(function () { /* no worker, or no network: the page still runs */ });
    };
    if (window.EP && EP.App && EP.App.shown) { register(); return; }
    document.addEventListener('ember-shown', register, { once: true });
    const late = function () { setTimeout(register, 30000); };
    if (document.readyState === 'complete') late(); else window.addEventListener('load', late);
  } catch (e) { /* no worker: the page still runs */ }
})();
