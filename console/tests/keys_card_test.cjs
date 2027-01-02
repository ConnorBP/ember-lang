#!/usr/bin/env node
// keys_card_test.cjs <REPO>
// The card of the keys (web/console/keys_card.js): what the code of a game reads, where the card may lie, and that the keys are the same on the page, in the handheld's program on a
// computer, in the guide and in the Docs tab: two whole hands, W A S D with J K and U I above them, the arrows with Z X C V. Each with a control. ASCII only.
'use strict';
const fs = require('fs'), path = require('path');
const ROOT = path.resolve(process.argv[2] || path.join(__dirname, '..', '..')), read = (...p) => fs.readFileSync(path.join(ROOT, ...p), 'utf8');
const K = require(path.join(ROOT, 'web', 'console', 'keys_card.js'));
let checks = 0, fails = 0;
const check = (ok, what) => { checks++; if (!ok) { fails++; console.log('FAIL ' + what); } };
const bits = (t) => { const u = K.usesOf(t); return Object.keys(u.bits).map(Number).sort((a, b) => a - b).join() + (u.sticks[0] ? ' L' : '') + (u.sticks[1] ? ' R' : '') + (u.unsure ? ' ?' : ''); };
for (const [t, want, why] of [
  ['@on_tick fn tick() { if (btn(0)) { x(); } if (btnp(8)) { y(); } }', '0,8', 'numbers'],
  ['const BTN_Y: i64 = 9;\nconst OTHER: i64 = 10;\nfn t() { btnp(BTN_Y); }', '9', 'names, and a name that is not asked for does not count'],
  ['// btn(8)\nfn t() { text("btn(9)"); btn(4); }', '4', 'comments and texts are not code'],
  ['fn held(b: i64) -> bool {\n    return btn(b);\n}\nfn t() {\n    held(10);\n    held(4);\n}', '4,10', 'a helper of the game\'s own'],
  ['fn t() { for (let mut b: i64 = 0; b < 6; b += 1) { if (btn(b)) { m |= 1 << b; } } }', '0,1,2,3,4,5', 'a loop over the buttons'],
  ['const A: i64 = 4;\nconst S: i64 = 7;\nfn t() { btnp(k ? A : S); }', '4,7', 'one or the other'],
  ['fn t() { btn(pick()); btn(4); }', '4 ?', 'what cannot be known is said'],
  ['fn t() { x = stick(0, 0); }', ' L', 'the left stick'], ['const R: i64 = 1;\nfn t() { x = stick(R, 0); }', ' R', 'the right stick by its name'], ['fn stick(a: i64) -> i64 { return a; }\nfn t() { stick(1); }', '', 'a stick of the game\'s own is none'], ['', '', 'no code']
]) check(bits(t) === want, 'what a game reads: ' + why + ': ' + JSON.stringify(bits(t)) + ', not ' + JSON.stringify(want));
// every game of the page is understood whole; only one of them has all there is
{
  const all = fs.readdirSync(path.join(ROOT, 'console', 'carts')).filter((f) => /\.ember$/.test(f)).map((f) => [f.replace('.ember', ''), K.usesOf(read('console', 'carts', f))]), dark = all.filter(([n, u]) => (u.unsure && !u.bits[8]) || !u.bits[4]).map((x) => x[0]), xy = all.filter(([n, u]) => u.bits[8] || u.bits[9]).map((x) => x[0]);
  check(all.length > 20 && dark.length === 0, 'the card knows the buttons of every game of the page (not of: ' + dark.join(', ') + ')');
  check(xy.length > 0 && xy.length < all.length / 2, 'X and Y stand on the card of the few games that read them (' + xy.join(', ') + ')');
}
// the places: inside the window, beside the picture, the free side first
{
  const rect = (l, t, r, b) => ({ l, t, r, b }), view = (w, h, screen, shell, button) => ({ w, h, floor: h, screen, shell, button });
  const WIN = { desktop: view(1366, 768, rect(61, 126, 381, 414), rect(16, 60, 424, 720), rect(364, 511, 390, 537)), low: view(1280, 600, rect(61, 126, 381, 414), rect(16, 60, 424, 720), rect(364, 511, 390, 537)), phone: view(390, 844, rect(35, 45, 355, 333), rect(0, 0, 390, 780), rect(330, 500, 356, 526)), side: view(844, 390, rect(262, 50, 582, 338), rect(0, 0, 844, 390), rect(170, 255, 196, 281)) };
  WIN.notch = Object.assign({}, WIN.side, { safe: { l: 59, t: 0, r: 59, b: 21 } });
  check(K.place(WIN.notch).every((a) => a.x >= 59 && a.x + a.w <= 785 && a.y + a.h <= 369), 'and where a notch and round corners take room, inside what is left');
  for (const n of Object.keys(WIN)) {
    const v = WIN[n], l = K.place(v);
    check(l.length > 0 && l.every((a) => a.x >= 8 && a.y >= 8 && a.x + a.w <= v.w - 8 && a.y + a.h <= v.floor - 8), n + ': every place lies inside the window');
    check(!l[0].covers && l.every((a) => a.covers || a.x >= v.button.r || a.x + a.w <= v.button.l || a.y >= v.button.b || a.y + a.h <= v.button.t), n + ': nor over the ? that closes it');
    check(l.every((a) => a.x >= v.screen.r || a.x + a.w <= v.screen.l || a.y >= v.screen.b || a.y + a.h <= v.screen.t), n + ': and never over the picture of the game');
  }
  check(K.place(WIN.desktop)[0].why === 'beside the handheld' && K.place(WIN.low)[0].why === 'beside the handheld' && K.place(WIN.phone)[0].why === 'under the picture' && K.place(WIN.side)[0].why === 'right of the picture', 'beside the handheld where there is room, else under or beside the picture');
  const old = { x: 20, y: 768 - 331 - 511 + 35, w: 358, h: 511 }; check(old.y < 8, 'control: the card as it was (511 px high, over its button) stuck out at the top');
}
// the same keys everywhere
{
  const km = /const KEYMAP = \{([\s\S]*?)\};/.exec(read('web', 'console', 'app.js'))[1], on = (code) => Number((new RegExp('\\b' + code + ': (\\d+)').exec(km) || [])[1]);
  const WANT = { KeyJ: 4, KeyK: 5, KeyU: 8, KeyI: 9, KeyZ: 4, KeyX: 5, KeyC: 8, KeyV: 9, Space: 4, KeyQ: 10, KeyE: 11, KeyR: 12, KeyF: 13, KeyG: 18, KeyH: 19, KeyW: 2, KeyA: 0, KeyS: 3, KeyD: 1 };
  const off = Object.keys(WANT).filter((c) => on(c) !== WANT[c]); check(off.length === 0, 'the page: J A, K B, U X, I Y, and what was there before (wrong: ' + off.join(', ') + ')');
  const sdl = read('console', 'native', 'pocket_sdl.cpp'), NAME = { 4: 'kBtnA', 5: 'kBtnB', 8: 'kPadX', 9: 'kPadY', 10: 'kPadL1', 11: 'kPadR1', 12: 'kPadL2', 13: 'kPadR2', 18: 'kPadL3', 19: 'kPadR3' };
  const at = (k) => (new RegExp('case SDL_SCANCODE_' + k + ':[^=]*?bit = (\\w+);').exec(sdl) || [])[1], bad = Object.keys(WANT).filter((c) => /^Key[^WASD]$/.test(c) && at(c.slice(3)) !== NAME[WANT[c]]);
  check(bad.length === 0, 'the handheld\'s program on a computer: the same keys (wrong: ' + bad.map((c) => c + ' ' + at(c.slice(3))).join(', ') + ')');
  check(/\| X \/ Y \| C \/ V, or U \/ I \|/.test(read('docs', 'guide', '40-console', '00-ember-pocket.md')) && /'C or U', 'V or I'/.test(read('web', 'console', 'ide_docs_ui.js')) && /C or U for X, V or I for Y/.test(read('web', 'console', 'index.html')) && /`C` \/ `V` or `U` \/ `I`/.test(read('docs', 'LINUX_HANDHELD.md')), 'the guide, the Docs tab, the page for a screen reader and the handheld\'s guide say so');
}
console.log(checks + ' checks, ' + fails + ' failed'); console.log('keys_card_test: ' + (fails ? 'FAIL' : 'PASS')); process.exit(fails ? 1 : 0);
