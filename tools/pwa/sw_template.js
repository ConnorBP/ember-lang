/* Ember Pocket service worker. tools/pwa/stage_pwa.py copies this file to sw.js at the root of the staged site and replaces the two
 * constants below: VERSION (the staged site's content hash, the same value as <meta name="ember-build">) and PRECACHE (every staged file
 * except this one and the wasm2js fallback module, which is cached the first time it is used).
 *   install   fetches each file into the cache "ember-pocket-<VERSION>" and fails when the server's page is not this build.
 *   activate  deletes the caches of other versions. There is no skipWaiting and no clients.claim: a game that is open keeps the worker and
 *             the files it started with, and a new version takes over when the app is next opened.
 *   fetch     a page navigation goes to the network first and falls back to the cached page (any query: ?cart=, ?embed=, ?link=);
 *             script, stylesheet and icon requests are answered from this version's cache and go to the network on a miss, so a page of an
 *             older build that asks for its stamped URLs after this version took over still gets its files. Other origins, other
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

async function precache() {
  const cache = await caches.open(CACHE);
  try {
    await Promise.all(PRECACHE.map(async function (entry) {
      const url = new URL(entry, SCOPE);
      const response = await fetch(new Request(url, { cache: 'reload' }));
      if (!response.ok || response.redirected) throw new Error(entry + ' answered ' + response.status);
      if (entry === './' && !(await response.clone().text()).includes('content="' + VERSION + '"')) throw new Error('the page on the server is not build ' + VERSION);
      await cache.put(url, response);
    }));
  } catch (error) {
    await caches.delete(CACHE);
    throw error;
  }
}

async function page(request) {
  let failed = null;
  try {
    const response = await fetch(request);
    if (response.status < 500) return response;
    failed = response;
  } catch (error) { /* offline */ }
  const cache = await caches.open(CACHE);
  return (await cache.match(SCOPE, { ignoreVary: true })) || failed || Response.error();
}

// The games the page fetches (carts/NAME.ember?v=<start of its SHA-256>, and the list carts/index.json): not precached, so that a first visit does not
// download them twice. A game's address names its content, so a cached one is always right; the list is asked for first and the cached one serves offline.
async function game(event, url) {
  const request = event.request;
  const cache = await caches.open(CACHE);
  if (url.pathname.endsWith('.ember')) {
    const hit = await cache.match(request, { ignoreVary: true });
    if (hit) return hit;
  }
  try {
    const response = await fetch(request);
    if (response.ok && response.type === 'basic') event.waitUntil(cache.put(request, response.clone()));
    return response;
  } catch (error) {
    const old = await cache.match(request, { ignoreVary: true });
    if (old) return old;
    throw error;
  }
}

async function asset(event, url) {
  const request = event.request;
  const cache = await caches.open(CACHE);
  const hit = await cache.match(request, { ignoreVary: true });
  if (hit) return hit;
  const response = await fetch(request);
  if (response.ok && response.type === 'basic' && url.searchParams.get('v') === VERSION) event.waitUntil(cache.put(request, response.clone()));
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
  if (request.mode === 'navigate') {
    if (PAGE_PATHS.includes(url.pathname)) event.respondWith(page(request));
    return;
  }
  if (url.pathname.startsWith(SCOPE_PATH + 'carts/')) { event.respondWith(game(event, url)); return; }
  event.respondWith(asset(event, url));
});
