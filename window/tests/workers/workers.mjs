// workers.mjs - starts tests/workers/worker.mjs with the built files (EW_DIST) in workerd, the runtime of Cloudflare Workers, on this machine: `wrangler dev`
// in local mode, no login. EW_WRANGLER names the folder of the package wrangler (npm install wrangler@4.172.1 somewhere, then .../node_modules/wrangler).
// It needs Node 22.12 or newer: EW_WRANGLER_NODE names that program when the tests themselves run on an older one.
import fs from 'node:fs';
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { DIST, WINDOW, proofData } from '../wasm/data.mjs';
import tidy from '../../../tools/test_tmp/tidy.cjs';

const freePort = () => new Promise((r) => { const s = net.createServer().listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => r(p)); }); });
const START_MS = 180000;      // the first start unpacks and bundles; this is only the end of the patience

const OWN = () => ({
  'proof.mjs': path.join(WINDOW, 'tests/wasm/proof.mjs'), 'check_run.mjs': path.join(WINDOW, 'sample/check_run.mjs'), 'worker.mjs': path.join(WINDOW, 'tests/workers/worker.mjs'),
  'data.json': Buffer.from(JSON.stringify(proofData())),
});

/** Starts the Worker; gives { url, get(path), post(path, body), stop() }. The folder it runs in is left lying in the folder for temporary files. The two built files
 *  lie in it, and `files`: name -> a path to copy or the bytes (a Buffer); `main` is the Worker's own file. Without them it is the Worker of this folder. */
export async function startWorker({ files = OWN(), main = 'worker.mjs' } = {}) {
  const wrangler = process.env.EW_WRANGLER, node = process.env.EW_WRANGLER_NODE || process.execPath;
  if (!wrangler || !fs.existsSync(path.join(wrangler, 'bin/wrangler.js'))) throw new Error('set EW_WRANGLER to the folder of the package wrangler (npm install wrangler@4.172.1)');
  const dir = tidy.mk('ew-worker-');
  for (const f of ['ember_window.mjs', 'ember_window.wasm']) fs.copyFileSync(path.join(DIST, f), path.join(dir, f));
  for (const [name, from] of Object.entries(files)) {
    fs.mkdirSync(path.dirname(path.join(dir, name)), { recursive: true });
    if (typeof from === 'string') fs.copyFileSync(from, path.join(dir, name)); else fs.writeFileSync(path.join(dir, name), from);
  }
  fs.writeFileSync(path.join(dir, 'wrangler.json'), JSON.stringify({ name: 'ew-test', main, compatibility_date: '2026-12-01', rules: [{ type: 'CompiledWasm', globs: ['**/*.wasm'], fallthrough: true }] }));
  const port = await freePort(), inspector = await freePort();
  const env = { ...process.env, WRANGLER_SEND_METRICS: 'false', CI: '1', NO_COLOR: '1', XDG_CONFIG_HOME: path.join(dir, 'config'), WRANGLER_LOG_PATH: path.join(dir, 'logs') };
  const p = spawn(node, [path.join(wrangler, 'bin/wrangler.js'), 'dev', '--local', '--ip', '127.0.0.1', '--port', String(port), '--inspector-port', String(inspector), '--show-interactive-dev-session=false'], { cwd: dir, env, stdio: ['ignore', 'pipe', 'pipe'] });
  let said = ''; for (const s of [p.stdout, p.stderr]) s.on('data', (d) => { said += d; });
  const gone = () => p.exitCode !== null || p.signalCode !== null;
  const stop = async () => { if (gone()) return; p.kill('SIGTERM'); for (let t = 0; t < 15000 && !gone(); t += 50) await new Promise((r) => setTimeout(r, 50)); if (!gone()) p.kill('SIGKILL'); };
  process.on('exit', () => { if (!gone()) p.kill('SIGKILL'); });
  const url = 'http://127.0.0.1:' + port;
  for (let t = 0; ; t += 200) {
    if (gone() || t > START_MS) { await stop(); throw new Error('wrangler dev did not start:\n' + said.slice(-3000)); }
    try { if ((await fetch(url + '/ready')).status === 200) break; } catch (e) { /* not yet */ }
    await new Promise((r) => setTimeout(r, 200));
  }
  const answer = async (r) => { const t = await r.text(); if (r.status !== 200) throw new Error(r.status + ': ' + t.slice(0, 1000)); return JSON.parse(t); };
  return { url, stop, get: async (where) => answer(await fetch(url + where)), post: async (where, body) => answer(await fetch(url + where, { method: 'POST', body })) };
}
