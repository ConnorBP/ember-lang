// node tools/page_check/live_worker_check.mjs [URL]     HS=/usr/bin/chromium [DBG=9677] [WAIT=60]
// After every go-live, by hand: does a visitor's browser have what it is meant to have? Whether that is the offline worker or none says tools/pwa/worker_mode of this working tree (EMBER_WORKER
// wins, as for the staging); a site in the other state is a failure, and the first line says both.
// on:  a fresh browser visits the page once (default: the public site), and within WAIT seconds the worker
// has to be active, of the same build as the page, with every file of its list in its store. Our own test hosts cannot answer that for the real one: from 2026-12-15 to 2027-01-02 no visitor
// got a worker, because the public host redirected one file of the list, and every check here was green.
// When it does not come, every file of the list is asked for once, without following a redirect, and the ones that stop the worker are named. Exit 0: it is there, 1: it is not.
// off: the page registers nothing, and the site's sw.js, registered by hand as a visitor from before has it, takes itself out within WAIT seconds.
// It only reads, as any visitor does. No CI job runs it: a pull request's site is not published yet. Never the user's browser: a fresh profile in a folder of its own.
if (typeof WebSocket === 'undefined') {
  const { spawnSync } = await import('node:child_process');
  const again = spawnSync(process.execPath, ['--experimental-websocket', ...process.argv.slice(1)], { stdio: 'inherit' });
  process.exit(again.status === null ? 1 : again.status);
}
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { launch, sleep, endBrowser } from '../display/gl/cdp.mjs';
import tidy from '../test_tmp/tidy.cjs';

const URL0 = new URL(process.argv[2] || 'https://ember.segfault.site/').href, DBG = +(process.env.DBG || 9677), WAIT = +(process.env.WAIT || 60);
if (!process.env.HS) throw new Error('set HS to a Chromium');
const MEANT = process.env.EMBER_WORKER || fs.readFileSync(new URL('../pwa/worker_mode', import.meta.url), 'utf8').split('\n').filter((l) => l.trim() && !l.startsWith('#')).join(' ').trim();
if (!['on', 'off'].includes(MEANT)) throw new Error('tools/pwa/worker_mode says "' + MEANT + '": on or off');
const sha16 = (b) => crypto.createHash('sha256').update(b).digest('hex').slice(0, 16);
const at = (e) => new URL(e, URL0).href;

// what the site says of itself: the page's build, the worker's build, its list and the digits it compares
const page = await (await fetch(URL0, { cache: 'no-store' })).text(), worker = await (await fetch(at('sw.js'), { cache: 'no-store' })).text();
const stamp = (/<meta name="ember-build" content="([0-9a-f]+)">/.exec(page) || [])[1] || '', version = (/^const VERSION = '([^']+)';$/m.exec(worker) || [])[1] || '';
const list = JSON.parse((/^const PRECACHE = (\[[\s\S]*?\n\]);$/m.exec(worker) || [0, '[]'])[1]), sums = JSON.parse((/^const SUMS = (\{[\s\S]*?\n\});$/m.exec(worker) || [0, '{}'])[1]);
const IS = list.length ? 'on' : /registration\.unregister\(\)/.test(worker) && /^const VERSION = /m.test(worker) ? 'off' : 'unknown';
console.log(URL0 + ': page ' + (stamp || 'without a build') + ', worker ' + (version || 'none') + ', ' + list.length + ' files in its list. The site is meant to be ' + MEANT + ' and is ' + IS);
if (IS !== MEANT) {
  console.log('FAIL the site is ' + (IS === 'unknown' ? 'without a worker file of ours: whoever has a worker keeps it (tools/build_pages_site.sh, IN A HURRY)' : IS + ', and tools/pwa/worker_mode of this working tree says ' + MEANT + ': not published yet, or another version'));
  console.log('live_worker_check: FAIL'); process.exit(1);
}
if (MEANT === 'off') {
  const g = await launch(path.join(tidy.mk('live_worker-'), 'p'), DBG), count = async () => JSON.parse(await g.ev("(async function () { return JSON.stringify({ workers: (await navigator.serviceWorker.getRegistrations()).length, kept: (await caches.keys()).filter(function (k) { return k.startsWith('ember-pocket-'); }).length }); })()"));
  let fault = '', s = 0;
  try {
    await g.nav(URL0);
    for (let i = 0; i < WAIT && !(await g.ev('!!(window.EP && EP.App && EP.App.shown)')); i++) await sleep(1000);
    await sleep(3000); let c = await count();
    if (!(await g.ev('!!(window.EP && EP.App && EP.App.shown)'))) fault = 'the page does not come up in ' + WAIT + ' s';
    else if (c.workers) fault = 'the page registers a worker though the site has none';
    else {
      const got = await g.ev("caches.open('ember-pocket-of-before').then(function () { return navigator.serviceWorker.register('sw.js'); }).then(function () { return ''; }, function (e) { return String(e); })");
      for (c = await count(); s < WAIT && (c.workers || c.kept); s++) { await sleep(1000); c = await count(); }
      if (got) fault = 'the browser does not take the site\'s sw.js: ' + got; else if (c.workers || c.kept) fault = 'sw.js does not take itself out in ' + WAIT + ' s (' + JSON.stringify(c) + ')';
    }
  } finally { g.close(); await endBrowser(DBG); }
  if (!fault && stamp !== version) fault = 'the page is build ' + stamp + ' and the worker ' + version + ': is the site still being distributed? Once more in a minute';
  console.log(fault ? 'FAIL ' + fault : 'the page works and registers no worker; the one that takes itself out was gone after ' + s + ' s, with what it had kept');
  console.log('live_worker_check: ' + (fault ? 'FAIL' : 'PASS')); process.exit(fault ? 1 : 0);
}

