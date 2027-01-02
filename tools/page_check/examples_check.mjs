// node examples_check.mjs : the examples of console/examples/ open as carts of the user's own, on the REAL console page: from the guide
// (OPEN AS A GAME beside every example the GPU Shaders page names) and from the Open panel (Examples). Desktop 1280x900 and a phone 390x844.
//   HS=/usr/bin/chromium OUT=/some/dir [PORT=9571 DBG=9573] node tools/page_check/examples_check.mjs [repo_root]
// Checks: the buttons are there; one click makes a My cart whose text is the example's text byte for byte; the example file itself is not touched;
// a second click makes a second cart with another name; the panel lists every example and opens the one picked; a failing fetch says so
// and makes no cart. Pictures go to OUT/shots.
import fs from 'node:fs';
import path from 'node:path';
import { start, sleep } from './lib_author.mjs';
import { GAMES, tool } from './person.mjs';

const S = start(9571, 9573);
await S.begin();
const { check, ev, evj, wait, section } = S;
const exFile = (id) => fs.readFileSync(path.join(S.root, 'web', 'console', 'examples', id + '.ember'), 'utf8');
const userCarts = async () => (await evj(GAMES)).map((x) => x.title).join('|');
const editorText = () => ev('EP.App.editor().getValue()');
const pickValue = () => ev('EP.App.state.cartId');

async function openGuide(phone) {
  if (phone) await ev("EP.App.phone.open('docs')"); else await ev(tool('docs'));
  check(await wait("document.querySelector('#docsRoot .dx-main')", 20000), 'the Docs build');
  // the page's row in the list of pages, once (on a phone the list is behind a button: the row is clicked where it is)
  const row = "Array.prototype.filter.call(document.querySelectorAll('.dx-prow'), function (x) { return /GPU Shaders/.test(x.querySelector('.dx-rtxt').textContent); })[0]";
  if (!(await wait('!!' + row, 5000))) { await S.pressSel('#dxTab-guide'); await wait('!!' + row, 15000); }
  if (phone) await ev('(' + row + ').click()'); else await S.pressEl(row, 'the page GPU Shaders in the list');
  check(await wait("document.querySelectorAll('.dx-openex').length >= 5", 20000), 'one click on the page GPU Shaders shows it with its buttons');
}

