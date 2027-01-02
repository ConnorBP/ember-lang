// lib.mjs - what the browser tests share: a page server and Chromium (HS) behind tools/display/gl/cdp.mjs, on free ports. No fixed waits: states are waited for.
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { serve } from './server.mjs';
import { launch, endBrowser, sleep } from '../../../tools/display/gl/cdp.mjs';
import tidy from '../../../tools/test_tmp/tidy.cjs';

export const WINDOW = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
export { sleep };
export const freePort = () => new Promise((r) => { const s = net.createServer().listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => r(p)); }); });

/** routes of the unbundled host and the stand-in; dist = the folder of the built files (EW_DIST), when there is one. */
export function routes(dist, extra = {}) {
  const r = { '/host/': path.join(WINDOW, 'host'), '/web/': path.join(WINDOW, 'web'), '/tests/': path.join(WINDOW, 'tests'), '/sample/': path.join(WINDOW, 'sample') };
  if (dist) r['/dist/'] = dist;
  return { ...extra, ...r };           // (the more special places first: the first prefix that fits is the one)
}

export async function session({ dist, flags = [], extra = {} } = {}) {
  if (!process.env.HS) throw new Error('set HS to the browser (as for tools/page_check)');
  if (typeof WebSocket === 'undefined') throw new Error('this Node has no WebSocket of its own: use Node 22, or node --experimental-websocket on Node 20');
  const srv = await serve(routes(dist, extra));
  const port = await freePort();
  const profile = tidy.mk('ew-browser-');
  const g = await launch(path.join(profile, 'p'), port, ['--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist', ...flags]);
  const waitFor = async (expr, ms = 60000) => { for (let t = 0; t < ms; t += 25) { let v; try { v = await g.ev('(' + expr + ')'); } catch (e) { v = false; } if (v) return v; await sleep(25); } throw new Error('timed out waiting for ' + expr); };
  const size = async (width, height, ratio = 1) => { await g.send('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: ratio, mobile: false }); };
  const shot = async (file) => { const r = await g.send('Page.captureScreenshot', { format: 'png', captureBeyondViewport: false }); fs.writeFileSync(file, Buffer.from(r.result.data, 'base64')); };
  const open = async (url) => { await g.nav(srv.url + url); await waitFor('window.TREADY === true'); };
  const key = async (type, code, key, vk, extra = {}) => g.send('Input.dispatchKeyEvent', { type, code, key, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk, ...extra });
  const mouse = async (type, x, y, extra = {}) => g.send('Input.dispatchMouseEvent', { type, x, y, ...extra });
  const close = async () => { try { g.close(); } catch (e) { /* gone */ } await endBrowser(port); await srv.close(); };
  return { g, srv, waitFor, size, shot, open, close, key, mouse, ev: g.ev, send: g.send, port };
}
