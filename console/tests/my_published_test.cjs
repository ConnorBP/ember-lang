#!/usr/bin/env node
// my_published_test.cjs <REPO>
// The games one has in the Market, in the browser one is in (web/console/my_published.js): which of the two is newer, which game here is the one there, what is asked before the
// Market's version is opened over the one here, and that nothing that was changed here is ever lost on the way. Each rule with a control. ASCII only.
'use strict';
const path = require('path'), crypto = require('crypto');
const ROOT = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const P = require(path.join(ROOT, 'web', 'console', 'my_published.js')), { addressOf } = require(path.join(ROOT, 'web', 'console', 'ui_publish.js'));
let checks = 0, fails = 0;
const check = (ok, what) => { checks++; if (!ok) { fails++; console.log('FAIL ' + what); } };
const sha = (t) => crypto.createHash('sha256').update(t).digest('hex');
// a browser of its own over one Market: games { id: { title, text, at } }, records { id: json }, what was asked and said, and the answers to give
function browser(market, o) {
  const b = Object.assign({ games: {}, records: {}, asked: [], told: [], opened: [], answer: 'market', signs: 0, n: 0 }, o);
  b.P = P.create({
    mine: async () => b.state || { state: 'in', carts: market.map((m) => Object.assign({}, m, { text: undefined })) }, addressOf, sha256: async (t) => (t === null ? null : sha(t)), split: (t) => ({ 'main.ember': t }),
    games: () => Object.keys(b.games).map((id) => ({ id, title: b.games[id].title, at: b.games[id].at || 0 })), textOf: (id) => b.games[id].text, kept: (id) => b.records[id] || null, keep: (id, t) => { b.records[id] = t; },
    text: async (m) => { const now = market.find((x) => x.slug === m.slug); return b.dead ? { ok: false, error: 'dead' } : (m.status || 'active') !== 'active' && !b.ownText ? { ok: false, error: 'not there' } : sha(now.text) === m.sha256 ? { ok: true, text: now.text } : { ok: false, error: 'not the one that was promised' }; },
    picture: async () => null, ask: async (title, text) => { b.asked.push(title + ' / ' + text); return b.answer; }, tell: async (title, text) => { b.told.push(title + ' / ' + text); },
    copyName: (id) => b.games[id].title + ' 2', copy: (id) => { if (b.full) return null; const to = id + '_2'; b.games[to] = Object.assign({}, b.games[id], { title: b.games[id].title + ' 2' }); return to; },
    replace: (id, files) => { b.games[id].text = files['main.ember']; return true; }, make: (files, m) => { const id = 'my_' + m.slug; b.games[id] = { title: m.title, text: files['main.ember'], at: 1 }; return id; },
    open: (id) => b.opened.push(id), opened: (id) => b.opened.push(id), underSign: async (m, get) => { b.signs++; const r = await get(() => 0); return r.ok ? r : null; }, signOff: () => 0
  });
  return b;
}
const put = (market, slug, text, more) => { const at = market.find((m) => m.slug === slug), v = at ? at.version_code / 10000 + 1 : 1, m = Object.assign(at || { slug, kind: 'game', title: slug.replace(/_/g, ' ').replace(/\b./g, (x) => x.toUpperCase()), tag: 'ARCADE', summary: 'One line.' }, { version: v + '.0.0', version_code: v * 10000, sha256: sha(text), text }, more); if (!at) market.push(m); return m; };
(async () => {
  const m = { sha256: 'B', version_code: 20000, version: '2.0.0' }, out = { code: 10000, sha: 'A', here: 'a' };
  for (const [o, s, want, why] of [[out, 'B', 'same', 'the same text'], [undefined, 'x', 'differs', 'nothing is known of it'], [out, 'a', 'newer', 'nothing changed here, another one there'], [out, 'x', 'both', 'changed here and there'],
    [{ code: 20000, sha: 'B', here: 'a' }, 'a', 'same', 'put together a little differently, but not changed'], [{ code: 20000, sha: 'B', here: 'a' }, 'x', 'changed', 'changed here'], [{ code: 30000, sha: 'C', here: 'c' }, 'c', 'same', 'sent a moment ago, the list does not know it yet'], [out, null, 'both', 'a broken game here is never taken for unchanged']])
    check(P.judge(m, o, s) === want, 'judge: ' + why + ' -> ' + want + ' (' + P.judge(m, o, s) + ')');
  check(P.say(m, 'same') === 'In the Market, version 2' && P.say(m, 'changed') === 'Changed here since version 2' && P.say(m, 'newer') === 'The Market has a newer version: 2' && /^Being looked at/.test(P.say(Object.assign({ status: 'pending' }, m), '')), 'the lines of the list: ' + P.say(m, 'same') + ' / ' + P.say(m, 'changed') + ' / ' + P.say(m, 'newer'));

  // another browser, same account: the game is listed, opens as one's own and is known by its address from then on
  const market = []; put(market, 'sky_ferry', 'v1'); put(market, 'the_menu', 'x', { kind: 'bootloader' });
  const B = browser(market); let l = await B.P.look();
  check(l.state === 'in' && l.rows.length === 1 && l.rows[0].slug === 'sky_ferry' && l.rows[0].id === '' && l.rows[0].say === 'In the Market, version 1', 'a browser that never saw it lists it (and no start menu): ' + JSON.stringify(l.rows.map((r) => r.say)));
  const id = await B.P.open('sky_ferry'), rec = JSON.parse(B.records[id]);
  check(id === 'my_sky_ferry' && B.games[id].title === 'Sky Ferry' && B.games[id].text === 'v1' && rec.live === 'sky_ferry' && rec.out.code === 10000 && B.asked.length === 0 && B.signs === 1, 'pressed, it is here under its own name, with its address and its version: ' + B.records[id]);
  l = await B.P.look(); check(l.rows.length === 1 && l.rows[0].id === id && l.rows[0].how === 'same', 'and stands in the list once');
  B.signs = 0; await B.P.open('sky_ferry'); check(B.signs === 0 && B.opened[B.opened.length - 1] === id && Object.keys(B.games).length === 1, 'the next time nothing is fetched');
  // newer there, nothing changed here: asked, and no copy is made
  put(market, 'sky_ferry', 'v2'); l = await B.P.look(); check(l.rows[0].how === 'newer', 'a version from somewhere else is seen: ' + l.rows[0].say);
  B.answer = 'here'; await B.P.open('sky_ferry'); check(B.games[id].text === 'v1' && B.asked.length === 1, 'asked, and "the one here" changes nothing');
  B.answer = ''; B.opened = []; await B.P.open('sky_ferry'); check(B.games[id].text === 'v1' && B.opened.length === 0, 'closed: nothing happens');
  B.answer = 'market'; await B.P.open('sky_ferry'); check(B.games[id].text === 'v2' && Object.keys(B.games).length === 1 && (await B.P.look()).rows[0].how === 'same', 'opened: it is here, under the same name');
  // changed here, then there too: what was here stays as a game of its own
  B.games[id].text = 'mine'; check((await B.P.look()).rows[0].say === 'Changed here since version 2', 'changed here is said'); B.asked = []; await B.P.open('sky_ferry'); check(B.asked.length === 0 && B.games[id].text === 'mine', 'and opens without a question');
  put(market, 'sky_ferry', 'v3'); l = await B.P.look(); await B.P.open('sky_ferry');
  check(l.rows[0].how === 'both' && /stays under My games as Sky Ferry 2\.$/.test(B.asked[0]) && B.games[id].text === 'v3' && B.games[id + '_2'].text === 'mine', 'both: the version of the Market is opened, and what was here is kept as the copy that was named: ' + B.asked[0]);
  B.games[id].text = 'mine too'; put(market, 'sky_ferry', 'v4'); await B.P.look(); B.full = true; delete B.games[id + '_2']; await B.P.open('sky_ferry'); check(B.games[id].text === 'mine too', 'no room for the copy: then nothing is replaced'); B.full = false;
  // published before any of this was kept: nobody guesses
  const C = browser(market, { games: { my_sky_ferry: { title: 'Sky Ferry', text: 'old' } }, records: { my_sky_ferry: JSON.stringify({ live: 'sky_ferry', line: 'L' }) } });
  l = await C.P.look(); check(l.rows[0].how === 'differs' && l.rows[0].id === 'my_sky_ferry', 'a game from before: ' + l.rows[0].say); await C.P.open('sky_ferry'); check(C.games.my_sky_ferry_2.text === 'old' && C.games.my_sky_ferry.text === 'v4', 'and its text is kept as a copy too');
  const D = browser(market, { games: { my_sky_ferry: { title: 'Sky Ferry', text: 'v4' }, my_other: { title: 'Other', text: 'x' } } }); l = await D.P.look(); check(l.rows[0].id === 'my_sky_ferry' && l.rows[0].how === 'same' && JSON.parse(D.records.my_sky_ferry).live === 'sky_ferry' && !D.records.my_other, 'the very text under the same name is that game: from now on it is known');
  const E = browser(market, { games: { my_sky_ferry: { title: 'Cloud Boat', text: 'v4' } } }); l = await E.P.look(); check(l.rows[0].id === '', 'control: a game of another name is not taken for it');
  // the list was a minute old and the game is another one now
  const F = browser(market); await F.P.look(); put(market, 'sky_ferry', 'v5'); const f = await F.P.open('sky_ferry'); check(F.games[f].text === 'v5' && JSON.parse(F.records[f]).out.code === 50000, 'published anew since the list was asked for: the new one is opened');
  // not in the Market just now
  put(market, 'in_line', 'w', { status: 'pending' }); const G = browser(market); await G.P.open('in_line'); check(G.told.length === 1 && /still being looked at/.test(G.told[0]) && G.signs === 0 && !G.games.my_in_line, 'one that is being looked at says so: ' + G.told[0]);
  G.ownText = true; await G.P.open('in_line'); check(G.games.my_in_line && G.games.my_in_line.text === 'w', 'and opens where the server gives its author the text');
  for (const [state, want] of [[{ state: 'out', ways: 1 }, /Sign in/], [{ state: 'away' }, /cannot be reached/], [{ state: 'in', carts: [] }, /not count this game as yours/]]) { const H = browser(market, { state }); check((await H.P.look()).state === state.state, 'the list: ' + state.state); await H.P.open('sky_ferry'); check(want.test(H.told[0]), state.state + ' in between is said: ' + H.told[0]); }
  console.log(checks + ' checks, ' + fails + ' failed'); console.log('my_published_test: ' + (fails ? 'FAIL' : 'PASS')); process.exit(fails ? 1 : 0);
})().catch((e) => { console.log('my_published_test: FAIL ' + (e && e.stack)); process.exit(1); });
