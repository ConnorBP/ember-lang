// node slim_check.mjs : the slim bundles (web/console/cart_bundle.js: a game's text without the spaces its lines begin with) on the REAL console page.
//   HS=/usr/bin/chromium OUT=/some/dir [PORT=9581 DBG=9583] node tools/page_check/slim_check.mjs [repo_root]
// Checks: a shipped game opens as the files its author wrote, CAIRNLIGHT with its 81 files too; Copy whole cart, Download .ember and Download project give them, and all of it
// (and the delivered file itself) imports back as the same files; an example of several files opens as them; a game of the Market whose signed text is slim shows its files, its
// stored record is not touched and the handheld export holds the delivered bytes again; a cart of the visitor's own is stored, sent and kept as he wrote it; one that is over the
// limit with its indentation runs, and a message names the line and the column of his file. Pictures go to OUT/shots.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import CT from '../../console/tests/cart_text.cjs';
import { start, sleep } from './lib_author.mjs';

const S = start(9581, 9583);
await S.begin();
const { check, ev, evj, wait, section } = S;
const NS = 'ember-pocket:v1:', g = S.g;
const delivered = (id) => fs.readFileSync(path.join(S.root, 'console', 'carts', id + '.ember'), 'utf8');
const B = (await import('../../web/console/cart_bundle.js')).default;
// the files of a game as they are in the repository (one that leaves its comments out: without them)
function author(id, sub = 'carts') {
  const dir = path.join(S.root, 'console', sub, id), out = {};
  for (const n of fs.readdirSync(dir)) if (n.endsWith('.ember')) out[n] = fs.readFileSync(path.join(dir, n), 'utf8');
  if (B.wantsBare(out['main.ember'])) for (const n of Object.keys(out)) out[n] = B.bareText(out[n], n === 'main.ember');
  return out;
}
const differs = (got, want) => { const a = Object.keys(got).sort(), b = Object.keys(want).sort(); if (a.join() !== b.join()) return 'files ' + a.length + ' of ' + b.length; for (const n of b) if (got[n] !== want[n]) return n; return ''; };
const session = () => evj('EP.App.session()');
const cartNow = () => ev('EP.App.state.cartId');
const opened = (before) => wait(`EP.App.state.cartId !== ${JSON.stringify(before)} && EP.App.state.loaded && !document.querySelector('.ep-modal')`, 60000);
const byText = (sel, text) => `Array.prototype.filter.call(document.querySelectorAll(${JSON.stringify(sel)}), function (b) { return b.textContent === ${JSON.stringify(text)}; })[0]`;
const share = async (label) => { if (!(await ev("!!document.querySelector('#sharePop:not([hidden])')"))) await S.pressSel('#btnShare'); await wait(byText('#sharePop button', label), 10000); await S.pressEl(byText('#sharePop button', label), label); };
const watchLoads = () => ev(`(function () { const M = EP.App.M; window.__sent = null; if (M.__slim) return; M.__slim = true; let p = 0; const sb = M._ec_src_buffer, ld = M._ec_load;
  M._ec_src_buffer = function (n) { p = sb(n); return p; }; M._ec_load = function (n, f) { window.__sent = new TextDecoder().decode(M.HEAPU8.slice(p, p + n)); return ld(n, f); }; })()`);
const DL = path.join(S.OUT, 'dl'); fs.mkdirSync(DL, { recursive: true });
await g.send('Browser.setDownloadBehavior', { behavior: 'allow', downloadPath: DL, eventsEnabled: false });
async function download(label, name) {
  const f = path.join(DL, name); if (fs.existsSync(f)) fs.unlinkSync(f);
  await share(label);
  for (let t = 0; t < 20000 && !fs.existsSync(f); t += 100) await sleep(100);
  await sleep(200);
  return fs.existsSync(f) ? f : null;
}
async function importFile(file) {
  const before = await cartNow();
  await g.send('DOM.enable');
  const doc = await g.send('DOM.getDocument'), n = await g.send('DOM.querySelector', { nodeId: doc.result.root.nodeId, selector: '#cartFile' });
  await g.send('DOM.setFileInputFiles', { files: [file], nodeId: n.result.nodeId });
  await wait(`document.querySelector('.ep-modal') || (EP.App.state.cartId !== ${JSON.stringify(before)} && EP.App.state.loaded)`, 60000);
  const copy = byText('.ep-modal button', 'Import as a copy');
  if (await ev('!!' + copy)) await S.pressEl(copy, 'Import as a copy');
  await opened(before);
  const s = await session();
  return { id: await cartNow(), texts: s.texts, say: await ev("(document.querySelector('.ep-modal') || {}).textContent || ''") };
}

