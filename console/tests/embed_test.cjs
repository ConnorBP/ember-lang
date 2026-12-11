#!/usr/bin/env node
// embed_test.cjs <REPO>
// The pure rules of web/console/embed.js: which query turns the embed mode on, the cart looked up by name in the list it is given,
// muted by default, the frame size, and the layout chosen for a frame.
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
test('embed=1 alone: game only, muted, no cart, no frame', () => {
  eq(Embed.parse('?embed=1'), { view: 'game', muted: true, cart: '', frame: null, link: true }, 'defaults');
  eq(Embed.parse('?embed'), { view: 'game', muted: true, cart: '', frame: null, link: true }, 'a bare embed');
});
test('view: code, full and both are the code view; anything else is the game', () => {
  for (const v of ['code', 'CODE', 'full', 'both']) eq(Embed.parse('?embed=1&view=' + v).view, 'code', v);
  for (const v of ['game', '', 'nope']) eq(Embed.parse('?embed=1&view=' + v).view, 'game', 'view=' + v);
});
test('muted: only an explicit off turns sound on', () => {
  for (const v of ['0', 'false', 'no', 'off', 'FALSE']) eq(Embed.parse('?embed=1&muted=' + v).muted, false, 'muted=' + v);
  for (const v of ['1', 'true', '', 'maybe']) eq(Embed.parse('?embed=1&muted=' + v).muted, true, 'muted=' + v);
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
  eq(Embed.plan('game', 1280, 720, 1), { layout: 'game', tiny: false, compact: false, screenW: 1280 }, '1280x720');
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

console.log(failures ? 'embed_test: FAIL' : 'embed_test: PASS');
process.exit(failures ? 1 : 0);
