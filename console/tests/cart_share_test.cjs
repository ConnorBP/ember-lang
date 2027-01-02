#!/usr/bin/env node
// cart_share_test.cjs <REPO>
// web/console/cart_share.js: the page's own inflate against node's zlib (stored, fixed and dynamic blocks), the share link made and read
// again for the shipped carts and for awkward ones, every way a link can be broken or hostile, the project schema, and the small rules
// (titles, slugs, tiers, the embed snippet, the import kinds). Node only.
'use strict';
const path = require('path');
const fs = require('fs');
const zlib = require('zlib');
const REPO = path.resolve(process.argv[2] || '.');
const S = require(path.join(REPO, 'web', 'console', 'cart_share.js'));
const Bundle = require(path.join(REPO, 'web', 'console', 'cart_bundle.js'));

let failures = 0;
function eq(a, b, what) { const x = JSON.stringify(a), y = JSON.stringify(b); if (x !== y) throw new Error(what + ': got ' + x + ', want ' + y); }
function assert(c, what) { if (!c) throw new Error(what); }
function test(name, fn) {
  return Promise.resolve().then(fn).then(() => console.log('ok   ' + name), (e) => { failures++; console.log('FAIL ' + name + ': ' + String((e && e.message) || e).slice(0, 600)); });
}
const ch = (...codes) => String.fromCharCode(...codes);
const cart = (n) => require('./cart_text.cjs').readCartFile(path.join(REPO, 'console', 'carts', n + '.ember'));
const deflate = (bytes) => Promise.resolve(new Uint8Array(zlib.deflateRawSync(Buffer.from(bytes), { level: 6 })));
const proj = (files, title) => ({ title: title || 'T', files });
const BASE = 'https://ember.segfault.site/';

function rnd(seed) { let s = seed >>> 0; return () => { s = (Math.imul(s, 1664525) + 1013904223) >>> 0; return s >>> 8; }; }