for (const id of ['homefire', 'cairnlight']) await section(id, async () => {
  const want = author(id), joined = CT.readCart(id, S.root);
  check(B.isSlim(delivered(id)) && !/^ +\w/m.test(delivered(id).slice(0, 4000)), id + ': what is delivered has no indentation');
  check(await S.boot(1280, 900, false, id), id + ': the page opens it');
  const s = await session();
  check(differs(s.texts, want) === '' && (await ev('EP.App.state.errCount')) === 0, id + ': the editor has the ' + Object.keys(want).length + ' files of its author, without errors (' + differs(s.texts, want) + ')');
  await S.shot(id + '_open');
  await ev("(function () { window.__copied = null; navigator.clipboard.writeText = function (t) { window.__copied = t; return Promise.resolve(); }; })()");
  await S.pressSel('#btnShare'); await wait(byText('#sharePop .share-copy button', 'Copy whole cart'), 10000);
  await S.pressEl(byText('#sharePop .share-copy button', 'Copy whole cart'), 'Copy whole cart'); await wait('window.__copied !== null', 5000);
  check((await ev('window.__copied')) === joined, id + ': Copy whole cart copies it with its indentation');
  await S.key('Escape', 'Escape', 27);
  const one = await download('Download .ember', id + '.ember');
  check(one && fs.readFileSync(one, 'utf8') === joined, id + ': Download .ember too');
  const proj = await download('Download project', id + '.cart.json');
  check(proj && differs(JSON.parse(fs.readFileSync(proj, 'utf8')).files, want) === '', id + ': Download project holds its files');
  const raw = path.join(DL, id + '_delivered.ember'); fs.writeFileSync(raw, delivered(id));
  for (const [what, file] of [['the downloaded .ember', one], ['the project file', proj], ['the delivered file itself', raw]]) {
    const r = await importFile(file);
    check(/^my_/.test(r.id) && differs(r.texts, want) === '' && (await ev('EP.App.state.errCount')) === 0, id + ': ' + what + ' imports back as the same files (' + r.id + ' ' + differs(r.texts, want) + ' ' + r.say.slice(0, 120) + ')');
  }
});

await section('example', async () => {
  check(await S.boot(1280, 900, false, 'hello'), 'example: the page loads');
  await share('Examples'); await wait("document.querySelector('.ep-modal .ep-modal-choice')", 10000);
  await S.pressEl("Array.prototype.filter.call(document.querySelectorAll('.ep-modal-choice'), function (l) { return /Cairnlight island/.test(l.textContent); })[0]", 'the block world');
  await S.pressEl("Array.prototype.filter.call(document.querySelectorAll('.ep-modal button'), function (b) { return /Open as a game/.test(b.textContent); })[0]", 'Open as a game');
  check(await opened('hello'), 'example: the block world opens');
  const d = differs((await session()).texts, author('voxel', 'examples'));
  check(d === '' && (await ev('EP.App.state.errCount')) === 0, 'example: as the files it was made of (' + d + ')');
});

