// node guard_check.mjs : the shader guard's news reaches the player on the REAL console page (app.js updateGpuNote, shader.js EPS.notices, render.js shadeNotice):
// each cause is forced and the page must say it in plain words with TRY AGAIN and CARRY ON; TRY AGAIN must lift it, CARRY ON must close it for good.
//   HS=/usr/bin/chromium OUT=/some/dir [PORT=9591 DBG=9593] node tools/page_check/guard_check.mjs [repo_root]
// Causes: stopped (the marker of a run that stopped the device is in the guard's record: the cart is locked), slow (every picture counts as slow: the limits are
// given through window.EPS_PACE_LIMITS), refused (the chip's compiler answers no for every shader). Desktop 1280x900 and a phone 390x844; pictures in OUT/shots.
// A page without WebGL2 cannot draw shaders on the chip at all: the check says so and stops (nothing to force there).
import fs from 'node:fs';
import path from 'node:path';
import { start, sleep } from './lib_author.mjs';

const S = start(9591, 9593);
await S.begin();
const { check, ev, evj, wait, section } = S;
const PLASMA = fs.readFileSync(path.join(S.root, 'console', 'examples', 'shaders', 'plasma.ember'), 'utf8');
const loadPlasma = async () => {
  await ev('EP.App.editor().setValue(' + JSON.stringify(PLASMA) + ')');
  const t0 = await ev('EP.App.M ? EP.App.M._ec_stat(0) : 0');
  await ev("EP.App.compile('edit')");
  await wait('EP.App.state.loaded && EP.App.state.errCount === 0 && EP.App.M._ec_stat(0) >= ' + (t0 > 10 ? 1 : t0 + 3), 20000);
  await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
};
const note = () => evj("(function () { const n = document.getElementById('gpuNote'); return { hidden: n.hidden, kind: n.dataset.kind || '', msg: document.getElementById('gpuMsg').textContent }; })()");
const texts = () => evj('EPS.notices');
// a software chip on a busy machine really is too slow, and the page then rightly says so: where another cause is looked at, no picture counts as slow
const CALM = 'window.EPS_PACE_LIMITS = { slowMs: 1e9, slowRun: 1e9, badMs: 1e9, recoverMs: 1e9 }';

