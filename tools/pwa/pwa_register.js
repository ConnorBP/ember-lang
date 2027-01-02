/* Loads the offer to install the app and registers the service worker of the staged site. tools/pwa/stage_pwa.py inlines this file at the end of the staged index.html; the page
 * in web/console/ never has it, so a dev server, the page checks and the artifact mirror never meet a worker. Not for an embed, not in a
 * frame, and only where browsers allow workers (https or localhost). The page works the same without a worker. */
(function () {
  'use strict';
  try {
    if (window.top === window.self && !(window.EP && EP.Embed && EP.Embed.parse(location.search))) {
      // The offer to install the app (pwa_install.js) comes when everything else is here: a second script file beside app.js could take the last thread of a small
      // browser's pool while the page is being laid out (tools/pwa/join_scripts.py). The browser may offer its dialog before that: it is kept for the offer.
      window.addEventListener('beforeinstallprompt', function (e) { e.preventDefault(); window.EmberInstall = e; });
      const offer = function () {
        const s = document.createElement('script'), build = document.querySelector('meta[name="ember-build"]');
        s.src = 'pwa_install.js' + (build ? '?v=' + build.content : '');
        document.body.appendChild(s);
      };
      if (document.readyState === 'complete') offer(); else window.addEventListener('load', offer);
    }
  } catch (e) { /* no offer: the page works the same */ }
  try {
    if (!('serviceWorker' in navigator)) return;
    const localhost = /^(localhost|127\.0\.0\.1|\[::1\])$/.test(location.hostname);
    if (location.protocol !== 'https:' && !(location.protocol === 'http:' && localhost)) return;
    if (window.top !== window.self) return;
    if (window.EP && EP.Embed && EP.Embed.parse(location.search)) return;
    // Not before the first picture of the game (app.js says 'ember-shown'): the worker fetches 4 MB, which took the line from the program and the game the player
    // waits for. A page whose console never shows anything registers it all the same, half a minute after it was loaded.
    const WORKER = 'on';   // ('off' when the site is published without the worker, tools/pwa/worker_mode: then nothing is registered, and who has one is given the sw.js that takes it out)
    let done = false;
    // A visitor who has a worker from before: it is asked for a newer one now. The browser does that by itself as well, but some time after the page, and not at all when the page is
    // left before: somebody who looks in for a few seconds each time would stay on the old version's files. It costs one small request, which the server mostly answers with "unchanged".
    const register = function () {
      if (done) return;
      done = true;
      if (WORKER === 'off') { navigator.serviceWorker.getRegistration().then(function (r) { if (r) return r.update(); }).catch(function () { /* the browser asks by itself, too */ }); return; }
      navigator.serviceWorker.register('sw.js').then(function (r) { if (r.active && !r.installing && !r.waiting) return r.update(); }).catch(function () { /* no worker, or no network: the page still runs */ });
    };
    if (window.EP && EP.App && EP.App.shown) { register(); return; }
    document.addEventListener('ember-shown', register, { once: true });
    const late = function () { setTimeout(register, 30000); };
    if (document.readyState === 'complete') late(); else window.addEventListener('load', late);
  } catch (e) { /* no worker: the page still runs */ }
})();
