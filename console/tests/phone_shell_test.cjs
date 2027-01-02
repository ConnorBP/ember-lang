#!/usr/bin/env node
// phone_shell_test.cjs <REPO>
// Pure rules of the phone shell (web/console/phone_shell.js): when app mode applies, bar or no bar, and the shell's size. The file is
// vm-loaded alone into a context with { window: {} } (it touches no DOM at load), prints `phone_shell_test: PASS` or exits 1. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const args = process.argv.slice(2);
if (args.length < 1) { console.error('usage: phone_shell_test.cjs <REPO>'); process.exit(2); }
const WEB = path.join(path.resolve(args[0]), 'web', 'console');

let failures = 0, checks = 0;
function check(ok, what) { checks++; if (!ok) { failures++; console.log('FAIL ' + what); } }
function eq(a, b, what) {
  checks++;
  const x = JSON.stringify(a), y = JSON.stringify(b);
  if (x !== y) { failures++; console.log('FAIL ' + what + '\n  got      ' + x + '\n  expected ' + y); }
}

const ctx = vm.createContext({ window: {} });
try { vm.runInContext(fs.readFileSync(path.join(WEB, 'phone_shell.js'), 'utf8'), ctx, { filename: 'phone_shell.js' }); }
catch (e) { console.log('FAIL loading phone_shell.js: ' + (e && e.stack || e)); process.exit(1); }
const P = ctx.window.EP && ctx.window.EP.Phone;
check(!!P, 'EP.Phone is defined');
if (!P) process.exit(1);
const T = P.T;

console.log('-- appMode');
eq([P.appMode(599, 900, false), P.appMode(600, 900, false), P.appMode(360, 640, true)], [true, false, true], 'width below 600 px');
eq([P.appMode(844, 390, true), P.appMode(667, 375, true), P.appMode(844, 390, false)], [true, true, false], 'a coarse-pointer landscape phone, not a short desktop window');
eq([P.appMode(844, 499, true), P.appMode(844, 500, true), P.appMode(980, 800, true)], [true, false, false], 'landscape below 500 px tall; tablets keep today\'s layout');

console.log('-- the sizes');
const SIZES = [[360, 640, 'bar', 'above-top'], [375, 667, 'bar', 'above-top'], [390, 844, 'bar', 'above'], [393, 852, 'bar', 'above'],
  [412, 915, 'bar', 'above'], [430, 932, 'bar', 'above'], [844, 390, 'float', 'side'], [667, 375, 'float', 'side'],
  [390, 664, 'bar', 'above-top'], [393, 740, 'bar', 'above-top'], [412, 780, 'bar', 'above-top'], [375, 548, 'float', 'below'], [360, 560, 'float', 'below']];
SIZES.forEach(function (s) {
  const L = P.layout(s[0], s[1]);
  eq([L.chrome, L.place], [s[2], s[3]], s[0] + 'x' + s[1] + ' chrome and placement');
  const shellH = L.sw * T.SHELL_RATIO;
  if (L.chrome === 'bar') {
    check(L.gap - T.SELECT_TAP_REACH >= T.SHOW_CLEAR - 1e-6 && L.sw >= T.MIN_SHELL_W, s[0] + 'x' + s[1] + ' bar: ' + (L.gap - T.SELECT_TAP_REACH).toFixed(1) + ' px under SELECT\'s tap zone and shell ' + L.sw.toFixed(1) + ' meet the thresholds');
    const top = L.top;
    check(top >= T.SHELL_MARGIN - 1e-6 && Math.abs(s[1] - T.BAR_H - top - shellH * T.SELECT_BOTTOM - L.gap) < 1e-6 && top + shellH <= s[1] - T.BAR_H + 1e-6, s[0] + 'x' + s[1] + ' bar: the gap is measured from the shell\'s top (' + top.toFixed(1) + ' px) and the shell fits above the bar');
  } else if (L.place === 'below') {
    check(shellH + 2 * T.SHELL_MARGIN <= s[1] - T.FAB_BAND + 1e-6, s[0] + 'x' + s[1] + ' float: the shell leaves the floating button its band');
  } else {
    check(shellH + 2 * T.SHELL_MARGIN <= s[1] + 1e-6 && (s[0] - L.sw) / 2 >= T.FAB_SIDE, s[0] + 'x' + s[1] + ' float: the shell fits the height, the button has a side gutter');
  }
  check(L.sw <= s[0] - 2 * T.SHELL_MARGIN + 1e-6, s[0] + 'x' + s[1] + ' the shell fits the width');
});
const topAligned = P.layout(390, 664);
check(Math.abs(topAligned.sw - 347.6) < 0.2 && Math.abs(P.layout(393, 740).sw - 381) < 0.2 && Math.abs(P.layout(412, 780).sw - 400) < 0.2, 'the top-aligned shells measure 347.6, 381.0 and 400.0 px wide');
check(P.layout(390, 664).sw < P.layout(390, 700).sw && P.layout(390, 700).sw < P.layout(390, 720).sw && P.layout(390, 720).sw <= 390 - 2 * T.SHELL_MARGIN, 'the shell grows with the height until the width limits it');

