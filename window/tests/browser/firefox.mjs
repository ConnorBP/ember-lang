// FIREFOX=/usr/bin/firefox EW_DIST=... node window/tests/browser/firefox.mjs - the engine and the host in Firefox (headless, WebDriver BiDi, a new profile). The CI job `window` runs it, too. It asks
// what only another JavaScript engine can answer (T1, the greatest depth) and what only another browser's page can (the size of the canvas, keys, mouse, focus). A headless Firefox has WebGL only
// where the machine has a driver for it; without one a stand-in takes the drawing calls, nothing is looked at, and the last line says so. Needs Node 22.
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { suite } from '../host/check.mjs';
import { api, module, proofData } from '../wasm/data.mjs';
import { proof } from '../wasm/proof.mjs';
import { freePort, routes, sleep } from './lib.mjs';
import { proofFolder } from './real_test.mjs';
import { serve } from './server.mjs';
import { proofOfCompiled } from '../compiled/both.mjs';
import { games } from '../compiled/games.mjs';
import { someGames } from '../compiled/games_test.mjs';
import { gamesFolder, deepFindings } from '../compiled/workers_test.mjs';
import tidy from '../../../tools/test_tmp/tidy.cjs';

if (!process.env.FIREFOX || !process.env.EW_DIST) { console.error('set FIREFOX to the browser and EW_DIST to the built files'); process.exit(2); }

async function firefox() {
  const profile = tidy.mk('ew-firefox-'), port = await freePort();
  const off = ['app.update.enabled', 'toolkit.telemetry.enabled', 'datareporting.policy.dataSubmissionEnabled', 'browser.shell.checkDefaultBrowser', 'network.captive-portal-service.enabled', 'network.connectivity-service.enabled'];
  fs.writeFileSync(path.join(profile, 'user.js'), off.map((p) => `user_pref("${p}", false);\n`).join('') + 'user_pref("webgl.force-enabled", true);\n');
  const p = spawn(process.env.FIREFOX, ['--headless', '--no-remote', '--profile', profile, '--remote-debugging-port', String(port), 'about:blank'], { stdio: 'ignore', env: { ...process.env, MOZ_HEADLESS: '1', MOZ_HEADLESS_WIDTH: '1200', MOZ_HEADLESS_HEIGHT: '900' } });
  process.on('exit', () => { try { p.kill('SIGKILL'); } catch (e) { /* gone */ } });
  let ws = null;
  for (let i = 0; i < 600 && !ws; i++) { await sleep(100); ws = await new Promise((r) => { const w = new WebSocket(`ws://127.0.0.1:${port}/session`); w.onopen = () => r(w); w.onerror = () => r(null); }); }
  if (!ws) throw new Error('Firefox gave no answer in a minute');
  let id = 0; const waiting = new Map();
  ws.onmessage = (m) => { const d = JSON.parse(m.data), w = waiting.get(d.id); if (!w) return; waiting.delete(d.id); if (d.type === 'error') w[1](new Error(d.error + ': ' + d.message)); else w[0](d.result); };
  const send = (method, params = {}) => new Promise((r, j) => { waiting.set(++id, [r, j]); ws.send(JSON.stringify({ id, method, params })); });
  const version = (await send('session.new', { capabilities: {} })).capabilities.browserVersion, context = (await send('browsingContext.getTree')).contexts[0].context;
  const ev = async (text) => {
    const r = await send('script.evaluate', { expression: `Promise.resolve((0, eval)(${JSON.stringify(text)})).then((v) => JSON.stringify(v === undefined ? null : v))`, target: { context }, awaitPromise: true });
    if (r.type === 'exception') throw new Error(r.exceptionDetails.text); return JSON.parse(r.result.value);
  };
  const waitFor = async (text) => { for (let t = 0; t < 60000; t += 50) { let v = false; try { v = await ev(text); } catch (e) { /* not yet */ } if (v) return v; await sleep(50); } throw new Error('timed out waiting for ' + text); };
  const act = (...actions) => send('input.performActions', { context, actions });
  const mouse = (...actions) => act({ type: 'pointer', id: 'mouse', parameters: { pointerType: 'mouse' }, actions });
  const key = (type, value) => act({ type: 'key', id: 'keys', actions: [{ type, value }] });
  const close = async () => { try { await send('browser.close'); } catch (e) { /* it is gone */ } for (let t = 0; t < 5000 && p.exitCode === null; t += 50) await sleep(50); if (p.exitCode === null) p.kill('SIGKILL'); };
  return { version, activate: () => send('browsingContext.activate', { context }), ev, waitFor, act, mouse, key, close, open: async (url) => { await send('browsingContext.navigate', { context, url, wait: 'complete' }); await waitFor('window.TREADY === true'); } };
}

