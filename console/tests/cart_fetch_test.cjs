#!/usr/bin/env node
// cart_fetch_test.cjs [REPO]: web/console/cart_fetch.js, the page's way to the games the web module does not hold, against the files of
// web/console/carts (tools/build_web_carts.cjs). A text is used only when its length and SHA-256 match the list, so a half-updated site can never
// mix versions: one changed byte, a cut text, a text of another version and a list of another version are all refused, and the page's next try
// fetches again.
'use strict';
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const CF = require(path.join(REPO, 'web', 'console', 'cart_fetch.js'));
const { sha256Hex } = require(path.join(REPO, 'web', 'console', 'cart_market.js'));
const WC = path.join(REPO, 'web', 'console', 'carts');
let fails = 0, checks = 0;
function check(c, m) { checks++; console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) fails++; }
async function refused(p) { try { await p; return null; } catch (e) { return String((e && e.message) || e); } }

// a fake site: files maps a path below carts/ to bytes; every request is counted
function site(files, log, badOnce) {   // badOnce: a game whose first answer (unless asked past the caches) is one byte off
  const sent = new Set();
  return (url, init) => {
    const u = String(url).replace(/\?.*$/, ''), name = u.replace(/^carts\//, '');
    log.push(String(url) + (init && init.cache ? ' [' + init.cache + ']' : ''));
    if (!files.has(name)) return Promise.resolve({ ok: false, status: 404 });
    let b = files.get(name);
    if (badOnce && name === badOnce && !sent.has(name) && !(init && init.cache === 'reload')) { sent.add(name); b = Uint8Array.from(b); b[10] ^= 1; }
    return Promise.resolve({ ok: true, status: 200, arrayBuffer: () => Promise.resolve(b.buffer.slice(b.byteOffset, b.byteOffset + b.length)) });
  };
}
function realFiles() { const m = new Map(); for (const n of fs.readdirSync(WC)) m.set(n, new Uint8Array(fs.readFileSync(path.join(WC, n)))); return m; }
const idx = JSON.parse(fs.readFileSync(path.join(WC, 'index.json'), 'utf8'));

(async () => {
  check(idx.format === 1 && idx.carts.length >= 20 && idx.carts.every((c) => /^[0-9a-f]{64}$/.test(c.sha256) && c.len > 0), 'the list has a format, and a length and a SHA-256 for each of ' + idx.carts.length + ' games');
  check(!idx.carts.some((c) => c.id === 'launcher'), 'the launcher is not in the list: the module holds it');
  { // every game arrives as the file it is
    const log = [], f = CF.create({ fetch: site(realFiles(), log), sha256Hex });
    let ok = 0;
    for (const c of idx.carts) { const t = await f.text(c.id); if (Buffer.from(t, 'utf8').equals(fs.readFileSync(path.join(REPO, 'console', 'carts', c.id + '.ember')))) ok++; }
    check(ok === idx.carts.length, 'all ' + idx.carts.length + ' games arrive equal to console/carts/NAME.ember');
    check(log.filter((u) => /index\.json/.test(u)).length === 1, 'the list is asked for once');
    const n = log.length; await f.text(idx.carts[0].id);
    check(log.length === n && f.loaded(idx.carts[0].id), 'a game that is in is not fetched again');
    check(log.every((u) => /index\.json( \[no-cache\])?$/.test(u) || /\.ember\?v=[0-9a-f]{16}$/.test(u)), 'a game is asked for with the start of its hash in the address (a new version is a new address)');
  }
  { // what the page has to know of a game's boards comes with the list (for the practice scoreboard): the tool puts it there from the table, the page hands it on
    const made = JSON.parse(require('../../tools/build_web_carts.cjs').build(REPO)['index.json'].toString('utf8')), rows = JSON.parse(fs.readFileSync(path.join(REPO, 'tools', 'market', 'boards.json'), 'utf8')).games;
    const want = (g) => Object.fromEntries(Object.keys(rows[g] || {}).filter((b) => rows[g][b].best === 'low' || rows[g][b].show).map((b) => [b, rows[g][b].show ? { best: rows[g][b].best, show: rows[g][b].show } : { best: rows[g][b].best }]));
    check(made.carts.every((c) => JSON.stringify(c.boards || {}) === JSON.stringify(want(c.id))), 'the list says of every board that is not a plain number what the table says');
    check(made.carts.some((c) => c.boards) && made.carts.some((c) => !c.boards), 'some games have such boards, others none');
    const files = realFiles(); files.set('index.json', new Uint8Array(Buffer.from(JSON.stringify(made))));
    const m = await CF.create({ fetch: site(files, []), sha256Hex }).list();
    check(made.carts.every((c) => JSON.stringify(m.get(c.id).boards) === JSON.stringify(c.boards || null)), 'the page finds them in the list');
  }
  { // a game's `// @cart.` lines must stand where the console reads them (the first 32 lines and 4,096 bytes); the tool refuses a game where one does not
    const lost = require('../../tools/build_web_carts.cjs').lostHeader, line = '// @cart.version_code: 7\n';
    check(lost(Buffer.from('// a game\n' + line + 'fn a() { }\n')) === '' && lost(Buffer.from('//\n'.repeat(31) + line)) === '' && lost(Buffer.from('fn a() { let s: u8[] = "// @cart.x"; }\n'.repeat(50))) === '', 'a head in its place, one on line 32 and the word in a text are fine');
    check(/line 33/.test(lost(Buffer.from('//\n'.repeat(32) + line))), 'a head on line 33 is refused: ' + lost(Buffer.from('//\n'.repeat(32) + line)));
    check(/line 3 /.test(lost(Buffer.from('// ' + 'x'.repeat(4070) + '\n//\n' + line))), 'one that ends behind byte 4,096 is refused');
  }
  const id = 'hello';
  { // one changed byte (same length)
    const files = realFiles(), b = Uint8Array.from(files.get(id + '.ember')); b[10] ^= 1; files.set(id + '.ember', b);
    const f = CF.create({ fetch: site(files, []), sha256Hex });
    const why = await refused(f.text(id));
    check(why && /SHA-256/.test(why), 'one changed byte in a fetched game is refused (' + why + ')');
    check(!f.loaded(id), 'a refused game is not kept');
    files.set(id + '.ember', new Uint8Array(fs.readFileSync(path.join(WC, id + '.ember'))));
    check((await f.text(id)).length > 0, 'and the right file is taken at the next try');
  }
  { // the published page asks for its list under its own stamp (its worker tells by it whose list is wanted), and for the games as ever
    const log = [], f = CF.create({ fetch: site(realFiles(), log), sha256Hex, stamp: 'abcdef0123' }), t = await f.text(id);
    check(t.length > 0 && log[0] === 'carts/index.json?v=abcdef0123 [no-cache]' && /^carts\/hello\.ember\?v=[0-9a-f]{16}$/.test(log[1]) && (await f.urls())[0] === 'carts/index.json?v=abcdef0123', 'a page with a stamp asks for its list under it');
  }
  { // a bad copy in a cache: the first answer is wrong, the one past the caches is right
    const log = [], f = CF.create({ fetch: site(realFiles(), log, id + '.ember'), sha256Hex });
    const t = await f.text(id);
    check(t.length > 0 && Buffer.from(t, 'utf8').equals(fs.readFileSync(path.join(REPO, 'console', 'carts', id + '.ember'))), 'a game whose first copy is wrong is fetched once more past every cache, and runs');
    check(log.filter((u) => /hello\.ember/.test(u)).length === 2 && /\[reload\]$/.test(log[log.length - 1]), 'exactly one more request, with cache: reload');
    const u = await f.urls();
    check(u[0] === 'carts/index.json' && u.length === idx.carts.length + 1 && u.every((x) => /^carts\/(index\.json|[a-z0-9_]+\.ember\?v=[0-9a-f]{16})$/.test(x)), 'urls(): the list and every game, as the page asks for them');
  }
  { // fetched ahead: the bytes only. Nothing is hashed or read before the game is opened, and then it asks for nothing more
    const run = async (make) => {
      const log = []; let hashed = 0;
      const f = make(CF.create({ fetch: site(realFiles(), log), sha256Hex: (b) => { hashed++; return Promise.resolve(sha256Hex(b)); } }));
      for (const c of idx.carts) await f.ahead(c.id);
      const before = hashed, n = log.length, t = await f.text(id);
      return { before, more: log.length - n, asked: n, good: Buffer.from(t, 'utf8').equals(fs.readFileSync(path.join(REPO, 'console', 'carts', id + '.ember'))), after: hashed };
    };
    const r = await run((f) => f);
    check(r.before === 0 && r.asked === idx.carts.length + 1, 'every game fetched ahead: one request each, none hashed');
    check(r.more === 0 && r.good && r.after === 1, 'opened then: no request more, hashed once (a hash that comes as a promise), the right text');
    const c = await run((f) => ({ ahead: (x) => f.text(x), text: f.text }));
    check(c.before === idx.carts.length, 'control: fetched the old way all ' + c.before + ' are hashed before anybody opens one');
    const log = [], f = CF.create({ fetch: site(realFiles(), log, id + '.ember'), sha256Hex });
    await f.ahead(id); const t = await f.text(id);
    check(t.length === idx.carts.find((e) => e.id === id).len && log.filter((u) => /hello\.ember/.test(u)).length === 2, 'a wrong copy that was fetched ahead is found out when the game is opened, and fetched again');
    const files = realFiles(), b = Uint8Array.from(files.get(id + '.ember')); b[10] ^= 1; files.set(id + '.ember', b);
    const g = CF.create({ fetch: site(files, []), sha256Hex }); await g.ahead(id);
    check(/SHA-256/.test(await refused(g.text(id)) || ''), 'and is refused when it is wrong every time');
    files.set(id + '.ember', new Uint8Array(fs.readFileSync(path.join(WC, id + '.ember'))));
    check((await g.text(id)).length > 0, 'the right file is taken at the next try');
  }
  { // a cut text
    const files = realFiles(); files.set(id + '.ember', files.get(id + '.ember').slice(0, 100));
    const why = await refused(CF.create({ fetch: site(files, []), sha256Hex }).text(id));
    check(why && /100 bytes/.test(why), 'a cut text is refused by its length (' + why + ')');
  }
  { // half-updated site: a new list, an old file, and the other way round
    const files = realFiles(), other = Uint8Array.from(files.get('homefire.ember'));
    files.set(id + '.ember', other);
    check(!!(await refused(CF.create({ fetch: site(files, []), sha256Hex }).text(id))), 'a file of another game (or version) behind the list is refused');
    const files2 = realFiles(), j = JSON.parse(Buffer.from(files2.get('index.json')).toString());
    j.carts.find((c) => c.id === id).sha256 = '0'.repeat(64); files2.set('index.json', new Uint8Array(Buffer.from(JSON.stringify(j))));
    check(!!(await refused(CF.create({ fetch: site(files2, []), sha256Hex }).text(id))), 'a list of another version over the old file is refused');
  }
  { // a missing game, a missing list, a list in a form the page does not know
    const files = realFiles(); files.delete(id + '.ember');
    check(/404/.test(await refused(CF.create({ fetch: site(files, []), sha256Hex }).text(id)) || ''), 'a game the server lacks is an error, not an empty game');
    const none = realFiles(); none.delete('index.json');
    const f = CF.create({ fetch: site(none, []), sha256Hex });
    check(!!(await refused(f.text(id))), 'no list: no game');
    none.set('index.json', realFiles().get('index.json'));
    check((await f.text(id)).length > 0, 'the list is asked for again after a failure');
    const bad = realFiles(); bad.set('index.json', new Uint8Array(Buffer.from('{"format":2,"carts":[]}')));
    check(!!(await refused(CF.create({ fetch: site(bad, []), sha256Hex }).text(id))), 'a list of an unknown format is refused');
    check(/does not hold/.test(await refused(CF.create({ fetch: site(realFiles(), []), sha256Hex }).text('nosuchgame')) || ''), 'a game that is not in the list is refused');
  }
  { // the examples of the guide: the same fetcher over examples/ (dir option), the same refusals
    const EX = path.join(REPO, 'web', 'console', 'examples');
    const exFiles = () => { const m = new Map(); for (const n of fs.readdirSync(EX)) m.set(n, new Uint8Array(fs.readFileSync(path.join(EX, n)))); return m; };
    const exSite = (files, log) => (url) => { const name = String(url).replace(/\?.*$/, '').replace(/^examples\//, ''); log.push(String(url)); return files.has(name) ? Promise.resolve({ ok: true, status: 200, arrayBuffer: () => Promise.resolve(files.get(name).buffer.slice(0)) }) : Promise.resolve({ ok: false, status: 404 }); };
    const log = [], f = CF.create({ fetch: exSite(exFiles(), log), sha256Hex, dir: 'examples' });
    const m = await f.list();
    check(m.size >= 25 && m.has('endless') && m.has('shader_plasma') && m.get('shader_plasma').title.length > 0, 'examples/index.json lists the games and the shaders with a title');
    for (const [id, e] of m) {
      const t = await f.text(id);
      check(Buffer.byteLength(t) === e.len && t.length > 0, 'example ' + id + ' arrives whole');
    }
    check(log.every((u) => /^examples\/(index\.json|[a-z0-9_]+\.ember\?v=[0-9a-f]{16})$/.test(u)), 'the fetcher asks the examples folder only');
    const bad = exFiles(); const b = Uint8Array.from(bad.get('shader_plasma.ember')); b[3] ^= 1; bad.set('shader_plasma.ember', b);
    check(!!(await refused(CF.create({ fetch: exSite(bad, []), sha256Hex, dir: 'examples' }).text('shader_plasma'))), 'a changed example is refused');
    // every example the guide names has a file (a guide that names an example the site lacks would show a button that fails)
    const DU = require(path.join(REPO, 'tools', 'build_web_examples.cjs'));
    { // a title of the list is a title the page keeps as it is (the cart is named by it)
      const Share = require(path.join(REPO, 'web', 'console', 'cart_share.js'));
      for (const [id, e] of m) check(Share.cleanTitle(e.title) === e.title && !Share.nameProblem({ title: e.title, files: { 'main.ember': 'x' }, tabs: [], active: '' }), 'the title of example ' + id + ' is a good cart name: ' + e.title);
    }
    check(DU.entries(REPO).length === m.size, 'the list holds every example file of console/examples');
  }
  console.log(checks + ' checks, ' + fails + ' failed');
  console.log('cart_fetch_test: ' + (fails ? 'FAIL' : 'PASS'));
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });
