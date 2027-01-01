// same_program.cjs OLD_DIR NEW_DIR [BACKEND ...]: are the shaders of two folders (NAME.glsl, the same names in both) the same programs to a driver?
// Each pair is given to a browser. ANGLE, its front end, parses a text and writes the tree out again for the driver below: with every bracket, without the functions nobody calls,
// without spaces. WEBGL_debug_shaders hands that text back. Equal texts are one program for everything below, so a picture cannot differ and a frame cannot be slower; a browser
// without that extension counts as a failure. The uniforms in use are compared, too. BACKEND: gl and swiftshader (both are the default), vulkan, ...
// With TIME=1: how long the texts of OLD_DIR take (front end, and link with a first picture), in a fresh browser; NEW_DIR is not read.
// The folders: shader_pins_test --repo . --out DIR writes one (EMBER_GLSL_TEXT=long: the text before shader_text.cpp).
'use strict';
const http = require('http'), fs = require('fs'), path = require('path'), cp = require('child_process'), os = require('os');
const tidy = require('../test_tmp/tidy.cjs');
const [oldDir, newDir, ...more] = process.argv.slice(2);
if (!oldDir || !newDir) { console.error('usage: node same_program.cjs OLD_DIR NEW_DIR [BACKEND ...]'); process.exit(2); }
const TIME = process.env.TIME === '1';
const names = fs.readdirSync(oldDir).filter((f) => f.endsWith('.glsl')).sort();
if (!TIME) for (const f of fs.readdirSync(newDir)) if (f.endsWith('.glsl') && !names.includes(f)) { console.error('only in the second folder: ' + f); process.exit(1); }

function inPage(names, TIME) {
  const out = { rows: [], info: '', err: '' };
  const run = async () => {
    const gl = document.createElement('canvas').getContext('webgl2'), di = gl.getExtension('WEBGL_debug_renderer_info'), ds = gl.getExtension('WEBGL_debug_shaders');
    out.info = gl.getParameter(di ? di.UNMASKED_RENDERER_WEBGL : gl.RENDERER);
    const vs = gl.createShader(gl.VERTEX_SHADER);
    gl.shaderSource(vs, '#version 300 es\nin vec2 a;void main(){gl_Position=vec4(a,0.0,1.0);}'); gl.compileShader(vs);
    [[gl.RGBA8, gl.RGBA], [gl.RGBA8UI, gl.RGBA_INTEGER]].forEach(([inner, fmt], unit) => {   // unit 0: float textures, unit 1: whole numbers
      gl.activeTexture(gl.TEXTURE0 + unit); gl.bindTexture(gl.TEXTURE_2D, gl.createTexture());
      for (const q of [gl.TEXTURE_MIN_FILTER, gl.TEXTURE_MAG_FILTER]) gl.texParameteri(gl.TEXTURE_2D, q, gl.NEAREST);
      gl.texImage2D(gl.TEXTURE_2D, 0, inner, 4, 4, 0, fmt, gl.UNSIGNED_BYTE, new Uint8Array(64));
    });
    gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer()); gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 3, -1, -1, 3]), gl.STATIC_DRAW);
    gl.enableVertexAttribArray(0); gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);
    const make = (text) => {
      const t0 = performance.now(), s = gl.createShader(gl.FRAGMENT_SHADER);
      gl.shaderSource(s, text); gl.compileShader(s);
      if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) return { err: gl.getShaderInfoLog(s).slice(0, 300) };
      const t1 = performance.now(), p = gl.createProgram();
      gl.attachShader(p, vs); gl.attachShader(p, s); gl.linkProgram(p);
      if (!gl.getProgramParameter(p, gl.LINK_STATUS)) return { err: gl.getProgramInfoLog(p).slice(0, 300) };
      gl.useProgram(p);
      const uniforms = [];
      for (let i = 0, n = gl.getProgramParameter(p, gl.ACTIVE_UNIFORMS); i < n; i++) {
        const u = gl.getActiveUniform(p, i);
        uniforms.push(u.name + ':' + u.type + ':' + u.size);
        if (u.type === gl.UNSIGNED_INT_SAMPLER_2D) gl.uniform1i(gl.getUniformLocation(p, u.name), 1);
      }
      if (TIME) { gl.viewport(0, 0, 2, 2); gl.drawArrays(gl.TRIANGLES, 0, 3); gl.readPixels(0, 0, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, new Uint8Array(4)); }
      return { front: t1 - t0, rest: performance.now() - t1, text: ds ? ds.getTranslatedShaderSource(s) : '', uniforms: uniforms.join(' ') };
    };
    const get = async (side, n) => (await fetch('/' + side + '/' + n)).text();
    for (const n of names) {
      const a = make(await get('old', n));
      if (TIME) { out.rows.push({ n, err: a.err || '', front: a.front, rest: a.rest }); continue; }
      const b = make(await get('new', n));
      out.rows.push({ n, err: [a.err, b.err].filter(Boolean).join(' | '), text: !!a.text && a.text === b.text, bytes: (a.text || '').length, uniforms: a.uniforms === b.uniforms });
    }
  };
  run().catch((e) => { out.err = String(e); }).then(() => fetch('/done', { method: 'POST', body: JSON.stringify(out) }));
}

