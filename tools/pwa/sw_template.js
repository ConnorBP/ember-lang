/* Ember Pocket service worker. tools/pwa/stage_pwa.py copies this file to sw.js at the root of the staged site and replaces the two
 * constants below: VERSION (the staged site's content hash, the same value as <meta name="ember-build">) and PRECACHE (every staged file
 * except this one and the two other forms of the program, the wasm2js fallback and the single file, which are cached the first time they are used).
 *   install   fetches each file into the cache "ember-pocket-<VERSION>", a few at a time, and fails when the server's page is not this build.
 *   activate  deletes the caches of other versions. There is no skipWaiting and no clients.claim: a game that is open keeps the worker and
 *             the files it started with, and a new version takes over when the app is next opened.
 *   fetch     a page navigation goes to the network first and falls back to the cached page (any query: ?cart=, ?embed=, ?link=), also when the network takes too long;
 *             script, stylesheet and icon requests are answered from this version's cache and go to the network on a miss, so a page of an
 *             older build that asks for its stamped URLs after this version took over still gets its files. The list of games
 *             (carts/index.json, an address without a stamp) goes to the network first, like the page: the page of a newer build must not be
 *             given this version's list, or it would run this version's games; offline it comes from the cache. Other origins, other
 *             methods and the worker's own file are left to the browser. */
'use strict';
const VERSION = 'unstamped';
const PRECACHE = [];
const CACHE_PREFIX = 'ember-pocket-';
const CACHE = CACHE_PREFIX + VERSION;
const SCOPE = self.registration.scope;
const SCOPE_PATH = new URL(SCOPE).pathname;
const PAGE_PATHS = [SCOPE_PATH, SCOPE_PATH + 'index.html'];
const WORKER_PATH = new URL(self.location.href).pathname;
const LIST_PATH = SCOPE_PATH + 'carts/index.json';

// Four files at a time, in the order of the list: the page that is open is being played. What the browser still has from loading that page is asked for with its tag
// (cache: 'no-cache': the server says "unchanged" and sends nothing) and not fetched a second time, the program before all.
async function precache() {
  const cache = await caches.open(CACHE);
  const one = async function (entry) {
    const url = new URL(entry, SCOPE);
    // the games and the program lie under digits of their own content: what the version before has under the same address is the same, and is not fetched again
    const kept = /\?v=[0-9a-f]{16}$/.test(entry) ? await caches.match(url.href, { ignoreVary: true }) : undefined;
    const ask = async function () {
      const r = await fetch(new Request(url, { cache: 'no-cache' }));
      if (!r.ok || r.redirected) throw new Error(entry + ' answered ' + r.status);
      return r;
    };
    let response = kept || await ask();
    if (entry === './' && !(await response.clone().text()).includes('content="' + VERSION + '"')) throw new Error('the page on the server is not build ' + VERSION);
    // a game (carts/NAME.ember?v=<start of its SHA-256>) is kept only when its bytes match the address: a half-updated site cannot be installed
    const game = /^carts\/[a-z0-9_]+\.ember\?v=([0-9a-f]{16})$/.exec(entry);
    if (game) {
      const digits = async function (bytes) { return Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', bytes))).map(function (b) { return b.toString(16).padStart(2, '0'); }).join('').slice(0, 16); };
      let bytes = await response.arrayBuffer();
      if (kept && await digits(bytes) !== game[1]) { response = await ask(); bytes = await response.arrayBuffer(); }
      if (await digits(bytes) !== game[1]) throw new Error(entry + ' does not match its address');
      await cache.put(url, new Response(bytes, { status: 200, headers: { 'content-type': response.headers.get('content-type') || 'text/plain' } }));
      return;
    }
    await cache.put(url, response);
  };
  try {
    let next = 0, failed = false;
    const line = async function () { while (next < PRECACHE.length && !failed) { try { await one(PRECACHE[next++]); } catch (error) { failed = true; throw error; } } };
    await Promise.all([line(), line(), line(), line()]);
  } catch (error) {
    await caches.delete(CACHE);
    throw error;
  }
}

// The network's answer, but not for ever: on a line that hangs, this version's copy after LIMIT (a page and its files of one version, so nothing is mixed), when there is
// one. A copy is also the answer without a network and when the server fails.
const LIMIT = 4000;
async function network_first(request, key, good) {
  let failed = null;
  const net = fetch(request).then(function (r) { if (good(r)) return r; failed = r; return null; }, function () { return null; /* offline */ });
  const first = await Promise.race([net, new Promise(function (done) { setTimeout(done, LIMIT, null); })]);
  if (first) return first;
  const cache = await caches.open(CACHE);
  return (await cache.match(key, { ignoreVary: true })) || (await net) || failed || Response.error();
}
const page = function (request) { return network_first(request, SCOPE, function (r) { return r.status < 500; }); };
const list = function (request) { return network_first(request, request, function (r) { return r.ok; }); };   // the list of games

async function asset(event, url) {
  const request = event.request;
  const cache = await caches.open(CACHE);
  const hit = await cache.match(request, { ignoreVary: true });
  if (hit) return hit;
  const response = await fetch(request);
  const cc = (response.headers.get('cache-control') || '').toLowerCase();
  if (response.ok && response.type === 'basic' && url.searchParams.get('v') === VERSION && !/\b(?:no-store|private)\b/.test(cc)) {
    event.waitUntil(cache.put(request, response.clone()));
  }
  return response;
}

self.addEventListener('install', function (event) { event.waitUntil(precache()); });

self.addEventListener('activate', function (event) {
  event.waitUntil(caches.keys().then(function (keys) {
    return Promise.all(keys.filter(function (key) { return key.startsWith(CACHE_PREFIX) && key !== CACHE; }).map(function (key) { return caches.delete(key); }));
  }));
});

self.addEventListener('fetch', function (event) {
  const request = event.request;
  const url = new URL(request.url);
  if (request.method !== 'GET' || url.origin !== self.location.origin || url.pathname === WORKER_PATH || !url.pathname.startsWith(SCOPE_PATH)) return;
  if (url.pathname.startsWith(SCOPE_PATH + 'api/') || url.pathname === SCOPE_PATH + 'admin' || url.pathname.startsWith(SCOPE_PATH + 'admin/') || url.pathname.startsWith(SCOPE_PATH + 'handheld/')) return;
  if (request.mode === 'navigate') {
    if (PAGE_PATHS.includes(url.pathname)) event.respondWith(page(request));
    return;
  }
  if (url.pathname === LIST_PATH) { event.respondWith(list(request)); return; }
  event.respondWith(asset(event, url));
});