console.log('-- easing down');
check(Math.abs(P.layout(393, 740).top - 28) < 4, 'at 393x740 the shell is about 30 px from the top (' + P.layout(393, 740).top.toFixed(1) + ')');
check(P.layout(390, 664).top === T.SHELL_MARGIN && P.layout(360, 640).top === T.SHELL_MARGIN, 'a shell the band shrinks stays at the margin');
let jump = 0, wasTop = 0, minTop = 1e9, gapLow = 1e9, rising = true, edges = 0;
for (let w = 360; w <= 430; w += 10) {
  let prev = null;
  for (let h = 600; h <= 1000; h++) {
    const L = P.layout(w, h, null, '');
    if (L.chrome !== 'bar') { prev = null; continue; }
    minTop = Math.min(minTop, L.top); gapLow = Math.min(gapLow, L.gap - T.SELECT_TAP_REACH);
    if (prev) {
      jump = Math.max(jump, Math.abs(L.top - prev.top));
      if (L.top < prev.top - 1e-9) rising = false;
      if (prev.place === 'above-top' && L.place === 'above') edges++;
    }
    if (L.place === 'above-top') wasTop = Math.max(wasTop, L.top);
    prev = L;
  }
}
check(jump < 1.3, 'the top offset grows at most 1.3 px per px of height, with no jump where centring takes over (largest step ' + jump.toFixed(2) + ')');
check(rising && edges > 0 && minTop >= T.SHELL_MARGIN - 1e-9 && gapLow >= T.SHOW_CLEAR - 1e-6, 'the top never falls with the height, never goes under the margin, and SELECT keeps the show band (' + edges + ' edges, lowest band ' + gapLow.toFixed(1) + ')');
check(wasTop > T.SHELL_MARGIN + 30, 'the eased top offset reaches the centred one (' + wasTop.toFixed(1) + ' px)');

console.log('-- the safe area');
eq(P.layout(390, 844, { t: 0, r: 0, b: 34, l: 0 }).chrome, 'bar', '390x844 with a 34 px home indicator stays a bar');
check(P.layout(375, 600).chrome === 'bar' && P.layout(375, 600, { t: 0, r: 0, b: 34, l: 0 }).chrome === 'float', '375x600: the inset takes the top-aligned shell below the minimum, so it is float');
const tight = P.layout(390, 700, null);
const tightIns = P.layout(390, 700, { t: 0, r: 0, b: 34, l: 0 });
check(tight.chrome === 'bar' && tightIns.chrome === 'bar' && tightIns.sw < tight.sw, '390x700: the inset takes height from the shell, not the bar');
const withSide = P.layout(844, 390, { t: 0, r: 47, b: 21, l: 47 });
check(withSide.chrome === 'float' && withSide.sw <= 844 - 94 - 12 && withSide.sw * T.SHELL_RATIO <= 390 - 21 - 12 + 1e-6, 'landscape notch insets shrink the usable area');

