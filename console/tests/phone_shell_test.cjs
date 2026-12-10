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

console.log('-- the eight sizes');
const SIZES = [[360, 640, 'float', 'below'], [375, 667, 'float', 'below'], [390, 844, 'bar', 'above'], [393, 852, 'bar', 'above'],
  [412, 915, 'bar', 'above'], [430, 932, 'bar', 'above'], [844, 390, 'float', 'side'], [667, 375, 'float', 'side']];
SIZES.forEach(function (s) {
  const L = P.layout(s[0], s[1]);
  eq([L.chrome, L.place], [s[2], s[3]], s[0] + 'x' + s[1] + ' chrome and placement');
  const shellH = L.sw * T.SHELL_RATIO;
  if (L.chrome === 'bar') {
    check(L.gap - T.SELECT_TAP_REACH >= T.SHOW_CLEAR && L.sw >= T.MIN_SHELL_W, s[0] + 'x' + s[1] + ' bar: ' + (L.gap - T.SELECT_TAP_REACH).toFixed(1) + ' px under SELECT\'s tap zone and shell ' + L.sw.toFixed(1) + ' meet the thresholds');
    check(shellH + 2 * T.SHELL_MARGIN <= s[1] - T.BAR_H + 1e-6, s[0] + 'x' + s[1] + ' bar: the shell fits above the bar');
  } else if (L.place === 'below') {
    check(shellH + 2 * T.SHELL_MARGIN <= s[1] - T.FAB_BAND + 1e-6, s[0] + 'x' + s[1] + ' float: the shell leaves the floating button its band');
  } else {
    check(shellH + 2 * T.SHELL_MARGIN <= s[1] + 1e-6 && (s[0] - L.sw) / 2 >= T.FAB_SIDE, s[0] + 'x' + s[1] + ' float: the shell fits the height, the button has a side gutter');
  }
  check(L.sw <= s[0] - 2 * T.SHELL_MARGIN + 1e-6, s[0] + 'x' + s[1] + ' the shell fits the width');
});

console.log('-- the safe area');
eq(P.layout(390, 844, { t: 0, r: 0, b: 34, l: 0 }).chrome, 'bar', '390x844 with a 34 px home indicator stays a bar');
eq(P.layout(375, 667, { t: 0, r: 0, b: 34, l: 0 }).chrome, 'float', '375x667 with an inset is still float');
const tight = P.layout(390, 760, null);
const tightIns = P.layout(390, 760, { t: 0, r: 0, b: 34, l: 0 });
check(tight.chrome === 'bar' && tightIns.chrome === 'float', '390x760: the inset takes the gap below the threshold');
const withSide = P.layout(844, 390, { t: 0, r: 47, b: 21, l: 47 });
check(withSide.chrome === 'float' && withSide.sw <= 844 - 94 - 12 && withSide.sw * T.SHELL_RATIO <= 390 - 21 - 12 + 1e-6, 'landscape notch insets shrink the usable area');

console.log('-- hysteresis');
let h0 = 0;
for (let h = 700; h < 780; h++) if (P.layout(390, h, null, '').chrome === 'bar') { h0 = h; break; }
check(h0 > 700, 'the bar starts at some height (' + h0 + ')');
const lower = P.layout(390, h0 - 4, null, 'bar'), none = P.layout(390, h0 - 4, null, 'float');
check(lower.chrome === 'bar' && none.chrome === 'float', 'a shown bar survives a few px less height; a float does not become a bar there');
check(P.layout(390, h0 - (T.SHOW_CLEAR - T.KEEP_CLEAR) * 2 - 4, null, 'bar').chrome === 'float', 'a bar goes after the hysteresis is used up');
let keptLow = 1e9;
for (let h = 560; h <= 1000; h++) { const L = P.layout(390, h, null, 'bar'); if (L.chrome === 'bar') keptLow = Math.min(keptLow, L.gap - T.SELECT_TAP_REACH); }
check(keptLow >= T.KEEP_CLEAR - 1e-6 && T.KEEP_CLEAR < T.SHOW_CLEAR, 'a kept bar never has less than ' + T.KEEP_CLEAR + ' px under the tap zone (lowest ' + keptLow.toFixed(1) + ')');

console.log('-- a sweep');
let bad = 0, bars = 0;
for (let w = 280; w <= 599; w += 7) {
  for (let h = 480; h <= 1000; h += 9) {
    const L = P.layout(w, h, null, '');
    if (!(L.sw > 0) || L.sw > w - 2 * T.SHELL_MARGIN + 1e-6) bad++;
    if (L.chrome === 'bar') {
      bars++;
      if (L.gap - T.SELECT_TAP_REACH < T.SHOW_CLEAR - 1e-6 || L.sw < T.MIN_SHELL_W || L.sw * T.SHELL_RATIO + 2 * T.SHELL_MARGIN > h - T.BAR_H + 1e-6) bad++;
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

if (failures) { console.log('phone_shell_test: FAILED ' + failures + ' of ' + checks); process.exit(1); }
console.log('phone_shell_test: PASS (' + checks + ' checks)');