await section('market', async () => {
  const src = delivered('ember_pong').replace('// ', '// From the Market. '), thin = B.slim(B.unslim(delivered('ember_pong')).replace('// ', '// From the Market. '));
  check(src !== thin && B.isSlim(thin), 'market: a slim text of its own');
  const want = B.split(thin, 'main.ember').files, sha = crypto.createHash('sha256').update(thin).digest('hex');
  check(await S.boot(1280, 900, false, 'hello'), 'market: the page loads');
  const map = { paddle_night: { slug: 'paddle_night', id: 'paddle_night', title: 'Paddle Night', src: thin, sha256: sha, version: '1.0.0', version_code: 10000, official: false, shell: 'pocket' } };
  await ev(`localStorage.setItem(${JSON.stringify(NS + 'mcarts')}, ${JSON.stringify(JSON.stringify(map))})`);
  await g.nav(S.BASE + '?again=1&cart=paddle_night');
  check(await wait("window.EP && EP.App && EP.App.state.loaded && EP.App.state.cartId === 'paddle_night'", 60000), 'market: the installed game opens');
  const d = differs((await session()).texts, want);
  check(d === '' && Object.keys(want).length > 5 && /\n {4}\w/.test(want['main.ember'] + Object.values(want).join('')) && (await ev('EP.App.state.errCount')) === 0, 'market: as its files, indented (' + d + ')');
  await ev("window.__link = null; EP.CartShare.encode({ title: 'x', files: EP.App.session().texts }, function (u8) { return new Response(new Blob([u8]).stream().pipeThrough(new CompressionStream('deflate-raw'))).arrayBuffer().then(function (b) { return new Uint8Array(b); }); }).then(function (r) { window.__link = EP.CartShare.decodeHash(r.fragment); })");
  await wait('window.__link', 20000);
  check(differs(await evj('window.__link.project ? window.__link.project.files : {}'), want) === '', 'market: a link carries the files as they are');
  // the export for the handheld: what leaves the page is what was delivered
  await ev(`(function () { const H = EP.HandheldExport; window.__out = null; H.loadManifest = function () { return Promise.resolve({ ok: false }); }; H.loadKit = function () { return Promise.resolve({ ok: true }); };
    H.build = function (spec) { window.__out = spec.games.map(function (x) { return { name: x.name, source: x.source }; }); return new Promise(function () {}); }; })()`);
  const label = await ev("(Array.prototype.filter.call(document.querySelectorAll('button'), function (b) { return /handheld/i.test(b.textContent); })[0] || {}).textContent || ''");
  await share(label || 'Export for handheld'); await wait("document.querySelector('.ep-modal')", 60000);
  await ev("Array.prototype.forEach.call(document.querySelectorAll('.ep-modal input[type=checkbox]'), function (c) { if (!c.checked && /Paddle|HOMEFIRE|Homefire/.test(c.closest('label').textContent)) c.click(); })");
  await S.pressEl(byText('.ep-modal button', 'Make the zip'), 'Make the zip');
  check(await wait('window.__out !== null', 20000), 'market: the export is made');
  const out = await evj('window.__out'), mine = out.filter((x) => x.name === 'paddle_night')[0], home = out.filter((x) => x.name === 'homefire')[0];
  check(mine && mine.source === thin, 'market: it holds the delivered bytes, over which the signature is');
  check(home && home.source === delivered('homefire'), 'market: a shipped game in it is the delivered text, too');
  check((await ev(`localStorage.getItem(${JSON.stringify(NS + 'mcarts')})`)) === JSON.stringify(map), 'market: the stored record is not touched');
  await g.nav(S.BASE + '?again=2&cart=paddle_night'); await wait("window.EP && EP.App && EP.App.state.loaded && EP.App.state.cartId === 'paddle_night'", 60000);
  await ev("(function () { const e = EP.App.editor(); e.setValue(e.getValue() + '// mine\\n'); })()"); await sleep(1500);
  const edited = (await session()).texts;
  check(edited['main.ember'] === want['main.ember'] + '// mine\n', 'market: an edit keeps everything around it');
});

// two files with an indentation no rule would make, tabs, blanks at the ends of lines
const ODD = { 'main.ember': 'import "odd.ember";\n@on_tick\nfn tick() {\n      cls(1);\n odd();   \n\t  odd();\n}\n', 'odd.ember': 'fn odd() {\n  \n           color(7);\n   rect(0, 0, 9,\n 9);\n}\n' };
const store = (files, id) => ev(`(function () { const f = ${JSON.stringify(files)}, ns = ${JSON.stringify(NS)}, id = ${JSON.stringify(id)}, names = Object.keys(f);
  localStorage.setItem(ns + 'mycarts', JSON.stringify({ v: 1, carts: [{ id: id, title: 'Mine', from: 'new', at: 1 }] })); localStorage.setItem(ns + 'draft:' + id, f['main.ember']);
  names.forEach(function (n) { if (n !== 'main.ember') localStorage.setItem(ns + 'fdraft:' + id + ':' + n, f[n]); });
  localStorage.setItem(ns + 'files:' + id, JSON.stringify({ v: 1, entry: 'main.ember', files: names, tabs: names, active: 'main.ember', view: {} })); })()`);
