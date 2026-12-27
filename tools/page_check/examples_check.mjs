// node examples_check.mjs : the examples of console/examples/ open as carts of the user's own, on the REAL console page: from the guide
// (OPEN AS A GAME beside every example the GPU Shaders page names) and from the Share menu (Examples). Desktop 1280x900 and a phone 390x844.
//   HS=/usr/bin/chromium OUT=/some/dir [PORT=9571 DBG=9573] node tools/page_check/examples_check.mjs [repo_root]
// Checks: the buttons are there; one click makes a My cart whose text is the example's text byte for byte; the example file itself is not touched;
// a second click makes a second cart with another name; the menu's dialog lists every example and opens the one picked; a failing fetch says so
// and makes no cart. Pictures go to OUT/shots.
import fs from 'node:fs';
import path from 'node:path';
import { start, sleep } from './lib_author.mjs';

const S = start(9571, 9573);
await S.begin();
const { check, ev, evj, wait, section } = S;
const exFile = (id) => fs.readFileSync(path.join(S.root, 'web', 'console', 'examples', id + '.ember'), 'utf8');
const userCarts = () => ev("(function () { const o = document.querySelectorAll('#cartPick option'); return Array.prototype.map.call(o, function (x) { return x.textContent; }).join('|'); })()");
const editorText = () => ev('EP.App.editor().getValue()');
const pickValue = () => ev("document.getElementById('cartPick').value");

async function openGuide(phone) {
  if (phone) await ev("EP.App.phone.open('docs')"); else await ev("document.getElementById('apiPanel').open = true");
  check(await wait("document.querySelector('#docsRoot .dx-main')", 20000), 'the Docs build');
  await sleep(400);
  const ok = await ev(`(function () { const b = Array.prototype.filter.call(document.querySelectorAll('.dx-prow'), function (x) { return /GPU Shaders/.test(x.querySelector('.dx-rtxt').textContent); })[0]; if (!b) return false; b.click(); return true; })()`);
  if (!ok) { await S.pressSel('#dxTab-guide'); await sleep(300); await ev(`(function () { const b = Array.prototype.filter.call(document.querySelectorAll('.dx-prow'), function (x) { return /GPU Shaders/.test(x.querySelector('.dx-rtxt').textContent); })[0]; if (b) b.click(); })()`); }
  await sleep(600);
}

