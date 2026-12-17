#!/usr/bin/env node
// embed_test.cjs <REPO>
// The pure rules of web/console/embed.js: which query turns the embed mode on, the cart looked up by name in the list it is given,
// sound on unless muted=1, the whole handheld asked for with shell=1, the frame size, and the layout chosen for a frame.
'use strict';
const path = require('path');
const REPO = path.resolve(process.argv[2] || '.');
const Embed = require(path.join(REPO, 'web', 'console', 'embed.js'));

let failures = 0;
function eq(a, b, what) { const x = JSON.stringify(a), y = JSON.stringify(b); if (x !== y) throw new Error(what + ': got ' + x + ', want ' + y); }
function test(name, fn) { try { fn(); console.log('ok   ' + name); } catch (e) { failures++; console.log('FAIL ' + name + ': ' + e.message); } }

test('no embed parameter is a normal page', () => {
  eq(Embed.parse(''), null, 'empty');
  eq(Embed.parse('?cart=hello&view=code&muted=0'), null, 'the other parameters alone');
  eq(Embed.parse('?embed=0'), null, 'embed=0');
  eq(Embed.parse('?embed=false'), null, 'embed=false');
});
test('embed: 1, true, yes, on or a bare embed turns it on; any other value leaves it off', () => {
  for (const v of ['1', 'true', 'YES', 'on', '']) if (Embed.parse('?embed=' + v) === null) throw new Error('embed=' + v + ' should be on');
  for (const v of ['0', 'false', 'no', 'off', '2', 'maybe']) eq(Embed.parse('?embed=' + v), null, 'embed=' + v);
});
test('link: on unless link=0 (or false, no, off)', () => {
  eq(Embed.parse('?embed=1').link, true, 'default');
  for (const v of ['0', 'false', 'no', 'off']) eq(Embed.parse('?embed=1&link=' + v).link, false, 'link=' + v);
  eq(Embed.parse('?embed=1&link=1').link, true, 'link=1');
});
test('embed=1 alone: game only, the bare screen, sound on, no cart, no frame', () => {
  eq(Embed.parse('?embed=1'), { view: 'game', shell: false, muted: false, cart: '', frame: null, link: true }, 'defaults');
  eq(Embed.parse('?embed'), { view: 'game', shell: false, muted: false, cart: '', frame: null, link: true }, 'a bare embed');
});
test('view: code, full and both are the code view; anything else is the game', () => {
  for (const v of ['code', 'CODE', 'full', 'both']) eq(Embed.parse('?embed=1&view=' + v).view, 'code', v);
  for (const v of ['game', '', 'nope']) eq(Embed.parse('?embed=1&view=' + v).view, 'game', 'view=' + v);
});
test('muted: sound is on as on the normal page; only an explicit on starts it muted', () => {
  for (const v of ['1', 'true', 'yes', 'on', 'ON']) eq(Embed.parse('?embed=1&muted=' + v).muted, true, 'muted=' + v);
  for (const v of ['0', 'false', 'no', 'off', 'FALSE', '', 'maybe']) eq(Embed.parse('?embed=1&muted=' + v).muted, false, 'muted=' + v);
  eq(Embed.parse('?embed=1&view=code&shell=1').muted, false, 'sound does not depend on the view or the shell');
  eq(Embed.parse('?embed=1&muted=1&shell=1').muted, true, 'muted with the shell');
});
test('shell: 1, full, true, yes or on shows the whole handheld; absent, 0 or anything else keeps the bare screen', () => {
  for (const v of ['1', 'full', 'FULL', 'true', 'yes', 'on']) eq(Embed.parse('?embed=1&shell=' + v).shell, true, 'shell=' + v);
  for (const v of ['0', 'false', 'no', 'off', '', 'maybe']) eq(Embed.parse('?embed=1&shell=' + v).shell, false, 'shell=' + v);
  eq(Embed.parse('?embed=1').shell, false, 'absent');
  eq(Embed.parse('?embed=1&shell=1&view=code').view, 'code', 'with the code view');
  eq(Embed.parse('?shell=1'), null, 'shell alone is not an embed');
});
test('border: full is an alias of shell=1; handheld is reserved (bare screen); an explicit border wins; unknown falls back to shell', () => {
  eq(Embed.parse('?embed=1&border=full').shell, true, 'border=full');
  eq(Embed.parse('?embed=1&border=FULL').shell, true, 'border=FULL');
  eq(Embed.parse('?embed=1&shell=1').shell, true, 'shell=1 unchanged');
  eq(Embed.parse('?embed=1&border=handheld').shell, false, 'border=handheld');
  eq(Embed.parse('?embed=1&border=handheld&shell=1').shell, false, 'handheld wins over shell=1');
  eq(Embed.parse('?embed=1&border=full&shell=0').shell, true, 'full wins over shell=0');
  eq(Embed.parse('?embed=1&border=bogus&shell=1').shell, true, 'unknown border, shell=1');
  eq(Embed.parse('?embed=1&border=bogus&shell=0').shell, false, 'unknown border, shell=0');
  eq(Embed.parse('?embed=1&border=bogus').shell, false, 'unknown border alone');
  eq(Embed.parse('?border=full'), null, 'border alone is not an embed');
});
test('frame: WxH within bounds, else ignored', () => {
  eq(Embed.parse('?embed=1&frame=320x180').frame, { w: 320, h: 180 }, '320x180');
  eq(Embed.parse('?embed=1&frame=1280X720').frame, { w: 1280, h: 720 }, 'capital X');
  for (const v of ['', '320', '320x', 'x180', '10x10', '9000x600', '320x180px', '-3x40', '3.5x40']) eq(Embed.parse('?embed=1&frame=' + v).frame, null, v);
});
test('the cart is looked up by name in the list it is given', () => {
  const ids = ['last_ember', 'hello', 'homefire', 'tiny_quest'];
  eq(Embed.resolveCart('hello', ids), { id: 'hello', found: true }, 'exact');
  eq(Embed.resolveCart('HomeFire', ids), { id: 'homefire', found: true }, 'case');
  eq(Embed.resolveCart('last-ember', ids), { id: 'last_ember', found: true }, 'dash for underscore');
  eq(Embed.resolveCart(' tiny quest ', ids), { id: 'tiny_quest', found: true }, 'a space for underscore, trimmed');
  eq(Embed.resolveCart('', ids), { id: 'last_ember', found: true }, 'no cart asked for: the first, no notice');
  eq(Embed.resolveCart('nope', ids), { id: 'last_ember', found: false }, 'unknown: the first, with a notice');
  eq(Embed.resolveCart('x', ['only']), { id: 'only', found: false }, 'a one-cart list');
});
test('layout: game view is always game', () => {
  eq(Embed.plan('game', 1280, 720, 1), { layout: 'game', tiny: false, compact: false, screenW: 1280, shell: false, shellW: 0 }, '1280x720');
  eq(Embed.plan('game', 400, 225, 1).compact, false, 'the game view has no toolbar');
  eq(Embed.plan('game', 320, 180, 1).tiny, true, 'a card');
  eq(Embed.plan('game', 400, 225, 1).tiny, true, 'a larger card');
  eq(Embed.plan('game', 640, 360, 1).tiny, false, 'a project frame');
});
test('layout: the code view is side by side when landscape, stacked when not, game when there is no room for an editor', () => {
  const layout = function (w, h, dpr) { return Embed.plan('code', w, h, dpr || 1).layout; };
  eq(layout(1000, 600), 'side', '1000x600');
  eq(layout(1280, 720), 'side', '1280x720');
  eq(layout(640, 360), 'side', '640x360');
  eq(layout(600, 300), 'side', '600x300, short but wide');
  eq(layout(480, 360, 2), 'side', '480x360 at dpr 2');
  eq(layout(800, 700), 'stack', 'not wider than tall by a quarter');
  eq(layout(400, 560), 'stack', '400x560');
  eq(layout(300, 400), 'game', 'too narrow');
  eq(layout(600, 200), 'game', 'too short for an editor');
  eq(layout(330, 300), 'game', 'neither beside nor above');
  eq(layout(320, 240), 'game', '320x240');
});
test('layout: the toolbar is compact when the editor is under 640 px wide', () => {
  eq(Embed.plan('code', 600, 300, 1).compact, true, '600x300: 440 beside the screen');
  eq(Embed.plan('code', 1000, 600, 1).compact, true, '1000x600: 520 beside the screen');
  eq(Embed.plan('code', 1280, 720, 1).compact, false, '1280x720: 640 beside the screen');
  eq(Embed.plan('code', 800, 700, 1).compact, false, '800x700 stacked: 800 wide');
  eq(Embed.plan('code', 400, 560, 1).compact, true, '400x560');
});
test('layout: the code screen is a whole number of device pixels per cell, fits, and leaves an editor', () => {
  const sizes = [[1000, 600], [1280, 720], [700, 520], [400, 560], [900, 900], [330, 300], [600, 300], [320, 240], [480, 360], [640, 360], [500, 260], [760, 480], [480, 270], [1920, 1080]];
  for (const dpr of [1, 1.25, 1.5, 2, 3]) {
    for (const [w, h] of sizes) {
      const p = Embed.plan('code', w, h, dpr), at = w + 'x' + h + ' at ' + dpr + ': ';
      if (p.layout === 'game') continue;
      const cells = Math.floor(p.screenW * dpr / 160);
      if (cells < 1) throw new Error(at + 'less than one device pixel per cell');
      if (Math.ceil(160 * cells / dpr) !== p.screenW) throw new Error(at + 'screenW ' + p.screenW + ' is not the box for ' + cells + ' cells');
      if (p.screenW > w) throw new Error(at + 'wider than the frame');
      const screenH = 144 * cells / dpr;
      const editorW = p.layout === 'side' ? w - p.screenW : w, editorH = p.layout === 'side' ? h - 130 : h - screenH - 130;
      if (screenH > h) throw new Error(at + 'screen taller than the frame');
      if (editorW < 320 || editorH < 120) throw new Error(at + 'editor ' + editorW + 'x' + editorH + ' in the ' + p.layout + ' layout');
    }
  }
});

