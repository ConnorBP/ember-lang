// node window/sample/serve.mjs [PORT] - shows window/sample/ as /sample/ and the built files (EW_DIST, default build_window_web/dist) as /dist/. For looking at the
// sample on this machine; it only reads files. PORT 0 or none: a free one.
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const roots = { '/sample/': here, '/dist/': path.resolve(process.env.EW_DIST || path.join(here, '..', '..', 'build_window_web', 'dist')) };
const TYPES = { '.html': 'text/html', '.mjs': 'text/javascript', '.js': 'text/javascript', '.wasm': 'application/wasm', '.png': 'image/png', '.json': 'application/json', '.ember': 'text/plain' };

export function serve(port = 0) {
  const server = http.createServer((req, res) => {
    const url = decodeURIComponent(req.url.split('?')[0]);
    if (url === '/') { res.writeHead(302, { location: '/sample/' }); res.end(); return; }
    for (const [prefix, dir] of Object.entries(roots)) {
      const p = url.endsWith('/') && url === prefix ? url + 'index.html' : url;
      if (!p.startsWith(prefix)) continue;
      const file = path.join(dir, p.slice(prefix.length));
      if (!file.startsWith(dir)) break;
      fs.readFile(file, (err, data) => {
        if (err) { res.writeHead(404); res.end('not found: ' + p); return; }
        res.writeHead(200, { 'content-type': TYPES[path.extname(file)] || 'application/octet-stream', 'cache-control': 'no-store' });
        res.end(data);
      });
      return;
    }
    res.writeHead(404); res.end('no such place');
  });
  return new Promise((resolve) => server.listen(port, '127.0.0.1', () => resolve({ server, port: server.address().port, roots })));
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const { port, roots: r } = await serve(Number(process.argv[2]) || 0);
  console.log(`http://127.0.0.1:${port}/sample/   (sample: ${r['/sample/']}, dist: ${r['/dist/']})`);
}