console.log('-- hysteresis');
let h0 = 0;
for (let h = 500; h < 700; h++) if (P.layout(390, h, null, '').chrome === 'bar') { h0 = h; break; }
check(h0 > 500, 'the bar starts at some height (' + h0 + ')');
check(P.layout(390, h0, null, '').sw < T.MIN_SHELL_W + 1.7 && P.layout(390, h0 - 1, null, '').chrome === 'float', 'a float becomes a bar where the top-aligned shell reaches ' + T.MIN_SHELL_W + ' px');
const lower = P.layout(390, h0 - 4, null, 'bar'), none = P.layout(390, h0 - 4, null, 'float');
check(lower.chrome === 'bar' && none.chrome === 'float', 'a shown bar survives a few px less height; a float does not become a bar there');
let hKeep = 0;
for (let h = h0; h > 400; h--) { if (P.layout(390, h, null, 'bar').chrome !== 'bar') { hKeep = h + 1; break; } }
check(hKeep > 0 && hKeep < h0 - 20 && P.layout(390, hKeep, null, 'bar').sw >= T.KEEP_SHELL_W - 1e-6, 'a shown bar goes ' + (h0 - hKeep) + ' px below where a float becomes one (shell ' + P.layout(390, hKeep, null, 'bar').sw.toFixed(1) + ' px at the end)');
let flips = 0, now = '';
[h0 + 30, h0 - 5, h0 + 20, h0 - 12, h0 + 25, h0 - 8].forEach(function (h) { const c = P.layout(390, h, null, now).chrome; if (now && c !== now) flips++; now = c; });
check(flips === 0, 'a toolbar sliding in and out within the band flips the chrome ' + flips + ' times');
let gapMin = 1e9;
for (let h = 560; h <= 1000; h++) { const L = P.layout(390, h, null, 'bar'); if (L.chrome === 'bar') gapMin = Math.min(gapMin, L.gap - T.SELECT_TAP_REACH); }
check(gapMin >= T.SHOW_CLEAR - 1e-6, 'a bar always keeps the show band under SELECT\'s tap zone, kept or new (lowest ' + gapMin.toFixed(1) + ')');

console.log('-- a sweep');
let bad = 0, bars = 0;
for (let w = 280; w <= 599; w += 7) {
  for (let h = 480; h <= 1000; h += 9) {
    const L = P.layout(w, h, null, '');
    if (!(L.sw > 0) || L.sw > w - 2 * T.SHELL_MARGIN + 1e-6) bad++;
    if (L.chrome === 'bar') {
      bars++;
      if (L.gap - T.SELECT_TAP_REACH < T.SHOW_CLEAR - 1e-6 || L.sw < T.MIN_SHELL_W || L.sw * T.SHELL_RATIO + 2 * T.SHELL_MARGIN > h - T.BAR_H + 1e-6) bad++;
      if (L.place === 'above-top' && Math.abs(P.layout(w, h, null, 'bar').sw - L.sw) > 1e-9) bad++;
    } else if (L.place === 'below' && L.sw * T.SHELL_RATIO + 2 * T.SHELL_MARGIN > h - T.FAB_BAND + 1e-6) bad++;
  }
}
check(bad === 0 && bars > 0, 'every size 280-599 x 480-1000 gives a shell that fits (' + bars + ' with a bar, ' + bad + ' bad)');

console.log('-- the soft keyboard');
eq(P.keyboardInset({ offsetTop: 0, height: 367, scale: 1 }, 667), { top: 0, bottom: 300 }, 'a keyboard under an unpanned page');
eq(P.keyboardInset({ offsetTop: 40, height: 327, scale: 1 }, 667), { top: 40, bottom: 300 }, 'a keyboard under a page the browser panned down');
eq(P.keyboardInset({ offsetTop: 0, height: 667, scale: 1 }, 667), null, 'no keyboard');
eq(P.keyboardInset({ offsetTop: 0, height: 667 - T.KEYBOARD_MIN + 1, scale: 1 }, 667), null, 'a URL bar sized change is not a keyboard');
eq(P.keyboardInset({ offsetTop: 100, height: 333.5, scale: 2 }, 667), null, 'a pinch zoom is not a keyboard');
eq(P.keyboardInset(null, 667), null, 'no visualViewport');