const SHELL_ASPECT = 1.33, SHELL_SCREEN_SHARE = 0.792;
test('shell layout: the game view centres a handheld that fits the frame, with whole device pixels per cell', () => {
  eq(Embed.plan('game', 1280, 720, 1, true), { layout: 'game', tiny: false, compact: false, screenW: 320, shell: true, shellW: 406 }, '1280x720');
  eq(Embed.plan('game', 640, 360, 1, true).shell, true, '640x360 holds the handheld at one pixel per cell');
  eq(Embed.plan('game', 640, 360, 1, true).screenW, 160, '640x360 screen');
  const sizes = [[1280, 720], [640, 360], [375, 667], [390, 844], [800, 600], [1920, 1080], [300, 500], [250, 340], [1000, 400]];
  for (const dpr of [1, 1.25, 1.5, 2, 3]) {
    for (const [w, h] of sizes) {
      const p = Embed.plan('game', w, h, dpr, true), at = w + 'x' + h + ' at ' + dpr + ': ';
      if (!p.shell) continue;
      const cells = Math.floor(p.screenW * dpr / 160);
      if (cells < 1 || Math.ceil(160 * cells / dpr) !== p.screenW) throw new Error(at + 'screenW ' + p.screenW + ' is not whole cells');
      if (p.shellW > w || p.shellW * SHELL_ASPECT > h) throw new Error(at + 'handheld ' + p.shellW + ' wide does not fit');
      if (p.shellW * SHELL_SCREEN_SHARE < p.screenW) throw new Error(at + 'the handheld is too narrow for its screen box');
      if (p.screenW < 160) throw new Error(at + 'screen under 160 px');
    }
  }
});
test('shell layout: a frame too small for a playable handheld falls back to the bare screen', () => {
  for (const [w, h] of [[320, 180], [400, 225], [200, 300], [160, 144], [80, 72], [300, 200], [600, 250]]) {
    eq(Embed.plan('game', w, h, 1, true).shell, false, w + 'x' + h);
    eq(Embed.plan('game', w, h, 1, true), Embed.plan('game', w, h, 1), w + 'x' + h + ' is the bare plan');
  }
  eq(Embed.plan('game', 228, 296, 1, true).shell, true, 'the smallest frame with a handheld');
  eq(Embed.plan('game', 228, 295, 1, true).shell, false, 'one pixel too short');
  eq(Embed.plan('game', 227, 296, 1, true).shell, false, 'one pixel too narrow');
  eq(Embed.plan('game', 430, 563, 1, true).shellW, 204, 'one pixel short of the 406 wide handheld and its margins');
  eq(Embed.plan('game', 430, 564, 1, true).shellW, 406, 'the smallest frame with the 2x handheld');
});
test('shell layout: at a fractional pixel ratio the handheld needs whole device pixels per cell, so it needs a larger frame', () => {
  for (const dpr of [1.25, 1.5, 2.25]) {
    eq(Embed.plan('game', 640, 360, dpr, true).shell, false, '640x360 at ' + dpr + ' is the bare screen');
    eq(Embed.plan('game', 1280, 720, dpr, true).shell, true, '1280x720 at ' + dpr + ' holds the handheld');
    eq(Embed.plan('code', 1280, 720, dpr, true).shell, true, 'the code view at 1280x720 and ' + dpr);
  }
  for (const [dpr, shellW] of [[1.75, 233], [2.5, 244]]) eq(Embed.plan('game', 640, 360, dpr, true).shellW, shellW, '640x360 at ' + dpr + ' holds a handheld wider than the smallest');
  eq(Embed.plan('game', 349, 457, 1.25, true).shell, true, 'the smallest frame at 1.25');
  eq(Embed.plan('game', 296, 386, 1.5, true).shell, true, 'the smallest frame at 1.5');
});
test('shell layout: the code view puts the handheld beside the editor when wide, above it when tall', () => {
  const at = function (w, h, dpr) { return Embed.plan('code', w, h, dpr || 1, true); };
  eq(at(1280, 720).layout, 'side', '1280x720');
  eq(at(1280, 720).shell, true, '1280x720 holds the handheld');
  eq(at(1000, 600).layout, 'side', '1000x600');
  eq(at(1000, 600).shell, true, '1000x600 holds the handheld');
  eq(at(1000, 600).screenW, 320, '1000x600: two pixels per cell, the handheld is 406 px wide');
  eq(at(1100, 585).screenW, 320, "1100x585, the portfolio's frame on a smaller screen: two pixels per cell");
  eq(at(1280, 617).screenW, 320, "1280x617, the portfolio's frame on a 1080p screen: two pixels per cell");
  eq(at(1100, 564).screenW, 320, 'the 2x handheld from 564 px tall');
  eq(at(1100, 563).screenW, 160, 'one pixel short of it: one pixel per cell');
  eq(at(1920, 833, 1).screenW, 480, 'three pixels per cell from 833 px tall');
  eq(at(1100, 585, 2).screenW, 320, '1100x585 at a pixel ratio of 2: 640 device pixels wide, four per cell');
  eq(at(800, 1000).layout, 'stack', 'tall');
  eq(at(800, 1000).shell, true, 'tall holds the handheld');
  eq(at(1280, 720).compact, false, '856 px of editor');
  eq(at(700, 520).compact, true, 'a narrow editor beside the handheld');
});
test('shell layout: the code view falls back to the bare screen when the handheld leaves no editor', () => {
  for (const [w, h] of [[330, 300], [320, 240], [300, 400], [500, 500], [420, 380]]) {
    const p = Embed.plan('code', w, h, 1, true);
    eq(p.shell, false, w + 'x' + h);
    eq(p, Embed.plan('code', w, h, 1), w + 'x' + h + ' is the bare plan');
  }
});
test('shell layout: the editor beside or below the handheld keeps its size', () => {
  const sizes = [[1280, 720], [1000, 600], [900, 700], [800, 1000], [700, 520], [1920, 1080], [760, 480], [640, 700]];
  for (const dpr of [1, 1.5, 2, 3]) {
    for (const [w, h] of sizes) {
      const p = Embed.plan('code', w, h, dpr, true), at = w + 'x' + h + ' at ' + dpr + ': ';
      if (!p.shell) continue;
      const shellH = p.shellW * SHELL_ASPECT;
      const editorW = p.layout === 'side' ? w - p.shellW : w, editorH = p.layout === 'side' ? h - 130 : h - shellH - 130;
      if (p.shellW > w || shellH > h) throw new Error(at + 'handheld outside the frame');
      if (editorW < 320 || editorH < 120) throw new Error(at + 'editor ' + editorW + 'x' + editorH + ' in the ' + p.layout + ' layout');
    }
  }
});

console.log(failures ? 'embed_test: FAIL' : 'embed_test: PASS');
process.exit(failures ? 1 : 0);
