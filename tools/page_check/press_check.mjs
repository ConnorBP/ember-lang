// node press_check.mjs : a press reaches what it was given to. On the REAL console page.
//   HS=/usr/bin/chromium OUT=/some/dir [PORT=9801 DBG=9803 ONLY=still] node tools/page_check/press_check.mjs [repo_root]
// A click counts only when the press and its release meet the same element, so a page that moves or draws a control anew between the two loses the press, in
// every browser. Three page checks went red now and then because of it (2026-12). Checked here, each with a control that must fail:
//   still   nothing on the page moves when it speaks by itself: the meter under the editor in its short and long forms, a status message of one row or two, the
//           backlight chip, the note about the sound, Run/Pause and Music on/off; at five widths. And with the real meter, over an edit and its hot swap.
//   sound   the first press on the page, held 100 ms, in a browser whose sound starts late (Firefox, Safari): the note must not push the toolbar away
//   palette a colour typed into its field and then a press on another colour, without Enter: the press arrives and the typed colour is written
//   files   a compile that ends while a tab of another file is being pressed (it draws the error count): the press still opens that file
//   phone   with the Screen or Share menu open in the More sheet, a tap on another button is that button's
import { start, sleep } from './lib_author.mjs';
import { tool } from './person.mjs';

const S = start(9801, 9803, ['--autoplay-policy=user-gesture-required']);
await S.begin();
const { check, ev, evj, wait, section } = S;
const HOLD = 100;   // ms between press and release, as a finger or a hand does it

// where every control stands on the page, and which of them another state of the page moves
const PLACES = `window.__places = function () { const o = {}; document.querySelectorAll('#toolbar button, .ws-tab, .codebar-tools button, #fileTabs button, #editorWrap, #statusbar, #statusChip, #logClear, #paletteBody button, #paletteBody input').forEach(function (e, i) {
  if (!e.getClientRects().length) return; const r = e.getBoundingClientRect(); o[i + ' ' + (e.id || e.textContent.trim().slice(0, 20) || e.className)] = [Math.round(r.left + scrollX), Math.round(r.top + scrollY)]; }); return o; };
  window.__moved = function (a, b) { return Object.keys(a).filter(function (k) { return !b[k] || b[k][0] !== a[k][0] || b[k][1] !== a[k][1]; }).map(function (k) { return k + ' ' + a[k] + ' -> ' + b[k]; }); }; 1`;
const SAYS = `(function () {
  const perf = document.getElementById('perf'), st = document.getElementById('statusText'), note = document.getElementById('soundNote'), run = document.getElementById('btnRun'), mark = document.querySelector('#tabLog .ws-mark'), bl = document.getElementById('blChip');
  const long = '127.5k u - 12.34 ms - interpreter, compiling - p99 21.5 ms handheld!, 41.9 ms web!';
  const states = {
    'the meter in its long form': function () { perf.textContent = long; }, 'the meter empty': function () { perf.textContent = ''; },
    'a status message of two rows': function () { st.textContent = new Array(9).join('two rows of words '); if (st.getClientRects()[0].width < 420) st.textContent = 'two rows of words, two rows of words, two rows of words'; },
    'the backlight chip': function () { bl.hidden = false; bl.textContent = 'backlight 12% + light'; }, 'the note about the sound': function () { note.hidden = false; },
    'Play in place of Pause': function () { EP.Ui.setIcon(run, 'play'); }, 'a mark on the Log': function () { mark.hidden = false; mark.textContent = '99+'; } };
  const keep = [perf.textContent, st.textContent, note.hidden, mark.hidden, bl.hidden], back = function () { perf.textContent = keep[0]; st.textContent = keep[1]; note.hidden = keep[2]; EP.Ui.setIcon(run, 'pause'); mark.hidden = keep[3]; bl.hidden = keep[4]; };
  const out = {};
  st.textContent = 'restarted'; keep[1] = 'restarted'; const a = __places();
  Object.keys(states).forEach(function (k) { states[k](); const m = __moved(a, __places()); if (m.length) out[k] = m.length + ' moved: ' + m[0]; back(); });
  return out; })()`;
// a page that moves: a status line that grows, and the note in a row of its own over the editor
const OLD = 'html:not(.ph):not(.embed) .statusbar { height: auto; } html .tb-note { display: block; position: static !important; height: 40px; }';
const oldCss = (on) => ev(on ? `(function () { const s = document.createElement('style'); s.id = 'oldCss'; s.textContent = ${JSON.stringify(OLD)}; document.head.appendChild(s); const n = document.getElementById('soundNote'), t = document.getElementById('toolbar'); t.parentNode.insertBefore(n, t); })()` : "(function () { document.getElementById('oldCss').remove(); document.getElementById('controls').appendChild(document.getElementById('soundNote')); })()");