const t = suite('host and engine (Firefox)'), list = [...await games(), ...await someGames(12)], srv = await serve(routes(process.env.EW_DIST, { '/proof/': proofFolder(proofData()), '/games/': await gamesFolder(list) })), f = await firefox();
let drawn = true;
try {
  await f.open(srv.url + '/tests/compiled/page.html');
  const both = await f.ev('T.proof()'); t.eq(both.problems, [], `${list.length} games compiled ahead of time (twelve of them random), the same as the interpreter after every step`);
  t.eq(both, await proofOfCompiled(api, module, { games: list }), 'and the same as in Node');
  for (const [where, how] of [['a page', 'T.deep()'], ['a Web Worker', 'T.deepInWorker()']]) { const d = await f.ev(how); t.eq([Object.keys(d).length, deepFindings(d)], [7, []], `${where}: seven kinds of compiled recursion at the greatest depth end in a trap of the game (${Object.values(d).map((v) => v[0]).join(', ')} levels)`); console.log('     interpreted there: ' + JSON.stringify(Object.values(d).map((v) => v[2]))); }

  await f.open(srv.url + '/tests/browser/page.html?dist=1');
  await f.ev('T.setEngine("dist", "/dist/ember_window.wasm")');
  const there = await f.ev('T.proof("/proof/data.json")'), here = await proof(api, module, proofData());
  t.eq(there.problems, [], 'T1 in Firefox ' + f.version + ': the vectors, the bad logs, the type games, two games step by step and the run played in the sample');
  t.eq([there.engine, there.facts], [here.engine, here.facts], 'T1 the same hashes, results and units as in Node ' + process.version);
  const deep = 'fn f(n: i64) -> i64 { return f(n + 1) + 1; }\n@on_step fn t() { result(0, f(0)); }';
  t.eq(await f.ev(`(() => { const r = T.engine_.start({ source: ${JSON.stringify(deep)}, seed: 1, limits: { depth: 512 } }), s = r.step(); return [s, r.diagnostics().at(-1).text]; })()`), [2, '@on_step: stack overflow: call depth exceeded'], 'the greatest depth (512 calls) ends in a trap of the game, not in a stop of the engine');

  drawn = await f.ev('!!document.createElement("canvas").getContext("webgl2")');
  if (!drawn) await f.ev(`HTMLCanvasElement.prototype.getContext = function () { const c = this, G = WebGL2RenderingContext; return this.standIn || (this.standIn = new Proxy({}, { get: (t, p) => p === 'drawingBufferWidth' ? c.width : p === 'drawingBufferHeight' ? c.height : p in G ? G[p] : p === 'isContextLost' ? () => false : p === 'getExtension' ? () => null : () => 1 })); }; 1`);
  const frames = (n) => f.ev(`new Promise((r) => { let n = ${n}; const g = () => (n-- > 0 ? requestAnimationFrame(g) : r(1)); g(); })`), mount = (css) => f.ev(`(() => { const c = document.createElement('canvas'); c.width = 320; c.height = 180; c.style.cssText = 'position:static;width:auto;height:auto;' + ${JSON.stringify(css)}; T.canvas.replaceWith(c); T.canvas = c; T.mount({ view: { width: 320, height: 180, mode: 0 } }); return 1; })()`);
  for (const css of ['', 'width:50%', 'width:640px;height:360px;border:20px solid red;padding:9px']) {
    await mount(css); await frames(8);
    const [w, h, bw, bh, ratio] = await f.ev('(() => { const c = T.canvas, s = getComputedStyle(c); return [parseFloat(s.width), parseFloat(s.height), c.width, c.height, devicePixelRatio]; })()');
    t.ok(Math.abs(bw - w * ratio) <= 1 && Math.abs(bh - h * ratio) <= 1 && Math.abs(w / h - 16 / 9) < 0.02 && (css !== '' || w === 320), `a canvas with "${css}" is sharp and keeps its size`, [w, h, bw, bh].join(' '));
  }
  // (a headless Firefox does not always say that its window has the focus; the host takes the first real key for it)
  await f.activate(); await f.mouse({ type: 'pointerMove', x: 29 + 160, y: 29 + 90, duration: 0 }, { type: 'pointerDown', button: 0 }, { type: 'pointerUp', button: 0 });
  for (let i = 0; i < 50 && !(await f.ev('T.focus.at(-1) === true')); i++) { await f.key('keyDown', 'x'); await f.key('keyUp', 'x'); await frames(2); }
  await f.mouse({ type: 'pointerDown', button: 0 }); await frames(4);
  const last = () => f.ev('T.run.inputsSeen.at(-1)'), a = await last();
  t.eq([a.x, a.y, a.buttons, a.flags], [-640, -360, 1, 3], 'the mouse is right inside border and padding, a click is seen');
  await f.mouse({ type: 'pointerUp', button: 0 }); await f.key('keyDown', 'w'); await frames(4); await f.key('keyUp', 'w'); await f.key('keyDown', 'w'); await frames(4); const b = await last(); await f.key('keyUp', 'w');
  t.eq(b.keys, [26], 'a held key is in the record');
  await f.act({ type: 'wheel', id: 'wheel', actions: [{ type: 'scroll', x: 189, y: 119, deltaX: 0, deltaY: -100, duration: 0 }] }); await frames(4);
  t.eq(await f.ev('T.run.inputsSeen.reduce((n, r) => n + r.wheel, 0)'), 1, 'the wheel is in the record');
  t.eq(await f.ev('T.errors'), [], 'no error was told');
} catch (e) { t.ok(false, 'the test ran to its end', String((e && e.stack) || e)); } finally { await f.close(); await srv.close(); }
process.exit(t.done(`Firefox ${f.version}, ${drawn ? 'with its own WebGL' : 'WebGL is not there: a stand-in, nothing drawn was looked at'}`) ? 0 : 1);