const stored = (id) => evj(`Object.keys(localStorage).filter(function (k) { return k.indexOf(${JSON.stringify(NS)}) === 0 && k.indexOf(${JSON.stringify(id)}) > 0 && !/saves|view|files:/.test(k); }).sort().map(function (k) { return [k, localStorage.getItem(k)]; })`);
await section('own', async () => {
  check(await S.boot(1280, 900, false, 'hello'), 'own: the page loads');
  await g.nav(S.BASE + '?own=0'); await store(ODD, 'my_odd');
  const before = await stored('my_odd');
  await g.nav(S.BASE + '?own=1&cart=my_odd');
  check(await wait("window.EP && EP.App && EP.App.state.loaded && EP.App.state.cartId === 'my_odd'", 60000), 'own: the visitor\'s cart opens');
  await watchLoads(); await ev('EP.App.compile("reset")'); await wait('window.__sent !== null', 10000);
  const sent = await ev('window.__sent');
  check(sent === B.bundle({ files: ODD, entry: 'main.ember' }).text && !B.isSlim(sent) && sent.includes('\n           color(7);\n'), 'own: the console gets it as he wrote it');
  check(differs((await session()).texts, ODD) === '', 'own: the editor shows it as he wrote it');
  await g.nav(S.BASE + '?own=2&cart=my_odd'); await wait("window.EP && EP.App && EP.App.state.loaded && EP.App.state.cartId === 'my_odd'", 60000);
  check(before.length === 2 && JSON.stringify(await stored('my_odd')) === JSON.stringify(before), 'own: what is stored has not changed by a letter');
});
await section('large', async () => {
  const fns = (bad) => { let t = ''; for (let i = 1; i <= 27; i++) t += 'fn a' + i + '(x: i64) -> i64 {\n' + '        if (x == 12345678) { return 1; }\n'.repeat(998) + '    return ' + (bad && i === 27 ? 'nope' : 'x') + ';\n}\n'; return t; };
  const files = (bad) => ({ 'main.ember': 'import "much.ember";\n@on_tick\nfn tick() {\n    cls(1); a1(2);\n}\n', 'much.ember': fns(bad) });
  check(Buffer.byteLength(files(false)['much.ember']) > B.MAX_BYTES, 'large: the files are over the limit');
  check(await S.boot(1280, 900, false, 'hello'), 'large: the page loads');
  for (const bad of [false, true]) {
    await g.nav(S.BASE + '?large=0' + bad); await store(files(bad), 'my_large');
    await g.nav(S.BASE + '?large=1' + bad + '&cart=my_large');
    await wait("window.EP && EP.App && EP.App.M && EP.App.state.cartId === 'my_large'", 60000); await sleep(2500);
    if (!bad) {
      check((await ev('EP.App.state.loaded && EP.App.state.errCount')) === 0, 'large: it compiles and runs');
      await watchLoads(); await ev('EP.App.compile("reset")'); await wait('window.__sent !== null', 20000);
      check(B.isSlim(await ev('window.__sent')), 'large: because it is sent without its indentation');
      check(differs((await session()).texts, files(false)) === '', 'large: the files keep theirs');
    } else {
      check(await wait("/nope/.test(document.getElementById('logList').textContent)", 20000), 'large: a mistake is told');
      const link = await ev("(Array.prototype.filter.call(document.querySelectorAll('#logList li, #logList div'), function (x) { return /nope/.test(x.textContent); })[0] || {}).textContent || ''");
      check(/much\.ember/.test(link) && link.includes(String(27 * 1001 - 1)), 'large: in the right file and line: ' + link.slice(0, 160));
      await ev(`(function () { const b = Array.prototype.filter.call(document.querySelectorAll('#logList button'), function (x) { return /much\\.ember/.test(x.textContent); })[0]; if (b) b.click(); })()`); await sleep(800);
      const at = await evj("(function () { const t = document.querySelector('#editorWrap textarea'); if (!t) return null; const v = t.value.slice(0, t.selectionStart); return [v.split('\\n').length, v.length - v.lastIndexOf('\\n')]; })()");
      check(at && at[0] === 27 * 1001 - 1 && at[1] === 12, 'large: a click puts the caret on the word (' + JSON.stringify(at) + ')');
      await S.shot('large_mistake');
    }
  }
});
check(S.errs().length === 0, 'no error in the browser\'s console ' + S.errs().slice(0, 3).join(' | ').slice(0, 300));
S.finish('slim_check');