await section('still', async () => {
  let seen = '';
  for (const w of [1440, 1280, 1120, 900, 640]) {
    check(await S.boot(w, 900, false, 'hello'), 'still, ' + w + ' px: the page loads');
    await ev(PLACES); await ev(tool('palette')); await wait("document.querySelector('#paletteBody .pl-add')", 15000);
    const m = await evj(SAYS);
    check(Object.keys(m).length === 0, 'still, ' + w + ' px: nothing moves when the page speaks by itself ' + JSON.stringify(m));
    await oldCss(true); seen += Object.keys(await evj(SAYS)).join(); await oldCss(false);
  }
  check(/two rows/.test(seen) && /note about/.test(seen), 'still: CONTROL, the page as it was does move (' + seen.slice(0, 160) + ')');
  // (the Log is open: a line comes at every build)
  // the real meter: it is short after a build and longer half a second later, at the start, after an edit and after the edit is taken back
  await S.boot(1280, 900, false, 'hello'); await ev(PLACES); await ev(tool('log')); await sleep(300);
  await ev(`(function () { const seen = window.__seen = { texts: {}, moved: [], n: 0 }; let a = null; (function look() { const b = __places(), p = document.getElementById('perf'); if (a) { const m = __moved(a, b); if (m.length) seen.moved.push(m[0]); } a = b; seen.texts[/p99/.test(p.textContent) ? 'long' : 'short'] = 1; seen.n++; requestAnimationFrame(look); })(); })()`);
  await wait('__seen.texts.long', 20000);
  const edit = async (t) => { const n = await ev("document.querySelectorAll('#logList li').length"); await ev(`(function () { const e = EP.App.editor(); e.textarea.setSelectionRange(0, 0); e.ext.apply(0, 0, ${JSON.stringify(t)}, 0, 0, 'type'); __seen.texts = {}; })()`); await wait("document.querySelectorAll('#logList li').length > " + n, 20000); return wait('__seen.texts.short && __seen.texts.long', 20000); };
  const both = (await edit('// one\n')) && (await edit('// two\n'));
  const r = await evj('({ moved: __seen.moved, n: __seen.n })');
  check(both && r.moved.length === 0, 'still: through two edits and their hot swaps the meter was short and long, and no control moved in ' + r.n + ' pictures ' + JSON.stringify(r.moved.slice(0, 3)));
});

await section('sound', async () => {
  // Chromium says "running" at once; Firefox and Safari say "suspended" for a moment and tell later. This page's sound does the same.
  const id = (await S.g.send('Page.addScriptToEvaluateOnNewDocument', { source: `(function () { const R = window.AudioContext, d = Object.getOwnPropertyDescriptor(BaseAudioContext.prototype, 'state'), born = new WeakMap();
    Object.defineProperty(BaseAudioContext.prototype, 'state', { configurable: true, get: function () { const t = born.get(this); return t && performance.now() - t < 400 ? 'suspended' : d.get.call(this); } });
    window.AudioContext = window.webkitAudioContext = new Proxy(R, { construct: function (T, a) { const c = Reflect.construct(T, a, T); born.set(c, performance.now()); setTimeout(function () { c.dispatchEvent(new Event('statechange')); }, 420); return c; } }); })();` })).result.identifier;
  for (const [name, old] of [['', false], ['CONTROL, the note in a row of its own', true]]) {
    for (const sel of ['#btnShare', '#btnPalette']) {
      await S.boot(1120, 900, false, 'hello');
      if (old) await oldCss(true);
      await ev("window.__note = 0; new MutationObserver(function () { if (!document.getElementById('soundNote').hidden) window.__note++; }).observe(document.getElementById('soundNote'), { attributes: true })");
      let lost = '';
      try { await S.pressEl(`document.querySelector('${sel}')`, sel, { hold: HOLD, answer: 1500 }); } catch (e) { lost = e.message; }
      check((await ev('window.__note')) > 0, 'sound: the note came with the first press, on ' + sel + (old ? ' (control)' : ''));
      check(old ? /was lost/.test(lost) : lost === '', 'sound: ' + (old ? name + ': the first press on ' + sel + ' is lost' : 'the first press on ' + sel + ' arrives') + ' ' + lost.slice(0, 200));
    }
  }
  await S.g.send('Page.removeScriptToEvaluateOnNewDocument', { identifier: id });
});

