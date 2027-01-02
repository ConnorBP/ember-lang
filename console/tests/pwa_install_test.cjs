#!/usr/bin/env node
// pwa_install_test.cjs <REPO>
// The rules of the offer to install the app (tools/pwa/pwa_install.js): which browser can do what, when the page already runs as the app, when it
// may ask again after "not now", and what a damaged memory does. The page itself is checked in a real browser by
// tools/page_check/pwa_install_check.mjs. Prints `pwa_install_test: PASS` or exits 1. ASCII only.
'use strict';
const path = require('path');
const ROOT = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const P = require(path.join(ROOT, 'tools', 'pwa', 'pwa_install.js'));
let checks = 0, failures = 0;
const same = (got, want, what) => { checks++; if (JSON.stringify(got) !== JSON.stringify(want)) { failures++; console.log('FAIL ' + what + ': got ' + JSON.stringify(got) + ', want ' + JSON.stringify(want)); } };

const UA = {
  iphone: 'Mozilla/5.0 (iPhone; CPU iPhone OS 18_5 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.5 Mobile/15E148 Safari/604.1',
  iphoneChrome: 'Mozilla/5.0 (iPhone; CPU iPhone OS 18_5 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) CriOS/140.0.0.0 Mobile/15E148 Safari/604.1',
  mac: 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.5 Safari/605.1.15',
  macOld: 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/16.6 Safari/605.1.15',
  macChrome: 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0.0.0 Safari/537.36',
  macFirefox: 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10.15; rv:143.0) Gecko/20100101 Firefox/143.0',
  androidFirefox: 'Mozilla/5.0 (Android 15; Mobile; rv:143.0) Gecko/143.0 Firefox/143.0',
  androidChrome: 'Mozilla/5.0 (Linux; Android 15; Pixel 9) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0.0.0 Mobile Safari/537.36',
  windowsFirefox: 'Mozilla/5.0 (Windows NT 10.0; Win64; x64; rv:143.0) Gecko/20100101 Firefox/143.0'
};
const fam = (ua, touch) => P.family({ userAgent: ua, maxTouchPoints: touch || 0 });
same(fam(UA.iphone, 5), 'ios', 'Safari on an iPhone');
same(fam(UA.iphoneChrome, 5), 'ios', 'Chrome on an iPhone installs the same way');
same(fam(UA.mac, 5), 'ios', 'an iPad says it is a Mac, with touch');
same(fam(UA.mac, 0), 'mac-safari', 'Safari 18 on a Mac');
same(fam(UA.macOld, 0), '', 'Safari 16 on a Mac cannot');
same(fam(UA.macChrome, 0), '', 'Chrome on a Mac brings its own dialog');
same(fam(UA.macFirefox, 0), '', 'Firefox on a Mac cannot');
same(fam(UA.androidFirefox, 5), 'android-firefox', 'Firefox on Android');
same(fam(UA.androidChrome, 5), '', 'Chrome on Android brings its own dialog');
same(fam(UA.windowsFirefox, 0), '', 'Firefox on Windows cannot');
same(P.family({}), '', 'a browser that says nothing');
Object.keys(P.STEPS).forEach((k) => same(P.STEPS[k].length, 2, k + ' has two steps'));

const win = (modes, extra) => Object.assign({ matchMedia: (q) => ({ matches: modes.some((m) => q === '(display-mode: ' + m + ')') }), navigator: {}, document: { referrer: '' } }, extra || {});
same(P.runsAsApp(win(['browser'])), false, 'a page in a tab');
same(P.runsAsApp(win(['standalone'])), true, 'the installed app');
same(P.runsAsApp(win(['window-controls-overlay'])), true, 'the installed app with its own title bar');
same(P.runsAsApp(win(['fullscreen'])), false, 'a tab with something in full screen is not the app');
same(P.runsAsApp(win([], { navigator: { standalone: true } })), true, 'the home-screen app on an iPhone');
same(P.runsAsApp(win([], { document: { referrer: 'android-app://com.android.chrome/' } })), true, 'opened by an Android app package');
same(P.runsAsApp({ navigator: {}, document: {} }), false, 'a browser without matchMedia');

same(P.way({ asApp: true, dialog: {}, family: 'ios' }), '', 'the installed app is offered nothing');
same(P.way({ installed: true, dialog: {}, family: '' }), '', 'installed on this device, opened in a tab: nothing');
same(P.way({ dialog: {}, family: 'ios' }), 'dialog', 'the browser\'s dialog wins over steps');
same(P.way({ dialog: null, family: 'ios' }), 'steps', 'an iPhone gets the steps');
same(P.way({ dialog: null, family: '' }), '', 'no way to install: nothing');

const NOW = 1800000000000, DAY = 86400000;
let m = P.readMemory(null);
same(m, { no: 0, until: 0, seen: false }, 'a first visit');
same(P.mayAsk(m, NOW), true, 'may ask on a first visit');
m = P.afterNo(m, NOW);
same([P.mayAsk(m, NOW + 29 * DAY), P.mayAsk(m, NOW + 30 * DAY)], [false, true], 'the first no lasts 30 days');
m = P.afterNo(m, NOW);
same([P.mayAsk(m, NOW + 89 * DAY), P.mayAsk(m, NOW + 90 * DAY)], [false, true], 'the second no lasts 90 days');
m = P.afterNo(m, NOW);
same([P.mayAsk(m, NOW + DAY), P.mayAsk(m, NOW + 4000 * DAY)], [false, false], 'the third no is for good');
same(P.mayAsk({ no: 1, until: NOW + 5000 * DAY, seen: true }, NOW), true, 'a clock that ran years ahead does not silence it for ever');
for (const bad of ['', '{', '7', 'null', '[]', '{"no":"x","until":{}}', '{"no":-3,"until":-1}', '{"no":1e999}']) same(P.readMemory(bad), { no: 0, until: 0, seen: false }, 'damaged memory ' + bad);
same(P.readMemory(JSON.stringify(P.afterNo(P.readMemory(null), NOW))).no, 1, 'what is written is read back');
same(P.RULES.WAIT_FIRST >= 60000 && P.RULES.WAIT_AGAIN >= 3000, true, 'it never comes in the first minute of a first visit, and never at once');

console.log(checks + ' checks, ' + failures + ' failed');
console.log(failures ? 'pwa_install_test: FAIL' : 'pwa_install_test: PASS');
process.exit(failures ? 1 : 0);