const g = await launch(path.join(tidy.mk('live_worker-'), 'p'), DBG);
let have = null, t = 0;
const there = () => have && have.state === 'activated' && have.files === list.length && list.length > 0;
try {
  await g.nav(URL0);
  for (const t0 = Date.now(); t < WAIT && !there(); t = Math.round((Date.now() - t0) / 1000)) {
    await sleep(1000);
    try {
      have = JSON.parse(await g.ev(`(async function () {
        const r = await navigator.serviceWorker.getRegistration(), k = await caches.keys(), name = 'ember-pocket-${version}';
        return JSON.stringify({ state: r ? (r.active || r.waiting || r.installing || {}).state || 'none' : 'no registration', files: k.includes(name) ? (await (await caches.open(name)).keys()).length : 0 });
      })()`));
    } catch (e) { /* the page is still coming */ }
  }
} finally { g.close(); await endBrowser(DBG); }

let fault = '';
if (!there()) fault = 'the worker is not there after ' + WAIT + ' s (' + (have ? have.state + ', ' + have.files + ' of ' + list.length + ' files kept' : 'the page did not answer') + ')';
else if (stamp !== version) fault = 'the page is build ' + stamp + ' and the worker ' + version + ': is the site still being distributed? Once more in a minute';
if (!fault) { console.log('live_worker_check: PASS, the worker is there after ' + t + ' s with all its ' + have.files + ' files'); process.exitCode = 0; } else {
  console.log('FAIL ' + fault);
  let bad = 0;
  for (const e of list) {
    const r = await fetch(at(e), { redirect: 'manual', cache: 'no-store' }), body = Buffer.from(await r.arrayBuffer()), name = e.replace(/\?.*$/, ''), want = (/\?v=([0-9a-f]{16})$/.exec(e) || [])[1] || sums[name], type = r.headers.get('content-type') || '';
    const why = r.status >= 300 && r.status < 400 ? 'the host answers ' + r.status + ' and leads to ' + r.headers.get('location') : r.status !== 200 ? 'the host answers ' + r.status : e === './' ? (body.includes('content="' + version + '"') ? '' : 'the page is another build') :
      want && sha16(body) !== want ? 'the host gives other bytes than this build has' : !want && /^text\/html\b/i.test(type) && !/\.html$/.test(name) ? 'the host gives a web page' : '';
    if (why) { bad++; console.log('  ' + e + ': ' + why); }
  }
  console.log(bad ? '  ' + bad + ' of ' + list.length + ' files stop the worker: it takes all of them or none' : '  every file of the list comes as it should: look at the worker itself (chrome://serviceworker-internals), or was the browser too slow?');
  console.log('live_worker_check: FAIL'); process.exitCode = 1;
}
