#!/usr/bin/env node
// handheld_export_test.cjs <REPO>
// web/console/handheld_export.js, "Export for handheld": the zip it writes (read back by unzip and python), the layout on the card, a second
// export unpacked over the first (every save stays), the program refused when it is damaged / cut / a web page / the wrong machine / not
// what runtime.json says, a hostile kit, the game names, the picture. The kit and the site files come from tools/stage_handheld.sh itself,
// and the launcher of the zip is run (with a stub program) from the unpacked card. Needs bash, python3, unzip. Node only otherwise.
'use strict';
const path = require('path');
const fs = require('fs');
const os = require('os');
const zlib = require('zlib');
const crypto = require('crypto');
const cp = require('child_process');
const REPO = path.resolve(process.argv[2] || '.');
const H = require(path.join(REPO, 'web', 'console', 'handheld_export.js'));
const tidy = require('../../tools/test_tmp/tidy.cjs');

let failures = 0;
function eq(a, b, what) { const x = JSON.stringify(a), y = JSON.stringify(b); if (x !== y) throw new Error(what + ': got ' + x + ', want ' + y); }
function assert(c, what) { if (!c) throw new Error(what); }
function test(name, fn) {
  return Promise.resolve().then(fn).then(() => console.log('ok   ' + name), (e) => { failures++; console.log('FAIL ' + name + ': ' + String((e && e.message) || e).slice(0, 600)); });
}
const TMP = tidy.mk('ember_handheld_test.');
let counter = 0;
const fresh = (n) => { const d = path.join(TMP, n + '_' + (counter++)); fs.mkdirSync(d); return d; };
const run = (cmd, args, opt) => cp.spawnSync(cmd, args, Object.assign({ encoding: 'utf8' }, opt || {}));
const deflate = (bytes) => Promise.resolve(new Uint8Array(zlib.deflateRawSync(Buffer.from(bytes), { level: 6 })));

// a program that looks like one: a real AArch64 ELF header and 1.2 MB of noise
function fakeRuntime(tag) {
  const b = Buffer.alloc(1200000); let s = 12345;
  for (let i = 0; i < b.length; i++) { s = (Math.imul(s, 1664525) + 1013904223) >>> 0; b[i] = s >>> 24; }
  Buffer.from([0x7f, 0x45, 0x4c, 0x46, 2, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0xb7, 0]).copy(b, 0);
  Buffer.from(tag).copy(b, 100);
  return b;
}
function manifestOf(bytes, over) {
  return Object.assign({ format: 1, file: 'ember_pocket_arkos', size: bytes.length, sha256: crypto.createHash('sha256').update(bytes).digest('hex'), version: 'vtest', commit: 'abc', glibc_max: '2.27', arch: 'aarch64' }, over || {});
}
// a site folder as the browser sees it: handheld/ made by tools/stage_handheld.sh from a runtime folder
function makeSite(bytes, man) {
  const rt = fresh('rt'), site = fresh('site');
  fs.writeFileSync(path.join(rt, 'ember_pocket_arkos'), bytes);
  fs.writeFileSync(path.join(rt, 'runtime.json'), JSON.stringify(man || manifestOf(bytes)));
  const r = run('bash', [path.join(REPO, 'tools', 'stage_handheld.sh'), REPO, site], { env: Object.assign({}, process.env, { EMBER_HANDHELD_RUNTIME_DIR: rt }) });
  return { site, status: r.status, out: r.stdout + r.stderr };
}
// io over a folder: a path that is not a file answers 200 with a web page, like the real host
function ioOver(site, over) {
  const sha = (b) => Promise.resolve(crypto.createHash('sha256').update(b).digest('hex'));
  return Object.assign({ base: 'handheld/', digest: sha, fetch: (url) => {
    const f = path.join(site, url);
    if (url.indexOf('MISSING') >= 0) return Promise.resolve({ ok: false, status: 404 });
    if (!fs.existsSync(f)) return Promise.resolve({ ok: true, status: 200, json: () => Promise.reject(new Error('<html>')), arrayBuffer: () => Promise.resolve(Buffer.from('<!doctype html><html></html>')) });
    const data = fs.readFileSync(f);
    return Promise.resolve({ ok: true, status: 200, json: () => Promise.resolve().then(() => JSON.parse(data.toString('utf8'))), arrayBuffer: () => Promise.resolve(data.buffer.slice(data.byteOffset, data.byteOffset + data.length)) });
  } }, over || {});
}
const unzipTo = (zipBytes, dir) => { const z = path.join(TMP, 'z' + (counter++) + '.zip'); fs.writeFileSync(z, Buffer.from(zipBytes)); const r = run('unzip', ['-o', '-q', z, '-d', dir]); assert(r.status === 0, 'unzip: ' + r.stdout + r.stderr); return z; };
const GAME_A = 'fn main() { }\n// game a\n', GAME_B = 'fn main() { }\n// game b with more text\n';
const listAll = (dir, base) => fs.readdirSync(path.join(dir, base || ''), { withFileTypes: true }).flatMap((e) => e.isDirectory() ? listAll(dir, path.join(base || '', e.name)) : [path.join(base || '', e.name)]);

