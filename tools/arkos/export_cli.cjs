#!/usr/bin/env node
// tools/arkos/export_cli.cjs <REPO> <SITE_DIR> <OUT.zip> [--games-only] TITLE=FILE.ember ...
// Runs the page's own export (web/console/handheld_export.js) in node against a staged site folder (SITE_DIR/handheld/): the program is
// loaded and checked exactly as the browser does, and the zip is the one the Share menu would download. Used by the CI export test.
'use strict';
const fs = require('fs'), path = require('path'), zlib = require('zlib'), crypto = require('crypto');
const [repo, site, out, ...rest] = process.argv.slice(2);
if (!repo || !site || !out || !rest.length) { console.error('usage: export_cli.cjs REPO SITE OUT.zip [--games-only] TITLE=FILE.ember ...'); process.exit(2); }
const H = require(path.join(path.resolve(repo), 'web', 'console', 'handheld_export.js'));
const gamesOnly = rest.indexOf('--games-only') >= 0;
const games = rest.filter((a) => a !== '--games-only').map((a) => { const i = a.indexOf('='); return { title: a.slice(0, i), source: fs.readFileSync(a.slice(i + 1), 'utf8') }; });
const io = {
  base: 'handheld/',
  digest: (b) => Promise.resolve(crypto.createHash('sha256').update(b).digest('hex')),
  fetch: (url) => {
    const f = path.join(site, url);
    if (!fs.existsSync(f)) return Promise.resolve({ ok: false, status: 404 });
    const d = fs.readFileSync(f);
    return Promise.resolve({ ok: true, status: 200, json: () => Promise.resolve(JSON.parse(d.toString('utf8'))), arrayBuffer: () => Promise.resolve(d.buffer.slice(d.byteOffset, d.byteOffset + d.length)) });
  },
};
(async () => {
  const kit = await H.loadKit(io);
  if (!kit.ok) { console.error('kit: ' + kit.reason); process.exit(1); }
  let rt = null;
  if (!gamesOnly) { rt = await H.loadRuntime(io); if (!rt.ok) { console.error('program: ' + rt.reason); process.exit(1); } }
  const r = await H.build({ games, kit, runtime: rt && rt.bytes, gamesOnly, deflate: (b) => Promise.resolve(new Uint8Array(zlib.deflateRawSync(Buffer.from(b)))) });
  fs.writeFileSync(out, Buffer.from(r.bytes));
  console.log('export: ' + r.bytes.length + ' bytes, ' + r.names.join(', '));
})().catch((e) => { console.error(String(e && e.message || e)); process.exit(1); });