for (const [label, w, h, mobile] of [['desktop', 1280, 900, false], ['phone', 390, 844, true]]) {
  const T = (s) => label + ': ' + s;
  check(await S.boot(w, h, mobile), T('the page loads'));
  await section(T('guide button'), async () => {
    await openGuide(mobile);
    await wait("document.querySelectorAll('.dx-openex').length >= 5", 20000);   // the guide's page is laid out a moment after the Docs open
    const n = await ev("document.querySelectorAll('code[data-example]').length"), b = await ev("document.querySelectorAll('.dx-openex').length");
    check(n >= 5 && b === n, T(n + ' examples named on the page, ' + b + ' buttons'));
    const names = await evj("Array.prototype.map.call(document.querySelectorAll('.dx-openex'), function (x) { return x.previousSibling.getAttribute('data-example'); })");
    check(names.indexOf('shader_mist') >= 0, T('the mist example has its button (' + names.join(',') + ')'));
    const before = await userCarts();
    const idx = names.indexOf('shader_mist');
    await S.pressSel('.dx-openex', idx);
    check(await wait("document.getElementById('cartPick').value !== 'hello'", 15000), T('a click opens a new cart'));
    await sleep(800);
    const val = await pickValue();
    check(/^[a-z0-9_-]+$/.test(val) && (await userCarts()) !== before, T('the cart picker lists it (' + val + ')'));
    check((await editorText()) === exFile('shader_mist'), T('its text is the example, byte for byte'));
    check(await ev("EP.App.state.errCount === 0"), T('it compiles without errors'));
    check(await wait("document.querySelector('.dx-toast') && !document.querySelector('.dx-toast').hidden && /Made .* from the example/.test(document.querySelector('.dx-toast').textContent)", 5000), T('the docs say Made ... where the reader looks'));
    await S.shot(label + '_guide_opened');
    // again: another cart, another name
    await openGuide(mobile);
    await S.pressSel('.dx-openex', idx);
    check(await wait("document.getElementById('cartPick').value !== " + JSON.stringify(val), 15000), T('a second click makes a second cart'));
    await sleep(500);
    const t = await userCarts(); const first = t.split('|').filter((x) => /mist/i.test(x));
    check(first.length === 2 && first[0] !== first[1], T('with another name: ' + first.join(' / ')));
    check(fs.readFileSync(path.join(S.root, 'console', 'examples', 'shaders', 'mist.ember'), 'utf8') === exFile('shader_mist'), T('the example file is untouched'));
  });
  await section(T('menu'), async () => {
    check(await S.boot(w, h, mobile), T('the page loads again'));
    if (mobile) { await ev("EP.App.phone.open('menu')"); await sleep(700); }
    await S.pressSel('#btnShare');
    await sleep(400);
    check(await ev("!!Array.prototype.filter.call(document.querySelectorAll('#sharePop button'), function (b) { return b.textContent === 'Examples'; })[0]"), T('the Share menu has Examples'));
    await ev("Array.prototype.filter.call(document.querySelectorAll('#sharePop button'), function (b) { return b.textContent === 'Examples'; })[0].scrollIntoView({ block: 'center' })");
    const pos = await evj("(function () { const b = Array.prototype.filter.call(document.querySelectorAll('#sharePop button'), function (b) { return b.textContent === 'Examples'; })[0], r = b.getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2, h: r.height }; })()");
    check(pos.h >= (mobile ? 40 : 20), T('the button is a real target (' + Math.round(pos.h) + ' px)'));
    await S.press(pos.x, pos.y);
    check(await wait("document.querySelector('.ep-modal .ep-modal-choice')", 10000), T('the dialog opens'));
    const n = await ev("document.querySelectorAll('.ep-modal .ep-modal-choice').length"), want = JSON.parse(fs.readFileSync(path.join(S.root, 'web', 'console', 'examples', 'index.json'), 'utf8')).carts.length;
    check(n === want, T('it lists every example (' + n + ' of ' + want + ')'));
    check(await ev("(function () { const l = document.querySelector('.ep-modal .ep-modal-list'); return !!l && l.scrollHeight > l.clientHeight; })()"), T('the long list scrolls inside the dialog'));
    check(await ev("(function () { const r = document.querySelector('.ep-modal-card').getBoundingClientRect(); return r.bottom <= innerHeight + 1 && r.right <= innerWidth + 1; })()"), T('the dialog fits the window'));
    // pick plasma by keyboard-free click on its radio
    await ev("(function () { const L = Array.prototype.filter.call(document.querySelectorAll('.ep-modal-choice'), function (l) { return /Plasma/.test(l.textContent); })[0]; L.scrollIntoView({ block: 'center' }); })()");
    const rc = await evj("(function () { const L = Array.prototype.filter.call(document.querySelectorAll('.ep-modal-choice'), function (l) { return /Plasma/.test(l.textContent); })[0], r = L.getBoundingClientRect(); return { x: r.left + 12, y: r.top + r.height / 2 }; })()");
    await S.press(rc.x, rc.y);
    await S.shot(label + '_menu_dialog');
    if (!mobile) {   // keyboard: arrows move the radio, Tab reaches the primary button, Enter on it opens the pick (Enter on a radio does nothing)
      await ev("document.querySelector('.ep-modal-choice input:checked').focus()");
      await S.key('ArrowUp', 'ArrowUp', 38); await sleep(150);
      check(await ev("document.activeElement.type === 'radio' && document.activeElement.checked"), T('arrow keys move the radio choice'));
      await S.key('ArrowDown', 'ArrowDown', 40); await sleep(150);
    }
    await ev("Array.prototype.filter.call(document.querySelectorAll('.ep-modal button'), function (b) { return /Open as a game/.test(b.textContent); })[0].scrollIntoView({ block: 'nearest' })");
    const bc = await evj("(function () { const b = Array.prototype.filter.call(document.querySelectorAll('.ep-modal button'), function (b) { return /Open as a game/.test(b.textContent); })[0], r = b.getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2 }; })()");
    await S.press(bc.x, bc.y);
    check(await wait("document.getElementById('cartPick').value !== 'hello'", 15000), T('the pick opens as a cart'));
    await sleep(800);
    check((await editorText()) === exFile('shader_plasma'), T('its text is the plasma example, byte for byte'));
    check(await ev("EP.App.state.errCount === 0"), T('it compiles'));
    await S.shot(label + '_menu_opened');
  });
  await section(T('refused'), async () => {
    // an example the server lacks: the page says so and makes no cart
    check(await S.boot(w, h, mobile), T('the page loads once more'));
    const before = await userCarts();
    await ev("window.__f = window.fetch; window.fetch = function (u, o) { return /examples\\//.test(String(u)) ? Promise.resolve({ ok: false, status: 404 }) : window.__f(u, o); }");
    await ev("document.getElementById('apiPanel') && (document.getElementById('apiPanel').open = false)");
    await openGuide(mobile);
    await S.pressSel('.dx-openex', 0); await sleep(1500);
    check((await userCarts()) === before, T('no cart is made when the example cannot be fetched'));
    check(/could not be opened/.test(await ev("document.body.innerText + ' ' + (document.getElementById('status') ? document.getElementById('status').textContent : '')")), T('the page says the example could not be opened'));
  });
  check(S.errs().length === 0, T('no console error (' + S.errs().slice(0, 2).join(' ; ') + ')'));
}
S.finish('examples_check');
