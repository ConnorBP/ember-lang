/* shader.js - the cart's @shader functions on the GPU (docs/planning/plan_GPU_SHADERS.md 4.2, 4.6). Classic script, WebGL2 only, ASCII.
   A JavaScript port of console/display/shader_gl.cpp: the core (ec_shade_*) hands over generated GLSL ES 3.00 and a list of `shade`
   calls; this draws each into its own 160x144 RGBA8 target, merges them with the cart's framebuffer (a pixel holding 16 + n is call
   n's) and leaves two textures, colour index and light in the red channel, that EPD.create(...).setOverride gives the display
   pipeline. Nothing is read back unless asked (Calm, tests). */
(function () {
  'use strict';
  const EPS = (window.EPS = window.EPS || {});
  const W = 160, H = 144, MAXCALLS = 8;
  const VS = '#version 300 es\nin vec2 a_pos;\nvoid main() { gl_Position = vec4(a_pos, 0.0, 1.0); }\n';
  const RESOLVE_FS = [
    '#version 300 es', 'precision highp float;', 'precision highp int;',
    'uniform sampler2D u_fb, u_lp, u_hu, u_dz, u_e0, u_e1, u_e2, u_e3, u_e4, u_e5, u_e6, u_e7;',
    'uniform int u_plane, u_chan, u_away;', 'out vec4 o;',
    'vec4 fetch_e(int j, ivec2 c) {',
    '  vec4 e = vec4(0.0, 1.0, 1.0, 1.0);',
    '  if (j == 0) e = texelFetch(u_e0, c, 0);',
    '  else if (j == 1) e = texelFetch(u_e1, c, 0);',
    '  else if (j == 2) e = texelFetch(u_e2, c, 0);',
    '  else if (j == 3) e = texelFetch(u_e3, c, 0);',
    '  else if (j == 4) e = texelFetch(u_e4, c, 0);',
    '  else if (j == 5) e = texelFetch(u_e5, c, 0);',
    '  else if (j == 6) e = texelFetch(u_e6, c, 0);',
    '  else if (j == 7) e = texelFetch(u_e7, c, 0);',
    '  return e;',
    '}',
    'void main() {',
    '  ivec2 c = ivec2(gl_FragCoord.xy);',
    '  int f = int(texelFetch(u_fb, c, 0).r * 255.0 + 0.5);',
    '  float idx = 0.0, lvl = 255.0;',
    '  if (f < 16 && u_away != 0) {',                      /* a sprite over a shader's land: it shows where it is nearer than the land (deep()) */
    '    int h = int(texelFetch(u_hu, c, 0).r * 255.0 + 0.5);',
    '    if (h >= 16) {',
    '      vec4 e = fetch_e(h - 16, c);',
    '      vec4 z = texelFetch(u_dz, c, 0);',
    '      int sd = int(e.b * 255.0 + 0.5) + 256 * int(e.a * 255.0 + 0.5);',
    '      int sp = int(z.r * 255.0 + 0.5) + 256 * int(z.a * 255.0 + 0.5);',
    '      if (sp >= sd) f = h;',
    '    }',
    '  }',
    '  if (f < 16) {',
    '    idx = float(f);',
    '    if (u_plane != 0) lvl = floor(texelFetch(u_lp, c, 0).r * 255.0 + 0.5);',
    '  } else {',
    '    vec4 e = fetch_e(f - 16, c);',
    '    idx = floor(e.r * 255.0 + 0.5);',
    '    lvl = floor(e.g * 255.0 + 0.5);',
    '  }',
    '  if (u_chan == 0) o = vec4(idx / 255.0, 0.0, 0.0, 1.0);',
    '  else if (u_chan == 1) o = vec4(lvl / 255.0, 0.0, 0.0, 1.0);',
    '  else o = vec4(idx / 255.0, lvl / 255.0, 0.0, 1.0);',
    '}'].join('\n') + '\n';
  const FIXUP_FS = [
    '#version 300 es', 'precision highp float;', 'precision highp int;',
    'uniform sampler2D u_p, u_s;', 'out vec4 o;',
    'void main() {',
    '  ivec2 c = ivec2(gl_FragCoord.xy);',
    '  vec4 p = texelFetch(u_p, c, 0), s = texelFetch(u_s, c, 0);',
    '  o = p.r * 255.0 > 15.5 ? vec4(s.r, s.g, 1.0, 1.0) : p;',
    '}'].join('\n') + '\n';

  // create(gl) -> pipeline, or null when gl is not a WebGL2 context or a fixed program fails
  EPS.create = function (gl) {
    if (!gl || typeof WebGL2RenderingContext === 'undefined' || !(gl instanceof WebGL2RenderingContext)) return null;
    function sh(type, src) {
      const s = gl.createShader(type); gl.shaderSource(s, src); gl.compileShader(s);
      if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) { const e = gl.getShaderInfoLog(s); gl.deleteShader(s); throw new Error(e); }
      return s;
    }
    function prog(fs) {
      const v = sh(gl.VERTEX_SHADER, VS);
      let f;
      try { f = sh(gl.FRAGMENT_SHADER, fs); } catch (e) { gl.deleteShader(v); throw e; }
      const p = gl.createProgram();
      gl.attachShader(p, v); gl.attachShader(p, f); gl.bindAttribLocation(p, 0, 'a_pos'); gl.linkProgram(p);
      gl.deleteShader(v); gl.deleteShader(f);
      if (!gl.getProgramParameter(p, gl.LINK_STATUS)) { const e = gl.getProgramInfoLog(p); gl.deleteProgram(p); throw new Error('link: ' + e); }
      return p;
    }
    function tex(fmt) {
      const t = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, t);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
      gl.texImage2D(gl.TEXTURE_2D, 0, fmt, W, H, 0, fmt, gl.UNSIGNED_BYTE, null);
      return t;
    }
    function target() {
      const t = tex(gl.RGBA), f = gl.createFramebuffer();
      gl.bindFramebuffer(gl.FRAMEBUFFER, f);
      gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, t, 0);
      const ok = gl.checkFramebufferStatus(gl.FRAMEBUFFER) === gl.FRAMEBUFFER_COMPLETE;
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      return { t: t, f: f, ok: ok };
    }
    let pResolve, pFixup;
    try { pResolve = prog(RESOLVE_FS); pFixup = prog(FIXUP_FS); } catch (e) { return null; }
    const loc = function (p, n) { return gl.getUniformLocation(p, n); };
    const uR = { fb: loc(pResolve, 'u_fb'), lp: loc(pResolve, 'u_lp'), plane: loc(pResolve, 'u_plane'), chan: loc(pResolve, 'u_chan'), hu: loc(pResolve, 'u_hu'), dz: loc(pResolve, 'u_dz'), away: loc(pResolve, 'u_away'), e: [] };
    for (let i = 0; i < MAXCALLS; i++) uR.e.push(loc(pResolve, 'u_e' + i));
    const uF = { p: loc(pFixup, 'u_p'), s: loc(pFixup, 'u_s') };
    const quad = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, quad);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STATIC_DRAW);
    const tFb = tex(gl.LUMINANCE), tLp = tex(gl.LUMINANCE), tHu = tex(gl.LUMINANCE), tDz = tex(gl.LUMINANCE_ALPHA);
    let awayOn = false;
    const E = [], pTmp = target(), sT = target(), oIdx = target(), oLvl = target();
    for (let i = 0; i < MAXCALLS; i++) E.push(target());
    if (!pTmp.ok || !sT.ok || !oIdx.ok || !oLvl.ok || E.some(function (e) { return !e.ok; })) return null;
    const progs = [], byHash = {};
    const f32 = new Float32Array(1), u32 = new Uint32Array(f32.buffer), i32 = new Int32Array(f32.buffer);

    function bind(unit, t) { gl.activeTexture(gl.TEXTURE0 + unit); gl.bindTexture(gl.TEXTURE_2D, t); }
    function into(tg, x, y, w, h) {
      gl.bindFramebuffer(gl.FRAMEBUFFER, tg.f); gl.viewport(x, y, w, h); gl.clear(gl.COLOR_BUFFER_BIT);
    }
    // u8 arrays a shader reads (ec_shader_array_*): R8UI textures, 2048 cells to a row; only the rows that changed are sent. Three copies are used
    // in turn: a frame draws from one and sub-uploads into the next, which the GPU finished with two frames ago (uploading into the texture that is
    // being drawn from makes the driver wait or copy it: 5.8 ms against 0.12 ms for one changed cell).
    const ROW = 2048, arrs = {};
    let frameNo = 0;
    function newTex() {
      const t = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, t);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      return t;
    }
    function uploadArray(id, data, len) {
      let a = arrs[id];
      const rows = Math.ceil(len / ROW);
      gl.activeTexture(gl.TEXTURE0 + 10);
      gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
      if (!a || a.rows !== rows || a.len !== len) {
        if (a) a.t.forEach(function (t) { gl.deleteTexture(t); });
        a = arrs[id] = { t: [newTex(), newTex(), newTex()], rows: rows, len: len, shadow: [], cur: 0, stamp: frameNo };
        for (let k = 0; k < 3; k++) {
          a.shadow[k] = new Uint8Array(rows * ROW);
          a.shadow[k].set(data.subarray(0, len));
          gl.bindTexture(gl.TEXTURE_2D, a.t[k]);
          gl.texImage2D(gl.TEXTURE_2D, 0, gl.R8UI, ROW, rows, 0, gl.RED_INTEGER, gl.UNSIGNED_BYTE, a.shadow[k]);
        }
        return a.t[0];
      }
      if (a.stamp === frameNo) return a.t[a.cur];   // a second shade call of the same frame
      a.stamp = frameNo;
      a.cur = (a.cur + 1) % 3;
      const sh = a.shadow[a.cur];
      gl.bindTexture(gl.TEXTURE_2D, a.t[a.cur]);
      function same(r) {
        const o = r * ROW, n = Math.min(ROW, len - o);
        for (let i = 0; i < n; i++) if (sh[o + i] !== data[o + i]) return false;
        return true;
      }
      let r = 0;
      while (r < rows) {
        if (same(r)) { r++; continue; }
        let r1 = r + 1, last = r;
        while (r1 < rows && r1 - last <= 3) { if (!same(r1)) last = r1; r1++; }
        const o = r * ROW, end = Math.min((last + 1) * ROW, len);
        sh.set(data.subarray(o, end), o);
        gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, r, ROW, last - r + 1, gl.RED_INTEGER, gl.UNSIGNED_BYTE, sh.subarray(o, o + (last - r + 1) * ROW));
        r = last + 1;
      }
      return a.t[a.cur];
    }
    // The block world (ec_vox_*; plan_GPU_SHADERS stage 5): the core plans which rows go to which of three copies; this carries the plan out.
    // R8UI, 2048 to a row, like the u8 arrays; the shaders that read `vox` draw from the copy the core names (vox.display).
    const voxTex = [null, null, null], voxRows = [0, 0, 0];
    let lookTex = null, lookVer = -1, blankTex = null, voxDisplay = -1, voxDims = [0, 0, 0, 0], voxCalls = 0, voxBytes = 0;
    function voxFrame(v) {
      gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
      gl.activeTexture(gl.TEXTURE0 + 10);
      for (let i = 0; i < v.ops.length; i++) {
        const o = v.ops[i];
        if (o.copy < 0 || o.copy > 2) continue;
        if (o.kind === 0) {
          if (voxTex[o.copy]) gl.deleteTexture(voxTex[o.copy]);
          voxTex[o.copy] = newTex();
          gl.bindTexture(gl.TEXTURE_2D, voxTex[o.copy]);
          gl.texImage2D(gl.TEXTURE_2D, 0, gl.R8UI, ROW, o.rows, 0, gl.RED_INTEGER, gl.UNSIGNED_BYTE, null);
          voxRows[o.copy] = o.rows;
        } else if (v.cells && voxTex[o.copy] && o.row >= 0 && o.row + o.rows <= voxRows[o.copy]) {
          gl.bindTexture(gl.TEXTURE_2D, voxTex[o.copy]);
          gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, o.row, ROW, o.rows, gl.RED_INTEGER, gl.UNSIGNED_BYTE, v.cells.subarray(o.row * ROW, (o.row + o.rows) * ROW));
          voxCalls++; voxBytes += o.rows * ROW;
        }
      }
      if (v.look && v.lookVer !== lookVer) {
        if (!lookTex) { lookTex = newTex(); gl.bindTexture(gl.TEXTURE_2D, lookTex); gl.texImage2D(gl.TEXTURE_2D, 0, gl.R8UI, 256, 176, 0, gl.RED_INTEGER, gl.UNSIGNED_BYTE, v.look); }
        else { gl.bindTexture(gl.TEXTURE_2D, lookTex); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, 256, 176, gl.RED_INTEGER, gl.UNSIGNED_BYTE, v.look); }
        lookVer = v.lookVer;
      }
      if (!blankTex) {   // what a shader sees while no copy of the world is complete: no blocks
        blankTex = newTex(); gl.bindTexture(gl.TEXTURE_2D, blankTex);
        gl.texImage2D(gl.TEXTURE_2D, 0, gl.R8UI, ROW, 1, 0, gl.RED_INTEGER, gl.UNSIGNED_BYTE, new Uint8Array(ROW));
      }
      voxDisplay = (v.display >= 0 && v.display <= 2 && voxTex[v.display]) ? v.display : -1;
      voxDims = voxDisplay >= 0 ? v.dims : [0, 0, 0, 0];
    }
    // a copy of the world as the GPU holds it (tests): a synchronous read, rows x 2048 bytes
    function readVoxCopy(c) {
      if (c < 0 || c > 2 || !voxTex[c] || voxRows[c] <= 0) return null;
      const f = gl.createFramebuffer();
      gl.bindFramebuffer(gl.FRAMEBUFFER, f);
      gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, voxTex[c], 0);
      const out = new Uint8Array(ROW * voxRows[c]), px = new Uint32Array(ROW * 16 * 4);
      gl.pixelStorei(gl.PACK_ALIGNMENT, 1);
      for (let r = 0; r < voxRows[c]; r += 16) {
        const n = Math.min(16, voxRows[c] - r);
        gl.readPixels(0, r, ROW, n, gl.RGBA_INTEGER, gl.UNSIGNED_INT, px);
        for (let i = 0; i < ROW * n; i++) out[r * ROW + i] = px[i * 4];
      }
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      gl.deleteFramebuffer(f);
      return out;
    }
    function addProgram(hash, glsl, names, kinds, anames) {
      if (byHash[hash] !== undefined) return byHash[hash];
      let p;
      try { p = prog(glsl); } catch (e) { addProgram.error = String(e && e.message || e); return -1; }
      const o = { p: p, view: loc(p, 'u_view'), pal0: loc(p, 'u_pal0'), pal1: loc(p, 'u_pal1'), pic: loc(p, 'u_pic'),
                  locs: names.map(function (n) { return loc(p, n); }), kinds: kinds,
                  aloc: (anames || []).map(function (n) { return loc(p, n); }),
                  vox: loc(p, 'u_vox'), vlook: loc(p, 'u_vlook'), vd: ['u_vdx', 'u_vdy', 'u_vdz', 'u_vdt'].map(function (n) { return loc(p, n); }), vcam: [] };
      if (o.vox) for (let i = 0; i < 24; i++) o.vcam.push(loc(p, 'u_vcam[' + i + ']'));
      progs.push(o);
      byHash[hash] = progs.length - 1;
      return progs.length - 1;
    }
    function clearPrograms() { progs.forEach(function (o) { gl.deleteProgram(o.p); }); progs.length = 0; for (const k in byHash) delete byHash[k]; }
    function resolve(plane, chan, dst, away) {
      gl.useProgram(pResolve);
      bind(0, tFb); gl.uniform1i(uR.fb, 0);
      bind(1, tLp); gl.uniform1i(uR.lp, 1);
      bind(10, tHu); gl.uniform1i(uR.hu, 10);
      bind(11, tDz); gl.uniform1i(uR.dz, 11);
      gl.uniform1i(uR.away, away && awayOn ? 1 : 0);
      for (let i = 0; i < MAXCALLS; i++) { bind(2 + i, E[i].t); gl.uniform1i(uR.e[i], 2 + i); }
      gl.uniform1i(uR.plane, plane ? 1 : 0); gl.uniform1i(uR.chan, chan);
      into(dst, 0, 0, W, H);
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    }
    // frame = { fb, lp, plane, calls: [{ prog, x0, y0, x1, y1, camX, camY, frame, dl, pal0, pal1, uniforms, snapFb, snapLp, plane }] }
    function render(frame) {
      frameNo++;
      if (frame.vox) voxFrame(frame.vox);
      awayOn = !!(frame.away && frame.away.hu && frame.away.dz);
      gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
      [gl.DITHER, gl.BLEND, gl.DEPTH_TEST, gl.SCISSOR_TEST, gl.CULL_FACE].forEach(function (c) { gl.disable(c); });
      gl.bindBuffer(gl.ARRAY_BUFFER, quad); gl.enableVertexAttribArray(0); gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);
      gl.clearColor(0, 0, 0, 1);
      const calls = frame.calls, n = Math.min(calls.length, MAXCALLS);
      for (let j = 0; j < n; j++) {
        const c = calls[j];
        if (c.prog < 0 || c.prog >= progs.length) continue;
        const pr = progs[c.prog], leaves = !!c.snapFb;
        if (leaves) {
          bind(0, tFb); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE, gl.UNSIGNED_BYTE, c.snapFb);
          if (c.plane && c.snapLp) { bind(1, tLp); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE, gl.UNSIGNED_BYTE, c.snapLp); }
          resolve(c.plane && !!c.snapLp, 2, sT);
        }
        gl.useProgram(pr.p);
        gl.uniform4f(pr.view, c.camX, c.camY, c.frame, c.dl);
        gl.uniform1i(pr.pal0, c.pal0); gl.uniform1i(pr.pal1, c.pal1);
        if (pr.pic) { bind(0, sT.t); gl.uniform1i(pr.pic, 0); }
        if (pr.vox) {   // the block world: the copy the core named, the look table, the sizes, the camera of this call
          bind(8, voxDisplay >= 0 ? voxTex[voxDisplay] : blankTex); gl.uniform1i(pr.vox, 8);
          bind(9, lookTex); if (pr.vlook) gl.uniform1i(pr.vlook, 9);
          for (let i = 0; i < 4; i++) if (pr.vd[i]) gl.uniform1i(pr.vd[i], voxDims[i]);
          if (c.vcam) for (let i = 0; i < 24; i++) if (pr.vcam[i]) gl.uniform1f(pr.vcam[i], c.vcam[i]);
        }
        if (c.arrays) for (let a = 0; a < c.arrays.length && a < pr.aloc.length; a++) {
          if (!pr.aloc[a]) continue;
          const t = uploadArray(c.arrays[a].id, c.arrays[a].data, c.arrays[a].len);
          bind(11 + a, t); gl.uniform1i(pr.aloc[a], 11 + a);
        }
        const m = Math.min(pr.locs.length, c.uniforms.length);
        for (let i = 0; i < m; i++) {
          if (!pr.locs[i]) continue;
          u32[0] = c.uniforms[i] >>> 0;
          if (pr.kinds[i] === 0) gl.uniform1f(pr.locs[i], f32[0]); else gl.uniform1i(pr.locs[i], i32[0]);
        }
        const w = c.x1 - c.x0, h = c.y1 - c.y0;
        if (w <= 0 || h <= 0) continue;
        into(leaves ? pTmp : E[j], c.x0, c.y0, w, h);
        gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
        if (leaves) {
          gl.useProgram(pFixup);
          bind(0, pTmp.t); gl.uniform1i(uF.p, 0);
          bind(1, sT.t); gl.uniform1i(uF.s, 1);
          into(E[j], c.x0, c.y0, w, h);
          gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
        }
      }
      bind(0, tFb); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE, gl.UNSIGNED_BYTE, frame.fb);
      const pl = !!(frame.plane && frame.lp);
      if (pl) { bind(1, tLp); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE, gl.UNSIGNED_BYTE, frame.lp); }
      if (awayOn) {
        bind(10, tHu); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE, gl.UNSIGNED_BYTE, frame.away.hu);
        bind(11, tDz); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE_ALPHA, gl.UNSIGNED_BYTE, frame.away.dz);
      }
      resolve(pl, 0, oIdx, true);
      resolve(pl, 1, oLvl, true);
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      return { idx: oIdx.t, lvl: oLvl.t };
    }
    // the merged picture as two 23040 byte arrays (Calm, the pixel tests): a synchronous read of the GPU's result
    function readBack() {
      const px = new Uint8Array(W * H * 4), idx = new Uint8Array(W * H), lvl = new Uint8Array(W * H);
      gl.pixelStorei(gl.PACK_ALIGNMENT, 1);
      [[oIdx, idx], [oLvl, lvl]].forEach(function (p) {
        gl.bindFramebuffer(gl.FRAMEBUFFER, p[0].f);
        gl.readPixels(0, 0, W, H, gl.RGBA, gl.UNSIGNED_BYTE, px);
        for (let i = 0; i < W * H; i++) p[1][i] = px[i * 4];
      });
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      return { idx: idx, lvl: lvl };
    }
    return { addProgram: addProgram, clearPrograms: clearPrograms, render: render, readBack: readBack, readVoxCopy: readVoxCopy,
             voxStat: function () { return { calls: voxCalls, bytes: voxBytes }; }, version: gl.getParameter(gl.VERSION) };
  };

  // The core's side, read through the module's ec_shade_* exports into the objects EPS.create(...).render takes.
  // M = the Emscripten module. Programs are added on first use and kept by hash; `pipe` is an EPS pipeline.
  EPS.voxBudget = 512 * 1024;   // bytes of the block world a frame may send (the core's planner spreads a big change over frames)
  EPS.frame = function (M, pipe, state) {
    const n = M._ec_shade_count();
    const calls = [];
    state.vox = null; state.away = null;
    for (let i = 0; i < n; i++) {
      const k = M._ec_shade_info(i, 0);
      const hash = (M._ec_shader_info(k, 3) >>> 0).toString(16) + ':' + (M._ec_shader_info(k, 2) >>> 0).toString(16);
      if (state.prog[k] === undefined || state.hash[k] !== hash) {      // a new cart (or a hot swap) reuses the numbers 0, 1, ...
        state.hash[k] = hash;
        const nu = M._ec_shader_info(k, 0), names = [], kinds = [];
        for (let u = 0; u < nu; u++) {
          names.push(M.UTF8ToString(M._ec_shader_uniform_name(k, u)));
          kinds.push(M._ec_shader_uniform_kind(k, u) === 0 ? 0 : 1);
        }
        const glsl = M.UTF8ToString(M._ec_shader_glsl(k), M._ec_shader_glsl_len(k));
        const anames = [];
        for (let a = 0; a < M._ec_shader_array_count(k); a++) anames.push(M.UTF8ToString(M._ec_shader_array_name(k, a)));
        state.prog[k] = pipe.addProgram(hash, glsl, names, kinds, anames);
        if (state.prog[k] < 0) state.error = 'shader ' + k + ': ' + (pipe.addProgram.error || 'did not compile');
      }
      const up = M._ec_shade_uniforms(i), nu = M._ec_shade_info(i, 13);
      const sf = M._ec_shade_snap_fb(i), sl = M._ec_shade_snap_lp(i);
      const arrays = [];
      for (let a = 0; a < M._ec_shader_array_count(k); a++) {
        const ap = M._ec_shader_array_data(k, a), al = M._ec_shader_array_len(k, a);
        if (ap) arrays.push({ id: M._ec_shader_array_id(k, a), len: al, data: M.HEAPU8.subarray(ap, ap + al) });
      }
      const vc = M._ec_shade_vcam ? M._ec_shade_vcam(i) : 0;
      if ((M._ec_shader_info(k, 1) & 16) && !state.vox && M._ec_vox_info(0)) {   // the block world, once a frame
        const nops = M._ec_vox_plan(EPS.voxBudget), ops = [];
        for (let o = 0; o < nops; o++) ops.push({ kind: M._ec_vox_op(o, 0), copy: M._ec_vox_op(o, 1), row: M._ec_vox_op(o, 2), rows: M._ec_vox_op(o, 3) });
        const cp = M._ec_vox_cells(), lp2 = M._ec_vox_look(), rows = M._ec_vox_info(5);
        state.vox = { ops: ops, cells: cp ? M.HEAPU8.subarray(cp, cp + rows * 2048) : null, display: M._ec_vox_info(7),
                      look: M.HEAPU8.subarray(lp2, lp2 + 256 * 176), lookVer: M._ec_vox_info(6),
                      dims: [M._ec_vox_info(1), M._ec_vox_info(2), M._ec_vox_info(3), M._ec_vox_info(4)] };
      }
      calls.push({
        vcam: vc ? new Float32Array(M.HEAPU8.buffer.slice(vc, vc + 96)) : null,
        arrays: arrays,
        prog: state.prog[k], x0: M._ec_shade_info(i, 1), y0: M._ec_shade_info(i, 2), x1: M._ec_shade_info(i, 3), y1: M._ec_shade_info(i, 4),
        camX: M._ec_shade_info(i, 5), camY: M._ec_shade_info(i, 6), frame: M._ec_shade_info(i, 7), dl: M._ec_shade_info(i, 8),
        plane: M._ec_shade_info(i, 9) !== 0, pal0: M._ec_shade_info(i, 11), pal1: M._ec_shade_info(i, 12),
        uniforms: nu ? new Uint32Array(M.HEAPU8.buffer.slice(up, up + 4 * nu)) : new Uint32Array(0),
        snapFb: sf ? M.HEAPU8.slice(sf, sf + W * H) : null, snapLp: sl ? M.HEAPU8.slice(sl, sl + W * H) : null });
    }
    const hp = M._ec_away_hu ? M._ec_away_hu() : 0, dp = M._ec_away_dist ? M._ec_away_dist() : 0;
    if (hp && dp) state.away = { hu: M.HEAPU8.subarray(hp, hp + W * H), dz: M.HEAPU8.subarray(dp, dp + W * H * 2) };
    return calls;
  };
  EPS.newState = function () { return { prog: [], hash: [], error: '' }; };
})();