function look(backend) {
  return new Promise((resolve) => {
    let browser = null, timer = null;
    const srv = http.createServer((q, r) => {
      const m = /^\/(old|new)\/([\w.-]+)$/.exec(q.url);
      if (q.url === '/') { r.setHeader('content-type', 'text/html'); r.end('<script>(' + inPage + ')(' + JSON.stringify(names) + ',' + TIME + ')</script>'); }
      else if (m) { const f = path.join(m[1] === 'old' ? oldDir : newDir, m[2]); if (fs.existsSync(f)) r.end(fs.readFileSync(f)); else { r.statusCode = 404; r.end(); } }
      else if (q.url === '/done') { let b = ''; q.on('data', (d) => { b += d; }); q.on('end', () => { r.end(); end(JSON.parse(b)); }); }
      else { r.statusCode = 404; r.end(); }
    });
    const end = (o) => { clearTimeout(timer); browser.kill(); srv.close(); resolve(o); };
    srv.listen(0, '127.0.0.1', () => {
      const profile = tidy.mk('same_program.');
      browser = cp.spawn(process.env.HS || 'chromium', ['--headless=new', '--no-sandbox', '--disable-gpu-sandbox', '--use-gl=angle', '--use-angle=' + backend, '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist',
        '--disable-gpu-watchdog', '--user-data-dir=' + profile, 'http://127.0.0.1:' + srv.address().port + '/'], { stdio: 'ignore' });
      timer = setTimeout(() => end({ rows: [], info: '', err: 'the browser did not answer' }), 500000);
    });
  });
}

(async () => {
  let bad = 0;
  for (const backend of more.length ? more : ['gl', 'swiftshader']) {
    const o = await look(backend);
    if (o.err || o.rows.length !== names.length) { bad++; console.log(backend + ': ' + (o.err || 'not every shader was looked at')); continue; }
    for (const r of o.rows) {
      if (TIME) console.log(r.n + ' front end ' + r.front.toFixed(0) + ' ms, link and first picture ' + r.rest.toFixed(0) + ' ms' + (r.err ? ' ' + r.err : ''));
      else if (r.err || !r.text || !r.uniforms) { bad++; console.log('NOT THE SAME ' + r.n + (r.err ? ': ' + r.err : r.text ? ': the uniforms in use' : ': the text for the driver (' + r.bytes + ' bytes)')); }
    }
    if (!TIME) console.log(backend + ' (' + o.info + '): ' + o.rows.filter((r) => r.text && r.uniforms && !r.err).length + ' of ' + o.rows.length + ' shaders are the same program');
  }
  process.exit(bad ? 1 : 0);
})();
