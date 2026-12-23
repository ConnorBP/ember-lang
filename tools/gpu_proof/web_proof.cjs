#!/usr/bin/env node
// web_proof.cjs DATA_DIR REF_DIR OUT.html   writes one self-contained page that draws the proof's voxel world in WebGL2 with the very
// same shader text, compares the twelve pictures with REF_DIR and times it. DATA_DIR comes from gpu_proof --dump-data. Then:
//   chromium --headless=new --use-angle=swiftshader --enable-unsafe-swiftshader --virtual-time-budget=60000 --dump-dom OUT.html
'use strict';
const fs = require('fs'), path = require('path');
const [data, ref, out] = process.argv.slice(2);
const b64 = (f) => fs.readFileSync(f).toString('base64');
const D = {};
for (const n of ['world', 'brick', 'tex', 'blk', 'lut']) D[n] = b64(path.join(data, n + '.bin'));
D.ref = Array.from({ length: 12 }, (_, i) => b64(path.join(ref, `view${String(i).padStart(2, '0')}.bin`)));
D.cams = JSON.parse(fs.readFileSync(path.join(data, 'cams.json'), 'utf8'));
D.frag = fs.readFileSync(path.join(data, 'voxel.frag'), 'utf8');
function page(D) {
  const log = [], say = (s) => log.push(s);
  const un = (s) => Uint8Array.from(atob(s), (c) => c.charCodeAt(0));
  const show = () => { document.body.innerHTML = ''; const p = document.createElement('pre'); p.id = 'log'; p.textContent = log.join('\n'); document.body.append(p); };
  try {
    const gl = document.createElement('canvas').getContext('webgl2', { antialias: false });
    if (!gl) { say('NO WEBGL2'); return show(); }
    const dbg = gl.getExtension('WEBGL_debug_renderer_info');
    say('INFO renderer=' + (dbg ? gl.getParameter(dbg.UNMASKED_RENDERER_WEBGL) : gl.getParameter(gl.RENDERER)) + ' max_3d=' + gl.getParameter(gl.MAX_3D_TEXTURE_SIZE));
    say('INFO parallel_compile=' + !!gl.getExtension('KHR_parallel_shader_compile') + ' timer=' + !!gl.getExtension('EXT_disjoint_timer_query_webgl2'));
    gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
    const sh = (t, s) => { const o = gl.createShader(t); gl.shaderSource(o, s); gl.compileShader(o); if (!gl.getShaderParameter(o, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(o)); return o; };
    const prog = (dist, skip) => {
      const t0 = performance.now(), p = gl.createProgram();
      gl.attachShader(p, sh(gl.VERTEX_SHADER, '#version 300 es\nin vec2 a_pos; void main() { gl_Position = vec4(a_pos, 0.0, 1.0); }'));
      gl.attachShader(p, sh(gl.FRAGMENT_SHADER, `#version 300 es\n#define DIST_MAX ${dist}\n#define SKIP ${skip}\n#define ATLAS 0\n` + D.frag));
      gl.bindAttribLocation(p, 0, 'a_pos'); gl.linkProgram(p);
      if (!gl.getProgramParameter(p, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(p));
      say(`COMPILE voxel dist=${dist} skip=${skip} ${(performance.now() - t0).toFixed(1)} ms`);
      gl.useProgram(p);
      ['u_world', 'u_brick', 'u_tex', 'u_blk', 'u_lut'].forEach((n, i) => gl.uniform1i(gl.getUniformLocation(p, n), i));
      gl.uniform3i(gl.getUniformLocation(p, 'u_dim'), 256, 64, 256);
      const u = {}; for (const n of ['size', 'eye', 'f', 'r', 'u', 'dist']) u[n] = gl.getUniformLocation(p, 'u_' + n);
      return { p, u };
    };
    const nearest = (t) => { for (const k of [gl.TEXTURE_MIN_FILTER, gl.TEXTURE_MAG_FILTER]) gl.texParameteri(t, k, gl.NEAREST); for (const k of [gl.TEXTURE_WRAP_S, gl.TEXTURE_WRAP_T]) gl.texParameteri(t, k, gl.CLAMP_TO_EDGE); };
    const t3 = (unit, w, h, d, b) => { gl.activeTexture(gl.TEXTURE0 + unit); gl.bindTexture(gl.TEXTURE_3D, gl.createTexture()); nearest(gl.TEXTURE_3D); gl.texImage3D(gl.TEXTURE_3D, 0, gl.R8UI, w, h, d, 0, gl.RED_INTEGER, gl.UNSIGNED_BYTE, b); };
    const t2 = (unit, w, h, b) => { gl.activeTexture(gl.TEXTURE0 + unit); gl.bindTexture(gl.TEXTURE_2D, gl.createTexture()); nearest(gl.TEXTURE_2D); gl.texImage2D(gl.TEXTURE_2D, 0, gl.R8UI, w, h, 0, gl.RED_INTEGER, gl.UNSIGNED_BYTE, b); };
    const world = un(D.world);
    let t0 = performance.now();
    t3(0, 64, 256, 256, world); say(`UPLOAD 4 MB world ${(performance.now() - t0).toFixed(1)} ms (call)`);
    t3(1, 16, 64, 64, un(D.brick)); t2(2, 256, 24, un(D.tex)); t2(3, 64, 4, un(D.blk)); t2(4, 128, 1, un(D.lut));
    gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STATIC_DRAW);
    gl.enableVertexAttribArray(0); gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);
    const target = (w, h) => {
      gl.activeTexture(gl.TEXTURE7); const t = gl.createTexture(); gl.bindTexture(gl.TEXTURE_2D, t); nearest(gl.TEXTURE_2D);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RG8, w, h, 0, gl.RG, gl.UNSIGNED_BYTE, null);
      const f = gl.createFramebuffer(); gl.bindFramebuffer(gl.FRAMEBUFFER, f); gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, t, 0);
      return { f, w, h };
    };
    const draw = (P, T, c, dist) => {
      const k = 2 * Math.PI / 1024, sy = Math.sin(c[3] * k), cy = Math.cos(c[3] * k), sp = Math.sin(c[4] * k), cp = Math.cos(c[4] * k);
      gl.bindFramebuffer(gl.FRAMEBUFFER, T.f); gl.viewport(0, 0, T.w, T.h); gl.useProgram(P.p);
      gl.uniform2f(P.u.size, T.w, T.h); gl.uniform3f(P.u.eye, c[0], c[1], c[2]); gl.uniform3f(P.u.f, sy * cp, sp, cy * cp); gl.uniform3f(P.u.r, cy, 0, -sy); gl.uniform3f(P.u.u, -sy * sp, cp, -cy * sp); gl.uniform1f(P.u.dist, dist);
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    };
    const px = new Uint8Array(320 * 288 * 4), one = new Uint8Array(4);
    const T144 = target(160, 144), P = {};
    for (const [d, s] of [[16, 0], [24, 0], [24, 1], [32, 0], [48, 0]]) P[d + '_' + s] = prog(d, s);
    let bad = 0;
    for (let v = 0; v < 12; v++) {
      draw(P[(v < 6 ? 16 : 32) + '_0'], T144, D.cams[v], v < 6 ? 16 : 32);
      gl.readPixels(0, 0, 160, 144, gl.RGBA, gl.UNSIGNED_BYTE, px);
      const r = un(D.ref[v]); let col = 0, lev = 0;
      for (let i = 0; i < 23040; i++) { if (px[i * 4] !== r[i * 2]) col++; if (px[i * 4 + 1] !== r[i * 2 + 1]) lev++; }
      bad += col; say(`PICTURE view=${v} colour differs in ${col} of 23040 pixels, brightness in ${lev}`);
    }
    say('PICTURES ' + (bad ? 'DIFFER' : 'EQUAL in colour'));
    for (const [w, h] of [[160, 72], [160, 144], [320, 288]]) {
      const T = target(w, h);
      for (const k of ['16_0', '24_0', '24_1', '32_0', '48_0']) {
        const ts = [];
        for (let i = 0; i < 24; i++) { const a = performance.now(); draw(P[k], T, D.cams[12 + i * 2], +k.split('_')[0]); gl.readPixels(0, 0, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, one); ts.push(performance.now() - a); }
        ts.sort((a, b) => a - b);
        say(`TIME voxel ${w}x${h} d${k.replace('_0', '').replace('_1', ' skip')}: p50=${ts[12].toFixed(2)} p95=${ts[22].toFixed(2)} ms`);
      }
    }
    say('GLERROR ' + gl.getError()); say('DONE');
  } catch (e) { say('FAIL ' + e.message); }
  show();
}
fs.writeFileSync(out, `<!doctype html><meta charset="utf-8"><body><script>(${page})(${JSON.stringify(D).replace(/</g, '\\u003c')})</script>`);
