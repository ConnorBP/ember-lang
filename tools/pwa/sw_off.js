/* Ember Pocket: the worker that takes the offline worker back. EMBER_WORKER=off tools/stage_console_site.sh ... puts this file in the place of sw.js (tools/pwa/stage_pwa.py).
 * A browser that has the offline worker keeps it until the site gives it another one: when sw.js is only taken away, the visitor keeps the old one for good, also when that one is
 * broken and no page comes any more. This one does not wait for the open pages to be closed, clears what the worker has kept (not the saves and not what the page keeps
 * itself) and takes itself out. It answers nothing, so every request goes to the server. */
'use strict';
const VERSION = 'unstamped';
self.addEventListener('install', function () { self.skipWaiting(); });
self.addEventListener('activate', function (event) {
  event.waitUntil(caches.keys().then(function (keys) {
    return Promise.all(keys.filter(function (key) { return key.startsWith('ember-pocket-'); }).map(function (key) { return caches.delete(key); }));
  }).catch(function () { /* it goes all the same */ }).then(function () { return self.registration.unregister(); }));
});
