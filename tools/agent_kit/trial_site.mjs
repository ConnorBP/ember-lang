#!/usr/bin/env node
// trial_site.mjs PORT [REPO_ROOT] [OUT_DIR]: the site, staged from this checkout and served on 127.0.0.1:PORT, for trials of the agent kit with no access to the real site.
// Everything an agent fetches says the address it was fetched from: in the staged copy the public address is replaced by http://127.0.0.1:PORT in the kit (its
// DEFAULT_SITE), the agent page, the skills and llms.txt, and the manifest is made again for the changed files, so `init`, `update` and the links all stay on
// this site. Nothing of the real site is asked for. Prints the address of the agent page and the folder it stages into (it is not deleted).
//   node tools/agent_kit/trial_site.mjs 18800            # then: the agent page is http://127.0.0.1:18800/agent/
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import crypto from 'node:crypto';
import { execFileSync } from 'node:child_process';

const port = Number(process.argv[2]);
if (!Number.isInteger(port) || port < 1 || port > 65535) { console.error('usage: trial_site.mjs PORT [REPO_ROOT] [OUT_DIR]'); process.exit(2); }
const root = path.resolve(process.argv[3] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const out = process.argv[4] ? path.resolve(process.argv[4]) : fs.mkdtempSync(path.join(os.tmpdir(), 'ember-trial-site-'));
const site = path.join(out, 'site');
execFileSync('bash', [path.join(root, 'tools', 'stage_console_site.sh'), root, site], { stdio: ['ignore', 'ignore', 'inherit'] });

const PUBLIC = 'https://ember.segfault.site';
const LOCAL = 'http://127.0.0.1:' + port;
const manifestFile = path.join(site, 'agent', 'manifest.json');
const manifest = JSON.parse(fs.readFileSync(manifestFile, 'utf8'));
const sha = (b) => crypto.createHash('sha256').update(b).digest('hex');
const texty = (f) => /\.(html|md|mjs|js|json|txt)$/.test(f);
let changed = 0;
const patch = (file, rel) => {
  const before = fs.readFileSync(file, 'utf8');
  const after = before.split(PUBLIC).join(LOCAL);
  if (after === before) return;
  fs.writeFileSync(file, after);
  changed++;
  if (rel && manifest.files[rel]) { const b = Buffer.from(after); manifest.files[rel] = { bytes: b.length, sha256: sha(b) }; }
};
(function walk(dir) {
  for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
    const f = path.join(dir, e.name);
    if (e.isDirectory()) walk(f);
    else if (texty(e.name)) patch(f, path.relative(site, f).split(path.sep).join('/'));
  }
})(path.join(site, 'agent'));
for (const f of ['llms.txt']) if (fs.existsSync(path.join(site, f))) patch(path.join(site, f), f);
fs.writeFileSync(manifestFile, JSON.stringify(manifest, null, 1) + '\n');

// The Market server of the repository (tools/market/server.cjs) serves the staged site and its API, with the dev sign-in on, so that a trial can also
// publish: nothing of the real Market is touched, the carts go into OUT_DIR/carts. The person who says yes is played by trial_person.mjs.
import { createRequire } from 'node:module';
const { createMarketServer } = createRequire(import.meta.url)(path.join(root, 'tools', 'market', 'server.cjs'));
const srv = createMarketServer({
  cartsDir: path.join(out, 'carts'), staticWebDir: site, sessionSecret: crypto.randomBytes(32).toString('hex'), rateLimitMax: 100,
  env: { EMBER_ALLOW_DEV_AUTH: '1' },
});
srv.listen(port, '127.0.0.1', () => console.log('trial site: ' + LOCAL + '/agent/   (' + changed + ' files say this address; staged in ' + site + '; the Market API is on it too, carts in ' + path.join(out, 'carts') + ')'));
