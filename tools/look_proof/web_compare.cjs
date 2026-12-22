// node web_compare.cjs SCENES.bin OLD_display.js [OUT_DIR] - today's display.js against the tree's, in headless Chromium's WebGL.
// Prints the differences for every look at scales 3, 4, 5 and 7 (plain, Calm, dim), and with OUT_DIR writes the new pictures of the first
// scenes as raw RGB for look_proof --against-web. CHROME=/path (default /usr/bin/chromium). Nothing is shown on the screen.
'use strict';
const fs = require('fs'), path = require('path'), os = require('os'), cp = require('child_process');
const repo = path.resolve(__dirname, '../..');
const [scenesF, oldF, outDir] = process.argv.slice(2);
if (!scenesF || !oldF) { console.error('usage: web_compare.cjs SCENES.bin OLD_display.js [OUT_DIR]'); process.exit(2); }
const every = +(process.env.EVERY || 1), scales = (process.env.SCALES || '3,4,5,7').split(',').map(Number);
const presets = JSON.parse(fs.readFileSync(path.join(repo, 'tools/display/presets.json'), 'utf8')).presets;
const page = `<!doctype html><meta charset=utf-8><pre id=o>starting</pre><script>
const wrap = (src) => { const w = {}; new Function('window', src)(w); return w.EPD; };
const OLD = wrap(${JSON.stringify(fs.readFileSync(oldF, 'latin1'))}), NEW = wrap(${JSON.stringify(fs.readFileSync(path.join(repo, 'tools/display/display.js'), 'latin1'))});
const P = ${JSON.stringify(presets)}, SCALES = ${JSON.stringify(scales)}, EVERY = ${every}, WANT = ${outDir ? 1 : 0};
const raw = Uint8Array.from(atob(${JSON.stringify(fs.readFileSync(scenesF).toString('base64'))}), (c) => c.charCodeAt(0));
const S = [], R = 114 + 46080, lines = [];
for (let i = 0, o = 12, n = new DataView(raw.buffer).getUint32(8, true); i < n; i++, o += R) {
  let name = ''; for (let k = 0; raw[o + k]; k++) name += String.fromCharCode(raw[o + k]);
  S.push({ name, level: raw[o + 48], on: raw[o + 49], pal: raw.slice(o + 50, o + 114), fb: raw.slice(o + 114, o + 23154), lp: raw.slice(o + 23154, o + R) });
}
try {
  const mk = (E) => { const c = document.createElement('canvas'); const p = E.create(c, { preserve: true }); if (!p) throw new Error('no WebGL'); return { c, p }; };
  const A = mk(OLD), B = mk(NEW);
  lines.push('RENDERER ' + B.p.status().renderer + ' highp ' + B.p.status().highp);
  const shot = (o, st, s, look) => { o.c.width = 160 * s; o.c.height = 144 * s; o.p.setPalette(st.pal); o.p.setLook(P[look === 'off' ? 'soft' : look], 0); o.p.draw(Object.assign({ s, fx: look !== 'off' }, st));
    const b = new Uint8Array(160 * s * 144 * s * 4); o.p.gl.readPixels(0, 0, 160 * s, 144 * s, 6408, 5121, b); return b; };
  for (const s of SCALES) for (const look of ['off', 'crisp', 'soft', 'glow']) for (const mode of ['plain', 'calm', 'dim']) {
    let mx = 0, sum = 0, n = 0, over2 = 0, at = '';
    for (let i = 0; i < S.length; i += EVERY) {
      const q = S[i], st = { pal: q.pal, fb: q.fb, plane: q.on ? q.lp : null, level: mode === 'dim' ? q.level * 35 / 100 | 0 : q.level, glow: mode === 'calm' ? 0.5 : 1, gain: mode === 'calm' ? 0.62 : 1 };
      const a = shot(A, st, s, look), b = shot(B, st, s, look);
      for (let k = 0; k < a.length; k++) { const d = Math.abs(a[k] - b[k]); if (d) { sum += d; if (d > 2) over2++; if (d > mx) { mx = d; at = q.name; } } }
      n += a.length * 3 / 4;
      if (WANT && mode === 'plain' && s === 4 && look === 'soft' && i < 8) { let t = ''; for (let y = 144 * s - 1; y >= 0; y--) for (let x = 0; x < 160 * s; x++) { const o = (y * 160 * s + x) * 4; t += String.fromCharCode(b[o], b[o + 1], b[o + 2]); } lines.push('RAW ' + q.name + ' ' + btoa(t)); }
    }
    lines.push('WEB s=' + s + ' ' + look + ' ' + mode + ' largest ' + mx + ' mean ' + (sum / n).toFixed(3) + ' channels off by >2 ' + (over2 * 100 / n).toFixed(4) + '% ' + at);
  }
  {                                                          // a picture that is on the GPU already (st.tex) against the same one uploaded
    const gl = B.p.gl, mkt = () => { const t = gl.createTexture(); gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, t);
      for (const [k, v] of [[gl.TEXTURE_MIN_FILTER, gl.NEAREST], [gl.TEXTURE_MAG_FILTER, gl.NEAREST], [gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE], [gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE]]) gl.texParameteri(gl.TEXTURE_2D, k, v); return t; };
    const ti = mkt(), tl = mkt(); let same = 0, n = 0;
    for (let i = 0; i < S.length; i += EVERY) {
      const q = S[i], st = { pal: q.pal, fb: q.fb, plane: q.on ? q.lp : null, level: q.level, glow: 1, gain: 1 }, a = shot(B, st, 4, 'soft');
      gl.activeTexture(gl.TEXTURE0);
      for (const [t, d] of [[ti, q.fb], [tl, q.lp]]) { gl.bindTexture(gl.TEXTURE_2D, t); gl.texImage2D(gl.TEXTURE_2D, 0, gl.LUMINANCE, 160, 144, 0, gl.LUMINANCE, gl.UNSIGNED_BYTE, d); }
      const b = shot(B, { pal: q.pal, fb: null, plane: null, tex: { idx: ti, lvl: q.on ? tl : null }, level: q.level, glow: 1, gain: 1 }, 4, 'soft');
      n++; if (a.every((v, k) => v === b[k])) same++;
    }
    lines.push('WEB picture already on the GPU: ' + same + ' of ' + n + ' the same byte for byte as uploaded');
  }
  lines.push('GLERROR old ' + A.p.gl.getError() + ' new ' + B.p.gl.getError(), 'DONE');
} catch (e) { lines.push('FAIL ' + (e && e.stack || e)); }
document.getElementById('o').textContent = lines.join('\\n');
</script>`;
const dir = fs.mkdtempSync(path.join(process.env.TMPDIR || os.tmpdir(), 'look_web_'));
const html = path.join(dir, 'page.html');
fs.writeFileSync(html, page);
const r = cp.spawnSync(process.env.CHROME || '/usr/bin/chromium', ['--headless=new', '--no-sandbox', '--disable-gpu-sandbox', '--use-gl=angle', '--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--user-data-dir=' + path.join(dir, 'profile'),
  '--virtual-time-budget=600000', '--timeout=600000', '--dump-dom', 'file://' + html], { encoding: 'latin1', maxBuffer: 1 << 30, timeout: 900000 });
fs.unlinkSync(html);
const m = /<pre id="o">([\s\S]*?)<\/pre>/.exec(r.stdout || '');
if (!m) { console.error('no answer from the browser: ' + (r.stderr || r.error || '').toString().slice(-2000)); process.exit(1); }
let bad = 0;
for (const l of m[1].split('\n')) {
  if (l.startsWith('RAW ')) { const [, name, b64] = l.split(' '); fs.writeFileSync(path.join(outDir, name + '_web.rgb'), Buffer.from(b64, 'base64')); continue; }
  if (l.startsWith('FAIL')) bad = 1;
  console.log(l);
}
console.log('(browser profile left in ' + dir + ')');
process.exit(bad || !m[1].includes('DONE') ? 1 : 0);
