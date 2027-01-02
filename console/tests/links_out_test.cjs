#!/usr/bin/env node
// links_out_test.cjs <REPO>
// Every link that leaves a page of the site, and what it does in the installed app, which has no address bar and, on some systems, no way back. The rule: a link to a page of its own
// opens beside the app (target _blank, rel noopener), and that page has a link back to Ember Pocket in its first lines all the same, for a system that opens it in the app's window;
// a file is saved and not shown; another site opens in the browser. Scripts that lead away stand in a list here, each with its way back. Controls for each rule. ASCII only.
//   Tried on 2027-01-02 with the installed app of Chromium 135 on Linux: with target _blank the page opens as a tab of the browser, without it in the app's window.
'use strict';
const fs = require('fs'), path = require('path');
const ROOT = path.resolve(process.argv[2] || path.join(__dirname, '..', '..')), W = path.join(ROOT, 'web', 'console');
let checks = 0, fails = 0;
const check = (ok, what) => { checks++; if (!ok) { fails++; console.log('FAIL ' + what); } };
const read = (f) => fs.readFileSync(path.join(ROOT, f), 'utf8');
// the pages of the site: where each is served, and its file
const PAGES = { '/': 'web/console/index.html', '/agent/': 'web/console/agent/index.html', '/agent/login': 'web/console/agent/login.html', '/admin/': 'web/console/admin/index.html', '/404': 'tools/pages_404.html' };
const html = {}; Object.keys(PAGES).forEach((k) => { html[k] = read(PAGES[k]); });
const bare = (t) => t.replace(/<!--[\s\S]*?-->/g, '').replace(/<script\b[\s\S]*?<\/script>/g, '').replace(/<style\b[\s\S]*?<\/style>/g, '');
const attrs = (tag) => { const o = {}; tag.replace(/([a-z-]+)(?:="([^"]*)")?/g, (m, k, v) => { o[k] = v === undefined ? '' : v; return ''; }); return o; };
const links = (text) => (bare(text).match(/<a\b[^>]*>/g) || []).map((t) => attrs(t.slice(2, -1)));
const beside = (a) => a.target === '_blank' && /\bnoopener\b/.test(a.rel || '');
const HOME = /^(\.\.\/|\/)$/;

// what is wrong with a page's links: [text]
function troubles(at, text) {
  const bad = [];
  links(text).forEach((a) => {
    const h = a.href || '';
    if (/^(#|\.\.\/#share=)/.test(h) || HOME.test(h)) return;                                    // in the page itself, or into Ember Pocket
    if (/^https?:\/\//.test(h)) { if (!beside(a)) bad.push(h + ' is another site and does not open beside the app'); return; }
    if (/\.(mjs|txt|zip|md|json|ember)$/.test(h)) { if (!('download' in a)) bad.push(h + ' is a file: shown in the app it has no way back'); return; }
    const to = new URL(h, 'https://x' + at).pathname;
    if (!html[to]) { bad.push(h + ' leads to a page this test does not know'); return; }
    if (!beside(a)) bad.push(h + ' takes the place of the page in the app');
  });
  return bad;
}
// a page one can land on: its link back stands before anything else one could press
const wayBack = (text) => { const l = links(text); return l.length > 0 && HOME.test(l[0].href || '') && /(Back|Go) to Ember Pocket/.test(text); };

for (const at of Object.keys(PAGES)) { const bad = troubles(at, html[at]); check(bad.length === 0, at + ': ' + bad.join('; ')); if (at !== '/') check(wayBack(html[at]), at + ' begins with a link back to Ember Pocket'); }
check(links(html['/']).filter((a) => a.href === 'agent/' && beside(a)).length === 2, 'both links to the agent page open beside the page');
check(troubles('/', html['/'].replace(/ target="_blank" rel="noopener"/, '')).length === 1, 'control: a link that takes the page\'s place is found');
check(troubles('/agent/', html['/agent/'].replace('llms.txt" download', 'llms.txt"')).length === 1, 'control: a file that is shown is found');
check(troubles('/', html['/'].replace('</body>', '<a href="somewhere/">x</a></body>')).length === 1, 'control: a page nobody thought of is found');
check(!wayBack(html['/agent/'].replace(/<p class="way">.*<\/p>/, '')), 'control: a page whose way back stands at its foot only is found');

// the agent's page: the address one needs elsewhere, never that of this computer
check(/<pre id="here"[^>]*>https:\/\/ember\.segfault\.site\/agent\/<\/pre>/.test(html['/agent/']) && /data-for="here">Copy this page's address</.test(html['/agent/']), 'the agent page shows its public address, with a button to copy it');
{ const line = html['/agent/'].split('\n').filter((l) => /getElementById\('here'\)/.test(l))[0] || '', at = (u) => { const el = { textContent: 'public' }, location = new URL(u); new Function('location', 'document', 'URL', line)(location, { getElementById: () => el }, URL); return el.textContent; };
  for (const u of ['http://127.0.0.1:8080/agent/', 'http://localhost/agent/', 'https://192.168.1.9/agent/', 'https://box.local/agent/', 'https://localhost/agent/']) check(at(u) === 'public', 'opened at ' + u + ' it shows the public address (' + at(u) + ')');
  check(at('https://games.example.org/agent/') === 'https://games.example.org/agent/', 'a copy of the site elsewhere shows its own'); }
check(/id="after"[^>]*hidden><a href="\.\.\/">Back to Ember Pocket</.test(html['/agent/login']) && /show\('after', true\)/.test(html['/agent/login']), 'after a yes or a no the way back stands under the answer');

// scripts that lead away: each line that does, and how one comes back
const KNOWN = [
  [/adminLink\.href = 'admin\/'/, 'the admin page begins with the way back'],
  [/window\.location\.assign\(apiBase \+ '\/auth\/login\?provider='/, 'signing in: return_to leads back'],
  [/location\.replace\(u\.href\)/, 'the same page with another game'],
  [/el\.embedOpen\.href = /, 'a frame in another page: opens beside it'],
  [/a\.href = url; a\.download = name/, 'a file is saved'],
  [/window\.location\.reload\(\)|location\.reload\(\)/, 'the page itself'],
  [/l\.href = stamp/, 'a style sheet'], [/var was = location\.href|now = location\.href|(new URL\(|: |\()location\.href/, 'read only']
];
const AWAY = /(\.href\s*=[^=]|location\.(assign|replace)\(|window\.open\(|location\s*=[^=]|\.location\s*=[^=])/;
const scripts = fs.readdirSync(W).filter((f) => /\.js$/.test(f) && !/^(ember_console|ember_console_js|ember_console_page|ide_docs_data)\.js$/.test(f));
const unknown = (f, text) => text.split('\n').map((l, i) => [f + ':' + (i + 1), l.replace(/(^|\s)\/\/.*$/, '')]).filter((x) => AWAY.test(x[1]) && !KNOWN.some((k) => k[0].test(x[1]))).map((x) => x[0] + ' ' + x[1].trim().slice(0, 100));
const found = [].concat.apply([], scripts.map((f) => unknown(f, fs.readFileSync(path.join(W, f), 'utf8'))));
check(scripts.length > 30 && found.length === 0, 'no script leads out of the page in a way that is not in the list: ' + found.join(' | '));
check(unknown('x.js', "  b.onclick = function () { window.open('agent/'); };").length === 1 && unknown('x.js', "  location.href = 'agent/';").length === 1, 'control: a new one is found');
check(/no element gets an href/.test(fs.readFileSync(path.join(W, 'ide_md.js'), 'utf8')), 'the Docs make no link out of the page');
console.log(checks + ' checks, ' + fails + ' failed'); console.log('links_out_test: ' + (fails ? 'FAIL' : 'PASS')); process.exit(fails ? 1 : 0);
