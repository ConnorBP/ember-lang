// node time_gl.mjs : SwiftShader proxy timing (CPU rasteriser: relative cost only, not a phone number)
import { launch, sleep } from './cdp.mjs';
import path from 'node:path';
const here = path.dirname(new URL(import.meta.url).pathname);
const b = await launch(path.join(here, '.profile_t'), 9534);
try {
  await b.nav('file://' + path.join(path.dirname(here), 'proto', 'index.html'));
  await sleep(300);
  const fn = `(function (s, mode, n) {
    const D = window.EP_DATA, c = document.createElement('canvas'); c.width = 160 * s; c.height = 144 * s;
    const b64 = (x) => { const q = atob(x), u = new Uint8Array(q.length); for (let i = 0; i < q.length; i++) u[i] = q.charCodeAt(i); return u; };
    const r = EPD.create(c, {}); r.setPalette(b64(D.palette));
    const P = JSON.parse(JSON.stringify(D.presets.presets[(mode === 'today' || mode === 'noglow') ? 'soft' : mode])); r.setLook(P, 0);
    const fb = b64(D.frames.find((f) => f.name === 'home_night').idx), one = new Uint8Array(4);
    const st = { fb: fb, level: 100, plane: null, s: s, fx: true, glow: mode === 'noglow' ? 0 : 1, today: mode === 'today' };
    if (mode === 'noglow') { r.setLook(JSON.parse(JSON.stringify(D.presets.presets.soft)), 0); }
    for (let i = 0; i < 5; i++) { r.draw(st); r.gl.readPixels(0, 0, 1, 1, r.gl.RGBA, r.gl.UNSIGNED_BYTE, one); }
    const t0 = performance.now();
    for (let i = 0; i < n; i++) { r.draw(st); r.gl.readPixels(0, 0, 1, 1, r.gl.RGBA, r.gl.UNSIGNED_BYTE, one); }
    const ms = (performance.now() - t0) / n; r.gl.getExtension('WEBGL_lose_context').loseContext(); return ms; })`;
  for (const s of [3, 4, 6, 7]) {
    const row = [];
    for (const m of ['today', 'soft', 'glow', 'noglow', 'today', 'soft']) row.push(m + ' ' + (await b.ev(fn + `(${s}, '${m}', 40)`)).toFixed(2));
    console.log('s=' + s + '  ' + row.join('  '));
  }
} finally { b.close(); }
