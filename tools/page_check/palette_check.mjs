// node palette_check.mjs : the Palette panel (web/console/ide_palette.js) on the REAL console page. Desktop 1280x900 and a phone 390x844.
//   HS=/usr/bin/chromium OUT=/some/dir [PORT=9581 DBG=9583] node tools/page_check/palette_check.mjs [repo_root]
// KILN STACK (a cart with its own palette, set again in @on_reload): the panel lists 16 colours with their names; a colour typed in the hex field is written as
// ONE edit that changes the six digits only (the text is byte for byte the text before, with those six characters different); the running game shows it
// (the hot swap); one Undo gives the old text back, byte for byte, and the panel follows; two changes are two Undo steps; two equal colours bring a warning.
// HELLO (no palette): the button gives it the console's own colours, named, and the game still compiles and shows them; Undo takes it away byte for byte.
// Phone: the panel opens as a sheet, nothing runs over the edge, every control is 44 px or more. Pictures go to OUT/shots.
import fs from 'node:fs';
import path from 'node:path';
import { start, sleep } from './lib_author.mjs';

const S = start(9581, 9583);
await S.begin();
const { check, ev, evj, wait, section } = S;
const text = () => ev('EP.App.editor().getValue()');
const rows = () => ev("document.querySelectorAll('#paletteBody .pl-row').length");
const live = (i) => evj("(function () { const M = EP.App.M, p = M._ec_palette_rgba(); return [M.HEAPU8[p + " + i + " * 4], M.HEAPU8[p + " + i + " * 4 + 1], M.HEAPU8[p + " + i + " * 4 + 2]]; })()");
// the state a check needs, waited for and never guessed by a time
const textIs = (t) => wait('EP.App.editor().getValue() === ' + JSON.stringify(t), 10000);
const hexIs = (i, v) => wait("document.querySelectorAll('.pl-hex')[" + i + "] && document.querySelectorAll('.pl-hex')[" + i + "].value === '" + v + "'", 10000);
const liveIs = (i, r, g, b) => wait("(function () { const M = EP.App.M, p = M._ec_palette_rgba() + " + i + " * 4; return M.HEAPU8[p] === " + r + " && M.HEAPU8[p + 1] === " + g + " && M.HEAPU8[p + 2] === " + b + "; })()", 20000);
const builds = () => ev("Array.prototype.filter.call(document.querySelectorAll('#logList li'), function (l) { return /^(hot-swapped|restarted|compiled)/.test(l.textContent); }).length");
const typeHex = async (i, v) => {
  await S.pressSel('.pl-hex', i);
  await ev("document.querySelectorAll('.pl-hex')[" + i + "].select()");
  await S.g.send('Input.insertText', { text: v });
  await S.key('Enter', 'Enter', 13);
  await sleep(300);
};
const focusEditor = () => ev('EP.App.editor().textarea.focus()');
// what a person presses in this tab: Ctrl+Z where the focus is, on a phone the button in the head of the sheet
const undo = async () => {
  const prev = await text();
  if (S.touch) await S.pressEl("document.querySelector('.ph-full .ph-head .ph-ibtn[aria-label^=Undo]')", 'Undo in the head of the sheet'); else await S.key('z', 'KeyZ', 90, 2);
  await wait('EP.App.editor().getValue() !== ' + JSON.stringify(prev), 5000);
  // Wait for the palette panel's debounced refresh so a stale .pl-hex cannot re-commit on blur.
  await wait(`(function () {
    const hs = document.querySelectorAll('#paletteBody .pl-hex');
    if (!hs.length) return true;
    const t = EP.App.editor().getValue().toLowerCase();
    return Array.prototype.every.call(hs, function (h) { return t.indexOf(h.value.toLowerCase()) >= 0; });
  })()`, 5000);
};
const openPanel = async (mobile) => {
  if (mobile) { await ev("EP.App.phone.open('palette')"); await wait("document.querySelector('#palettePanel').open", 10000); }
  else { await S.pressSel('#btnPalette'); await wait("document.querySelector('#palettePanel').open", 10000); }
};