console.log('-- the height the page can use');
eq(P.usableHeight(664, { offsetTop: 0, height: 664, scale: 1 }), 664, 'the two agree');
eq(P.usableHeight(664, null), 664, 'no visualViewport');
eq(P.usableHeight(664, { offsetTop: 0, height: 580, scale: 1 }), 580, 'iOS 26: innerHeight reaches under the open floating toolbar, the visual viewport stops above it');
eq(P.usableHeight(664, { offsetTop: 0, height: 664 - T.VIEWPORT_NOISE, scale: 1 }), 664, 'a few px of slack is not a lost strip');
eq(P.usableHeight(664, { offsetTop: 0, height: 664 - T.VIEWPORT_NOISE - 1, scale: 1 }), 660, 'one px past the slack is');
eq(P.usableHeight(664, { offsetTop: 40, height: 624, scale: 1 }), 664, 'a page the browser panned down: the bottom edge is still the layout viewport');
eq(P.usableHeight(664, { offsetTop: 50, height: 664, scale: 1 }), 664, 'an offsetTop left behind with the full height never exceeds innerHeight');
eq(P.usableHeight(664, { offsetTop: 0, height: 664 - T.KEYBOARD_MIN, scale: 1 }), 664, 'under a keyboard innerHeight stands');
eq(P.usableHeight(664, { offsetTop: 0, height: 300, scale: 2 }), 664, 'under a pinch zoom innerHeight stands');
eq(P.landscapeInsets({ t: 20, r: 47, b: 21, l: 0 }, 844, 390), { t: 0, r: 47, b: 21, l: 0 }, 'a top inset in landscape (iOS 26.1) is dropped, the side and bottom insets stay');
eq(P.landscapeInsets({ t: 59, r: 0, b: 34, l: 0 }, 390, 844), { t: 59, r: 0, b: 34, l: 0 }, 'a portrait top inset stays');
const topped = P.layout(844, 390, { t: 0, r: 0, b: 21, l: 47 }, ''), bogus = P.layout(844, 390, P.landscapeInsets({ t: 20, r: 0, b: 21, l: 47 }, 844, 390), '');
eq(bogus, topped, 'the bogus landscape top inset leaves the layout as it was');

console.log('-- the home indicator in landscape');
let reach = 0, sides = 0;
for (let w = 568; w <= 932; w += 4) {
  for (let h = 300; h <= 430; h += 5) {
    const ins = { t: 0, r: 47, b: 21, l: 47 }, L = P.layout(w, h, ins, '');
    if (L.place !== 'side') continue;
    sides++;
    const areaH = h - ins.b, shellH = L.sw * T.SHELL_RATIO, top = (areaH - shellH) / 2;
    if (top + T.SELECT_BOTTOM * shellH + T.SELECT_TAP_REACH > areaH + 1e-6) reach++;
  }
}
check(sides > 0 && reach === 0, 'with a home indicator inset SELECT\'s tap zone ends above it at every landscape size (' + sides + ' sizes, ' + reach + ' reach into it)');
eq(P.layout(844, 390, { t: 0, r: 0, b: 0, l: 0 }, '').sw, P.layout(844, 390, null, '').sw, 'no bottom inset: the landscape shell keeps the size it had');

console.log('-- page_first.js decides as appMode does');
{
  const fsx = require('fs'), px = require('path'), vm = require('vm'), html = fsx.readFileSync(px.join(px.resolve(process.argv[2] || px.join(__dirname, '..', '..')), 'web', 'console', 'index.html'), 'utf8');
  const code = fsx.readFileSync(px.join(px.resolve(process.argv[2] || px.join(__dirname, '..', '..')), 'web', 'console', 'page_first.js'), 'utf8');
  const soon = (w, h, coarse, search) => { let on = false; vm.runInNewContext(code, { window: { innerWidth: w, innerHeight: h, matchMedia: () => ({ matches: coarse }) }, setInterval: () => 0, location: { search: search || '' }, document: { documentElement: { classList: { add: (c) => { on = on || c === 'ph-soon'; } } } } }); return on; };
  let n = 0, other = [];
  for (let w = 300; w <= 1400; w += 13) for (let h = 280; h <= 1000; h += 17) for (const coarse of [false, true]) { n++; if (soon(w, h, coarse) !== P.appMode(w, h, coarse)) other.push(w + 'x' + h + ' ' + coarse); }
  for (const [w, h] of [[599, 900], [600, 900], [844, 499], [844, 500]]) { n++; if (soon(w, h, true) !== P.appMode(w, h, true)) other.push(w + 'x' + h); }
  check(code && other.length === 0, 'at ' + n + ' sizes: ' + other.slice(0, 4).join(', '));
  eq([soon(390, 844, true, '?embed=1'), soon(390, 844, true, '?cart=hello&embed'), soon(390, 844, true, '?cart=hello')], [false, false, true], 'a frame in another page is no phone page');
  check(html.indexOf('<script src="page_first.js"></script>') > 0 && html.indexOf('<script src="page_first.js"></script>') < html.indexOf('<link rel="stylesheet"'), 'it stands before the first style sheet, so the first picture has it');
}

if (failures) { console.log('phone_shell_test: FAILED ' + failures + ' of ' + checks); process.exit(1); }
console.log('phone_shell_test: PASS (' + checks + ' checks)');
