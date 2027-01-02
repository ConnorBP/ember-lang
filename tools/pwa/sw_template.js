/* Ember Pocket service worker. tools/pwa/stage_pwa.py copies this file to sw.js at the root of the staged site and replaces the three
 * constants below: VERSION (the staged site's content hash, the same value as <meta name="ember-build">), PRECACHE (every staged file
 * except this one, the agent kit's folder and the admin page's, and the two other forms of the program, the wasm2js fallback and the single file, which are cached the first time they are used)
 * and SUMS (the start of the SHA-256 of every file that is asked for under VERSION).
 *   install   fetches each file into the cache "ember-pocket-<VERSION>", a few at a time, and fails when the server's page is not this build or a file is not
 *             the one this build has (the site may be updated in between). The next try, at the next visit, begins with the file that stopped it, and ends there when it still does.
 *   activate  deletes the caches of other versions. There is no skipWaiting and no clients.claim: a game that is open keeps the worker and
 *             the files it started with, and a new version takes over when the app is next opened.
 *   fetch     a page navigation goes to the network first and falls back to the cached page (any query: ?cart=, ?embed=, ?link=), also when the network takes too long;
 *             script, stylesheet and icon requests are answered from this version's cache and go to the network on a miss, so a page of an
 *             older build that asks for its stamped URLs after this version took over still gets its files. The lists of games and examples
 *             (carts/index.json, examples/index.json) are asked for under the stamp of the page like its scripts, so a page runs the games of its
 *             own version and never another's: this version's page has its list here, any other page gets the network's or none. Other
 *             origins, other methods and the worker's own file are left to the browser. */
'use strict';
const VERSION = 'unstamped';
const PRECACHE = [];
const SUMS = {};
const CACHE_PREFIX = 'ember-pocket-';
const CACHE = CACHE_PREFIX + VERSION;
const SCOPE = self.registration.scope;
const SCOPE_PATH = new URL(SCOPE).pathname;
const PAGE_PATHS = [SCOPE_PATH, SCOPE_PATH + 'index.html'];
const WORKER_PATH = new URL(self.location.href).pathname;

// What may be kept under an address: only the bytes that this version has there. An address with 16 digits names its content, the start of its SHA-256 (the games, the
// examples, the two halves of the program); for what is asked for under the stamp of the site (scripts, styles, the lists of games and examples) the digits stand in SUMS. A site
// that is being updated may give one file of this version and the next one of another, in any order, and nothing but the bytes tells them apart. For the rest (pictures, fonts):
// not a web page where none was asked for, which is what many hosts send, with 200, for a file they do not have.
const DIGITS = /\?v=([0-9a-f]{16})$/;
async function rightBytes(entry, response) {   // the response to keep, or null
  const name = entry.replace(/\?.*$/, ''), named = DIGITS.exec(entry), type = response.headers.get('content-type') || '';
  const want = named ? named[1] : Object.prototype.hasOwnProperty.call(SUMS, name) ? SUMS[name] : '';
  if (!want) return entry !== './' && !/\.html$/.test(name) && /^text\/html\b/i.test(type) ? null : response;
  const bytes = await response.arrayBuffer();
  const digest = Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', bytes))).map(function (b) { return b.toString(16).padStart(2, '0'); }).join('');
  return digest.slice(0, 16) === want ? new Response(bytes, { status: 200, headers: { 'content-type': type || 'text/plain' } }) : null;
}

// Four files at a time, in the order of the list: the page that is open is being played. What the browser still has from loading that page is asked for with its tag
// (cache: 'no-cache': the server says "unchanged" and sends nothing) and not fetched a second time, the program before all. What lies under digits of its own content is
// taken from the version before when that one has it, and when it is right.
// The page is told by its stamp and not by digits: the host may add something to it. One file of another version, and nothing is installed.
// A worker that cannot be installed is tried again at every visit, and must not cost every visit the whole list: what stopped it is written down (TRIED), and the next try asks for
// that file first, and for nothing else while it is not right. Wrong bytes may also be the browser's own, damaged or cut off under the right tag: so the first time a file is
// asked for once more past its store ('reload'), never again and never for the whole list: such a request that is cut off takes from the page what the browser had kept for it.
const TRIED = 'ember-tried', NOTE = SCOPE + 'tried';
async function precache() {
  const cache = await caches.open(CACHE), tried = await caches.open(TRIED), note = await tried.match(NOTE), said = note ? await note.text() : '';
  const stopped = PRECACHE.find(function (entry) { return said === VERSION + ' ' + entry; }) || '';
  let fault = '';
  const one = async function (entry) {
    const url = new URL(entry, SCOPE);
    const old = DIGITS.test(entry) ? await caches.match(url.href, { ignoreVary: true }) : undefined;
    let right = old ? await rightBytes(entry, old) : null;
    for (const mode of entry === stopped ? ['no-cache'] : ['no-cache', 'reload']) {
      if (right) break;
      const response = await fetch(new Request(url, { cache: mode }));
      if (!response.ok || response.redirected) throw new Error(entry + (response.redirected ? ' was redirected' : ' answered ' + response.status));
      if (entry === './' && !(await response.clone().text()).includes('content="' + VERSION + '"')) throw new Error('the page on the server is not build ' + VERSION);
      right = await rightBytes(entry, response);
    }
    if (!right) throw new Error(entry + ' is not the one of build ' + VERSION);   // (a half-updated site cannot be installed)
    await cache.put(url, right);
  };
  const get = async function (entry) { try { await one(entry); } catch (error) { fault = fault || entry; throw error; } };
  try {
    if (stopped) await get(stopped);
    const rest = PRECACHE.filter(function (entry) { return entry !== stopped; });
    let next = 0;
    const line = async function () { while (next < rest.length && !fault) await get(rest[next++]); };
    await Promise.all([line(), line(), line(), line()]);
    await caches.delete(TRIED);
  } catch (error) {
    await caches.delete(CACHE);
    await tried.put(NOTE, new Response(VERSION + ' ' + fault));
    throw error;
  }
}

// The page: the network's, but not for ever: on a line that hangs this version's copy after LIMIT, when there is one. The copy is also the answer without a network and
// when the server fails. Whatever page it is, it goes on with files of its own version: its scripts and its lists of games and examples are asked for under its stamp
// (asset): the copy gets the ones that lie beside it, the page of another version the network's, for which it waits as it would without a worker.
const LIMIT = 4000;
async function page(request) {
  let failed = null;
  const net = fetch(request).then(function (r) { if (r.status < 500) return r; failed = r; return null; }, function () { return null; /* offline */ });
  const first = await Promise.race([net, new Promise(function (done) { setTimeout(done, LIMIT, null); })]);
  if (first) return first;
  const cache = await caches.open(CACHE);
  return (await cache.match(SCOPE, { ignoreVary: true })) || (await net) || failed || Response.error();
}

async function asset(event, url) {
  const request = event.request;
  const cache = await caches.open(CACHE);
  const hit = await cache.match(request, { ignoreVary: true });
  if (hit) return hit;
  const response = await fetch(request);
  const cc = (response.headers.get('cache-control') || '').toLowerCase();
  if (response.ok && response.type === 'basic' && url.searchParams.get('v') === VERSION && !/\b(?:no-store|private)\b/.test(cc)) {
    const entry = url.pathname.slice(SCOPE_PATH.length) + url.search;   // (the two other forms of the program, above all)
    event.waitUntil(rightBytes(entry, response.clone()).then(function (right) { return right ? cache.put(request, right) : undefined; }));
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
  event.respondWith(asset(event, url));
});
