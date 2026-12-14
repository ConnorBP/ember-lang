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
    const register = function () { navigator.serviceWorker.register('sw.js').catch(function () { /* no worker: the page still runs */ }); };
    if (document.readyState === 'complete') register(); else window.addEventListener('load', register);
  } catch (e) { /* no worker: the page still runs */ }
})();