(async function main() {
  const RT = fakeRuntime('one');
  const S = makeSite(RT);
  await test('stage_handheld stages the kit and the program', () => {
    eq(S.status, 0, 'stage exit ' + S.out);
    assert(fs.existsSync(path.join(S.site, 'handheld', 'kit.json')) && fs.existsSync(path.join(S.site, 'handheld', 'ember_pocket_arkos')) && fs.existsSync(path.join(S.site, 'handheld', 'runtime.json')), 'files');
  });
  const io = ioOver(S.site);
  const rt = await H.loadRuntime(io), kit = await H.loadKit(io);

  await test('a good program and the kit are accepted', () => {
    assert(rt.ok && Buffer.compare(Buffer.from(rt.bytes), RT) === 0, 'runtime ' + JSON.stringify(rt.reason));
    assert(kit.ok && kit.files.length >= 8 && kit.defaultIcon && kit.defaultIcon.length > 54, 'kit ' + JSON.stringify(kit.reason));
  });

  await test('the zip is read by unzip and by python; the layout is the card root', async () => {
    const out = await H.build({ games: [{ title: 'Moon Walk', source: GAME_A }], kit, runtime: rt.bytes, deflate });
    const z = path.join(TMP, 'a.zip'); fs.writeFileSync(z, Buffer.from(out.bytes));
    eq(run('unzip', ['-tq', z]).status, 0, 'unzip -t');
    eq(run('python3', ['-I', '-c', 'import zipfile,sys; z=zipfile.ZipFile(sys.argv[1]); assert z.testzip() is None; print(len(z.namelist()))', z]).status, 0, 'python zipfile');
    const names = out.files;
    for (const want of ['ports/Ember Pocket.sh', 'ports_scripts/Ember Pocket.sh', 'ports/emberpocket/ember_pocket_native', 'ports/emberpocket/README.txt', 'ports/emberpocket/scripts/moon_walk.ember', 'ports/emberpocket/scripts/moon_walk.bmp', 'ports/emberpocket/es_restore.sh'])
      assert(names.indexOf(want) >= 0, 'missing ' + want + ' in ' + names.join(', '));
    for (const n of names) assert(!/gamelist\.xml|\.sav$|\.epsav$|\/saves\/.|ember\.conf/.test(n), 'forbidden entry ' + n);
    // the file modes: the scripts and the program are executable
    const py = run('python3', ['-I', '-c', 'import zipfile,sys; z=zipfile.ZipFile(sys.argv[1]); print(" ".join("%s:%o" % (i.filename, i.external_attr >> 16) for i in z.infolist() if i.filename.endswith(".sh") or i.filename.endswith("native")))', z]).stdout;
    assert(/ports\/Ember Pocket\.sh:100755/.test(py) && /ember_pocket_native:100755/.test(py), 'modes ' + py);
  });

  await test('without a deflate function every entry is stored and still valid', async () => {
    const out = await H.build({ games: [{ title: 'Moon Walk', source: GAME_A }], kit, runtime: rt.bytes });
    const z = path.join(TMP, 'stored.zip'); fs.writeFileSync(z, Buffer.from(out.bytes));
    eq(run('unzip', ['-tq', z]).status, 0, 'unzip -t');
  });

  await test('the second export keeps every save and adds games', async () => {
    const card = fresh('card');
    const A = await H.build({ games: [{ title: 'Moon Walk', source: GAME_A }], kit, runtime: rt.bytes, deflate });
    unzipTo(A.bytes, card);
    // the player plays: saves beside the game and in saves/, a settings file, a game of their own
    const sav1 = path.join(card, 'ports/emberpocket/saves/moon_walk.sav'), sav2 = path.join(card, 'ports/emberpocket/scripts/moon_walk.epsav');
    const conf = path.join(card, 'ports/emberpocket/ember.conf'), gl = path.join(card, 'ports/gamelist.xml'), own = path.join(card, 'ports/emberpocket/scripts/own.ember');
    fs.mkdirSync(path.dirname(sav1), { recursive: true });
    fs.writeFileSync(sav1, 'SAVE-ONE'); fs.writeFileSync(sav2, 'SAVE-TWO'); fs.writeFileSync(conf, 'EMBER_POCKET_DISPLAY=off\n');
    fs.writeFileSync(gl, '<gameList><game><path>./Other.sh</path></game></gameList>'); fs.writeFileSync(own, 'fn main() {}\n');
    const B = await H.build({ games: [{ title: 'Star Pond', source: GAME_B }], kit, runtime: rt.bytes, deflate });
    unzipTo(B.bytes, card);
    eq(fs.readFileSync(sav1, 'utf8'), 'SAVE-ONE', 'save in saves/'); eq(fs.readFileSync(sav2, 'utf8'), 'SAVE-TWO', 'save beside the game');
    eq(fs.readFileSync(conf, 'utf8'), 'EMBER_POCKET_DISPLAY=off\n', 'ember.conf'); assert(fs.readFileSync(gl, 'utf8').indexOf('Other.sh') > 0, 'the gamelist of the card');
    eq(fs.readFileSync(own, 'utf8'), 'fn main() {}\n', 'the player\'s own game');
    eq(fs.readFileSync(path.join(card, 'ports/emberpocket/scripts/moon_walk.ember'), 'utf8'), GAME_A, 'game one still there');
    eq(fs.readFileSync(path.join(card, 'ports/emberpocket/scripts/star_pond.ember'), 'utf8'), GAME_B, 'game two added');
    // games only: a small zip with nothing but games and pictures, and the program of the card is untouched
    const before = fs.readFileSync(path.join(card, 'ports/emberpocket/ember_pocket_native'));
    const C = await H.build({ games: [{ title: 'Third One', source: GAME_A }], kit, gamesOnly: true, deflate });
    assert(C.bytes.length < 20000, 'games only is small: ' + C.bytes.length);
    for (const n of C.files) assert(n.indexOf('ports/emberpocket/scripts/') === 0, 'games only holds ' + n);
    unzipTo(C.bytes, card);
    assert(Buffer.compare(before, fs.readFileSync(path.join(card, 'ports/emberpocket/ember_pocket_native'))) === 0, 'program unchanged');
    assert(fs.existsSync(path.join(card, 'ports/emberpocket/scripts/third_one.ember')), 'third game');
  });

  await test('several games in one export, each with a picture, none called launcher', async () => {
    const out = await H.build({ games: [{ title: 'Launcher', source: GAME_A }, { title: 'Launcher', source: GAME_B }, { title: '!!!', source: GAME_A, icon: H.bmpFlat(new Uint8Array(24 * 24 * 3).fill(90)) }], kit, runtime: rt.bytes, deflate });
    const ember = out.files.filter((n) => /scripts\/.*\.ember$/.test(n)), bmp = out.files.filter((n) => /scripts\/.*\.bmp$/.test(n));
    eq(ember.length, 3, 'three games'); eq(bmp.length, 3, 'three pictures');
    assert(new Set(ember).size === 3 && ember.indexOf('ports/emberpocket/scripts/launcher.ember') < 0, 'names ' + ember.join(','));
    for (const n of out.names) assert(/^[a-z0-9_-]+$/.test(n) && n.length <= 29, 'name ' + n);
  });

  await test('a ready-made game keeps its id and its own picture; a taken name gets a number', async () => {
    eq(H.gameNames([{ title: 'ROOM 404', name: 'room_404' }, { title: 'Room 404', name: undefined }, { title: 'x', name: 'launcher' }, { title: 'y', name: 'Bad Name' }, { title: 'Room 404' }]),
      ['room_404', 'room_404_2', 'x', 'y', 'room_404_3'], 'names');
    assert(kit.icons && Object.keys(kit.icons).length >= 5 && kit.icons.last_ember && kit.icons.last_ember[0] === 0x42, 'the kit carries the pictures of the ready-made games');
    const out = await H.build({ games: [{ title: 'LAST EMBER', source: GAME_A, name: 'last_ember' }, { title: 'Mine', source: GAME_B }], kit, runtime: rt.bytes, deflate });
    assert(out.files.indexOf('ports/emberpocket/scripts/last_ember.ember') >= 0 && out.files.indexOf('ports/emberpocket/scripts/mine.ember') >= 0, 'file names ' + out.files.join(','));
    const card = fresh('card'); unzipTo(out.bytes, card);
    const pic = fs.readFileSync(path.join(card, 'ports/emberpocket/scripts/last_ember.bmp')), own = fs.readFileSync(path.join(card, 'ports/emberpocket/scripts/mine.bmp'));
    assert(Buffer.compare(pic, Buffer.from(kit.icons.last_ember)) === 0, 'last_ember has its own picture');
    assert(Buffer.compare(own, Buffer.from(kit.defaultIcon)) === 0, 'a game of the visitor has the shared picture');
    for (const id of Object.keys(kit.icons)) assert(fs.existsSync(path.join(REPO, 'console', 'carts', id + '.ember')), 'a picture for a cart that does not exist: ' + id);
  });

  await test('the launcher of the unpacked zip starts the program on the exported games (stub program)', async () => {
    const card = fresh('card');
    const out = await H.build({ games: [{ title: 'Moon Walk', source: GAME_A }, { title: 'Star Pond', source: GAME_B }], kit, runtime: rt.bytes, deflate });
    unzipTo(out.bytes, card);
    const prog = path.join(card, 'ports/emberpocket/ember_pocket_native');
    fs.writeFileSync(prog, '#!/bin/bash\necho "ARGS: $*" > "$PWD/stub_args.txt"\nls "$2" >/dev/null 2>&1\n');
    fs.chmodSync(prog, 0o755);
    const r = run('bash', [path.join(card, 'ports/Ember Pocket.sh')], { cwd: '/' });
    const args = fs.readFileSync(path.join(card, 'ports/emberpocket/stub_args.txt'), 'utf8');
    assert(args.indexOf('--scripts-dir ' + card + '/ports/emberpocket/scripts') > 0, 'args ' + args + r.stderr);
    assert(fs.existsSync(path.join(card, 'ports/emberpocket/scripts/star_pond.ember')), 'game there');
    // the EmuELEC entry is a different file with the EmuELEC logic and the same market address
    const emu = fs.readFileSync(path.join(card, 'ports_scripts/Ember Pocket.sh'), 'utf8');
    assert(/emberpocket-game/.test(emu) && emu.indexOf('__DEFAULT_MARKET_URL__') < 0, 'emuelec launcher');
    assert(fs.readFileSync(path.join(card, 'ports/Ember Pocket.sh'), 'utf8').indexOf('__DEFAULT_MARKET_URL__') < 0, 'placeholder left');
    eq(run('bash', ['-n', path.join(card, 'ports_scripts/Ember Pocket.sh')]).status, 0, 'emuelec launcher syntax');
    // the EmuELEC entry runs too, from the unpacked card, with every helper it needs (a file missing from the kit shows here)
    fs.rmSync(path.join(card, 'ports/emberpocket/stub_args.txt'));
    const r2 = run('bash', [path.join(card, 'ports_scripts/Ember Pocket.sh')], { cwd: '/', env: Object.assign({}, process.env, { EMBER_POCKET_STOP_ES: '0', EMBER_POCKET_ES_CFG_DIR: path.join(card, 'no_es') }) });
    assert(fs.existsSync(path.join(card, 'ports/emberpocket/stub_args.txt')), 'the EmuELEC entry did not start the program: ' + r2.stdout + r2.stderr);
    const log = fs.readFileSync(path.join(card, 'ports/emberpocket/log.txt'), 'utf8');
    assert(/game folder: .*ports\/emberpocket/.test(log) && !/No such file|not found/.test(log.replace(/gptokeyb|oga_controls/g, '')), 'its log: ' + log.slice(0, 600));
  });

  // ---- a damaged or false program is refused ----
  const refused = async (what, bytes, man, ioOpt, want) => {
    const s = makeSite(bytes, man);
    // the site stage itself leaves a bad program out; to test the PAGE's own check the files are put there by hand
    const dir = path.join(s.site, 'handheld'); fs.mkdirSync(dir, { recursive: true });
    fs.writeFileSync(path.join(dir, 'ember_pocket_arkos'), bytes); fs.writeFileSync(path.join(dir, 'runtime.json'), JSON.stringify(man || manifestOf(bytes)));
    const r = await H.loadRuntime(ioOver(s.site, ioOpt));
    assert(r.ok === false && !r.bytes, what + ' was accepted');
    if (want) assert(want.test(r.reason), what + ': ' + r.reason);
  };
  const good = manifestOf(RT);
  await test('one flipped byte is refused (damaged)', () => { const b = Buffer.from(RT); b[500000] ^= 1; return refused('flipped byte', b, good, null, /damaged/); });
  await test('a cut file is refused', () => refused('cut', RT.subarray(0, 900000), good, null, /damaged/));
  await test('a file one byte longer is refused', () => refused('longer', Buffer.concat([RT, Buffer.from([0])]), good, null, /damaged/));
  await test('an x86-64 program with the right checksum is refused', () => { const b = Buffer.from(RT); b[18] = 0x3e; return refused('x86', b, manifestOf(b), null, /damaged/); });
  await test('a web page where the program should be is refused', () => { const html = Buffer.alloc(RT.length, 32); Buffer.from('<!doctype html>').copy(html); return refused('html', html, manifestOf(html), null, /damaged/); });
  await test('a manifest that says something else is refused', async () => {
    await refused('wrong hash', RT, Object.assign({}, good, { sha256: '0'.repeat(64) }), null, /damaged/);
    await refused('wrong size', RT, Object.assign({}, good, { size: good.size + 1 }), null, /damaged/);
    await refused('size too small', RT, Object.assign({}, good, { size: 10 }), null, /not on this site/);
    await refused('size too big', RT, Object.assign({}, good, { size: 99 * 1024 * 1024 }), null, /not on this site/);
    await refused('bad hash text', RT, Object.assign({}, good, { sha256: 'XYZ' }), null, /not on this site/);
    await refused('other file name', RT, Object.assign({}, good, { file: '../x' }), null, /not on this site/);
    await refused('other arch', RT, Object.assign({}, good, { arch: 'x86_64' }), null, /not on this site/);
  });
  await test('no digest function (an insecure page) refuses with its own text', () => refused('no digest', RT, good, { digest: () => Promise.reject(new Error('no subtle')) }, /secure page/));
  await test('no program on the site says so, and so does a 404', async () => {
    const empty = fresh('empty');
    const a = await H.loadRuntime(ioOver(empty)); assert(!a.ok && /not on this site/.test(a.reason), 'html answer: ' + a.reason);
    const b = await H.loadRuntime(ioOver(empty, { base: 'MISSING/' })); assert(!b.ok && /not on this site/.test(b.reason), '404: ' + b.reason);
    const c = await H.loadKit(ioOver(empty)); assert(!c.ok, 'kit from html');
    const d = await H.loadRuntime(ioOver(empty, { fetch: () => Promise.reject(new Error('offline')) })); assert(!d.ok, 'offline');
  });
  await test('stage_handheld leaves a damaged program out and still stages the kit', () => {
    const b = Buffer.from(RT); b[700000] ^= 255;
    const s = makeSite(b, good);
    eq(s.status, 0, 'exit');
    assert(/left out of the site/.test(s.out), 'warning: ' + s.out);
    assert(!fs.existsSync(path.join(s.site, 'handheld', 'ember_pocket_arkos')) && fs.existsSync(path.join(s.site, 'handheld', 'kit.json')), 'files');
    const html = Buffer.alloc(RT.length, 32); Buffer.from('<html>').copy(html);
    const s2 = makeSite(html, manifestOf(html)); assert(/left out/.test(s2.out) && !fs.existsSync(path.join(s2.site, 'handheld', 'ember_pocket_arkos')), 'html program staged');
    const s3 = run('bash', [path.join(REPO, 'tools', 'stage_handheld.sh'), REPO, fresh('site')], { env: Object.assign({}, process.env, { EMBER_HANDHELD_RUNTIME_DIR: fresh('rt'), EMBER_HANDHELD_REQUIRE: '1' }) });
    assert(s3.status !== 0, 'EMBER_HANDHELD_REQUIRE=1 must fail without a program');
  });

  // ---- a hostile kit ----
  const kitOf = (files) => ({ format: 1, files: files.concat([{ path: 'ports/Ember Pocket.sh', text: 'x' }, { path: 'ports_scripts/Ember Pocket.sh', text: 'y' }]) });
  await test('a kit with a path that could reach a save, the gamelist or a folder above is refused', () => {
    for (const p of ['../evil', 'ports/../../evil', '/etc/passwd', 'ports/emberpocket/saves/a.sav', 'ports/emberpocket/scripts/a.epsav', 'ports/gamelist.xml', 'ports/emberpocket/ember.conf',
      'ports/emberpocket/ember_pocket_native', 'ports/emberpocket/scripts/x.ember', 'other/a.txt', 'ports\\a', 'ports/a\u00e9', '']) {
      const r = H.checkKit(kitOf([{ path: p, text: 'x' }]));
      assert(r.ok === false, 'accepted ' + JSON.stringify(p));
    }
    assert(H.checkKit(kitOf([{ path: 'ports/emberpocket/README.txt', text: 'x' }])).ok === true, 'a normal kit is refused');
    assert(H.checkKit(kitOf([{ path: 'ports/a.txt', text: 'x' }, { path: 'ports/a.txt', text: 'y' }])).ok === false, 'a path twice');
    assert(H.checkKit({ format: 2, files: [] }).ok === false && H.checkKit(null).ok === false && H.checkKit({ format: 1, files: [{ path: 'ports/Ember Pocket.sh', text: 'x' }] }).ok === false, 'bad shapes');
  });

  await test('the game names and the picture', () => {
    eq(H.gameNames(['Romi Castle', 'Romi Castle', 'launcher', 'main', '???', 'A'.repeat(80)]).slice(0, 5), ['romi_castle', 'romi_castle_2', 'launcher_2', 'main_2', 'game'], 'names');
    const rgb = new Uint8Array(24 * 24 * 3); for (let i = 0; i < rgb.length; i += 3) { rgb[i] = 255; rgb[i + 1] = 128; rgb[i + 2] = 0; }
    const b = H.bmpFlat(rgb), dv = new DataView(b.buffer, b.byteOffset, b.byteLength);
    assert(b[0] === 0x42 && b[1] === 0x4d && dv.getUint32(2, true) === b.length && dv.getInt32(18, true) === 24 && dv.getInt32(22, true) === 24 && dv.getUint16(28, true) === 24 && dv.getUint32(30, true) === 0, 'bmp header');
    eq([b[54], b[55], b[56]], [0, 128, 255], 'bgr order');
    const fb = new Uint8Array(160 * 144); for (let i = 0; i < fb.length; i++) fb[i] = (i % 160) < 80 ? 1 : 2;
    const pal = new Array(16).fill(0); pal[1] = 0xff0000; pal[2] = 0x0000ff;
    const pic = H.bmpFromIndexed(fb, 160, 144, pal);
    eq([pic[54 + 2], pic[54 + 22 * 3 + 2]], [255, 0], 'left red, right blue (bmp stores bgr)');
    assert(H.bmpFromIndexed(new Uint8Array(160 * 144), 160, 144, pal) === null, 'a blank frame gives no picture');
  });

  await test('the Market games come with a record in the native format; the user\'s own games get none', async () => {
    const sha = (t) => crypto.createHash('sha256').update(t).digest('hex');
    const off = { slug: 'offi', version: '1.2.0', version_code: 7, official: true, sha256: sha(GAME_A), min_runtime_version: 10000, icon_sha256: 'none', pubkey: 'a'.repeat(64), signature: 'b'.repeat(128),
                  title: 'Offi', author: 'Ember Team', tag: 'ARCADE', summary: 'S', changelog: 'C', shell: 'pocket', meta_signature: 'c'.repeat(128) };
    const read = (out) => { const z = path.join(TMP, 'rec_' + (counter++) + '.zip'); fs.writeFileSync(z, Buffer.from(out.bytes)); const r = run('unzip', ['-p', z, 'ports/emberpocket/scripts/.market_meta.export.json']); return r.status === 0 ? JSON.parse(r.stdout) : null; };
    const out = await H.build({ games: [
      { title: 'Offi', source: GAME_A, name: 'offi', market: true, marketRecord: off },
      { title: 'Changed', source: GAME_B, name: 'changed', market: true, marketRecord: Object.assign({}, off, { slug: 'changed' }) },      // not the signed bytes
      { title: 'Comm', source: GAME_A, name: 'comm', market: true, marketRecord: { slug: 'comm', version: '0.9.0', version_code: 3, official: false } },
      { title: 'Nothing', source: GAME_A, name: 'nothing', market: true, marketRecord: null },
      { title: 'Mine', source: GAME_B }], marketOthers: [{ name: 'later', record: Object.assign({}, off, { slug: 'later' }) }, { name: 'offi', record: off }, { name: '../x', record: off }],
      sha256Hex: sha, gamesOnly: true, kit, runtime: rt.bytes });
    const rec = read(out);
    assert(rec, 'the zip holds the record file');
    assert(out.files.indexOf('ports/emberpocket/scripts/.market_meta.json') < 0, 'the zip never holds the handheld\'s own record file (unpacking would replace the records of the games installed there)');
    eq(Object.keys(rec).sort(), ['changed', 'comm', 'later', 'nothing', 'offi'], 'one entry for each Market game, none for the own game, none for a name that is taken or not valid');
    eq([rec.offi.official, rec.offi.version, rec.offi.version_code, rec.offi.sha256, rec.offi.pubkey, rec.offi.signature, rec.offi.meta_signature, rec.offi.author, rec.offi.kind, rec.offi.shell],
       [true, '1.2.0', 7, off.sha256, off.pubkey, off.signature, off.meta_signature, 'Ember Team', 0, 'pocket'], 'an official game keeps its proof and its words');
    eq(rec.changed, { version: '1.2.0', version_code: 7, official: false }, 'a game whose bytes are not the signed ones is written as community');
    eq(rec.comm, { version: '0.9.0', version_code: 3, official: false }, 'a community game is written as community');
    eq(rec.nothing, { version: '1.0.0', version_code: 1, official: false }, 'a Market game without a record is written as community');
    assert(rec.later.official === true, 'the record of a Market game that is not chosen is kept');
    assert(out.files.indexOf('ports/emberpocket/scripts/mine.ember') >= 0 && !('mine' in rec), 'the own game is in the zip and has no record');
    // without a hash function nothing is written as official
    const noHash = read(await H.build({ games: [{ title: 'Offi', source: GAME_A, name: 'offi', market: true, marketRecord: off }], gamesOnly: true, kit, runtime: rt.bytes }));
    eq(noHash.offi.official, false, 'no way to check the bytes: community');
    // a partial proof, or non-ASCII words, is community
    for (const bad of [Object.assign({}, off, { signature: 'zz' }), Object.assign({}, off, { author: 'caf\u00e9' }), Object.assign({}, off, { slug: 'other' }), Object.assign({}, off, { min_runtime_version: 'x' })])
      eq(read(await H.build({ games: [{ title: 'Offi', source: GAME_A, name: 'offi', market: true, marketRecord: bad }], sha256Hex: sha, gamesOnly: true, kit, runtime: rt.bytes })).offi.official, false, 'a broken proof is community');
    // no Market game: no record file
    const plain = await H.build({ games: [{ title: 'Mine', source: GAME_A }], gamesOnly: true, kit, runtime: rt.bytes });
    assert(plain.files.indexOf('ports/emberpocket/scripts/.market_meta.export.json') < 0 && plain.records === null, 'only the own games: no record file');
  });

  await test('refusals of build: no game, a huge game, no program', async () => {
    for (const spec of [{ games: [], kit, runtime: rt.bytes }, { games: [{ title: 'x', source: 'a'.repeat(1048577) }], kit, runtime: rt.bytes }, { games: [{ title: 'x', source: 'a' }], kit }]) {
      let failed = false; try { await H.build(spec); } catch (e) { failed = true; }
      assert(failed, 'accepted ' + JSON.stringify(Object.keys(spec)));
    }
  });

  console.log('handheld_export_test: ' + (failures ? failures + ' FAILED' : 'PASS'));
  // the large files of a good run (the made-up programs and the zips, 1.2 MB each) go, by name
  if (!failures) for (const f of fs.readdirSync(TMP)) {
    for (const p of f.endsWith('.zip') ? [f] : [f + '/ember_pocket_arkos', f + '/handheld/ember_pocket_arkos', f + '/ports/emberpocket/ember_pocket_native']) { try { fs.unlinkSync(path.join(TMP, p)); } catch (e) { /* not in this folder */ } }
  }
  process.exit(failures ? 1 : 0);
})();
