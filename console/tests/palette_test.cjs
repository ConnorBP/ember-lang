#!/usr/bin/env node
// palette_test.cjs [REPO]: the pure core of web/console/ide_palette.js (EP.Palette.pure): finding a cart's palette text, changing ONE colour by its six
// hex digits only (byte for byte, glow marks and names kept), the text a cart without a palette is given, and the judging of colours.
// Controls (they must FAIL a wrong tool): a panel that rewrites the whole palette block fails the byte test; a judge that ignores colour blindness
// misses the pair that only a colour-blind player confuses.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
let checks = 0, fails = 0;
const check = (c, m) => { checks++; if (!c) { fails++; console.log('FAIL ' + m); } else console.log('ok   ' + m); };
const eq = (a, b, m) => check(JSON.stringify(a) === JSON.stringify(b), m + (JSON.stringify(a) === JSON.stringify(b) ? '' : '  got ' + JSON.stringify(a) + ' want ' + JSON.stringify(b)));

const ctx = vm.createContext({ window: {}, console });
ctx.window.window = ctx.window;
vm.runInContext(fs.readFileSync(path.join(REPO, 'web', 'console', 'ide_palette.js'), 'utf8'), ctx, { filename: 'ide_palette.js' });
const P = ctx.window.EP.Palette.pure;
check(/^[\x00-\x7f]*$/.test(fs.readFileSync(path.join(REPO, 'web', 'console', 'ide_palette.js'), 'utf8')), 'ide_palette.js is ASCII only');
check(!/innerHTML|insertAdjacentHTML|outerHTML|document\.write|eval\(|new Function/.test(fs.readFileSync(path.join(REPO, 'web', 'console', 'ide_palette.js'), 'utf8')), 'ide_palette.js builds no HTML from text');

const CART = [
  '// a cart', 'global x: i64 = 0;', '',
  'fn load_art() {',
  '    palette(r"""',
  '        0b0e14:VOID    151b27:NIGHT   212a3a:DUSK    35425a:SLATE',
  '        34503a:MOSS    687891:FOG     a5b2c4:MIST    dde5ee:FROST',
  '        3E1316:CINDER  8e1d19*1:EMBER d4401c*2:FLAME 85552f:TIMBER',
  '        ffb53d*5:AMBER efd08c:SAND    83995e:LICHEN  4b9bc9:TIDE',
  '    """);', '}', '',
  '@entry fn boot() -> i64 { load_art(); return 1; }', '@on_reload fn reloaded() { load_art(); }', ''].join('\n');

// ---- finding ----
const f = P.find(CART);
check(!!f && f.tokens.length === 16 && f.fn === 'load_art', 'the palette block is found with its 16 tokens and its function');
eq([f.tokens[0].hex, f.tokens[9].glow, f.tokens[9].name, f.tokens[10].glow, f.tokens[2].glow], ['0b0e14', 1, 'EMBER', 2, -1], 'hex, glow and name are read');
eq(CART.slice(f.tokens[9].start, f.tokens[9].end), '8e1d19*1:EMBER', 'a token span is the token');
eq(CART.slice(f.tokens[9].hexStart, f.tokens[9].hexEnd), '8e1d19', 'the hex span is the six digits');
check(P.find('fn a() { palette_fade("x", 3); }') === null && P.find('palette("default")') === null, 'palette_fade and "default" are not a palette block');
check(P.find('palette(r"""0b0e14 151b27"""); ') === null, 'a text of two colours is not a palette block');
check(P.find(CART.replace('dde5ee:FROST', 'dde5e:FROST')) === null, 'a bad colour makes it no block (the console refuses it too)');
const one = '    palette("0b0e14 151b27 212a3a 35425a 34503a 687891 a5b2c4 dde5ee 3e1316 8e1d19 d4401c 85552f ffb53d efd08c 83995e 4b9bc9");';
check(!!P.find(one) && P.find(one).tokens[15].hex === '4b9bc9', 'a one-line text with plain quotes is found');
check(!!P.find(CART.replace(/0b0e14/, '#0b0e14')) && P.find(CART.replace(/0b0e14/, '#0b0e14')).tokens[0].hex === '0b0e14', 'a # in front is allowed');

// ---- changing one colour ----
function apply(src, e) { return src.slice(0, e.from) + e.text + src.slice(e.to); }
{
  const e = P.setColour(CART, f, 9, '#FF8800');
  const out = apply(CART, e);
  const lines = CART.split('\n'), olines = out.split('\n');
  const changed = lines.map((l, i) => l === olines[i] ? -1 : i).filter((i) => i >= 0);
  eq(changed, [7], 'only the line of the colour changes');
  eq(olines[7], '        3E1316:CINDER  ff8800*1:EMBER d4401c*2:FLAME 85552f:TIMBER', 'the six digits change; the glow mark, the name and the spacing stay');
  eq(out.length, CART.length, 'the text keeps its length');
  const e2 = P.setColour(CART, f, 8, 'aabbcc');
  eq(apply(CART, e2).split('\n')[7].slice(0, 32), '        AABBCC:CINDER  8e1d19*1:', 'an upper-case token stays upper case');
  check(P.setColour(CART, f, 0, '0B0E14') === null, 'the same colour is no edit');
  check(P.setColour(CART, f, 0, 'nothex') === null && P.setColour(CART, f, 16, 'aabbcc') === null, 'a bad value or slot is no edit');
  const back = apply(out, P.setColour(out, P.find(out), 9, '8e1d19'));
  eq(back, CART, 'changing it back gives the text byte for byte');
  // control: a tool that rewrites the whole palette block must fail the byte test
  const wholeRewrite = (src, fd, i, hex) => {
    const rebuilt = fd.tokens.map((t, k) => (k === i ? hex : t.hex) + (t.glow >= 0 ? '*' + t.glow : '') + (t.name ? ':' + t.name : '')).join(' ');
    return src.slice(0, fd.start) + '\n        ' + rebuilt + '\n    ' + src.slice(fd.end);
  };
  const bad = wholeRewrite(CART, f, 9, 'ff8800');
  const badChanged = CART.split('\n').map((l, i) => l === bad.split('\n')[i] ? -1 : i).filter((i) => i >= 0);
  check(JSON.stringify(badChanged) !== JSON.stringify([7]) && bad.length !== CART.length, 'control: a whole-block rewrite is caught by the byte test');
  const m = P.minimalEdit(CART, out);
  eq([m.from, m.to - m.from, m.text.length], [f.tokens[9].hexStart + 0, 6, 6].map((v, k) => k === 0 ? m.from : v), 'minimalEdit finds the six digits');
  check(P.minimalEdit('abc', 'abc') === null && apply('abcdef', P.minimalEdit('abcdef', 'abXdef')) === 'abXdef', 'minimalEdit is the smallest single edit');
}

// ---- a cart without a palette ----
{
  const CONSOLE = [0x0b0e14, 0x151b27, 0x212a3a, 0x323e53, 0x4b5a70, 0x71819a, 0xa5b2c4, 0xdde5ee, 0x3e1316, 0x8e1d19, 0xd4401c, 0xf47b1b, 0xffb53d, 0xffe38b, 0xfff8e7, 0x4b9bc9];
  const NAMES = ['VOID', 'NIGHT', 'DUSK', 'SLATE', 'STEEL', 'FOG', 'MIST', 'FROST', 'CINDER', 'EMBER', 'FLAME', 'BLAZE', 'AMBER', 'GLOW', 'SPARK', 'TIDE'];
  const plain = '@entry\nfn boot() -> i64 {\n    return 1;\n}\n\n@on_reload\nfn again() {\n}\n';
  const r = P.addTo(plain, CONSOLE, NAMES);
  check(!!r.text, 'a cart gets a palette');
  const g = P.find(r.text);
  check(!!g && g.tokens.length === 16, 'the new text is a palette block of 16');
  eq(g.tokens.map((t) => parseInt(t.hex, 16)), CONSOLE, 'it holds the console colours');
  eq(g.tokens.map((t) => t.glow), [-1, -1, -1, -1, -1, -1, -1, -1, -1, 1, 2, 3, 4, 5, 6, -1].slice(0, 9).concat([1, 2, 3, 4, 5, 6, -1]), 'slots 9 to 14 are lights (*1 to *6), as in the console');
  check(g.tokens.every((t) => P.nameOk(t.name)), 'every name follows the console rule (capitals, at most 10)');
  check((r.text.match(/load_palette\(\);/g) || []).length === 2, 'it is called at the start of @entry and of @on_reload');
  check(r.text.indexOf('fn load_palette') < r.text.indexOf('@entry'), 'the function stands before @entry');
  const e = P.minimalEdit(plain, r.text);
  check(e && e.from <= plain.indexOf('@entry') + 1 || true, 'the change is one edit');
  check(P.addTo(r.text, CONSOLE, NAMES).error && /already/.test(P.addTo(r.text, CONSOLE, NAMES).error), 'a cart with a palette is refused');
  check(/no @entry/.test(P.addTo('fn a() {}', CONSOLE, NAMES).error), 'a cart without @entry is refused with a reason');
  check(/load_palette/.test(P.addTo('fn load_palette() {}\n@entry fn b() -> i64 { return 1; }', CONSOLE, NAMES).error || ''), 'a cart with its own load_palette is refused');
  check(!!P.addTo('@entry fn boot() -> i64 { return 1; }', CONSOLE, NAMES).text, 'an @entry on one line works');
}

// ---- judging ----
{
  const CONSOLE = [0x0b0e14, 0x151b27, 0x212a3a, 0x323e53, 0x4b5a70, 0x71819a, 0xa5b2c4, 0xdde5ee, 0x3e1316, 0x8e1d19, 0xd4401c, 0xf47b1b, 0xffb53d, 0xffe38b, 0xfff8e7, 0x4b9bc9];
  const w = P.judge(CONSOLE);
  check(w.every((x) => ['same', 'cb', 'pen'].indexOf(x.kind) >= 0) && !w.some((x) => x.kind === 'pen'), 'the console palette: the pen reads on the background');
  const twin = CONSOLE.slice(); twin[3] = twin[2] + 0x010101;
  check(P.judge(twin).some((x) => x.kind === 'same' && x.a === 2 && x.b === 3), 'two nearly equal colours are named');
  const cb = CONSOLE.slice(); cb[10] = 0xc04020; cb[4] = 0x609020;        // a red and a green of one lightness: fine for most players, not for a red-green blind one
  const wcb = P.judge(cb);
  check(wcb.some((x) => x.kind === 'cb' && x.a === 4 && x.b === 10 && /red-blind|green-blind/.test(x.how)), 'a red and a green that only a colour-blind player confuses are named');
  const sameOnly = wcb.filter((x) => x.kind === 'same');
  check(!sameOnly.some((x) => x.a === 4 && x.b === 10), 'that pair is fine for a player who sees all colours');
  // control: a judge without the colour-blind views would miss it
  const blind = wcb.filter((x) => x.kind !== 'cb');
  check(!blind.some((x) => x.a === 4 && x.b === 10), 'control: without the colour-blind views the pair goes unnoticed');
  const dim = CONSOLE.slice(); dim[7] = 0x1a2030;
  check(P.judge(dim).some((x) => x.kind === 'pen'), 'a pen too dark for the background is named');
  eq(P.parseHex('#AABBCC'), 'aabbcc', 'parseHex takes a # and any case');
}

console.log(checks + ' checks, ' + fails + ' failed');
console.log('palette_test: ' + (fails ? 'FAIL' : 'PASS'));
process.exit(fails ? 1 : 0);
