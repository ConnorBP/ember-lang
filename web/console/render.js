/* EP.Render: WebGL1 FX renderer with a Canvas2D fallback (spec 4.B.5). Classic script, no dependencies. */
(function () {
  'use strict';
  const EP = (window.EP = window.EP || {});
  const W = 160, H = 144;

  const VS = [
    'attribute vec2 a_pos; varying vec2 v;',
    'void main() { v = vec2(a_pos.x * 0.5 + 0.5, 0.5 - a_pos.y * 0.5); gl_Position = vec4(a_pos, 0.0, 1.0); }'
  ].join('\n');

  const FS = [
    '#ifdef GL_FRAGMENT_PRECISION_HIGH',
    'precision highp float;',
    '#else',
    'precision mediump float;',
    '#endif',
    'varying vec2 v;',
    'uniform sampler2D u_idx, u_pal;',
    'uniform float u_fx;',
    'uniform float u_s;',
    'uniform float u_h;',
    'const vec2 R = vec2(160.0, 144.0);',
    'float idx(vec2 uv) { return floor(texture2D(u_idx, uv).r * 255.0 + 0.5); }',
    'vec3 rgb(float i) { return texture2D(u_pal, vec2((i + 0.5) / 16.0, 0.5)).rgb; }',
    'vec3 warm(vec2 uv) { float i = idx(uv); return (i >= 9.0 && i <= 14.0) ? rgb(i) : vec3(0.0); }',
    'void main() {',
    '  vec2 gp = vec2(gl_FragCoord.x, u_h - gl_FragCoord.y) / u_s;',
    '  vec2 c = (floor(gp) + 0.5) / R;',
    '  vec3 col = rgb(idx(c));',
    '  if (u_fx > 0.5) {',
    '    vec2 o = 1.0 / R;',
    '    vec3 g = 0.6 * (warm(c + vec2(1.0, 0.0) * o) + warm(c - vec2(1.0, 0.0) * o)',
    '                  + warm(c + vec2(0.0, 1.0) * o) + warm(c - vec2(0.0, 1.0) * o))',
    '           + 0.3 * (warm(c + vec2(2.0, 0.0) * o) + warm(c - vec2(2.0, 0.0) * o)',
    '                  + warm(c + vec2(0.0, 2.0) * o) + warm(c - vec2(0.0, 2.0) * o));',
    '    col += g * 0.18;',
    '    vec2 cell = fract(gp);',
    '    if (u_s >= 3.0 && (cell.x * u_s < 1.0 || cell.y * u_s < 1.0)) col *= 0.82;',
    '    col *= 0.92 + 0.08 * sin(3.14159265 * cell.y);',
    '    vec2 d = v - 0.5; col *= 1.0 - 0.6 * dot(d, d);',
    '  }',
    '  gl_FragColor = vec4(min(col, vec3(1.0)), 1.0);',
    '}'
  ].join('\n');

  function create(canvas, overlayEl) {
    const forceNoGL = (location.hash === '#no-webgl');
    const parent = canvas.parentNode;
    let glCanvas = canvas;          // the canvas that holds (or held) the WebGL context
    let c2dCanvas = null;           // the 2D canvas (the original one when GL was never tried)
    let cur = canvas;               // the visible canvas
    let gl = null, prog = null, tIdx = null, tPal = null, buf = null;
    let uFx = null, uS = null, uH = null;
    let mode = '2d';                // 'gl' | '2d'
    let fx = true, s = 1, dpr = 1, cssW = 160, cssH = 144;
    let availW = 160, availH = 144;
    let pal = new Uint8Array(64);
    for (let i = 0; i < 16; i++) pal[i * 4 + 3] = 255;
    const lastFb = new Uint8Array(W * H);
    let haveFb = false;
    let ctx2d = null, img = null, px32 = null;
    const lut = new Uint32Array(16);
    const self = { isGL: false, setPalette, draw, setFx, resize, get canvas() { return cur; } };

    function copyAttrs(from, to) {
      to.className = from.className;
      const label = from.getAttribute('aria-label');
      if (label) to.setAttribute('aria-label', label);
      if (from.getAttribute('role')) to.setAttribute('role', from.getAttribute('role'));
    }

    // ---- 2D --------------------------------------------------------------------------------
    function ensure2d() {
      if (c2dCanvas === null) {
        if (!glCanvas.__triedGL) { c2dCanvas = glCanvas; }          // never had a GL context
        else {
          c2dCanvas = document.createElement('canvas');
          copyAttrs(glCanvas, c2dCanvas);
          parent.insertBefore(c2dCanvas, glCanvas.nextSibling);
        }
        c2dCanvas.width = W; c2dCanvas.height = H;
      }
      if (!ctx2d) {
        ctx2d = c2dCanvas.getContext('2d', { alpha: false });
        img = ctx2d.createImageData(W, H);
        px32 = new Uint32Array(img.data.buffer);
      }
      return ctx2d;
    }
    function use2d() {
      ensure2d();
      mode = '2d'; self.isGL = false;
      if (glCanvas !== c2dCanvas) glCanvas.style.display = 'none';
      c2dCanvas.style.display = '';
      cur = c2dCanvas;
      rebuildLut();
      applySize();
      if (haveFb) draw(lastFb);
    }
    function rebuildLut() {
      for (let i = 0; i < 16; i++) {
        lut[i] = (pal[i * 4] | (pal[i * 4 + 1] << 8) | (pal[i * 4 + 2] << 16) | (255 << 24)) >>> 0;
      }
    }

    // ---- GL --------------------------------------------------------------------------------
    function compile(type, src) {
      const sh = gl.createShader(type);
      gl.shaderSource(sh, src); gl.compileShader(sh);
      if (!gl.getShaderParameter(sh, gl.COMPILE_STATUS)) { gl.deleteShader(sh); return null; }
      return sh;
    }
    function makeTex(w, h, fmt) {
      const t = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, t);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
      gl.texImage2D(gl.TEXTURE_2D, 0, fmt, w, h, 0, fmt, gl.UNSIGNED_BYTE, null);
      return t;
    }
    function buildGL() {
      const vs = compile(gl.VERTEX_SHADER, VS), fs = compile(gl.FRAGMENT_SHADER, FS);
      if (!vs || !fs) return false;
      prog = gl.createProgram();
      gl.attachShader(prog, vs); gl.attachShader(prog, fs);
      gl.bindAttribLocation(prog, 0, 'a_pos');
      gl.linkProgram(prog);
      if (!gl.getProgramParameter(prog, gl.LINK_STATUS)) return false;
      gl.useProgram(prog);
      buf = gl.createBuffer();
      gl.bindBuffer(gl.ARRAY_BUFFER, buf);
      gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STATIC_DRAW);
      gl.enableVertexAttribArray(0);
      gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);
      gl.activeTexture(gl.TEXTURE0);
      tIdx = makeTex(W, H, gl.LUMINANCE);
      gl.activeTexture(gl.TEXTURE1);
      tPal = makeTex(16, 1, gl.RGBA);
      gl.uniform1i(gl.getUniformLocation(prog, 'u_idx'), 0);
      gl.uniform1i(gl.getUniformLocation(prog, 'u_pal'), 1);
      uFx = gl.getUniformLocation(prog, 'u_fx');
      uS = gl.getUniformLocation(prog, 'u_s');
      uH = gl.getUniformLocation(prog, 'u_h');
      uploadPalette();
      return true;
    }
    function uploadPalette() {
      if (!gl) return;
      gl.activeTexture(gl.TEXTURE1);
      gl.bindTexture(gl.TEXTURE_2D, tPal);
      gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
      gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, 16, 1, gl.RGBA, gl.UNSIGNED_BYTE, pal);
    }
    function tryGL() {
      glCanvas.__triedGL = true;
      try {
        gl = glCanvas.getContext('webgl', { antialias: false, alpha: false, premultipliedAlpha: false });
      } catch (e) { gl = null; }
      if (!gl) return false;
      let ok = false;
      try { ok = buildGL(); } catch (e) { ok = false; }
      if (!ok) { gl = null; return false; }
      mode = 'gl'; self.isGL = true; cur = glCanvas;
      return true;
    }
    function setUniforms() {
      if (!gl || gl.isContextLost()) return;
      gl.useProgram(prog);
      gl.viewport(0, 0, W * s, H * s);
      gl.uniform1f(uS, s);
      gl.uniform1f(uH, H * s);
      gl.uniform1f(uFx, fx ? 1 : 0);
    }

    // ---- sizing ----------------------------------------------------------------------------
    function applySize() {
      const w = (W * s / dpr) + 'px', h = (H * s / dpr) + 'px';
      [glCanvas, c2dCanvas].forEach(function (c) {
        if (!c) return;
        c.style.width = w; c.style.height = h;
      });
      if (mode === 'gl') {
        if (glCanvas.width !== W * s || glCanvas.height !== H * s) { glCanvas.width = W * s; glCanvas.height = H * s; }
        setUniforms();
      } else if (c2dCanvas) {
        c2dCanvas.width = W; c2dCanvas.height = H;   // (re)setting clears; the caller redraws
        ctx2d = c2dCanvas.getContext('2d', { alpha: false });
        img = ctx2d.createImageData(W, H);
        px32 = new Uint32Array(img.data.buffer);
      }
      if (overlayEl) {
        overlayEl.style.width = w; overlayEl.style.height = h;
        const pitch = (s / dpr);
        overlayEl.style.setProperty('--pitch', pitch + 'px');
        overlayEl.classList.toggle('on', fx && mode !== 'gl');
      }
    }

    function resize(aw, ah) {
      availW = aw; availH = ah;
      dpr = window.devicePixelRatio || 1;
      s = Math.max(1, Math.floor(Math.min(aw * dpr / W, ah * dpr / H)));
      cssW = W * s / dpr; cssH = H * s / dpr;
      applySize();
      if (haveFb) draw(lastFb);
      return { s: s, cssW: cssW, cssH: cssH };
    }

    function setPalette(rgba64) {
      pal = new Uint8Array(64);
      pal.set(rgba64.subarray ? rgba64.subarray(0, 64) : rgba64);
      rebuildLut();
      uploadPalette();
      if (haveFb) draw(lastFb);
    }

    function draw(fb) {
      if (fb !== lastFb) { lastFb.set(fb); }
      haveFb = true;
      if (mode === 'gl') {
        if (!gl || gl.isContextLost()) return;
        gl.activeTexture(gl.TEXTURE0);
        gl.bindTexture(gl.TEXTURE_2D, tIdx);
        gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
        gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE, gl.UNSIGNED_BYTE, lastFb);
        gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
      } else if (ctx2d) {
        for (let i = 0; i < W * H; i++) px32[i] = lut[lastFb[i] & 15];
        ctx2d.putImageData(img, 0, 0);
      }
    }

    function setFx(on) {
      fx = !!on;
      if (mode === 'gl') { setUniforms(); if (haveFb) draw(lastFb); }
      if (overlayEl) overlayEl.classList.toggle('on', fx && mode !== 'gl');
    }

    // ---- boot ------------------------------------------------------------------------------
    glCanvas.addEventListener('webglcontextlost', function (ev) {
      ev.preventDefault();
      use2d();
    });
    glCanvas.addEventListener('webglcontextrestored', function () {
      try {
        if (buildGL()) {
          mode = 'gl'; self.isGL = true; cur = glCanvas;
          glCanvas.style.display = '';
          if (c2dCanvas && c2dCanvas !== glCanvas) c2dCanvas.style.display = 'none';
          applySize();
          if (haveFb) draw(lastFb);
        }
      } catch (e) { /* stay on 2D */ }
    });

    if (forceNoGL || !tryGL()) {
      if (!forceNoGL && glCanvas.__triedGL) {
        // The canvas now belongs to a (failed) WebGL context: swap in a clean 2D canvas.
        c2dCanvas = null;
      }
      use2d();
    } else {
      applySize();
    }
    if (overlayEl) overlayEl.classList.toggle('on', fx && mode !== 'gl');
    return self;
  }

  EP.Render = { create: create };
})();