(async function main() {
  await test('inflateRaw matches zlib at every level, on carts, noise and long runs', () => {
    const r = rnd(7), noise = new Uint8Array(5000).map(() => r() & 255), runs = Buffer.alloc(100000, 'ab');
    const samples = [Buffer.from(cart('hello')), Buffer.from(cart('last_ember')), Buffer.from(noise), runs, Buffer.alloc(0), Buffer.from('x')];
    for (const data of samples) {
      for (let level = 0; level <= 9; level++) {
        const z = zlib.deflateRawSync(data, { level });
        assert(Buffer.compare(Buffer.from(S.inflateRaw(new Uint8Array(z), data.length)), data) === 0, 'level ' + level + ' size ' + data.length);
      }
    }
  });
  await test('inflateRaw reads fixed-code blocks and stored blocks too', () => {
    const data = Buffer.from(cart('hello'));
    const fixed = zlib.deflateRawSync(data, { strategy: zlib.constants.Z_FIXED });
    assert(Buffer.compare(Buffer.from(S.inflateRaw(new Uint8Array(fixed), data.length)), data) === 0, 'fixed');
    const stored = zlib.deflateRawSync(data, { level: 0 });
    assert((stored[0] & 6) === 0, 'level 0 is a stored block');
    assert(Buffer.compare(Buffer.from(S.inflateRaw(new Uint8Array(stored), data.length)), data) === 0, 'stored');
    const huge = zlib.deflateRawSync(Buffer.alloc(200000, 7), { strategy: zlib.constants.Z_FIXED });
    eq(S.inflateRaw(new Uint8Array(huge), 200000).length, 200000, 'long matches');
  });
  await test('inflateRaw refuses a bomb at its limit, a cut stream and a distance before the start', () => {
    const bomb = new Uint8Array(zlib.deflateRawSync(Buffer.alloc(10 * 1024 * 1024, 0), { level: 9 }));
    assert(bomb.length < 20000, 'the bomb is small');
    let threw = false;
    try { S.inflateRaw(bomb, 4096); } catch (e) { threw = true; }
    assert(threw, 'stopped at the limit');
    const z = new Uint8Array(zlib.deflateRawSync(Buffer.from(cart('hello'))));
    threw = false; try { S.inflateRaw(z.subarray(0, z.length - 5), 100000); } catch (e) { threw = true; }
    assert(threw, 'cut');
    threw = false; try { S.inflateRaw(new Uint8Array([0x03, 0x00]).subarray(0, 1), 10); } catch (e) { threw = true; }
    assert(threw, 'truncated');
    threw = false; try { S.inflateRaw(new Uint8Array([0x4b, 0x04, 0x00]), 10); } catch (e) { threw = true; }
    eq(threw, false, 'a short valid stream reads');
    threw = false; try { S.inflateRaw(new Uint8Array([0x23, 0x02, 0x00]), 10); } catch (e) { threw = true; }
    assert(threw, 'a distance that reaches before the start');
  });

  for (const name of ['hello', 'launcher', 'last_ember', 'homefire']) {
    await test('round trip: ' + name + ' as z and as p', async () => {
      const p = proj({ 'main.ember': cart(name) }, name.toUpperCase());
      for (const d of [deflate, null]) {
        const e = await S.encode(p, d);
        eq(e.codec, d ? 'z' : 'p', 'codec');
        const r = S.decodeHash(e.fragment);
        if (name === 'homefire' || (name === 'last_ember' && !d)) {
          assert(!r.ok && r.reason.indexOf('too long') >= 0, 'a link past the reader cap is refused with a reason');
          assert(S.tier((BASE + e.fragment).length) === 'big', name + ' is too big for a link');
          continue;
        }
        assert(r.ok, 'decodes: ' + r.reason);
        eq(r.project.files, p.files, 'files');
        eq(r.project.title, name.toUpperCase(), 'title');
        if (name === 'hello' && d) eq(S.tier((BASE + e.fragment).length), 'fits', 'hello fits anywhere');
        if (name === 'last_ember' && d) eq(S.tier((BASE + e.fragment).length), 'long', 'last ember is a long link');
      }
    });
  }
  await test('round trip: three files with one nothing imports, non-ASCII text and an empty file', async () => {
    const files = { 'main.ember': 'import "a.ember";\n// ' + ch(0x2603, 0xd83d, 0xdd25) + ' caf' + ch(0xe9) + '\n', 'a.ember': 'fn a() {}\n', 'lonely.ember': '', 'z-1.ember': 'x' };
    for (const d of [deflate, null]) {
      const e = await S.encode(proj(files, 'Sn' + ch(0x2603) + 'w'), d);
      const r = S.decodeHash(e.fragment);
      assert(r.ok, r.reason);
      eq(r.project.files, files, 'every file travels');
      eq(r.project.title, 'Sn' + ch(0x2603) + 'w', 'title');
    }
  });

  const good = await S.encode(proj({ 'main.ember': cart('last_ember') }, 'x'), deflate);
  const frag = good.fragment;
  await test('a link cut short or changed is refused with one plain reason', () => {
    let n = 0;
    for (let at = 8; at < frag.length; at += 997) { const r = S.decodeHash(frag.slice(0, at)); assert(!r.ok && r.reason, 'cut at ' + at); n++; }
    assert(n > 5, 'several cuts');
    for (let at = 20; at < frag.length; at += 1013) {
      const flip = frag.slice(0, at) + (frag.charAt(at) === 'A' ? 'B' : 'A') + frag.slice(at + 1);
      assert(!S.decodeHash(flip).ok, 'flip at ' + at);
    }
    assert(S.decodeHash(frag.slice(0, frag.length - 1)).reason.indexOf('cut short') >= 0, 'the reason says so');
  });
  await test('size caps come before any decoding', () => {
    const big = '#share=1.p.10.00000000.' + 'A'.repeat(S.READ_FRAGMENT_MAX);
    assert(!S.decodeHash(big).ok, 'oversize fragment');
    const parts = frag.split('.');
    parts[2] = String(S.MAX_JSON_BYTES + 1);
    assert(S.decodeHash(parts.join('.')).reason.indexOf('larger') >= 0, 'a declared size over the cap');
    parts[2] = '5';
    assert(!S.decodeHash(parts.join('.')).ok, 'a lie about the size');
    const bombData = S.b64urlEncode(new Uint8Array(zlib.deflateRawSync(Buffer.alloc(10 * 1024 * 1024, 0), { level: 9 })));
    assert(!S.decodeHash('#share=1.z.1000.00000000.' + bombData).ok, 'a bomb stops at its declared size');
    eq(S.decodeHash('#mock'), { ok: false, none: true, reason: '' }, 'a debug hash is no link');
    assert(!S.decodeHash('#share=2.z.1.00000000.AA').ok, 'an unknown version');
    assert(!S.decodeHash('#share=1.z.1.zzzzzzzz.AA').ok, 'a bad check');
  });
  await test('a wrong check, bad UTF-8 and bad JSON are refused', async () => {
    const mk = (bytes, check) => '#share=1.p.' + bytes.length + '.' + (check || ('00000000' + S.fnv1a(bytes).toString(16)).slice(-8)) + '.' + S.b64urlEncode(bytes);
    assert(S.decodeHash(mk(Buffer.from('{"format":"ember-cart"}'), 'deadbeef')).ok === false, 'wrong check');
    assert(S.decodeHash(mk(new Uint8Array([0x7b, 0xff, 0xfe, 0x7d]))).ok === false, 'bad UTF-8');
    assert(S.decodeHash(mk(Buffer.from('{not json'))).ok === false, 'bad JSON');
    assert(S.decodeHash(mk(Buffer.from('[]'))).ok === false, 'not an object');
  });

  const ok = (files, extra) => S.readProject(Object.assign({ format: 'ember-cart', v: 1, title: 't', entry: 'main.ember', files }, extra || {}));
  await test('the project schema', () => {
    assert(ok({ 'main.ember': '' }).ok, 'the smallest cart');
    assert(!ok({ 'a.ember': '' }).ok, 'no main.ember');
    assert(!ok({ 'main.ember': '', '../x.ember': '' }).ok, 'a folder name');
    assert(!ok({ 'main.ember': '', 'A.ember': '' }).ok, 'an upper case name');
    assert(!S.readProject(JSON.parse('{"format":"ember-cart","v":1,"entry":"main.ember","files":{"main.ember":"","__proto__":"x"}}')).ok, '__proto__ as a name');
    const many = { 'main.ember': '' }; for (let i = 1; i < S.MAX_FILES; i++) many['f' + i + '.ember'] = '';
    assert(ok(many).ok, 'as many files as a cart may hold'); many['one_more.ember'] = ''; assert(!ok(many).ok, 'one file more');
    assert(!ok({ 'main.ember': 5 }).ok, 'a file that is not text');
    assert(!ok({ 'main.ember': 'x'.repeat(600000), 'b.ember': 'y'.repeat(600000) }).ok, 'over 1 MiB in all');
    assert(!S.readProject({ format: 'other', v: 1, entry: 'main.ember', files: { 'main.ember': '' } }).ok, 'another format');
    assert(!S.readProject({ format: 'ember-cart', v: 2, entry: 'main.ember', files: { 'main.ember': '' } }).ok, 'another version');
    assert(!S.readProject({ format: 'ember-cart', v: 1, entry: 'x.ember', files: { 'x.ember': '' } }).ok, 'another entry');
    const r = ok({ 'main.ember': 'a', 'b.ember': 'b' }, { id: 'my_x', tabs: ['b.ember', 'nope.ember', 5], active: 'b.ember', extra: { evil: true } });
    eq([r.project.id, r.project.tabs, r.project.active, Object.keys(r.project).includes('extra')], ['my_x', ['b.ember'], 'b.ember', false], 'optional keys are checked and unknown ones dropped');
    eq(ok({ 'main.ember': '' }, { id: '../../x' }).project.id, '', 'a bad id is dropped');
  });
  await test('cleanTitle and slug', () => {
    eq(S.cleanTitle(' a  b\n'), 'a b', 'whitespace');
    eq(S.cleanTitle('x' + ch(0x202e) + 'y' + ch(0x200b) + 'z' + ch(0xfeff) + ch(0x2066) + ch(0x85)), 'xyz', 'bidi, zero-width and controls');
    eq(S.cleanTitle(''), 'Shared game', 'empty');
    eq(S.cleanTitle(ch(0x202e)), 'Shared game', 'only invisible');
    eq(S.cleanTitle(42), 'Shared game', 'not text');
    const pair = ch(0xd83d, 0xdd25);
    const t = S.cleanTitle('a'.repeat(47) + pair);
    eq(t.length, 47, 'a surrogate pair is not split');
    eq(S.cleanTitle('b'.repeat(60)).length, 48, 'cut to 48');
    eq(S.slug("Wick's Garden!"), 'wick_s_garden', 'slug');
    eq(S.slug('!!!'), 'cart', 'empty slug');
    eq(S.slug('a'.repeat(40)).length, 29, 'slug length');
    assert(S.ID_RE.test('my_' + S.slug('Z'.repeat(60))), 'the id passes the saves rule');
  });
  await test('tiers, base address, the shipped-cart link and the embed snippet', () => {
    eq([S.tier(2000), S.tier(2001), S.tier(32000), S.tier(32001)], ['fits', 'long', 'long', 'big'], 'tiers');
    eq(S.shareBase({ protocol: 'https:', origin: 'https://x.test', pathname: '/c/' }, false), 'https://x.test/c/', 'top level');
    eq(S.shareBase({ protocol: 'https:', origin: 'https://x.test', pathname: '/c/' }, true), S.SITE, 'framed');
    eq(S.shareBase({ protocol: 'file:', origin: 'null', pathname: '/c' }, false), S.SITE, 'file');
    eq(S.shippedLink(BASE, 'homefire'), BASE + '?cart=homefire', 'stock link');
    const frag = '#share=1.p.1.00000000.AA';
    const url = S.embedUrl(BASE, frag, { view: 'code', sound: false, openLink: false });
    eq(url, BASE + '?embed=1&view=code&muted=1&link=0' + frag, 'embed url');
    eq(S.embedUrl(BASE, '', { view: 'game', cart: 'homefire' }), BASE + '?embed=1&view=game&cart=homefire', 'stock embed');
    const evil = S.embedSnippet(url, { view: 'game', title: '"><script>alert(1)</script>' });
    assert(evil.indexOf('"><script>') < 0 && evil.indexOf('<script') < 0, 'the title cannot leave its attribute: ' + evil);
    assert(/^<iframe src="[^"]*" width="480" height="432" title="[^"]*" allow="clipboard-write; fullscreen" loading="lazy"><\/iframe>$/.test(evil), 'one tag');
    assert(S.embedSnippet(url, { view: 'code', title: 'x' }).indexOf('width="1000" height="600"') > 0, 'code size');
    // every combination of view, sound and Whole console, with Open link on: the address and the frame size
    for (const view of ['game', 'code']) for (const sound of [true, false]) for (const shell of [false, true]) {
      const u = S.embedUrl(BASE, frag, { view: view, sound: sound, shell: shell, openLink: true });
      eq(u, BASE + '?embed=1&view=' + view + (sound ? '' : '&muted=1') + (shell ? '&shell=1' : '') + frag, 'url ' + [view, sound, shell]);
      assert(u.indexOf('muted=0') < 0 && u.indexOf('link=0') < 0, 'never muted=0, link left on');
      const size = shell ? 'width="1280" height="720"' : view === 'code' ? 'width="1000" height="600"' : 'width="480" height="432"';
      assert(S.embedSnippet(u, { view: view, shell: shell, title: 'T' }).indexOf(' ' + size + ' ') > 0, 'size ' + [view, sound, shell] + ' is ' + size);
    }
    eq(S.embedUrl(BASE, '', { view: 'game', sound: true, shell: true, openLink: false, cart: 'homefire' }), BASE + '?embed=1&view=game&shell=1&link=0&cart=homefire', 'stock cart, Whole console, link off');
    eq(S.embedUrl(BASE, '', { view: 'game' }), BASE + '?embed=1&view=game', 'no options leave sound on');
    assert(!/sandbox|tabindex/.test(S.embedSnippet(url, { view: 'game', shell: true, title: 'x' })), 'no sandbox or tabindex');
  });
  await test('import kinds', async () => {
    const e = await S.encode(proj({ 'main.ember': 'fn a() {}\n', 'b.ember': 'fn b() {}\n' }, 'Two'), deflate);
    const file = S.projectFileText({ title: 'Two', files: { 'main.ember': 'fn a() {}\n' } }, { id: 'my_two', tabs: ['main.ember'] });
    const rp = S.readImport(file);
    eq([rp.kind, rp.project.id, rp.project.title], ['project', 'my_two', 'Two'], 'project file');
    const rl = S.readImport('  ' + BASE + '?x=1' + e.fragment + '\n');
    eq([rl.kind, Object.keys(rl.project.files)], ['link', ['main.ember', 'b.ember']], 'a link');
    eq(S.readImport(e.fragment).kind, 'link', 'a bare fragment');
    eq(S.readImport('// see ' + BASE + e.fragment + '\nfn main() {}\n').kind, 'source', 'a comment that mentions a link stays source');
    const bundle = Bundle.bundle({ entry: 'main.ember', files: { 'main.ember': 'import "b.ember";\nfn a() {}\n', 'b.ember': 'fn b() {}\n' } }).text;
    const rs = S.readImport(bundle);
    eq([rs.kind, Object.keys(rs.project.files).sort()], ['source', ['b.ember', 'main.ember']], 'a marked bundle splits');
    eq(S.readImport('fn plain() {}\n').project.files, { 'main.ember': 'fn plain() {}\n' }, 'plain source');
    eq(S.readImport('').kind, 'none', 'empty');
    eq(S.readImport('{"format":"ember-cart","v":1,"entry":"main.ember","files":{"x":"y"}}').kind, 'none', 'a broken project is refused, not run as source');
    eq(S.readImport('x'.repeat(S.MAX_IMPORT_BYTES + 1)).kind, 'none', 'too big');
    eq(S.readImport(S.SITE + '#share=1.p.2.00000000.AAAA').kind, 'none', 'a damaged link is refused');
    const marked = (n) => Bundle.bundle({ entry: 'main.ember', files: { 'main.ember': 'import "' + n + '";\nfn a() {}\n', [n]: 'fn b() {}\n' } }).text;
    eq(S.readImport(marked('a'.repeat(58) + '.ember')).kind, 'source', 'a 64 character name in a marked bundle');
    const long = S.readImport(marked('a'.repeat(59) + '.ember'));
    eq(long.kind, 'none', 'a 65 character name in a marked bundle is refused');
    assert(/at most 64 characters/.test(long.reason), long.reason);
    eq(S.readImport(S.SITE + '?cart=hello').shipped, 'hello', 'this site stock link');
    eq(S.readImport('https://evil.example/?cart=hello').shipped, '', 'a foreign address vouches for nothing');
    eq(S.readImport('HTTPS://EMBER.SEGFAULT.SITE/' + e.fragment).kind, 'link', 'an uppercase scheme and host');
    eq(/at most 64 characters\)$/.test(S.nameProblem({ files: { 'main.ember': '', ['a'.repeat(59) + '.ember']: '' } })), true, 'a legacy long name is named, and the caller says what to do');
    eq(S.nameProblem({ files: { 'main.ember': '' } }), '', 'short names pass');
  });
  await test('nested or swarming JSON is refused before it is parsed', async () => {
    // The best of five: one run also measures what else the machine does (the site's build machine took 62 ms once, over a fixed limit of 50, and was refused a deploy).
    // And no fixed limit: refused BEFORE it is parsed means clearly cheaper than parsing it, on this machine, whatever its speed.
    const cpuMs = (fn) => { let v, ms = Infinity; for (let k = 0; k < 5; k++) { const t = process.cpuUsage(); v = fn(); ms = Math.min(ms, process.cpuUsage(t).user / 1000); } return { v: v, ms: ms }; };
    const nested = '['.repeat(1e6) + ']'.repeat(1e6);
    const swarm = '[' + '{},'.repeat(650000) + '{}]';
    for (const text of ['{"a":' + nested + '}', '{"format":"' + S.FORMAT + '","a":' + nested + '}', '{"a":' + swarm + '}']) {
      assert(text.length <= S.MAX_IMPORT_BYTES, 'the text is under the import cap');
      const r = cpuMs(() => S.readImport(text));
      const parsed = cpuMs(() => { try { JSON.parse(text); } catch (e) { /* too deep: also a price */ } });
      assert(r.v.kind !== 'project', 'it is not a cart');
      assert(r.ms < 0.5 * parsed.ms, 'an import of ' + text.length + ' characters takes ' + r.ms + ' ms of CPU, parsing it ' + parsed.ms);
    }
    const json = Buffer.from('{"a":' + nested.slice(0, 500000) + nested.slice(1e6, 1e6 + 500000) + '}');
    const hex = ('00000000' + (S.fnv1a(json) >>> 0).toString(16)).slice(-8);
    const link = '#share=1.z.' + json.length + '.' + hex + '.' + S.b64urlEncode(new Uint8Array(zlib.deflateRawSync(json, { level: 9 })));
    assert(link.length < S.READ_FRAGMENT_MAX, 'the hostile link is short enough to be read');
    const d = cpuMs(() => S.decodeHash(link));
    eq(d.v.ok, false, 'a nested link is refused'); eq(d.v.reason, 'This is not an Ember Pocket game.', 'as not a cart');
    const parsedLink = cpuMs(() => { try { JSON.parse(json.toString('latin1')); } catch (e) { /* too deep: also a price */ } });
    assert(d.ms < 0.5 * parsedLink.ms, 'a nested link takes ' + d.ms + ' ms of CPU, parsing it ' + parsedLink.ms);
    const small = '{"a":' + '['.repeat(9) + ']'.repeat(9) + '}';
    eq(S.readImport(small), { kind: 'none', reason: 'This is not an Ember Pocket game.' }, 'a small project file nested 9 deep is not a cart, and is not read as source');
    const real = await S.encode({ title: 'T', files: { 'main.ember': 'fn a() {}\n', 'util.ember': 'fn b() {}\n' } }, deflate);
    eq(S.decodeHash(real.fragment).ok, true, 'a real link still reads');
    eq(S.readImport(S.projectFileText({ title: 'T', files: { 'main.ember': 'fn a() {}\n' } }, { tabs: ['main.ember'], active: 'main.ember' })).kind, 'project', 'a real project file still reads');
  });
  await test('hostile text stays fast and a link names no cart of this browser', async () => {
    const t0 = Date.now();
    eq(S.readImport('http://' + '?'.repeat(200000) + '#a#share=').kind, 'none', 'a long run of ? before the marker is a web address and is refused fast');
    eq(S.readImport('?'.repeat(200000) + '#share=').kind, 'none', 'a bare run of ? with no link after it');
    const took = Date.now() - t0;
    if (took > 200) throw new Error('both finish in under 200 ms, took ' + took);
    eq(S.readImport('https://a/b#c' + '#share=1.p.2.00000000.AAAA').kind, 'none', 'a second # leaves a web address, which is refused');
    const json = new TextEncoder().encode(JSON.stringify({ format: S.FORMAT, v: 1, title: 'Id', id: 'hello', entry: 'main.ember', files: { 'main.ember': 'fn a() {}\n' } }));
    const fragment = '#share=1.p.' + json.length + '.' + ('00000000' + S.fnv1a(json).toString(16)).slice(-8) + '.' + S.b64urlEncode(json);
    eq(S.readProject(JSON.parse(new TextDecoder().decode(json))).project.id, 'hello', 'the project reader keeps an id');
    eq(S.decodeHash(fragment).project.id, '', 'a link carries no id');
    const lines = '\n'.repeat(S.MAX_LINES + 5);
    eq(S.readProject({ format: S.FORMAT, v: 1, entry: 'main.ember', files: { 'main.ember': lines } }).ok, false, 'too many lines in a project');
    eq(S.readImport(lines).kind, 'none', 'too many lines in source');
  });
  await test('base64url round trips every length', () => {
    const r = rnd(3);
    for (let n = 0; n < 40; n++) {
      const b = new Uint8Array(n).map(() => r() & 255);
      eq(Array.from(S.b64urlDecode(S.b64urlEncode(b))), Array.from(b), 'length ' + n);
    }
    eq(S.b64urlDecode('A'), null, 'a lone character');
    eq(S.b64urlDecode('A+B/'), null, 'the standard alphabet');
  });

  await test('review round 2: tab repeats, long names, web addresses, stray text, oversize JSON', async () => {
    const proj = (files, tabs) => ({ format: S.FORMAT, v: 1, title: 't', entry: 'main.ember', files, tabs });
    const base = { 'main.ember': 'fn a() {}\n', 'util.ember': 'fn b() {}\n' };
    eq(S.readProject(proj(base, Array(40).fill('util.ember'))).project.tabs, ['util.ember'], 'forty copies of one tab decode to one');
    eq(S.readProject(proj(base, ['main.ember', 'util.ember', 'main.ember'])).project.tabs, ['main.ember', 'util.ember'], 'a repeated tab is kept once, in order');
    eq(S.readProject(proj({ 'main.ember': 'x', ['x'.repeat(5000) + '.ember']: 'y' })).ok, false, 'a 5000 character file name is refused');
    eq(S.readProject(proj({ 'main.ember': 'x', ['x'.repeat(58) + '.ember']: 'y' })).ok, true, 'a 64 character file name is allowed');
    eq(S.readProject(proj({ 'main.ember': 'x', ['x'.repeat(59) + '.ember']: 'y' })).ok, false, 'a 65 character file name is refused');
    eq(/at most 64/.test(S.readProject(proj({ 'main.ember': 'x', ['x'.repeat(59) + '.ember']: 'y' })).reason), true, 'and the reason says the limit');
    const hostile = (junk, copies) => ({ format: S.FORMAT, v: 1, title: 't', entry: 'main.ember', files: { 'main.ember': 'fn a() {}\n' }, tabs: Array(junk).fill(0).concat(Array(copies).fill('main.ember')) });
    for (const [junk, copies] of [[150000, 30000], [250000, 45000]]) {
      const json = new TextEncoder().encode(JSON.stringify(hostile(junk, copies)));
      const t0 = Date.now();
      const r = S.readProject(JSON.parse(new TextDecoder().decode(json)));
      const took = Date.now() - t0;
      eq(r.ok, true, 'a link with ' + junk + ' junk tabs and ' + copies + ' copies still reads');
      eq(r.project.tabs, [], 'the junk fills the scanned part, so no tab is kept');
      if (took > 200) throw new Error('reading ' + junk + ' junk tabs finishes in under 200 ms, took ' + took);
    }
    const mixed = { format: S.FORMAT, v: 1, title: 't', entry: 'main.ember', files: { 'main.ember': 'x', 'util.ember': 'y' }, tabs: ['util.ember', 'main.ember'].concat(Array(200000).fill('util.ember')) };
    const t1 = Date.now();
    eq(S.readProject(mixed).project.tabs, ['util.ember', 'main.ember'], 'a long run of copies after the real tabs keeps each once');
    if (Date.now() - t1 > 200) throw new Error('copies of one tab finish in under 200 ms, took ' + (Date.now() - t1));
    eq(S.readImport(S.SITE + '?cart=hello').shipped, 'hello', 'the stock link of a shipped cart names its id');
    eq(S.readImport(S.SITE + '?x=1&cart=last_ember#top').shipped, 'last_ember', 'in any query position');
    eq(S.readImport('https://example.com/?cart=%E0%A4%A').shipped, '', 'a broken escape names nothing');
    eq(S.readImport('https://example.com/?cart=Not%20An%20Id').shipped, '', 'a bad id names nothing');
    eq(S.readImport('https://example.com/some/page').shipped, '', 'a plain address names nothing');
    const url = S.readImport('https://example.com/some/page');
    eq(url.kind, 'none', 'a bare web address is not importable'); eq(/web address/.test(url.reason), true, 'and says so');
    eq(S.readImport('hello there').unlikely, true, 'text with no fn, struct or global is flagged');
    eq(!!S.readImport('fn tick() {}\n').unlikely, false, 'ember code is not flagged');
    const quotes = { title: 't', files: { 'main.ember': '"'.repeat(S.MAX_SOURCE_BYTES) } };
    const e = await S.encode(quotes, null);
    eq(e.tooBig === true && e.fragment === '', true, 'a cart whose JSON passes the cap gets no link');
  });

  console.log(failures ? 'cart_share_test: FAIL (' + failures + ')' : 'cart_share_test: PASS');
  process.exit(failures ? 1 : 0);
})();