for (const [label, w, h, mobile] of [['desktop', 1280, 900, false], ['phone', 390, 844, true]]) {
  const T = (s) => label + ': ' + s;
  check(await S.boot(w, h, mobile), T('the page loads'));
  await section(T('guide button'), async () => {
    await openGuide(mobile);
    const n = await ev("document.querySelectorAll('code[data-example]').length"), b = await ev("document.querySelectorAll('.dx-openex').length");
    check(n >= 5 && b === n, T(n + ' examples named on the page, ' + b + ' buttons'));
    const names = await evj("Array.prototype.map.call(document.querySelectorAll('.dx-openex'), function (x) { return x.previousSibling.getAttribute('data-example'); })");
    check(names.indexOf('shader_mist') >= 0, T('the mist example has its button (' + names.join(',') + ')'));
    const before = await userCarts();
    const idx = names.indexOf('shader_mist');
    await S.pressSel('.dx-openex', idx);
    check(await wait("EP.App.state.cartId !== 'hello'", 15000), T('a click opens a new cart'));
    await wait("EP.App.state.loaded", 15000);
    const val = await pickValue();
    check(/^[a-z0-9_-]+$/.test(val) && (await userCarts()) !== before, T('the cart picker lists it (' + val + ')'));
    check((await editorText()) === exFile('shader_mist'), T('its text is the example, byte for byte'));
    check(await ev("EP.App.state.errCount === 0"), T('it compiles without errors'));
    check(await wait("document.querySelector('.dx-toast') && !document.querySelector('.dx-toast').hidden && /Made .* from the example/.test(document.querySelector('.dx-toast').textContent)", 5000), T('the docs say Made ... where the reader looks'));
    await S.shot(label + '_guide_opened');
    // again: another cart, another name
    await openGuide(mobile);
    await S.pressSel('.dx-openex', idx);
    check(await wait("EP.App.state.cartId !== " + JSON.stringify(val), 15000), T('a second click makes a second cart'));
    await wait("EP.App.state.loaded", 15000);
    const t = await userCarts(); const first = t.split('|').filter((x) => /mist/i.test(x));
    check(first.length === 2 && first[0] !== first[1], T('with another name: ' + first.join(' / ')));
    check(fs.readFileSync(path.join(S.root, 'console', 'examples', 'shaders', 'mist.ember'), 'utf8') === exFile('shader_mist'), T('the example file is untouched'));
  });
  await section(T('menu'), async () => {
    check(await S.boot(w, h, mobile), T('the page loads again'));
    if (mobile) { await ev("EP.App.phone.open('menu')"); await wait("document.getElementById('btnShare') && document.getElementById('btnShare').getClientRects().length > 0", 10000); }
    await S.pressSel('#btnGame');
    check(await wait("document.querySelector('.dlg-open-game [data-example]')", 10000), T('the Open panel has the examples'));
    const n = await ev("document.querySelectorAll('.dlg-open-game [data-example]').length"), want = JSON.parse(fs.readFileSync(path.join(S.root, 'web', 'console', 'examples', 'index.json'), 'utf8')).carts.length;
    check(n === want, T('it lists every example (' + n + ' of ' + want + ')'));
    check(await ev("(function () { const l = document.querySelector('.dlg-open-game .dlg-body'); return !!l && l.scrollHeight > l.clientHeight; })()"), T('the long list scrolls inside the panel'));
    check(await ev("(function () { const r = document.querySelector('.dlg-open-game').getBoundingClientRect(); return r.bottom <= innerHeight + 1 && r.right <= innerWidth + 1 && r.left >= 0 && r.top >= 0; })()"), T('the panel fits the window'));
    const plasma = "Array.prototype.filter.call(document.querySelectorAll('.dlg-open-game [data-example]'), function (b) { return /Plasma/.test(b.textContent); })[0]";
    await ev('(' + plasma + ").scrollIntoView({ block: 'center' })");
    const high = await ev('(' + plasma + ').getBoundingClientRect().height');
    check(high >= (mobile ? 44 : 32), T('the button is a real target (' + Math.round(high) + ' px)'));
    await S.shot(label + '_menu_dialog');
    if (!mobile) {   // keyboard: a word in the field leaves what fits, Enter opens the first of it
      await ev("(function () { const f = document.querySelector('.og-find'); f.focus(); f.value = 'plasma'; f.dispatchEvent(new Event('input')); })()");
      check((await ev("Array.prototype.filter.call(document.querySelectorAll('.dlg-open-game .og-game'), function (b) { return b.getClientRects().length > 0; }).length")) === 1, T('the field leaves the one that fits'));
      await S.key('Enter', 'Enter', 13);
    } else await S.pressEl(plasma, 'the example Plasma');
    check(await wait("EP.App.state.cartId !== 'hello'", 15000), T('the pick opens as a cart'));
    await wait("EP.App.state.loaded", 15000);
    check((await editorText()) === exFile('shader_plasma'), T('its text is the plasma example, byte for byte'));
    check(await ev("EP.App.state.errCount === 0"), T('it compiles'));
    await S.shot(label + '_menu_opened');
  });
  await section(T('refused'), async () => {
    // an example the server lacks: the page says so and makes no cart
    check(await S.boot(w, h, mobile), T('the page loads once more'));
    await ev("window.__f = window.fetch; window.fetch = function (u, o) { return /examples\\//.test(String(u)) ? Promise.resolve({ ok: false, status: 404 }) : window.__f(u, o); }");
    const before = await userCarts();          // (the Open panel fetches the list of examples: only after the server lacks them)
    await ev(tool('code'));
    await openGuide(mobile);
    await S.pressSel('.dx-openex', 0);
    check(await wait("/could not be opened/.test(document.body.innerText + ' ' + (document.getElementById('status') ? document.getElementById('status').textContent : ''))", 10000), T('the page says the example could not be opened'));
    check((await userCarts()) === before, T('no cart is made when the example cannot be fetched'));
  });
  check(S.errs().length === 0, T('no console error (' + S.errs().slice(0, 2).join(' ; ') + ')'));
}
S.finish('examples_check');