for (const [label, w, h, mobile] of [['desktop', 1280, 900, false], ['phone', 390, 844, true]]) {
  const T = (s) => label + ': ' + s;
  await section(T('guard'), async () => {
    check(await S.boot(w, h, mobile), T('the page loads'));
    await ev(CALM);
    await loadPlasma();
    const gl = await ev("!!(EP.App.renderer() && EP.App.renderer().isGL && EP.App.renderer().gl && typeof WebGL2RenderingContext !== 'undefined' && EP.App.renderer().gl instanceof WebGL2RenderingContext)");
    if (!gl) { check(true, T('no WebGL2 in this browser: nothing to force (the chip is not used)')); return; }
    check((await note()).hidden === true, T('a good run says nothing'));
    const N = await texts();

    // -- stopped: the guard's record holds the key of a run that stopped the device
    await wait("(localStorage.getItem('ember.shader.good') || localStorage.getItem('ember.shader.booting') || '').length > 0", 20000);
    const key = await ev("(localStorage.getItem('ember.shader.good') || localStorage.getItem('ember.shader.booting') || '').split('\\n')[0]");
    check(key.length > 0, T('the guard keeps the key of the cart it has seen (' + key.slice(0, 20) + '...)'));
    check(await S.boot(w, h, mobile), T('the page loads again (its store is cleared)'));
    await ev(CALM);
    await ev("localStorage.setItem('ember.shader.quarantine', " + JSON.stringify(key) + ")");
    await loadPlasma();
    check(await wait("!document.getElementById('gpuNote').hidden", 10000), T('stopped: the page tells the player'));
    let n = await note();
    check(n.kind === 'stopped' && n.msg === N.stopped, T('stopped: in plain words (' + n.msg.slice(0, 60) + '...)'));
    check(/stopped your device/.test(n.msg) && n.msg.length < 200, T('stopped: it says what happened'));
    await S.shot(label + '_guard_stopped');
    const m = await evj("(function () { const r = document.getElementById('gpuTry').getBoundingClientRect(), b = document.getElementById('gpuNote').getBoundingClientRect(); return { h: r.height, right: b.right, iw: innerWidth, vis: r.width > 0 }; })()");
    check(m.vis && m.h >= (mobile ? 44 : 38) && m.right <= m.iw, T('TRY AGAIN is a real target inside the page (' + Math.round(m.h) + ' px)'));
    await S.pressSel('#gpuTry');
    check(await wait("document.getElementById('gpuNote').hidden === true", 10000) && !(await ev("localStorage.getItem('ember.shader.quarantine') || ''")).includes(key), T('stopped: TRY AGAIN lifts the lock and the note goes'));
    check(await ev("(EP.App.renderer().shadeInfo().pace || {}).locked === false"), T('stopped: the cart is drawn by the chip again'));

    // -- slow: every picture counts as slow
    check(await S.boot(w, h, mobile), T('the page loads for the slow case'));
    await ev("window.EPS_PACE_LIMITS = { slowMs: 0, slowRun: 1, badMs: 1e9, recoverMs: 1e9 }");
    await loadPlasma();
    check(await wait("!document.getElementById('gpuNote').hidden", 15000), T('slow: the page tells the player'));
    n = await note();
    check(n.kind === 'slow' && n.msg === N.slow, T('slow: in plain words (' + n.msg.slice(0, 60) + '...)'));
    await S.shot(label + '_guard_slow');
    // the device stays slow: TRY AGAIN brings the note back (it is true again), CARRY ON closes it for good, and the Log holds the text once
    await S.pressSel('#gpuTry');
    check(await wait("!document.getElementById('gpuNote').hidden", 10000), T('slow: after TRY AGAIN on a device that is still slow the page says it again'));
    const cb = await evj("(function () { const r = document.getElementById('gpuCarry').getBoundingClientRect(), b = document.getElementById('gpuNote').getBoundingClientRect(); return { h: r.height, in: r.right <= b.right + 1 && r.bottom <= b.bottom + 1, text: document.getElementById('gpuCarry').textContent }; })()");
    check(cb.text === 'CARRY ON' && cb.h >= (mobile ? 44 : 38) && cb.in, T('slow: CARRY ON is a real target inside the note (' + Math.round(cb.h) + ' px)'));
    await S.pressSel('#gpuCarry'); await sleep(4000); // negative control: confirm the dismissed note stays hidden across slow frames
    check((await note()).hidden === true && (await ev("EP.App.renderer().shadeNotice()")) === 'slow', T('slow: after CARRY ON the note stays away while the game is still slow'));
    check((await ev("Array.prototype.filter.call(document.querySelectorAll('#logList > *'), function (x) { return x.textContent.indexOf(" + JSON.stringify(N.slow.slice(0, 40)) + ") >= 0; }).length")) === 1, T('slow: the Log holds the text once'));
    await ev("window.EPS_PACE_LIMITS = undefined");

    // -- refused: the chip's compiler says no
    check(await S.boot(w, h, mobile), T('the page loads for the refused case'));
    await ev("window.__gsp = WebGL2RenderingContext.prototype.getShaderParameter; WebGL2RenderingContext.prototype.getShaderParameter = function (s, p) { return p === this.COMPILE_STATUS ? false : window.__gsp.call(this, s, p); }");
    await loadPlasma();
    check(await wait("!document.getElementById('gpuNote').hidden", 15000), T('refused: the page tells the player'));
    n = await note();
    check(n.kind === 'refused' && n.msg === N.refused, T('refused: in plain words (' + n.msg.slice(0, 60) + '...)'));
    await S.shot(label + '_guard_refused');
    const said = await evj("Array.prototype.map.call(document.querySelectorAll('#logList > *'), function (x) { return x.textContent; }).filter(function (x) { return x.indexOf(" + JSON.stringify(N.refused.slice(0, 40)) + ") >= 0; })");
    check(said.length === 1 && /The reason: \S/.test(said[0]), T('refused: the Log has the text once, with the reason for the author (' + String(said[0]).slice(-60) + ')'));
    await ev("WebGL2RenderingContext.prototype.getShaderParameter = window.__gsp");
    await S.pressSel('#gpuTry');
    await wait("document.getElementById('gpuNote').hidden || document.getElementById('gpuNote').dataset.kind !== 'refused'", 10000);
    const nr = await note();
    check((nr.hidden || nr.kind !== 'refused') && (await ev("EP.App.renderer().shadeNotice()")) !== 'refused', T('refused: TRY AGAIN builds it again, the refusal is gone' + (nr.hidden ? '' : ' (the software chip of this machine may say "slow" now: ' + nr.kind + ')')));
    check(await ev("!EP.App.renderer().shadeInfo().error"), T('refused: no error is left'));
    check(S.errs().length === 0, T('no console error (' + S.errs().slice(0, 2).join(' ; ') + ')'));
  });
}
// The note in a game that stands in another site's page: the Sound button at the bottom of the picture stays free and can be pressed.
await section('embedded: the note and the Sound button', async () => {
  for (const [w, h] of [[640, 576], [480, 432]]) {
    await S.setViewport(w, h, false);
    await S.g.nav(S.BASE + '?embed=1&cart=hello&run=' + w);
    check(await wait('window.EP && EP.App && EP.App.state.loaded', 90000), 'embedded ' + w + ' x ' + h + ': the game loads');
    const look = () => evj("(function () { const n = document.getElementById('gpuNote'), b = document.getElementById('btnSound'); document.getElementById('gpuMsg').textContent = EPS.notices.slow; n.hidden = false; const a = n.getBoundingClientRect(), r = b.getBoundingClientRect(), at = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2); const o = { over: a.left < r.right && a.right > r.left && a.top < r.bottom && a.bottom > r.top, free: at === b || b.contains(at), seen: r.width > 0, game: document.documentElement.classList.contains('embed-game'), in: a.top >= 0 && a.bottom <= innerHeight }; n.hidden = true; return o; })()");
    const now = await look();
    check(now.game && now.seen && now.in && !now.over && now.free, 'embedded ' + w + ' x ' + h + ': the note does not cover Sound (' + JSON.stringify(now) + ')');
    await ev("(function () { const s = document.createElement('style'); s.textContent = 'html.embed-game:not(.embed-shell) .gpu-note { top: auto; bottom: 6px; }'; document.head.appendChild(s); return 1; })()");
    check((await look()).over, 'embedded ' + w + ' x ' + h + ': control, where the note stood before it covered the button');
  }
});
S.finish('guard_check');
