// EmberNoirBG - Lightweight, zero-dependency WebGL2 website background runtime
// for Ember Lang @shader programs (compiled by examples/portfolio_shader/build_glsl.cjs).
//
// Executes the verbatim Ember-generated GLSL ES 3.00 fragment shader into a
// responsive painterly framebuffer (Pass 1), then grades the 16-color palette
// and luminance plane with subtle neo-noir bloom and readability vignette (Pass 2).
// Automatically falls back to a minimal Canvas 2D painterly sunset if WebGL2
// is unavailable.
//
// Usage:
//   const bg = EmberNoirBG.mount('#noir-bg', { mood: 'dusk', pixelScale: 3 });
//   bg.setMood('rain');
//   bg.pulse(0.6, 0.78);
//   bg.destroy();
(function (root) {
  'use strict';

  var VS_SRC = [
    '#version 300 es',
    'in vec2 a_pos;',
    'out vec2 v_uv;',
    'void main() {',
    '  v_uv = a_pos * 0.5 + 0.5;',
    '  gl_Position = vec4(a_pos, 0.0, 1.0);',
    '}'
  ].join('\n');

  // Pass 2: Palette lookup + equal-luminance smooth dusk bloom + vignette + scrim.
  var DISPLAY_FS_SRC = [
    '#version 300 es',
    'precision highp float;',
    'in vec2 v_uv;',
    'out vec4 o_frag;',
    'uniform sampler2D u_tex;',
    'uniform vec2 u_res;',
    'uniform vec3 u_pal[16];',
    'uniform float u_bloom;',
    'uniform float u_vignette;',
    'uniform float u_scrim;',
    'uniform float u_time;',
    'uniform float u_grain;',
    '',
    'vec3 sample_ember(vec2 uv) {',
    '  // Pass 1 renders Ember coordinates with y=0 at bottom of FBO; flip so y=0 is top.',
    '  vec2 fuv = vec2(clamp(uv.x, 0.0, 1.0), clamp(1.0 - uv.y, 0.0, 1.0));',
    '  vec4 t = texture(u_tex, fuv);',
    '  int idx = int(clamp(t.r * 255.0 + 0.5, 0.0, 15.0));',
    '  float lvl = clamp(t.g * 255.0, 0.0, 100.0) / 100.0;',
    '  // Gentle Cairnlight-style tone curve keeps shadows rich and dusk highlights creamy.',
    '  float k = mix(0.14, 1.06, pow(lvl, 0.92));',
    '  return u_pal[idx] * k;',
    '}',
    '',
    'float sample_lvl(vec2 uv) {',
    '  vec2 fuv = vec2(clamp(uv.x, 0.0, 1.0), clamp(1.0 - uv.y, 0.0, 1.0));',
    '  return clamp(texture(u_tex, fuv).g * 255.0, 0.0, 100.0) / 100.0;',
    '}',
    '',
    'void main() {',
    '  vec3 col = sample_ember(v_uv);',
    '  if (u_bloom > 0.001) {',
    '    vec2 texel = 1.0 / max(u_res, vec2(1.0));',
    '    vec3 glow = vec3(0.0);',
    '    float wsum = 0.0;',
    '    // Compact 8-tap cross+diagonal dusk halo around bright amber, cream, and neon accents.',
    '    vec2 o1 = texel * 1.6;',
    '    vec2 o2 = texel * 3.8;',
    '    for (int i = 0; i < 4; i++) {',
    '      vec2 d = (i == 0) ? vec2(1.0, 0.0) : (i == 1) ? vec2(-1.0, 0.0) : (i == 2) ? vec2(0.0, 1.0) : vec2(0.0, -1.0);',
    '      vec2 g = (i == 0) ? vec2(0.7, 0.7) : (i == 1) ? vec2(-0.7, 0.7) : (i == 2) ? vec2(0.7, -0.7) : vec2(-0.7, -0.7);',
    '      float l1 = max(sample_lvl(v_uv + d * o1) - 0.70, 0.0);',
    '      float l2 = max(sample_lvl(v_uv + g * o2) - 0.72, 0.0);',
    '      glow += sample_ember(v_uv + d * o1) * l1 * 1.4;',
    '      glow += sample_ember(v_uv + g * o2) * l2 * 1.0;',
    '      wsum += 2.4;',
    '    }',
    '    col += (glow / wsum) * u_bloom * 1.9;',
    '  }',
    '',
    '  // Soft radial readability vignette.',
    '  vec2 q = v_uv - 0.5;',
    '  float vig = 1.0 - smoothstep(0.32, 0.92, length(q * vec2(1.15, 1.05))) * u_vignette;',
    '  col *= vig;',
    '',
    '  // Subtle analog film grain.',
    '  if (u_grain > 0.001) {',
    '    float n = fract(sin(dot(gl_FragCoord.xy + vec2(u_time * 13.7, u_time * 7.3), vec2(12.9898, 78.233))) * 43758.5453);',
    '    col += (n - 0.5) * u_grain;',
    '  }',
    '',
    '  // Optional darkening scrim for high-contrast portfolio text.',
    '  col = mix(col, vec3(0.02, 0.015, 0.045), clamp(u_scrim, 0.0, 0.85));',
    '  // Mild filmic shoulder so bright sun/neon blends smoothly.',
    '  col = col / (vec3(1.0) + max(col - 0.88, vec3(0.0)) * 0.45);',
    '  o_frag = vec4(clamp(col, 0.0, 1.0), 1.0);',
    '}'
  ].join('\n');

  function hexToRgb(hex) {
    var h = String(hex || '#000000').replace('#', '');
    if (h.length === 3) h = h[0] + h[0] + h[1] + h[1] + h[2] + h[2];
    var n = parseInt(h, 16) || 0;
    return [((n >> 16) & 255) / 255, ((n >> 8) & 255) / 255, (n & 255) / 255];
  }

  function compileShader(gl, type, src, label) {
    var sh = gl.createShader(type);
    gl.shaderSource(sh, src);
    gl.compileShader(sh);
    if (!gl.getShaderParameter(sh, gl.COMPILE_STATUS)) {
      var log = gl.getShaderInfoLog(sh) || 'compile error';
      gl.deleteShader(sh);
      throw new Error('EmberNoirBG ' + label + ': ' + log);
    }
    return sh;
  }

  function linkProgram(gl, vsSrc, fsSrc, label) {
    var vs = compileShader(gl, gl.VERTEX_SHADER, vsSrc, label + ' VS');
    var fs = compileShader(gl, gl.FRAGMENT_SHADER, fsSrc, label + ' FS');
    var prog = gl.createProgram();
    gl.attachShader(prog, vs);
    gl.attachShader(prog, fs);
    gl.bindAttribLocation(prog, 0, 'a_pos');
    gl.linkProgram(prog);
    gl.deleteShader(vs);
    gl.deleteShader(fs);
    if (!gl.getProgramParameter(prog, gl.LINK_STATUS)) {
      var log = gl.getProgramInfoLog(prog) || 'link error';
      gl.deleteProgram(prog);
      throw new Error('EmberNoirBG ' + label + ' link: ' + log);
    }
    return prog;
  }

  function resolveTarget(target) {
    if (typeof target === 'string') return document.querySelector(target);
    return target || null;
  }

  function resolveMood(moods, mood) {
    if (typeof mood === 'number' && moods[mood]) return mood;
    var key = String(mood || '').toLowerCase();
    for (var i = 0; i < moods.length; i++) {
      if (moods[i].id === key) return i;
    }
    return 0;
  }

  function mountFallback2D(canvas, moods, opts) {
    var ctx = canvas.getContext('2d');
    var moodIdx = resolveMood(moods, opts.mood);
    var raf = 0;
    var destroyed = false;
    var paused = !!opts.paused;

    function draw() {
      if (destroyed) return;
      var w = canvas.clientWidth || window.innerWidth || 1;
      var h = canvas.clientHeight || window.innerHeight || 1;
      if (canvas.width !== w || canvas.height !== h) {
        canvas.width = w;
        canvas.height = h;
      }
      var pal = moods[moodIdx].colors;
      var g = ctx.createLinearGradient(0, 0, 0, h);
      g.addColorStop(0.0, pal[1]);
      g.addColorStop(0.32, pal[3]);
      g.addColorStop(0.54, pal[5]);
      g.addColorStop(0.66, pal[7]);
      g.addColorStop(0.68, pal[11]);
      g.addColorStop(1.0, pal[0]);
      ctx.fillStyle = g;
      ctx.fillRect(0, 0, w, h);
      var sunX = w * 0.5;
      var sunY = h * 0.52;
      var r = Math.min(w, h) * 0.16;
      var sg = ctx.createRadialGradient(sunX, sunY, r * 0.2, sunX, sunY, r * 1.4);
      sg.addColorStop(0.0, pal[10]);
      sg.addColorStop(0.55, pal[8]);
      sg.addColorStop(1.0, 'rgba(0,0,0,0)');
      ctx.fillStyle = sg;
      ctx.beginPath();
      ctx.arc(sunX, sunY, r * 1.4, 0, Math.PI * 2);
      ctx.fill();
      if (opts.scrim > 0) {
        ctx.fillStyle = 'rgba(5,4,12,' + Math.min(0.85, Math.max(0, opts.scrim)) + ')';
        ctx.fillRect(0, 0, w, h);
      }
    }

    draw();
    window.addEventListener('resize', draw);
    return {
      backend: 'canvas2d',
      setMood: function (m) { moodIdx = resolveMood(moods, m); if (!paused) draw(); },
      setOptions: function (next) { Object.assign(opts, next || {}); draw(); },
      pulse: function () {},
      pause: function () { paused = true; if (raf) cancelAnimationFrame(raf); raf = 0; },
      resume: function () { paused = false; draw(); },
      destroy: function () {
        destroyed = true;
        if (raf) cancelAnimationFrame(raf);
        window.removeEventListener('resize', draw);
      }
    };
  }

  function mount(target, userOpts) {
    var shaderData = (userOpts && userOpts.shader) || root.EMBER_NOIR_SHADER;
    if (!shaderData || !shaderData.glsl) {
      throw new Error('EmberNoirBG: neo_noir_shader.generated.js must be loaded before mount()');
    }
    var host = resolveTarget(target);
    if (!host) throw new Error('EmberNoirBG: target element not found');

    var ownsCanvas = host.tagName !== 'CANVAS';
    var canvas = ownsCanvas ? document.createElement('canvas') : host;
    if (ownsCanvas) {
      canvas.setAttribute('aria-hidden', 'true');
      canvas.style.cssText = 'display:block;width:100%;height:100%;image-rendering:pixelated;';
      host.appendChild(canvas);
    }

    var moods = shaderData.moods || [];
    var mq = window.matchMedia ? window.matchMedia('(prefers-reduced-motion: reduce)') : null;
    var opts = Object.assign({
      mood: 'dusk',
      pixelScale: 3,
      maxPixels: 360000,
      interactive: true,
      scrollParallax: 0.22,
      bloom: 0.38,
      vignette: 0.32,
      scrim: 0.0,
      grain: 0.02,
      paused: false,
      calm: mq ? mq.matches : false,
      onMoodChange: null
    }, userOpts || {});

    var gl = null;
    try {
      gl = canvas.getContext('webgl2', {
        alpha: false,
        antialias: false,
        depth: false,
        stencil: false,
        preserveDrawingBuffer: false,
        powerPreference: 'low-power'
      });
    } catch (_) {
      gl = null;
    }

    if (!gl) {
      return mountFallback2D(canvas, moods, opts);
    }

    // Compile Pass 1 (verbatim Ember-generated GLSL ES 3.00) and Pass 2 (palette & bloom).
    var pass1 = linkProgram(gl, VS_SRC, shaderData.glsl, 'EmberPass');
    var pass2 = linkProgram(gl, VS_SRC, DISPLAY_FS_SRC, 'DisplayPass');

    var quadVao = gl.createVertexArray();
    var quadBuf = gl.createBuffer();
    gl.bindVertexArray(quadVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, quadBuf);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STATIC_DRAW);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);
    gl.bindVertexArray(null);

    // Dummy 1x1 textures for unused Ember prelude samplers (u_pic, u_fb, u_lp, u_hu, u_dz, u_snap, u_lut).
    var dummyTex = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, dummyTex);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 1, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, new Uint8Array([0, 0, 0, 255]));
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);

    // Pass 1 offscreen framebuffer (responsive painterly resolution pw x ph).
    var fbo = gl.createFramebuffer();
    var fboTex = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, fboTex);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);

    var pw = 160;
    var ph = 90;

    function resize() {
      var cw = Math.max(1, Math.round(canvas.clientWidth || host.clientWidth || window.innerWidth || 160));
      var ch = Math.max(1, Math.round(canvas.clientHeight || host.clientHeight || window.innerHeight || 90));
      var dpr = Math.min(window.devicePixelRatio || 1, 2);
      var scale = Math.max(1, Math.min(8, Number(opts.pixelScale) || 3));
      var nextPw = Math.max(96, Math.round(cw / scale));
      var nextPh = Math.max(64, Math.round(ch / scale));
      var count = nextPw * nextPh;
      if (count > opts.maxPixels) {
        var shrink = Math.sqrt(opts.maxPixels / count);
        nextPw = Math.max(96, Math.round(nextPw * shrink));
        nextPh = Math.max(64, Math.round(nextPh * shrink));
      }
      var backW = Math.round(cw * dpr);
      var backH = Math.round(ch * dpr);
      if (canvas.width !== backW || canvas.height !== backH) {
        canvas.width = backW;
        canvas.height = backH;
      }
      if (nextPw !== pw || nextPh !== ph || !fboTex._sized) {
        pw = nextPw;
        ph = nextPh;
        gl.bindTexture(gl.TEXTURE_2D, fboTex);
        gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, pw, ph, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
        gl.bindFramebuffer(gl.FRAMEBUFFER, fbo);
        gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, fboTex, 0);
        gl.bindFramebuffer(gl.FRAMEBUFFER, null);
        fboTex._sized = true;
      }
    }

    // Look up uniform locations once.
    var u1 = {
      view: gl.getUniformLocation(pass1, 'u_view'),
      pal0: gl.getUniformLocation(pass1, 'u_pal0'),
      pal1: gl.getUniformLocation(pass1, 'u_pal1'),
      fuse: gl.getUniformLocation(pass1, 'u_fuse'),
      plane: gl.getUniformLocation(pass1, 'u_plane'),
      away: gl.getUniformLocation(pass1, 'u_away'),
      sw: gl.getUniformLocation(pass1, 'e_sw'),
      sh: gl.getUniformLocation(pass1, 'e_sh'),
      t: gl.getUniformLocation(pass1, 'e_t'),
      px: gl.getUniformLocation(pass1, 'e_px'),
      py: gl.getUniformLocation(pass1, 'e_py'),
      pwarm: gl.getUniformLocation(pass1, 'e_pwarm'),
      scrollY: gl.getUniformLocation(pass1, 'e_scroll_y'),
      calm: gl.getUniformLocation(pass1, 'e_calm'),
      starX: gl.getUniformLocation(pass1, 'e_star_x'),
      starY: gl.getUniformLocation(pass1, 'e_star_y'),
      starT: gl.getUniformLocation(pass1, 'e_star_t'),
      rx: [], ry: [], rt: []
    };
    for (var ri = 1; ri <= 4; ri++) {
      u1.rx.push(gl.getUniformLocation(pass1, 'e_r' + ri + 'x'));
      u1.ry.push(gl.getUniformLocation(pass1, 'e_r' + ri + 'y'));
      u1.rt.push(gl.getUniformLocation(pass1, 'e_r' + ri + 't'));
    }

    var u2 = {
      tex: gl.getUniformLocation(pass2, 'u_tex'),
      res: gl.getUniformLocation(pass2, 'u_res'),
      pal: gl.getUniformLocation(pass2, 'u_pal'),
      bloom: gl.getUniformLocation(pass2, 'u_bloom'),
      vignette: gl.getUniformLocation(pass2, 'u_vignette'),
      scrim: gl.getUniformLocation(pass2, 'u_scrim'),
      time: gl.getUniformLocation(pass2, 'u_time'),
      grain: gl.getUniformLocation(pass2, 'u_grain')
    };

    // Palette blending state (16 RGB triples packed into Float32Array(48)).
    var palTables = moods.map(function (m) {
      var arr = new Float32Array(48);
      for (var i = 0; i < 16; i++) {
        var rgb = hexToRgb(m.colors[i]);
        arr[i * 3 + 0] = rgb[0];
        arr[i * 3 + 1] = rgb[1];
        arr[i * 3 + 2] = rgb[2];
      }
      return arr;
    });
    var moodIdx = resolveMood(moods, opts.mood);
    var curPal = new Float32Array(palTables[moodIdx]);
    var targetPal = palTables[moodIdx];

    // Interactive state.
    var simTime = 0;
    var lastTs = 0;
    var px = 0.5, py = 0.42;
    var tpx = 0.5, tpy = 0.42;
    var pwarm = 0, tpwarm = 0;
    var scrollY = 0, tscrollY = 0;
    var ripples = [
      { x: 0.5, y: 0.78, t: -1 },
      { x: 0.5, y: 0.78, t: -1 },
      { x: 0.5, y: 0.78, t: -1 },
      { x: 0.5, y: 0.78, t: -1 }
    ];
    var rslot = 0;
    var starX = 0.22, starY = 0.14, starT = -1;
    var autoStarIn = 7.5;
    var idleTimer = 0;
    var paused = !!opts.paused;
    var inView = true;
    var tabHidden = document.hidden;
    var destroyed = false;
    var contextLost = false;
    var raf = 0;

    function pulse(nx, ny) {
      var cx = Math.max(0.02, Math.min(0.98, typeof nx === 'number' ? nx : 0.5));
      var cy = Math.max(0.04, Math.min(0.98, typeof ny === 'number' ? ny : 0.78));
      var ry = Math.max(0.68, Math.min(0.97, cy));
      ripples[rslot % 4] = { x: cx, y: ry, t: 0 };
      rslot++;
      starX = Math.max(0.06, Math.min(0.58, cx - 0.14));
      starY = Math.max(0.06, Math.min(0.28, 0.08 + Math.random() * 0.18));
      starT = 0;
      autoStarIn = 9 + Math.random() * 9;
      if (paused && !destroyed && !contextLost) renderFrame();
    }

    function updateScroll() {
      var maxScroll = Math.max(1, document.documentElement.scrollHeight - window.innerHeight);
      var frac = Math.max(0, Math.min(1, (window.scrollY || 0) / maxScroll));
      tscrollY = (frac - 0.15) * (Number(opts.scrollParallax) || 0) * 2.0;
    }

    function onPointerMove(e) {
      if (!opts.interactive) return;
      var rect = canvas.getBoundingClientRect();
      if (rect.width < 1 || rect.height < 1) return;
      tpx = Math.max(0, Math.min(1, (e.clientX - rect.left) / rect.width));
      tpy = Math.max(0, Math.min(1, (e.clientY - rect.top) / rect.height));
      tpwarm = 1.0;
      idleTimer = 0;
    }

    function onPointerDown(e) {
      if (!opts.interactive) return;
      // Ignore clicks on explicit interactive controls marked with data-noir-ui.
      if (e.target && e.target.closest && e.target.closest('[data-noir-ui], a, button, input, select, textarea')) return;
      var rect = canvas.getBoundingClientRect();
      if (rect.width < 1 || rect.height < 1) return;
      var nx = (e.clientX - rect.left) / rect.width;
      var ny = (e.clientY - rect.top) / rect.height;
      tpx = Math.max(0, Math.min(1, nx));
      tpy = Math.max(0, Math.min(1, ny));
      tpwarm = 1.0;
      idleTimer = 0;
      pulse(nx, ny);
    }

    function onPointerLeave() {
      tpwarm = 0;
    }

    function onVisibility() {
      tabHidden = document.hidden;
      lastTs = 0;
      schedule();
    }

    function onReducedMotion(e) {
      opts.calm = !!e.matches;
      renderFrame();
    }

    function onContextLost(e) {
      e.preventDefault();
      contextLost = true;
      if (raf) cancelAnimationFrame(raf);
      raf = 0;
    }

    function onContextRestored() {
      contextLost = false;
      fboTex._sized = false;
      resize();
      schedule();
    }

    function renderFrame() {
      if (destroyed || contextLost) return;
      // Pass 1: run Ember's compiled @shader into pw x ph FBO.
      gl.bindFramebuffer(gl.FRAMEBUFFER, fbo);
      gl.viewport(0, 0, pw, ph);
      gl.useProgram(pass1);
      gl.bindVertexArray(quadVao);

      gl.activeTexture(gl.TEXTURE0);
      gl.bindTexture(gl.TEXTURE_2D, dummyTex);
      if (u1.view) gl.uniform4f(u1.view, 0, 0, simTime * 60, 100);
      if (u1.pal0) gl.uniform1i(u1.pal0, 0x76543210);
      if (u1.pal1) gl.uniform1i(u1.pal1, 0xfedcba98 | 0);
      if (u1.fuse) gl.uniform1i(u1.fuse, 0);
      if (u1.plane) gl.uniform1i(u1.plane, 1);
      if (u1.away) gl.uniform1i(u1.away, 0);
      if (u1.sw) gl.uniform1f(u1.sw, pw);
      if (u1.sh) gl.uniform1f(u1.sh, ph);
      if (u1.t) gl.uniform1f(u1.t, simTime);
      if (u1.px) gl.uniform1f(u1.px, px);
      if (u1.py) gl.uniform1f(u1.py, py);
      if (u1.pwarm) gl.uniform1f(u1.pwarm, pwarm);
      if (u1.scrollY) gl.uniform1f(u1.scrollY, scrollY);
      if (u1.calm) gl.uniform1f(u1.calm, opts.calm ? 1.0 : 0.0);
      if (u1.starX) gl.uniform1f(u1.starX, starX);
      if (u1.starY) gl.uniform1f(u1.starY, starY);
      if (u1.starT) gl.uniform1f(u1.starT, starT);
      for (var i = 0; i < 4; i++) {
        if (u1.rx[i]) gl.uniform1f(u1.rx[i], ripples[i].x);
        if (u1.ry[i]) gl.uniform1f(u1.ry[i], ripples[i].y);
        if (u1.rt[i]) gl.uniform1f(u1.rt[i], ripples[i].t);
      }
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);

      // Pass 2: palette lookup + neo-noir dusk bloom + readability vignette.
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      gl.viewport(0, 0, canvas.width, canvas.height);
      gl.useProgram(pass2);
      gl.activeTexture(gl.TEXTURE0);
      gl.bindTexture(gl.TEXTURE_2D, fboTex);
      gl.uniform1i(u2.tex, 0);
      gl.uniform2f(u2.res, pw, ph);
      gl.uniform3fv(u2.pal, curPal);
      gl.uniform1f(u2.bloom, opts.calm ? opts.bloom * 0.65 : opts.bloom);
      gl.uniform1f(u2.vignette, opts.vignette);
      gl.uniform1f(u2.scrim, opts.scrim);
      gl.uniform1f(u2.time, simTime);
      gl.uniform1f(u2.grain, opts.calm ? 0.0 : opts.grain);
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
      gl.bindVertexArray(null);
    }

    function step(ts) {
      raf = 0;
      if (destroyed || paused || tabHidden || !inView || contextLost) return;
      if (!lastTs) lastTs = ts;
      var dt = Math.min(0.05, Math.max(0.001, (ts - lastTs) / 1000));
      lastTs = ts;
      simTime += opts.calm ? dt * 0.35 : dt;

      // Smooth pointer easing and gentle idle fade.
      var ease = 1 - Math.exp(-dt * 5.2);
      px += (tpx - px) * ease;
      py += (tpy - py) * ease;
      scrollY += (tscrollY - scrollY) * (1 - Math.exp(-dt * 6.0));
      idleTimer += dt;
      if (idleTimer > 2.8) tpwarm = 0;
      pwarm += (tpwarm - pwarm) * (1 - Math.exp(-dt * 3.0));

      // Smooth mood palette cross-fade.
      var blend = 1 - Math.exp(-dt * 3.8);
      for (var k = 0; k < 48; k++) {
        curPal[k] += (targetPal[k] - curPal[k]) * blend;
      }

      // Advance active ripples and shooting star.
      for (var i = 0; i < 4; i++) {
        if (ripples[i].t >= 0) {
          ripples[i].t += dt;
          if (ripples[i].t > 3.2) ripples[i].t = -1;
        }
      }
      if (starT >= 0) {
        starT += dt;
        if (starT > 1.35) starT = -1;
      } else if (!opts.calm) {
        autoStarIn -= dt;
        if (autoStarIn <= 0) {
          starX = 0.08 + Math.random() * 0.45;
          starY = 0.06 + Math.random() * 0.18;
          starT = 0;
          autoStarIn = 11 + Math.random() * 11;
        }
      }

      renderFrame();
      schedule();
    }

    function schedule() {
      if (!raf && !destroyed && !paused && !tabHidden && inView && !contextLost) {
        raf = requestAnimationFrame(step);
      }
    }

    var ro = null;
    if (typeof ResizeObserver === 'function') {
      ro = new ResizeObserver(function () { resize(); if (paused) renderFrame(); });
      ro.observe(canvas);
    }
    var io = null;
    if (typeof IntersectionObserver === 'function') {
      io = new IntersectionObserver(function (entries) {
        inView = entries.some(function (en) { return en.isIntersecting; });
        if (inView) { lastTs = 0; schedule(); }
      }, { threshold: 0.01 });
      io.observe(canvas);
    }

    window.addEventListener('resize', resize);
    window.addEventListener('scroll', updateScroll, { passive: true });
    window.addEventListener('pointermove', onPointerMove, { passive: true });
    window.addEventListener('pointerdown', onPointerDown, { passive: true });
    window.addEventListener('pointerleave', onPointerLeave, { passive: true });
    document.addEventListener('visibilitychange', onVisibility);
    canvas.addEventListener('webglcontextlost', onContextLost);
    canvas.addEventListener('webglcontextrestored', onContextRestored);
    if (mq && mq.addEventListener) mq.addEventListener('change', onReducedMotion);

    resize();
    updateScroll();
    renderFrame();
    schedule();

    return {
      backend: 'webgl2',
      moods: moods.map(function (m) { return { id: m.id, name: m.name }; }),
      setMood: function (m) {
        moodIdx = resolveMood(moods, m);
        targetPal = palTables[moodIdx];
        if (paused) curPal.set(targetPal);
        if (typeof opts.onMoodChange === 'function') opts.onMoodChange(moods[moodIdx].id, moodIdx);
        if (paused) renderFrame();
      },
      getMood: function () { return moods[moodIdx].id; },
      setOptions: function (next) {
        var needResize = next && (next.pixelScale !== undefined || next.maxPixels !== undefined);
        Object.assign(opts, next || {});
        if (needResize) resize();
        updateScroll();
        if (paused) renderFrame();
      },
      pulse: pulse,
      pause: function () {
        paused = true;
        if (raf) cancelAnimationFrame(raf);
        raf = 0;
      },
      resume: function () {
        paused = false;
        lastTs = 0;
        schedule();
      },
      isPaused: function () { return paused; },
      destroy: function () {
        destroyed = true;
        if (raf) cancelAnimationFrame(raf);
        if (ro) ro.disconnect();
        if (io) io.disconnect();
        window.removeEventListener('resize', resize);
        window.removeEventListener('scroll', updateScroll);
        window.removeEventListener('pointermove', onPointerMove);
        window.removeEventListener('pointerdown', onPointerDown);
        window.removeEventListener('pointerleave', onPointerLeave);
        document.removeEventListener('visibilitychange', onVisibility);
        canvas.removeEventListener('webglcontextlost', onContextLost);
        canvas.removeEventListener('webglcontextrestored', onContextRestored);
        if (mq && mq.removeEventListener) mq.removeEventListener('change', onReducedMotion);
        gl.deleteTexture(dummyTex);
        gl.deleteTexture(fboTex);
        gl.deleteFramebuffer(fbo);
        gl.deleteBuffer(quadBuf);
        gl.deleteVertexArray(quadVao);
        gl.deleteProgram(pass1);
        gl.deleteProgram(pass2);
        if (ownsCanvas && canvas.parentNode) canvas.parentNode.removeChild(canvas);
      }
    };
  }

  root.EmberNoirBG = { mount: mount };
  if (typeof module === 'object' && module && module.exports) module.exports = root.EmberNoirBG;
})(typeof window !== 'undefined' ? window : globalThis);
