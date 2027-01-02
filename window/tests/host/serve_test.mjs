// The little server of the sample (window/sample/serve.mjs) as a process of its own: an address that is none is refused and the server goes on. Control: the server as it was, which ends.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const FILE = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..', 'sample', 'serve.mjs');

export async function serveProblems(file) {
  const bad = [], child = spawn(process.execPath, [file, '0'], { stdio: ['ignore', 'pipe', 'ignore'] });
  let ended = false; const gone = new Promise((r) => child.on('exit', () => { ended = true; r(0); }));
  try {
    const at = await new Promise((r) => { let t = ''; child.stdout.on('data', (d) => { t += d; const m = /http:\/\/127\.0\.0\.1:\d+/.exec(t); if (m) r(m[0]); }); gone.then(() => r('')); });
    if (!at) return ['the server did not start'];
    const ask = async (p) => { const a = await Promise.race([fetch(at + p, { redirect: 'manual' }).then((x) => x.status, () => 0), gone]); return ended ? 0 : a; };
    for (const [p, want] of [['/sample/%', 400], ['/%E0%A4', 400], ['/sample/%00', 400], ['/sample/..%2f..%2fREADME.md', 404], ['/sample/..%2fsample_x', 404], ['/nowhere', 404], ['/sample/serve.mjs', 200]]) {
      const got = await ask(p);
      if (got !== want) bad.push(`${p}: ${got || 'the server is gone'}, wanted ${want}`);
    }
  } finally { if (!ended) { child.kill(); await gone; } }
  return bad;
}

export async function serveTests(s) {
  s.eq(await serveProblems(FILE), [], 'the sample server: an address with a lone %, with a zero byte or out of its folders is refused, and it goes on');
  const text = fs.readFileSync(FILE, 'utf8'), old = text.replace(/let url = '';\n.*\n.*\n/, "const url = decodeURIComponent(req.url.split('?')[0]);\n");
  const copy = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'ew-serve-')), 'serve.mjs'); fs.writeFileSync(copy, old);
  s.control(old === text ? [] : await serveProblems(copy), 'the server that reads an address without a look');
}