for (const [label, w, h, mobile] of [['desktop', 1280, 900, false], ['phone', 390, 844, true]]) {
  const T = (s) => label + ': ' + s;
  await S.section(T('kiln stack'), async () => {
    check(await S.boot(w, h, mobile, 'kiln_stack'), T('the page loads with KILN STACK'));
    await openPanel(mobile);
    check(await wait("document.querySelector('#paletteBody .pl-open') && !document.querySelector('#paletteBody .pl-open').hidden", 15000), T('the palette is in another file: the panel says which and offers to open it'));
    await S.shot(label + '_palette_otherfile');
    await S.pressSel('#paletteBody .pl-open');
    check(await wait("document.querySelectorAll('#paletteBody .pl-row').length === 16", 15000), T('after opening that file the panel lists 16 colours'));
    const names = await evj("Array.prototype.map.call(document.querySelectorAll('#paletteBody .pl-name'), function (n) { return n.textContent; })");
    check(names[0] === 'SOOT' && names[15] === 'WHITEH', T('with the names of the cart (' + names.slice(0, 3).join(',') + '...)'));
    check((await ev("document.querySelectorAll('.pl-hex')[0].value")) === '0d0a0c', T('colour 0 shows its hex'));
    await S.shot(label + '_palette_open');
    const before = await text();
    await typeHex(13, 'ff0000');
    const after = await text();
    check(after === before.replace('e6732c*3:TERRAC', 'ff0000*3:TERRAC') && after !== before, T('one colour typed: the text changes by those six characters and nothing else (byte for byte)'));
    await liveIs(13, 255, 0, 0);
    const p = await live(13);
    check(p[0] === 255 && p[1] === 0 && p[2] === 0, T('the running game shows it (' + p.join(',') + ')'));
    check(await hexIs(13, 'ff0000'), T('the panel shows the new value'));
    const bg = (n) => ev("(function () { const e = Array.prototype.filter.call(document.querySelectorAll('.ed-hl .pn.sw-13'), function (x) { return x.textContent === 'TERRAC'; })[0]; return e ? getComputedStyle(e).backgroundColor : 'none'; })()");
    const bgIs = (col) => wait("(function () { const e = Array.prototype.filter.call(document.querySelectorAll('.ed-hl .pn.sw-13'), function (x) { return x.textContent === 'TERRAC'; })[0]; return e ? getComputedStyle(e).backgroundColor === " + JSON.stringify(col) + " : false; })()", 5000);
    check((await bg()) === 'rgb(255, 0, 0)', T('code colours: the name TERRAC in the editor is drawn in its new colour (' + (await bg()) + ')'));
    check(await ev("document.querySelectorAll('.ed-hl .pn').length >= 16"), T('code colours: the names of the palette text are drawn in their colours'));
    await ev("(function () { const ta = EP.App.editor().textarea, i = ta.value.indexOf('0d0a0c:SOOT'); const line = ta.value.slice(0, i).split('\\n').length; ta.scrollTop = Math.max(0, (line - 3) * 20); ta.dispatchEvent(new Event('scroll')); document.querySelector('.ed-hl').scrollIntoView({ block: 'start' }); })()");
    await S.g.send('Runtime.evaluate', { expression: 'new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))', awaitPromise: true });
    if (!mobile) await S.shot(label + '_code_colours');
    await S.shot(label + '_palette_changed');
    await undo();
    check(await textIs(before), T('one Undo gives the old text back, byte for byte'));
    check(await hexIs(13, 'e6732c'), T('the panel follows the Undo'));
    check(await bgIs('rgb(230, 115, 44)'), T('code colours: and the name goes back to its old colour (' + (await bg()) + ')'));
    // two changes: two steps
    await typeHex(1, '112233'); await wait("EP.App.editor().getValue().indexOf('112233:ASH') >= 0", 5000);
    await typeHex(2, '445566'); await wait("EP.App.editor().getValue().indexOf('445566') >= 0", 5000);
    const two = await text();
    await undo();
    check((await text()) === before.replace('1b1418:ASH', '112233:ASH') && (await text()) !== two, T('two changes are two Undo steps'));
    await undo();
    check(await textIs(before), T('and the second Undo gives the start'));
    // a wrong value changes nothing
    await typeHex(3, 'zzz');
    check(await textIs(before), T('a value that is not six hex digits changes nothing'));
    // a warning for two equal colours
    await typeHex(3, '2e2229');       // one step from colour 2 (2e2228)
    check(await wait("document.querySelector('#paletteBody .pl-w-same')", 3000), T('two colours that look the same bring a warning'));
    await S.shot(label + '_palette_warning');
    await undo();
    check(await textIs(before), T('undone'));
    // the picker's own events: input events (a drag) write nothing, the change event writes once
    await ev("(function () { const p = document.querySelectorAll('.pl-pick')[5]; p.value = '#123456'; p.dispatchEvent(new Event('input', { bubbles: true })); p.dispatchEvent(new Event('input', { bubbles: true })); })()");
    await sleep(300);
    check(await textIs(before), T('input events of the picker (a drag) write nothing'));
    await ev("document.querySelectorAll('.pl-pick')[5].dispatchEvent(new Event('change', { bubbles: true }))");
    const wantPick = before.replace(/bfa496/, '123456');
    const okPick = await wait("EP.App.editor().getValue() === " + JSON.stringify(wantPick) + " && EP.App.editor().ext.canUndo()", 10000);
    check(okPick, T('its change event writes once') + (okPick ? '' : ' (eq=' + ((await text()) === wantPick) + ', canUndo=' + (await ev('EP.App.editor().ext.canUndo()')) + ')'));
    await undo();
    check(await textIs(before), T('and one Undo takes it back'));
    if (mobile) {
      const m = await evj("(function () { const b = document.querySelector('#palettePanel').getBoundingClientRect(); const els = Array.prototype.slice.call(document.querySelectorAll('#paletteBody .pl-pick, #paletteBody .pl-hex')); return { over: document.documentElement.scrollWidth > innerWidth, small: els.filter(function (e) { return e.getBoundingClientRect().height < 40 || e.getBoundingClientRect().width < 40; }).length, n: els.length, right: Math.max.apply(null, els.map(function (e) { return e.getBoundingClientRect().right; })), iw: innerWidth }; })()");
      check(!m.over && m.small === 0 && m.right <= m.iw, T('390 px: no overflow, every control at least 40 px (' + JSON.stringify(m) + ')'));
    }
    check(S.errs().length === 0, T('no console error (' + S.errs().slice(0, 2).join(' ; ') + ')'));
  });
  await S.section(T('hello'), async () => {
    check(await S.boot(w, h, mobile, 'hello'), T('the page loads with HELLO'));
    await openPanel(mobile);
    check(await wait("document.querySelector('#paletteBody .pl-add') && !document.querySelector('#paletteBody .pl-add').hidden", 15000), T('a cart without a palette is offered one by a button'));
    const before = await text();
    const built = await builds();
    await S.pressSel('#paletteBody .pl-add');
    await wait("/fn load_palette/.test(EP.App.editor().getValue()) && document.querySelectorAll('#paletteBody .pl-row').length === 16", 10000);
    check(await wait("Array.prototype.filter.call(document.querySelectorAll('#logList li'), function (l) { return /^(hot-swapped|restarted|compiled)/.test(l.textContent); }).length > " + built, 20000), T('the cart is compiled again'));
    const after = await text();
    check(/fn load_palette\(\)/.test(after) && (after.match(/load_palette\(\);/g) || []).length === 2, T('the cart has load_palette, called in @entry and @on_reload'));
    check((await rows()) === 16, T('the panel lists 16 colours'));
    check((await ev("document.querySelectorAll('.pl-w:not(.pl-w-ok)').length")) === 0, T('the console\'s own colours, just given, bring no warning'));
    check(await ev("EP.App.state.errCount === 0"), T('the cart still compiles'));
    const p = await live(12);
    check(p[0] === 0xff && p[1] === 0xb5 && p[2] === 0x3d, T('the game still shows the console colours (' + p.join(',') + ')'));
    const names = await evj("Array.prototype.map.call(document.querySelectorAll('#paletteBody .pl-name'), function (n) { return n.textContent; })");
    check(names[9] === 'EMBER' && names[15] === 'TIDE', T('with the console names'));
    await S.shot(label + '_palette_added');
    await undo();
    check(await textIs(before), T('one Undo takes the palette away, byte for byte'));
    check(await wait("document.querySelector('#paletteBody .pl-add') && !document.querySelector('#paletteBody .pl-add').hidden", 5000), T('the panel offers it again'));
    check(S.errs().length === 0, T('no console error (' + S.errs().slice(0, 2).join(' ; ') + ')'));
  });
  // a cart that sets its palette at the start only: a changed colour is not seen until Reset, and the second button puts an end to that
  await S.section(T('set at the start only'), async () => {
    check(await S.boot(w, h, mobile, 'hello'), T('the page loads'));
    const cart = 'fn load_art() {\n    palette("' + Array(16).fill(0).map((_, i) => '1' + i.toString(16) + '2030').join(' ') + '");\n}\n@entry\nfn boot() -> i64 { load_art(); return 1; }\n@on_tick\nfn tick() { cls(3); }\n';
    await ev('EP.App.editor().setValue(' + JSON.stringify(cart) + ')'); await ev("EP.App.compile('edit')");
    await wait('EP.App.state.loaded && EP.App.state.errCount === 0', 20000);
    await openPanel(mobile);
    await wait("document.querySelectorAll('#paletteBody .pl-row').length === 16", 15000);
    await typeHex(3, 'c04020');
    check(await wait("!document.querySelector('.pl-reset').hidden && !document.querySelector('.pl-live').hidden", 15000), T('the panel says that the game needs a Reset, and offers to show changes at once'));
    await S.shot(label + '_palette_live');
    await S.pressSel('#paletteBody .pl-live');
    check(await wait("/@on_reload\\nfn palette_reloaded\\(\\) \\{\\n    load_art\\(\\);/.test(EP.App.editor().getValue())", 10000) && await liveIs(3, 0xc0, 0x40, 0x20), T('the function is added and the game shows the colour without a Reset'));
    await typeHex(3, '20a060');
    check(await liveIs(3, 0x20, 0xa0, 0x60) && await ev("document.querySelector('.pl-reset').hidden && document.querySelector('.pl-live').hidden"), T('the next colour is seen at once, and neither button is offered'));
    check(S.errs().length === 0, T('no console error (' + S.errs().slice(0, 2).join(' ; ') + ')'));
  });
}
S.finish('palette_check');