await section('palette', async () => {
  await S.boot(1280, 900, false, 'hello');
  await S.pressSel('#btnPalette');
  await wait("document.querySelector('#paletteBody .pl-add') && !document.querySelector('#paletteBody .pl-add').hidden", 15000);
  await S.pressSel('#paletteBody .pl-add');
  check(await wait("document.querySelectorAll('#paletteBody .pl-row').length === 16", 10000), 'palette: HELLO has a palette of its own');
  for (const [from, sel, to] of [[3, '.pl-hex', 5], [5, '.pl-hex', 4], [4, '.pl-pick', 9]]) {
    const hex = '31425' + from;
    await S.pressSel('.pl-hex', from);
    await ev(`document.querySelectorAll('.pl-hex')[${from}].select()`); await S.g.send('Input.insertText', { text: hex });
    let lost = ''; try { await S.pressEl(`document.querySelectorAll('${sel}')[${to}]`, sel + ' ' + to, { hold: HOLD, answer: 1500 }); } catch (e) { lost = e.message; }
    check(lost === '', 'palette: colour ' + from + ' typed, then a press on ' + sel + ' ' + to + ' arrives ' + lost.slice(0, 200));
    check((await ev('EP.App.editor().getValue()')).indexOf(hex) > 0 && (await ev(`document.querySelectorAll('.pl-hex')[${from}].value`)) === hex, 'palette: and the typed colour is in the code and in its field');
    if (sel === '.pl-hex') check(await ev(`document.activeElement === document.querySelectorAll('.pl-hex')[${to}]`), 'palette: the caret is in the field that was pressed');
    else await S.key('Escape', 'Escape', 27);
  }
});

await section('files', async () => {
  check(await S.boot(1280, 900, false, 'kiln_stack'), 'files: a cart of several files loads');
  const tab = (i) => `document.querySelectorAll('#fileTabs .ft-name')[${i}]`, active = () => ev('EP.App.session().active');
  if ((await ev("document.querySelectorAll('#fileTabs .ft-name').length")) < 2) {   // a second file is opened from the list
    await S.pressSel('#fileTabs .ft-files');
    await S.pressEl("Array.prototype.filter.call(document.querySelectorAll('#fileTabs .ft-pick'), function (b) { return b.textContent !== EP.App.session().active; })[0]", 'another file in the list');
    await wait("document.querySelectorAll('#fileTabs .ft-name').length > 1", 5000);
  }
  const a = await ev(tab(0) + ".querySelector('.ft-label').textContent"), b = await ev(tab(1) + ".querySelector('.ft-label').textContent");
  await S.pressEl(tab(0), 'the tab ' + a); await wait('EP.App.session().active === ' + JSON.stringify(a), 5000);
  await ev(`window.__tab = ${tab(1)}; EP.App.editor().ext.apply(0, 0, ${JSON.stringify('fn broken( {\n')}, 0, 0, 'type')`);
  let lost = ''; try { await S.pressEl(tab(1), 'the tab ' + b, { hold: HOLD, answer: 1500, during: () => ev("EP.App.compile('edit')") }); } catch (e) { lost = e.message; }
  check(await wait("document.querySelector('#fileTabs .ft-err')", 10000) && (await ev('!window.__tab.isConnected')), 'files: the compile found the error and the strip was drawn anew with its count');
  // what counts is the file: when the strip is drawn anew between down and up, the click falls on the new tab of the same file, and press() calls the old one lost
  check(await wait('EP.App.session().active === ' + JSON.stringify(b), 5000), 'files: the press on the tab ' + b + ' while that compile ran opens the file (' + (await active()) + ') ' + lost.slice(0, 200));
});

await section('phone', async () => {
  for (const [b, d, name] of [['#phScreen', '.dlg-screen', 'Screen and sound'], ['#btnShare', '.dlg-share', 'Share'], ['#btnGame', '.dlg-open-game', 'Open']]) {
    await S.boot(390, 844, true, 'hello');
    const open = async () => { await ev("EP.App.phone.open('menu')"); await S.pressSel('.ph-menu ' + b); return wait(`document.querySelector('${d}')`, 5000); };
    check(await open(), 'phone: ' + name + ' comes up over the More sheet');
    const r = await evj(`(function () { const r = document.querySelector('${d}').getBoundingClientRect(), b = document.querySelector('${d} .dlg-body'); return { bottom: Math.round(innerHeight - r.bottom), left: r.left, right: Math.round(innerWidth - r.right), top: r.top, scroll: b.scrollTop }; })()`);
    check(r.bottom === 0 && r.left === 0 && r.right === 0 && r.top >= 0 && r.scroll === 0, 'phone: from below, as wide as the screen, and it begins at its top ' + JSON.stringify(r));
    await S.pressSel(d + ' .dlg-x');
    check(await wait(`!document.querySelector('${d}')`, 5000) && (await ev('EP.App.phone.stack().join()')) === 'menu', 'phone: its X closes it, the More sheet is still open');
    check(await ev(`document.activeElement === document.querySelector('${b}')`), 'phone: and the focus is back on its button');
    await S.pressSel('.ph-menu #btnRun'); check(await wait('EP.App.state.paused', 5000), 'phone: a tap on Pause then pauses the game');
    await S.pressSel('.ph-menu #btnRun'); await wait('!EP.App.state.paused', 5000);
    await S.pressSel('.ph-menu .ph-opens[data-tool=log]');
    check(await wait("EP.App.phone.stack().join() === 'log'", 5000) && (await ev('EP.App.state.paused')) === false, 'phone: a tap on Log opens the Log (' + (await ev('EP.App.phone.stack().join()')) + ')');
  }
});
check(S.errs().length === 0, 'no console error (' + S.errs().slice(0, 2).join(' ; ') + ')');
S.finish('press_check');
