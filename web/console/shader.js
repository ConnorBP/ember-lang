/* shader.js - the cart's @shader functions on the GPU (docs/planning/plan_GPU_SHADERS.md 4.2, 4.6). Classic script, WebGL2 only, ASCII.
   A JavaScript port of console/display/shader_gl.cpp: the core (ec_shade_*) hands over generated GLSL ES 3.00 and a list of `shade`
   calls; this draws each into its own 160x144 RGBA8 target, merges them with the cart's framebuffer (a pixel holding 16 + n is call
   n's) and leaves two textures, colour index and light in the red channel, that EPD.create(...).setOverride gives the display
   pipeline. Nothing is read back unless asked (Calm, tests).
   The block world (plan_GPU_SHADERS 7.3): three copies of the cells beside three copies of the map of heights (u_vh, RGBA8UI 256 x 320).
   The fused pass (7.3 D): a frame with one shade call (the whole screen or a rectangle) is drawn in place of the
   display's first pass, with three attachments: the display's cells, the colour index and the light. The caller asks for it with
   frame.defer = pipe.fuseTargets() of the display; render then only prepares and returns { idx, lvl, fuse(level) }, and the display calls
   fuse(level) where it would make the cells (P1). Without WebGL2 (EPS.create gives null), without three colour attachments, with a program that has no
   u_fuse or no u_snap in its text (an older module), with Calm or a second call, everything runs as before. A call with a picture under it (a shader that may leave a pixel, or reads one with pget) fuses too: the program reads the game's pixel from a snapshot texture (u_snap) where it returns a negative number. */
(function () {
  'use strict';
  const EPS = (window.EPS = window.EPS || {});
  const W = 160, H = 144, MAXCALLS = 8;
  // Texture units of a shader draw. The merge pass keeps u_fb, u_lp, u_hu, u_dz on 0, 1, 10, 11; a shader has at most 16 samplers, and a sampler
  // of one type must not share a unit with one of another type (the arrays and the cells are usampler2D). Unit 7 is the scratch for uploads.
  const U_FB = 0, U_LP = 1, U_LUT = 2, U_VH = 3, U_HIT = 4, U_AIM = 5, U_SCRATCH = 7, U_VOX = 8, U_LOOK = 9, U_HU = 10, U_DZ = 11, U_ARR = 12, U_FAR = 6, U_HITB = U_AIM;   // (U_HITB: the pane behind which a colour pass looks; the coarse start on that unit belongs to the walk's passes, which do not read the pane. Not U_SCRATCH: a fused pass has the picture beneath the call there, and two kinds of sampler on one unit draw nothing at all.) (U_FAR: the far map of an endless world with an @far function: 256 x 288 RG8UI)
  const FAR_W = 256, FAR_ROWS = 288;
  const VH_W = 256, VH_H = 576;

  // ---- the run time limit (plan_GPU_SHADERS 10.1): the same states as console/display/shader_pace.hpp ---------------------------------
  // EPS.Pace(limits) is the state machine (the host feeds it the milliseconds of each picture); EPS.Guard(storage, prefix) keeps the marker, the
  // record of good keys and the quarantine in localStorage (any object with getItem / setItem / removeItem will do, a test gives its own).
  // States: 0 new, 1 good, 2 slow, 3 bad, 4 locked. Coarser pixels are not built: a step goes straight to every other picture (coarse: false).
  EPS.Pace = function (limits) {
    const L = Object.assign({ goodPictures: 60, slowMs: 40, slowRun: 6, badMs: 1000, recoverMs: 5000, maxLevel: 3, coarse: false }, limits || {});
    let state = 0, level = 0, run = 0, goodRun = 0, pictures = 0, lost = 0, since = 0, lastMs = 0, maxMs = 0, wait = 1, upAt = -1;
    let everGood = false, badSeen = false, off = false, madeGood = false, flip = false, why = '';
    const self = {
      start: function (knownGood, locked) {
        state = locked ? 4 : (knownGood ? 1 : 0); everGood = !!knownGood; why = locked ? 'stopped' : '';
        level = run = goodRun = pictures = lost = 0; since = 0; badSeen = off = madeGood = flip = false; maxMs = lastMs = 0; wait = 1; upAt = -1;
      },
      picture: function (ms, now) {
        if (state === 4 || off) return;
        pictures++; lastMs = ms; if (ms > maxMs) maxMs = ms;
        const slow = ms > L.slowMs, bad = ms > L.badMs;
        if (ms > (level >= 3 ? L.slowMs : L.slowMs * 0.5)) since = now;   // (room: see shader_pace.hpp; every picture again needs no more than pictures that are not slow)
        if (bad) {
          if (badSeen) { off = true; return; }
          badSeen = true; state = 3; level = Math.max(level, L.coarse ? 2 : L.maxLevel); run = 0;
          return;
        }
        if (slow) {
          if (++run >= L.slowRun) {
            run = 0;
            if (level < L.maxLevel) {
              level = L.coarse ? level + 1 : L.maxLevel;
              wait = upAt >= 0 && now - upAt < L.recoverMs * wait ? Math.min(wait * 2, 8) : 1;
            }
            if (state !== 3) state = 2;
            goodRun = 0;
          }
          return;
        }
        run = 0;
        if (state === 0 && level === 0 && ++goodRun >= L.goodPictures) { state = 1; madeGood = true; everGood = true; }
        if (level > 0 && now - since >= L.recoverMs * wait) {
          level = L.coarse ? level - 1 : 0; since = upAt = now;
          if (level === 0 && (state === 2 || state === 3)) { state = everGood ? 1 : 0; goodRun = 0; }
        }
      },
      contextLost: function () { if (++lost >= 2) { state = 4; why = 'context'; } },
      // why the picture is not (or not fully) drawn by the chip: 'stopped' (the marker of a run that stopped the device), 'context' (the chip was reset twice),
      // 'slow' (pictures are skipped or the cart was given up), or '' (nothing to say)
      notice: function () { return state === 4 ? why : (off || (state >= 2 && level > 0)) ? 'slow' : ''; },
      skipPicture: function () { if (level < 3) return false; flip = !flip; return flip; },
      takeMadeGood: function () { const r = madeGood; madeGood = false; return r; },
      state: function () { return state; }, off: function () { return off || state === 4; }, level: function () { return level; },
      needsMarker: function () { return state === 0 || state === 2 || state === 3; },
      bands: function () { return state === 0 || state === 3; }, pictures: function () { return pictures; },
      lastMs: function () { return lastMs; }, maxMs: function () { return maxMs; }
    };
    return self;
  };
  EPS.Guard = function (storage, prefix) {
    const P = prefix || 'ember.shader.';
    function get(k) { try { return storage.getItem(P + k); } catch (e) { return null; } }
    function set(k, v) { try { storage.setItem(P + k, v); } catch (e) { /* a full or forbidden store: the guard is then blind, the pace still works */ } }
    function del(k) { try { storage.removeItem(P + k); } catch (e) { /* as above */ } }
    function list(k) { const v = get(k); return v ? v.split('\n').filter(Boolean) : []; }
    const g = {
      stale: '', once: '',
      // The first time a key's marker is found the cart is drawn without its graphics for this one run and tried again at the next start (a closed tab or
      // a second tab is not a stopped machine, and nothing lifts a lock yet); the second time it is locked until the cart or the browser's driver changes.
      init: function () {
        g.stale = get('booting') || ''; g.once = '';
        if (!g.stale) return;
        if (list('strikes').indexOf(g.stale) >= 0) { if (list('quarantine').indexOf(g.stale) < 0) set('quarantine', list('quarantine').concat([g.stale]).slice(-64).join('\n')); }
        else { set('strikes', list('strikes').concat([g.stale]).slice(-64).join('\n')); g.once = g.stale; }
        del('booting');
      },
      locked: function (k) { return (g.once !== '' && k === g.once) || list('quarantine').indexOf(k) >= 0; },
      knownGood: function (k) { return list('good').indexOf(k) >= 0; },
      arm: function (k) { set('booting', k); },
      disarm: function () { del('booting'); },
      recordGood: function (k) { if (!g.knownGood(k)) set('good', list('good').concat([k]).slice(-64).join('\n')); g.disarm(); },
      lock: function (k) { if (!g.locked(k)) set('quarantine', list('quarantine').concat([k]).slice(-64).join('\n')); g.disarm(); },
      tryAgain: function (k) {
        set('quarantine', list('quarantine').filter(function (x) { return x !== k; }).join('\n'));
        set('strikes', list('strikes').filter(function (x) { return x !== k; }).join('\n'));
        if (g.once === k) g.once = '';
      }
    };
    return g;
  };
  // What the page tells the player (plain words; the native program says the same through post_message): one text for each cause, with TRY AGAIN and CARRY ON for all.
  EPS.notices = {
    stopped: 'The graphics of this game stopped your device last time, so they are switched off and the game is drawn the plain way.',
    context: 'The graphics chip was reset twice while this game ran, so it is drawn the plain way now.',
    slow: 'The graphics of this game are too slow on this device: some pictures are skipped or the game is drawn the plain way.',
    refused: 'The graphics of this game could not be built here, so the game is drawn the plain way.'      // by the chip or by us: the Log has the reason
  };
  // When the page shows a text of EPS.notices, and when it writes it into the Log. The key names the game (the cart's id). A cause is written into the Log once
  // for a game; after CARRY ON the same cause is not shown again over that game (it plays on, drawn the plain way or with pictures left out), a new game starts fresh.
  EPS.NoticeGate = function () {
    let key = null, quiet = {}, said = {};
    const at = function (k) { if (k !== key) { key = k; quiet = {}; said = {}; } };
    return {
      look: function (k, kind) {
        at(k);
        if (!kind || !Object.prototype.hasOwnProperty.call(EPS.notices, kind)) return { show: false, log: false };
        const log = !said[kind]; said[kind] = true;
        return { show: !quiet[kind], log: log };
      },
      carryOn: function (k, kind) { at(k); if (kind) quiet[kind] = true; }
    };
  };
  const VS = '#version 300 es\nin vec2 a_pos;\nvoid main() { gl_Position = vec4(a_pos, 0.0, 1.0); }\n';
  const RESOLVE_FS = [
    '#version 300 es', 'precision highp float;', 'precision highp int;',
    'uniform sampler2D u_fb, u_lp, u_hu, u_dz, u_e0, u_e1, u_e2, u_e3, u_e4, u_e5, u_e6, u_e7;',
    'uniform int u_plane, u_chan, u_away;', 'uniform vec4 u_under[8];', 'out vec4 o;',   /* u_under: per call the colour and the light beneath it where its shader left the pixel (red 16) and no fix-up pass ran */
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
    '    if (idx > 15.5 && f < 24) { idx = u_under[f - 16].x; lvl = u_under[f - 16].y; }',   /* left by its shader over one flat colour: that colour */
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
  // vox_see (RAYS.md): the engine's walk in a pass of its own into an RG32UI target of 160 x 144. WebGL2 renders into it without an extension; a context that does not
  // says so here and the cart's carts then load with the shader walking itself (the core's ec_shader_see(0), asked before a cart loads).
  EPS.seeProbe = function (gl) {
    if (!gl || typeof gl.clearBufferuiv !== 'function') return false;
    const t = gl.createTexture(), f = gl.createFramebuffer();
    gl.bindTexture(gl.TEXTURE_2D, t);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST); gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RG32UI, W, H, 0, gl.RG_INTEGER, gl.UNSIGNED_INT, null);
    gl.bindFramebuffer(gl.FRAMEBUFFER, f); gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, t, 0);
    const ok = gl.checkFramebufferStatus(gl.FRAMEBUFFER) === gl.FRAMEBUFFER_COMPLETE && gl.getError() === 0;
    gl.bindFramebuffer(gl.FRAMEBUFFER, null); gl.deleteFramebuffer(f); gl.deleteTexture(t); gl.getError();
    return ok;
  };
  // Before the first cart loads (the module is told: _ec_shader_see(EPS.probeSee() ? 1 : 0)): a scratch context of the same browser.
  EPS.probeSee = function () {
    try { const c = document.createElement('canvas'); c.width = c.height = 4; return EPS.seeProbe(c.getContext('webgl2')); } catch (e) { return false; }
  };
  EPS.create = function (gl) {
    if (!gl || typeof WebGL2RenderingContext === 'undefined' || !(gl instanceof WebGL2RenderingContext)) return null;
    function sh(type, src) {
      const s = gl.createShader(type); gl.shaderSource(s, src); gl.compileShader(s);
      if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) { const e = gl.getShaderInfoLog(s); gl.deleteShader(s); throw new Error(e); }
      return s;
    }
    let links = 0;   // how many programs were built (the run time limit does not judge a picture in which one was)
    function prog(fs) {
      links++;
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
    uR.under = []; for (let i = 0; i < MAXCALLS; i++) uR.under.push(loc(pResolve, 'u_under[' + i + ']'));
    const under = []; for (let i = 0; i < MAXCALLS; i++) under.push([0, 255]);   // per slot: the flat colour and light beneath a call drawn without a fix-up pass
    let flatUnderOn = true, flatCalls = 0;
    const uF = { p: loc(pFixup, 'u_p'), s: loc(pFixup, 'u_s') };
    const quad = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, quad);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STATIC_DRAW);
    const tFb = tex(gl.LUMINANCE), tLp = tex(gl.LUMINANCE), tHu = tex(gl.LUMINANCE), tDz = tex(gl.LUMINANCE_ALPHA), tSnap = tex(gl.LUMINANCE_ALPHA), tSnapL = tex(gl.LUMINANCE);   // tSnap: the game's colour (r) and light (a) at a call with a picture beneath it; tSnapL: the colour alone, for a call without a light plane (alpha reads 1: light 255, none)
    let awayOn = false, snapIl = null, snapSent = null, snapSentLp = null, snapTex = null;   // snapIl: the snapshot's colour and light interleaved, made once; snapSent, snapSentLp: the snapshot as it was sent last (the same one is not sent again); snapTex: the texture that holds this call's
    const E = [], pTmp = target(), sT = target(), oIdx = target(), oLvl = target(), lastT = target();
    for (let i = 0; i < MAXCALLS; i++) E.push(target());
    if (!pTmp.ok || !sT.ok || !oIdx.ok || !oLvl.ok || !lastT.ok || E.some(function (e) { return !e.ok; })) return null;
    const progs = [], byHash = {};
    // before(): the picture shown after the last render (r colour, g light) and what the calls that read it drew, kept under their numbers (slotSerial[s] holds E[s]);
    // a call that reads the picture of the tick before is drawn once and stays (plan_GPU_SHADERS 10.11, as ShaderGl does)
    const U_LAST = U_HU;                        // a unit the unfused call does not use (before() programs are never fused); units 1..4 hold the grids (plan 10.12)
    let keepLast = false, lastUpdate = true, lastEpoch = -1;
    const slotSerial = new Array(MAXCALLS).fill(0), slotFrozen = new Array(MAXCALLS).fill(false), slotOf = [0, 1, 2, 3, 4, 5, 6, 7];
    const f32 = new Float32Array(1), u32 = new Uint32Array(f32.buffer), i32 = new Int32Array(f32.buffer);

    const grids = [null, null, null, null];     // { w, h, t: [tex, tex], f: [fbo, fbo], cur } (plan 10.12: two R32UI textures each, a fill draws into the one not read)
    let gridEpoch = -1, gridSwap = true;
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
      gl.activeTexture(gl.TEXTURE0 + U_SCRATCH);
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
    const voxTex = [null, null, null], vhTex = [null, null, null], voxRows = [0, 0, 0], sunTex = [null, null, null], SUN_W = 512, SUN_ROWS = 256, SUN_ZERO = new Float32Array(9);   // the sun map (vox_sunlit): three R32UI textures of 512 x 256, a row of the map a row
    let farCell = 4, sunBlank = null, sunCalls = 0, sunBytes = 0, lookTex = null, lookVer = -1, blankTex = null, blankVh = null, noHeights = null, voxDisplay = -1, voxDims = [0, 0, 0, 0], voxCalls = 0, voxBytes = 0, vhCalls = 0, vhBytes = 0, seeGen = 1, farTex = null, farSeen = 0;   // seeGen: counts what changes the walk pass's input (the pass is left out while it stays)
    function newVh() {                                      // the map of heights of one copy: RGBA8UI, 256 x 576 whatever the world's size (7.3 A); as in the program every texel is 0, 0, 255, 0 (no block, nothing hangs)
      if (!noHeights) { noHeights = new Uint8Array(VH_W * VH_H * 4); for (let i = 2; i < noHeights.length; i += 4) noHeights[i] = 255; }   // until its rows arrive: those beside a small world and those of running liquid are not sent
      const t = newTex();
      gl.bindTexture(gl.TEXTURE_2D, t);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA8UI, VH_W, VH_H, 0, gl.RGBA_INTEGER, gl.UNSIGNED_BYTE, noHeights);
      return t;
    }
    function voxFrame(v) {
      gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
      gl.activeTexture(gl.TEXTURE0 + U_SCRATCH);
      for (let i = 0; i < v.ops.length; i++) {
        const o = v.ops[i];
        if (o.copy < 0 || o.copy > 2) continue;
        seeGen++;
        if (o.kind === 0) {
          if (voxTex[o.copy]) gl.deleteTexture(voxTex[o.copy]);
          if (vhTex[o.copy]) gl.deleteTexture(vhTex[o.copy]);
          voxTex[o.copy] = newTex();
          gl.bindTexture(gl.TEXTURE_2D, voxTex[o.copy]);
          gl.texImage2D(gl.TEXTURE_2D, 0, gl.R8UI, ROW, o.rows, 0, gl.RED_INTEGER, gl.UNSIGNED_BYTE, null);
          vhTex[o.copy] = newVh();
          voxRows[o.copy] = o.rows;
        } else if (o.kind === 1) {
          if (v.cells && voxTex[o.copy] && o.row >= 0 && o.row + o.rows <= voxRows[o.copy]) {
            gl.bindTexture(gl.TEXTURE_2D, voxTex[o.copy]);
            gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, o.row, ROW, o.rows, gl.RED_INTEGER, gl.UNSIGNED_BYTE, v.cells.subarray(o.row * ROW, (o.row + o.rows) * ROW));
            voxCalls++; voxBytes += o.rows * ROW;
          }
        } else if (o.kind === 3) {                          // a piece of an endless world: 16 x 16 columns as one rectangle of 1,024 x 16 texels (row = qx * 16 + qz, rows = 0 the cells, 1 their light)
          const qx = (o.row >> 4) & 15, qz = o.row & 15, pl = o.rows ? 1 : 0;
          if (v.cells && voxTex[o.copy] && voxRows[o.copy] >= 2048 * (pl + 1)) {
            const off = (qx * 16 * 256 + qz * 16) * 64 + (pl ? 4194304 : 0);
            gl.bindTexture(gl.TEXTURE_2D, voxTex[o.copy]);
            gl.pixelStorei(gl.UNPACK_ROW_LENGTH, 16384);
            gl.texSubImage2D(gl.TEXTURE_2D, 0, (qz & 1) * 1024, qx * 128 + (qz >> 1) * 16 + pl * 2048, 1024, 16, gl.RED_INTEGER, gl.UNSIGNED_BYTE, v.cells, off);
            gl.pixelStorei(gl.UNPACK_ROW_LENGTH, 0);
            voxCalls++; voxBytes += 16384;
          }
        } else if (o.kind === 4) {                          // the columns x0 .. x1 and z0 .. z1 of a piece: a smaller rectangle out of the same one
          const qx = (o.row >> 4) & 15, qz = o.row & 15, pl = (o.row >> 8) & 1, x0 = o.rows & 15, x1 = (o.rows >> 4) & 15, z0 = (o.rows >> 8) & 15, z1 = (o.rows >> 12) & 15;
          if (v.cells && x0 <= x1 && z0 <= z1 && voxTex[o.copy] && voxRows[o.copy] >= 2048 * (pl + 1)) {
            const off = ((qx * 16 + x0) * 256 + qz * 16 + z0) * 64 + (pl ? 4194304 : 0);
            gl.bindTexture(gl.TEXTURE_2D, voxTex[o.copy]);
            gl.pixelStorei(gl.UNPACK_ROW_LENGTH, 16384);
            gl.texSubImage2D(gl.TEXTURE_2D, 0, (qz & 1) * 1024 + z0 * 64, qx * 128 + (qz >> 1) * 16 + pl * 2048 + x0, (z1 - z0 + 1) * 64, x1 - x0 + 1, gl.RED_INTEGER, gl.UNSIGNED_BYTE, v.cells, off);
            gl.pixelStorei(gl.UNPACK_ROW_LENGTH, 0);
            voxCalls++; voxBytes += (z1 - z0 + 1) * (x1 - x0 + 1) * 64;
          }
        } else if (o.kind === 5) {                          // some rows of the map of heights, of each the same run of 16 texels (or more)
          const n = o.rows & 65535, k = (o.rows >> 16) & 15, m = (o.rows >> 24) & 31;
          if (v.heights && vhTex[o.copy] && o.row >= 0 && n > 0 && o.row + n <= VH_H && m > 0 && k + m <= 16 && v.heights.length >= (o.row + n) * VH_W * 4) {
            gl.bindTexture(gl.TEXTURE_2D, vhTex[o.copy]);
            gl.pixelStorei(gl.UNPACK_ROW_LENGTH, VH_W);
            gl.texSubImage2D(gl.TEXTURE_2D, 0, k * 16, o.row, m * 16, n, gl.RGBA_INTEGER, gl.UNSIGNED_BYTE, v.heights, (o.row * VH_W + k * 16) * 4);
            gl.pixelStorei(gl.UNPACK_ROW_LENGTH, 0);
            vhCalls++; vhBytes += n * m * 64;
          }
        } else if (o.kind === 2) {                          // rows of the map of heights, 256 texels of 4 bytes a row
          if (v.heights && vhTex[o.copy] && o.row >= 0 && o.rows > 0 && o.row + o.rows <= VH_H && v.heights.length >= (o.row + o.rows) * VH_W * 4) {
            gl.bindTexture(gl.TEXTURE_2D, vhTex[o.copy]);
            gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, o.row, VH_W, o.rows, gl.RGBA_INTEGER, gl.UNSIGNED_BYTE, v.heights.subarray(o.row * VH_W * 4, (o.row + o.rows) * VH_W * 4));
            vhCalls++; vhBytes += o.rows * VH_W * 4;
          }
        }
      }
      if (v.far) {   // the far map: one texture, only the rows that changed since the stamp the pipeline holds (farSeen); a new texture takes them all
        const two = v.far.cell === 2, fmt = two ? gl.RG_INTEGER : gl.RGBA_INTEGER;   // (two bytes a cell: an older module, see EPS.farAsk)
        gl.activeTexture(gl.TEXTURE0 + U_SCRATCH);
        if (!farTex) {
          farTex = newTex(); gl.bindTexture(gl.TEXTURE_2D, farTex);
          gl.texImage2D(gl.TEXTURE_2D, 0, two ? gl.RG8UI : gl.RGBA8UI, FAR_W, FAR_ROWS, 0, fmt, gl.UNSIGNED_BYTE, v.far.data); farCell = v.far.cell;
          farSeen = v.far.stamp; seeGen++;
        } else if (v.far.stamp !== farSeen) {
          gl.bindTexture(gl.TEXTURE_2D, farTex);
          if (v.far.n < 0) {   // the whole map (a stamp the core cannot answer, or more rectangles than it lists)
            gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, FAR_W, FAR_ROWS, fmt, gl.UNSIGNED_BYTE, v.far.data);
            voxCalls++; voxBytes += FAR_W * FAR_ROWS * v.far.cell;
          } else if (v.far.n > 0) {   // thin rectangles: a row, a column one texel wide, runs of single texels (the rows of the map are FAR_W texels apart)
            gl.pixelStorei(gl.UNPACK_ROW_LENGTH, FAR_W);
            for (let i = 0; i < v.far.n; i++) {
              const x = v.far.rects[i * 4], y = v.far.rects[i * 4 + 1], w = v.far.rects[i * 4 + 2], h = v.far.rects[i * 4 + 3];
              if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > FAR_W || y + h > FAR_ROWS) continue;
              gl.texSubImage2D(gl.TEXTURE_2D, 0, x, y, w, h, fmt, gl.UNSIGNED_BYTE, v.far.data.subarray((y * FAR_W + x) * v.far.cell, ((y + h - 1) * FAR_W + x + w) * v.far.cell));
              voxCalls++; voxBytes += w * h * v.far.cell;
            }
            gl.pixelStorei(gl.UNPACK_ROW_LENGTH, 0);
          }
          farSeen = v.far.stamp; seeGen++;
        }
      }
      if (v.look && v.lookVer !== lookVer) {
        if (!lookTex) { lookTex = newTex(); gl.bindTexture(gl.TEXTURE_2D, lookTex); gl.texImage2D(gl.TEXTURE_2D, 0, gl.R8UI, 256, v.lookH || 176, 0, gl.RED_INTEGER, gl.UNSIGNED_BYTE, v.look); }
        else { gl.bindTexture(gl.TEXTURE_2D, lookTex); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, 256, v.lookH || 176, gl.RED_INTEGER, gl.UNSIGNED_BYTE, v.look); }
        lookVer = v.lookVer; seeGen++;
      }
      if (v.sun) {   // the sun map: the rows the core says this pipeline does not have (a new pipeline, or a new context, asked for all of them first); the core is told which buffers were taken
        gl.activeTexture(gl.TEXTURE0 + U_SCRATCH);
        if (!sunTex[0]) for (let i = 0; i < 3; i++) { sunTex[i] = newTex(); gl.bindTexture(gl.TEXTURE_2D, sunTex[i]); gl.texImage2D(gl.TEXTURE_2D, 0, gl.R32UI, SUN_W, SUN_ROWS, 0, gl.RED_INTEGER, gl.UNSIGNED_INT, null); }
        for (let b = 0; b < 3; b++) {
          const r = v.sun.bufs[b];
          if (r && r.rows > 0 && r.first >= 0 && r.first + r.rows <= SUN_ROWS) {
            gl.bindTexture(gl.TEXTURE_2D, sunTex[b]);
            gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, r.first, SUN_W, r.rows, gl.RED_INTEGER, gl.UNSIGNED_INT, r.data.subarray(r.first * SUN_W, (r.first + r.rows) * SUN_W));
            sunCalls++; sunBytes += r.rows * SUN_W * 4;
          }
          if (r) v.sun.sent(b);
        }
      }
      if (!sunBlank) {   // what a shader sees of the sun map while it has none: a texture of the right kind (the draw is refused without one), and its first number says "no map"
        gl.activeTexture(gl.TEXTURE0 + U_SCRATCH);
        sunBlank = newTex(); gl.bindTexture(gl.TEXTURE_2D, sunBlank);
        gl.texImage2D(gl.TEXTURE_2D, 0, gl.R32UI, 1, 1, 0, gl.RED_INTEGER, gl.UNSIGNED_INT, new Uint32Array(1));
      }
      if (!blankTex) {   // what a shader sees while no copy of the world is complete: no blocks, and a map without a column (every texel 0, 0, 255, 0)
        blankTex = newTex(); gl.bindTexture(gl.TEXTURE_2D, blankTex);
        gl.texImage2D(gl.TEXTURE_2D, 0, gl.R8UI, ROW, 1, 0, gl.RED_INTEGER, gl.UNSIGNED_BYTE, new Uint8Array(ROW));
        blankVh = newVh();
      }
      const oldDisplay = voxDisplay, oldDims = voxDims;
      voxDisplay = (v.display >= 0 && v.display <= 2 && voxTex[v.display] && vhTex[v.display]) ? v.display : -1;
      voxDims = voxDisplay >= 0 ? v.dims : [0, 0, 0, 0];
      if (oldDisplay !== voxDisplay || oldDims[0] !== voxDims[0] || oldDims[1] !== voxDims[1] || oldDims[2] !== voxDims[2] || oldDims[3] !== voxDims[3]) seeGen++;
    }
    // a copy of the world as the GPU holds it (tests): a synchronous read, rows x 2048 bytes; the map of heights, 320 x 1024 bytes
    function readInt(tex, w, h, comps, out, take) {
      const f = gl.createFramebuffer();
      gl.bindFramebuffer(gl.FRAMEBUFFER, f);
      gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, tex, 0);
      const px = new Uint32Array(w * 16 * 4);
      gl.pixelStorei(gl.PACK_ALIGNMENT, 1);
      for (let r = 0; r < h; r += 16) {
        const n = Math.min(16, h - r);
        gl.readPixels(0, r, w, n, gl.RGBA_INTEGER, gl.UNSIGNED_INT, px);
        for (let i = 0; i < w * n; i++) for (let k = 0; k < comps; k++) out[(r * w + i) * comps + k] = px[i * 4 + k];
      }
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      gl.deleteFramebuffer(f);
      return out;
    }
    function readVoxCopy(c) {
      if (c < 0 || c > 2 || !voxTex[c] || voxRows[c] <= 0) return null;
      return readInt(voxTex[c], ROW, voxRows[c], 1, new Uint8Array(ROW * voxRows[c]));
    }
    function readVhCopy(c) {
      if (c < 0 || c > 2 || !vhTex[c]) return null;
      return readInt(vhTex[c], VH_W, VH_H, 4, new Uint8Array(VH_W * VH_H * 4));
    }
    function addProgram(hash, glsl, names, kinds, anames) {
      if (byHash[hash] !== undefined) return byHash[hash];
      let p;
      try { p = prog(glsl); } catch (e) { addProgram.error = String(e && e.message || e); return -1; }
      const o = { p: p, view: loc(p, 'u_view'), pal0: loc(p, 'u_pal0'), pal1: loc(p, 'u_pal1'), pic: loc(p, 'u_pic'),
                  locs: names.map(function (n) { return loc(p, n); }), kinds: kinds,
                  aloc: (anames || []).map(function (n) { return loc(p, n); }),
                  vox: loc(p, 'u_vox'), vlook: loc(p, 'u_vlook'), vd: ['u_vdx', 'u_vdy', 'u_vdz', 'u_vdt'].map(function (n) { return loc(p, n); }), vcam: [],
                  grid: [0, 1, 2, 3].map(function (k) { return loc(p, 'u_grid' + k); }), vh: loc(p, 'u_vh'), last: loc(p, 'u_last'), ve: loc(p, 'u_ve[0]'), hit: loc(p, 'u_hit'), hitb: loc(p, 'u_hitb'), aim: loc(p, 'u_aim'), reach: loc(p, 'u_reach'), far: loc(p, 'u_far'), sun: loc(p, 'u_sun'), sunp: loc(p, 'u_sunp[0]'),
                  fuse: loc(p, 'u_fuse'), fuseOn: { snap: loc(p, 'u_snap'), fb: loc(p, 'u_fb'), lp: loc(p, 'u_lp'), hu: loc(p, 'u_hu'), dz: loc(p, 'u_dz'), lut: loc(p, 'u_lut'),
                                                    plane: loc(p, 'u_plane'), away: loc(p, 'u_away'), level: loc(p, 'u_level') } };
      o.readsPic = !!o.pic && glsl.indexOf('texelFetch(u_pic, ivec2(') >= 0;   // pget() read (distinct from the fused leave-pixel snapshot read of u_pic at p)
      o.snapOk = glsl.indexOf('texelFetch(u_snap') >= 0 || glsl.indexOf('texelFetch(u_pic, p, 0)') >= 0 ||
                 (o.readsPic && glsl.indexOf('if (v < 0)') < 0);   // the read itself is looked for, not the letters: a cart's name such as `menu_snap` is written `e_menu_snap`
      o.readsGrid = o.grid.some(function (g) { return !!g; });
      if (o.readsGrid && (o.vh || o.hit || o.far || o.aim)) {   // the units 3 to 6 of the block world's tables are the grids' (the chip's host has other numbers): say so, the processor draws it
        gl.deleteProgram(p); addProgram.error = 'a shader that reads a grid and the block world together is not on the chip yet'; return -1;
      }
      if (o.vox) for (let i = 0; i < 24; i++) o.vcam.push(loc(p, 'u_vcam[' + i + ']'));
      progs.push(o);
      byHash[hash] = progs.length - 1;
      return progs.length - 1;
    }
    let cleared = 0;   // how often the programs were thrown away (a cart that starts): what is built after that belongs to another run
    function clearPrograms() { cleared++; seeBox = [-1, -1, -1]; seeClr = [-1, -1, -1]; seeClear = false; seeProg = -1; seeProgE = -1; seeProgF = -1; seeKey = null; progs.forEach(function (o) { gl.deleteProgram(o.p); }); progs.length = 0; for (const k in byHash) delete byHash[k]; }
    function resolve(plane, chan, dst, away) {
      gl.useProgram(pResolve);
      bind(0, tFb); gl.uniform1i(uR.fb, 0);
      bind(1, tLp); gl.uniform1i(uR.lp, 1);
      bind(10, tHu); gl.uniform1i(uR.hu, 10);
      bind(11, tDz); gl.uniform1i(uR.dz, 11);
      gl.uniform1i(uR.away, away && awayOn ? 1 : 0);
      for (let i = 0; i < MAXCALLS; i++) { bind(2 + i, E[slotOf[i]].t); gl.uniform1i(uR.e[i], 2 + i); if (uR.under[i]) gl.uniform4f(uR.under[i], under[slotOf[i]][0], under[slotOf[i]][1], 0, 0); }
      gl.uniform1i(uR.plane, plane ? 1 : 0); gl.uniform1i(uR.chan, chan);
      into(dst, 0, 0, W, H);
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    }
    // The three-attachment target of the fused pass: the display's cells texture, then oIdx and oLvl (7.3 D). One per cells texture.
    const canFuse = (gl.getParameter(gl.MAX_DRAW_BUFFERS) >= 3 && gl.getParameter(gl.MAX_COLOR_ATTACHMENTS) >= 3);
    let fusedFbo = null;
    function fuseTarget(cells) {                            // a complete framebuffer for this cells texture, or null
      if (!canFuse || !cells) return null;
      if (fusedFbo && fusedFbo.cells === cells) return fusedFbo.ok ? fusedFbo : null;
      if (fusedFbo) gl.deleteFramebuffer(fusedFbo.f);
      const f = gl.createFramebuffer();
      gl.bindFramebuffer(gl.FRAMEBUFFER, f);
      gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, cells, 0);
      gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT1, gl.TEXTURE_2D, oIdx.t, 0);
      gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT2, gl.TEXTURE_2D, oLvl.t, 0);
      gl.drawBuffers([gl.COLOR_ATTACHMENT0, gl.COLOR_ATTACHMENT1, gl.COLOR_ATTACHMENT2]);
      fusedFbo = { cells: cells, f: f, ok: gl.checkFramebufferStatus(gl.FRAMEBUFFER) === gl.FRAMEBUFFER_COMPLETE };
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      return fusedFbo.ok ? fusedFbo : null;
    }
    // Everything a shader program reads that is not one of its own uniforms: the block world (the copy the core named, the look table, the map
    // of heights, the sizes, the camera of the call), the arrays, and, for a program with the fused main, its planes and table. All samplers get
    // a unit on every call, because a sampler left on unit 0 beside one of another type makes the draw fail. pic: the texture of u_pic (or null).
    // arrTex: the array textures made by uploadArray for this call. fz: null for a call drawn as before, else { lut, plane, away, level }.
    function setupCall(pr, c, arrTex, fz) {
      gl.useProgram(pr.p);
      gl.uniform4f(pr.view, c.camX, c.camY, c.frame, c.dl);
      gl.uniform1i(pr.pal0, c.pal0); gl.uniform1i(pr.pal1, c.pal1);
      if (pr.vox) {   // the block world: the copy the core named, the look table, the map of heights, the sizes, the camera of this call
        bind(U_VOX, voxDisplay >= 0 ? voxTex[voxDisplay] : blankTex); gl.uniform1i(pr.vox, U_VOX);
        bind(U_LOOK, lookTex); if (pr.vlook) gl.uniform1i(pr.vlook, U_LOOK);
        for (let i = 0; i < 4; i++) if (pr.vd[i]) gl.uniform1i(pr.vd[i], voxDims[i]);
        if (c.vend && pr.ve) gl.uniform1iv(pr.ve, c.vend);   // an endless world: home, the ready cells, the eye's cell
        if (c.vcam) {                                       // one call for the 24 numbers (element 0 unused: the others one by one)
          if (pr.vcam[0]) gl.uniform1fv(pr.vcam[0], c.vcam);
          else for (let i = 1; i < 24; i++) if (pr.vcam[i]) gl.uniform1f(pr.vcam[i], c.vcam[i]);
        }
      }
      if (pr.hit && seeTex[seeAt]) { bind(U_HIT, seeTex[seeAt]); gl.uniform1i(pr.hit, U_HIT); }
      if (pr.hitb) {   // vox_behind: the pane and the place the pass with clear blocks wrote (zeros when that pass was not drawn)
        if (!seeBlank) { gl.activeTexture(gl.TEXTURE0 + U_HITB); seeBlank = newTex(); bind(U_HITB, seeBlank); gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA32UI, W, H, 0, gl.RGBA_INTEGER, gl.UNSIGNED_INT, new Uint32Array(W * H * 4)); }
        bind(U_HITB, seeClear && seeTex2[seeAt] ? seeTex2[seeAt] : seeBlank); gl.uniform1i(pr.hitb, U_HITB);
      }
      if (pr.far && farTex) { bind(U_FAR, farTex); gl.uniform1i(pr.far, U_FAR); }   // the far map
      if (pr.aim && c.aim) {                                // the aim table: four copies in turn, 20 x 18 floats
        gl.activeTexture(gl.TEXTURE0 + U_AIM);              // newTex binds on the active unit: not on the look table's, which the walk pass reads
        if (!aimTex[0]) for (let i = 0; i < 4; i++) { aimTex[i] = newTex(); bind(U_AIM, aimTex[i]); gl.texImage2D(gl.TEXTURE_2D, 0, gl.R32F, 20, 18, 0, gl.RED, gl.FLOAT, null); }
        if (!sameFloats(aimLast, c.aim)) {                  // sent only when it changed (all 0 while the aim is off): the copy in the ring stays
          aimAt = (aimAt + 1) & 3; bind(U_AIM, aimTex[aimAt]); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, 20, 18, gl.RED, gl.FLOAT, c.aim); aimLast = c.aim; aimUploads++;
        } else bind(U_AIM, aimTex[aimAt]);
        gl.uniform1i(pr.aim, U_AIM);
      }
      if (pr.vh) { bind(U_VH, voxDisplay >= 0 ? vhTex[voxDisplay] : blankVh); gl.uniform1i(pr.vh, U_VH); }
      if (pr.sun && sunBlank) {                             // the sun map the call kept (the unit of the far map: only the walk pass reads that one)
        const have = c.sun && c.sunBuf >= 0 && c.sunBuf <= 2 && sunTex[c.sunBuf] && c.sun[0] >= 0.5;
        bind(U_FAR, have ? sunTex[c.sunBuf] : sunBlank); gl.uniform1i(pr.sun, U_FAR);
        if (pr.sunp) gl.uniform1fv(pr.sunp, have ? c.sun : SUN_ZERO);
      }
      for (let a = 0; a < arrTex.length; a++) if (arrTex[a]) { bind(U_ARR + a, arrTex[a].t); gl.uniform1i(arrTex[a].loc, U_ARR + a); }
      if (pr.fuse) {                                        // the fused main: u_fuse 0 draws as before (its other outputs have no attachment)
        const u = pr.fuseOn;
        if (fz) {
          bind(U_FB, tFb); bind(U_LP, tLp); bind(U_HU, tHu); bind(U_DZ, tDz); bind(U_LUT, fz.lut);
          if (u.fb) gl.uniform1i(u.fb, U_FB);
          if (u.lp) gl.uniform1i(u.lp, U_LP);
          if (u.hu) gl.uniform1i(u.hu, U_HU);
          if (u.dz) gl.uniform1i(u.dz, U_DZ);
          if (u.lut) gl.uniform1i(u.lut, U_LUT);
          if (fz.snap) { bind(U_SCRATCH, fz.snap); if (u.snap) gl.uniform1i(u.snap, U_SCRATCH); if (pr.pic) gl.uniform1i(pr.pic, U_SCRATCH); }   // the picture beneath the call (pget reads it, too)
          else if (u.snap) gl.uniform1i(u.snap, U_FB);
        } else {   // not fused: the fused pass's samplers all look at one plain texture on unit 0, so units 1 to 4 can hold the grids (whole number textures: a float sampler there would make the draw fail)
          bind(U_FB, tFb);
          [u.fb, u.lp, u.hu, u.dz, u.lut, u.snap].forEach(function (l) { if (l) gl.uniform1i(l, U_FB); });
        }
        gl.uniform1i(pr.fuse, fz ? 1 : 0);
        if (u.plane) gl.uniform1i(u.plane, fz && fz.plane ? 1 : 0);
        if (u.away) gl.uniform1i(u.away, fz && fz.away ? 1 : 0);
        if (u.level) gl.uniform1f(u.level, fz ? fz.level : 0);
      }
      for (let k = 0; k < 4; k++) if (pr.grid[k] && grids[k] && grids[k].t[0]) { bind(1 + k, grids[k].t[grids[k].cur]); gl.uniform1i(pr.grid[k], 1 + k); }   // the cells every grid holds now
      if (pr.last) { bind(U_LAST, lastT.t); gl.uniform1i(pr.last, U_LAST); }   // the picture of the tick before (before / before_light)
      const m = Math.min(pr.locs.length, c.uniforms.length);
      for (let i = 0; i < m; i++) {
        if (!pr.locs[i]) continue;
        u32[0] = c.uniforms[i] >>> 0;
        if (pr.kinds[i] === 0) gl.uniform1f(pr.locs[i], f32[0]); else gl.uniform1i(pr.locs[i], i32[0]);
      }
    }
    function uploadArrays(pr, c) {                          // the u8 arrays the call reads, as { t, loc } by position
      const out = [];
      if (c.arrays) for (let a = 0; a < c.arrays.length && a < pr.aloc.length; a++) {
        if (!pr.aloc[a]) continue;
        out[a] = { t: uploadArray(c.arrays[a].id, c.arrays[a].data, c.arrays[a].len), loc: pr.aloc[a] };
      }
      return out;
    }
    function uploadPlanes(frame, pl) {
      bind(U_FB, tFb); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE, gl.UNSIGNED_BYTE, frame.fb);
      if (pl) { bind(U_LP, tLp); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE, gl.UNSIGNED_BYTE, frame.lp); }
      if (awayOn) {
        bind(U_HU, tHu); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE, gl.UNSIGNED_BYTE, frame.away.hu);
        bind(U_DZ, tDz); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE_ALPHA, gl.UNSIGNED_BYTE, frame.away.dz);
      }
    }
    function drawState() {
      [gl.DITHER, gl.BLEND, gl.DEPTH_TEST, gl.SCISSOR_TEST, gl.CULL_FACE].forEach(function (c) { gl.disable(c); });
      gl.bindBuffer(gl.ARRAY_BUFFER, quad); gl.enableVertexAttribArray(0); gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);
      gl.clearColor(0, 0, 0, 1);
    }
    // vox_see: the walk pass, one RG32UI target for each of three frames in turn
    const seeOk = EPS.seeProbe(gl), seeTex = [], seeFbo = [], seeTex2 = [], seeFbo2 = [], aimTex = [];
    let seeBlank = null, seeClear = false, seeClr = [-1, -1, -1];   // the pass with clear blocks (glass, ice) writes a second target, read as u_hitb
    let seeAt = 0, aimAt = 0, aimLast = null, aimUploads = 0, aimTexC = [], aimFboC = [], aimAtC = 0, aimDraws = 0, seeProg = -1, seeProgE = -1, seeProgF = -1, seeBox = [-1, -1, -1], seeKey = null, seeSkipOn = true, seeDraws = 0, seeSkips = 0, seeBoxDraws = 0;
    let snapUploads = 0;
    function sameBytes(a, b) { if (!a || !b || a.length !== b.length) return false; for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false; return true; }
    function sameFloats(a, b) { if (!a || !b || a.length !== b.length) return a === b; for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false; return true; }
    // The pass is drawn again only when its input changed: the camera, the aim, the reach, the origin of the rectangle, the program and the world
    // (seeGen); the target of the last pass (what seeKey describes) is then still right, for the next call as for the next picture.
    function seePass(c) {
      if (!seeOk || !c.see) return false;
      const kind = c.seeFar ? 2 : (c.seeEndless ? 1 : 0);
      // the coarse start made by the chip (as in the native host): a pass of 20 x 18 pixels before the walk, which starts where the squares of 8 x 8 rays are surely free
      const aimed = !!(EPS.chipAim !== false && c.aimText && c.seeAimed && c.vcam);
      let sp = c.seeFar ? seeProgF : (c.seeEndless ? seeProgE : seeProg);   // (an endless world's walk pass is a text of its own, and so is one with a far map)
      if (aimed) { sp = addProgram('see_aimed' + kind, c.seeAimed, [], [], []); if (sp < 0) return false; }
      else if (sp < 0) { sp = addProgram(c.seeFar ? 'see_far' : (c.seeEndless ? 'see_endless' : 'see'), c.see, [], [], []); if (sp < 0) return false; if (c.seeFar) seeProgF = sp; else if (c.seeEndless) seeProgE = sp; else seeProg = sp; }
      const two = !!(c.seeBoxes && c.seeClear && gl.drawBuffers);   // the text with the bend: it writes the pane and the place, too
      const boxes = !!c.seeBoxes;   // the shapes made of boxes (plan_BLOCK_SHAPES.md): a second pass over the first's hits, or alone with the eye in the cell of one (seeAlone)
      const k = { vend: c.vend || null, camX: c.camX, camY: c.camY, reach: c.seeReach, prog: sp * 8 + (boxes ? 1 + (c.seeAlone ? 1 : 0) + (two ? 4 : 0) : 0), gen: seeGen, display: voxDisplay, dims: voxDims.slice(0, 4), vcam: c.vcam, aim: c.aim };
      if (seeSkipOn && seeKey && seeTex[seeAt] && seeKey.camX === k.camX && seeKey.camY === k.camY && seeKey.reach === k.reach && seeKey.prog === k.prog && sameFloats(seeKey.vend, k.vend) &&
          seeKey.gen === k.gen && seeKey.display === k.display && sameFloats(seeKey.dims, k.dims) && sameFloats(seeKey.vcam, k.vcam) && sameFloats(seeKey.aim, k.aim)) { seeSkips++; return true; }
      seeKey = k;
      seeDraws++;
      seeClear = false;
      if (aimed && (!boxes || !c.seeAlone) && !aimPass(c, kind)) return false;
      if (!boxes || !c.seeAlone) { if (!seeDraw(sp, c, aimed)) return false; }
      if (boxes) {
        const bk = c.seeFar ? 2 : (c.seeEndless ? 1 : 0);   // the second pass has a text for a bounded world, an endless one and one with a far map
        const bl = two ? seeClr : seeBox;
        if (bl[bk] < 0) { bl[bk] = addProgram((two ? 'see_clear' : 'see_boxes') + bk, c.seeBoxes, [], [], []); if (bl[bk] < 0) return false; }
        if (!seeDraw(bl[bk], c, false, two)) return false;
        seeClear = two;
        seeBoxDraws++;
      }
      return true;
    }
    // one pass of vox_see into the next of the three targets (the one before is what the second pass reads as u_hit)
    function aimPass(c, kind) {
      const ap = addProgram('aim' + kind, c.aimText, [], [], []); if (ap < 0) return false;
      aimAtC = (aimAtC + 1) % 3;
      if (!aimTexC[aimAtC]) {
        gl.activeTexture(gl.TEXTURE0 + U_AIM);              // newTex binds on the active unit
        const t = aimTexC[aimAtC] = newTex();
        bind(U_AIM, t); gl.texImage2D(gl.TEXTURE_2D, 0, gl.R32UI, 20, 18, 0, gl.RED_INTEGER, gl.UNSIGNED_INT, null);
        const f = aimFboC[aimAtC] = gl.createFramebuffer();
        gl.bindFramebuffer(gl.FRAMEBUFFER, f); gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, t, 0);
        if (gl.checkFramebufferStatus(gl.FRAMEBUFFER) !== gl.FRAMEBUFFER_COMPLETE) return false;
      }
      bind(U_AIM, null);
      drawState();
      setupCall(progs[ap], Object.assign({}, c, { uniforms: [], aim: null }), [], null);
      gl.bindFramebuffer(gl.FRAMEBUFFER, aimFboC[aimAtC]); gl.viewport(0, 0, 20, 18);
      gl.clearBufferuiv(gl.COLOR, 0, new Uint32Array([0, 0, 0, 0]));
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      aimDraws++;
      return true;
    }
    function seeDraw(sp, c, aimed, two) {
      const first = seeTex[seeAt] || null;
      seeAt = (seeAt + 1) % 3;
      if (!seeTex[seeAt]) {
        gl.activeTexture(gl.TEXTURE0 + U_HIT);              // newTex binds on the active unit: this one is cleared again below
        const t = seeTex[seeAt] = newTex();
        bind(U_HIT, t); gl.texImage2D(gl.TEXTURE_2D, 0, gl.RG32UI, W, H, 0, gl.RG_INTEGER, gl.UNSIGNED_INT, null);
        const f = seeFbo[seeAt] = gl.createFramebuffer();
        gl.bindFramebuffer(gl.FRAMEBUFFER, f); gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, t, 0);
        if (gl.checkFramebufferStatus(gl.FRAMEBUFFER) !== gl.FRAMEBUFFER_COMPLETE) return false;
      }
      if (two && !seeTex2[seeAt]) {   // a second target and a framebuffer for both
        gl.activeTexture(gl.TEXTURE0 + U_HITB);
        const t2 = seeTex2[seeAt] = newTex();
        bind(U_HITB, t2); gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA32UI, W, H, 0, gl.RGBA_INTEGER, gl.UNSIGNED_INT, null);
        const f2 = seeFbo2[seeAt] = gl.createFramebuffer();
        gl.bindFramebuffer(gl.FRAMEBUFFER, f2);
        gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, seeTex[seeAt], 0);
        gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT1, gl.TEXTURE_2D, t2, 0);
        gl.drawBuffers([gl.COLOR_ATTACHMENT0, gl.COLOR_ATTACHMENT1]);
        if (gl.checkFramebufferStatus(gl.FRAMEBUFFER) !== gl.FRAMEBUFFER_COMPLETE) return false;
      }
      const pr = progs[sp];
      bind(U_HIT, null);
      drawState();
      setupCall(pr, Object.assign({}, c, { uniforms: [], aim: aimed ? null : c.aim }), [], null);
      if (aimed && pr.aim) { bind(U_AIM, aimTexC[aimAtC]); gl.uniform1i(pr.aim, U_AIM); }
      if (pr.hit && first) { bind(U_HIT, first); gl.uniform1i(pr.hit, U_HIT); }
      if (pr.reach) gl.uniform1f(pr.reach, c.seeReach);
      gl.bindFramebuffer(gl.FRAMEBUFFER, two ? seeFbo2[seeAt] : seeFbo[seeAt]); gl.viewport(0, 0, W, H);
      gl.clearBufferuiv(gl.COLOR, 0, new Uint32Array([0xffffffff, 0, 0, 0]));   // a ray that finds nothing writes 0xffffffff
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      return true;
    }
    let lastFused = false;
    // frame = { fb, lp, plane, calls: [{ prog, x0, y0, x1, y1, camX, camY, frame, dl, pal0, pal1, uniforms, snapFb, snapLp, plane, fusable }], vox, away,
    //           defer: the display's fuseTargets() or absent }
    // Returns { idx, lvl } with the merged picture drawn; or, when the frame can be fused (see the top) and frame.defer is given,
    // { idx, lvl, fuse: function (level) } where nothing is drawn yet and fuse(level) draws the shader, the merge and the display's cells.
    function render(frame) {
      frameNo++;
      lastFused = false;
      if (frame.vox) voxFrame(frame.vox);
      awayOn = !!(frame.away && frame.away.hu && frame.away.dz);
      gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
      const calls = frame.calls, n = Math.min(calls.length, MAXCALLS);
      const pl = !!(frame.plane && frame.lp);
      lastFrame(!!frame.keepLast, frame.epoch | 0);
      for (let j = 0; j < MAXCALLS; j++) slotOf[j] = j;
      if (keepLast) {   // a call that reads the picture before keeps the slot of its number while it shows; the others take any slot
        const used = new Array(MAXCALLS).fill(false), known = new Array(MAXCALLS).fill(false);
        for (let j = 0; j < n; j++)
          for (let sl = 0; sl < MAXCALLS; sl++)
            if (calls[j].readsLast && calls[j].serial && slotSerial[sl] === calls[j].serial && !used[sl]) { slotOf[j] = sl; used[sl] = known[j] = true; break; }
        for (let j = 0; j < n; j++) {
          if (known[j]) continue;
          let sl = 0;
          while (sl < MAXCALLS - 1 && used[sl]) sl++;
          used[sl] = true; slotOf[j] = sl;
          slotSerial[sl] = calls[j].readsLast ? calls[j].serial : 0; slotFrozen[sl] = false;
        }
        for (let sl = 0; sl < MAXCALLS; sl++) if (!used[sl]) { slotSerial[sl] = 0; slotFrozen[sl] = false; }
        for (let j = n, sl = 0; j < MAXCALLS; j++) { while (sl < MAXCALLS && used[sl]) sl++; slotOf[j] = sl < MAXCALLS ? sl : 0; if (sl < MAXCALLS) used[sl] = true; }
      }
      if (frame.defer && n === 1 && calls.length === 1 && !keepLast) {   // the fused pass?
        const c = calls[0], pr = c.prog >= 0 && c.prog < progs.length ? progs[c.prog] : null, ft = pr && pr.fuse ? fuseTarget(frame.defer.cells) : null;
        if (ft && c.fusable && !pr.readsGrid && (!c.snapFb || pr.snapOk) && frame.defer.lut) {   // (a picture beneath the call: a program of an older module has no u_snap and is drawn the long way)
          if (c.see) seePass(c);
          const arrTex = uploadArrays(pr, c);
          uploadPlanes(frame, pl);
          if (c.snapFb) {   // the picture as it was at the call: colour and light in one texture, one upload
            // (with a light plane: colour and light in one texture; without: the colour alone, half the bytes. A snapshot that is the one sent last is not sent again:
            //  a cart that draws the same thing beneath its call in every tick pays for it once)
            const lpOn = !!(c.plane && c.snapLp);
            if (!(snapSent && (snapSentLp !== null) === lpOn && sameBytes(snapSent, c.snapFb) && (!lpOn || sameBytes(snapSentLp, c.snapLp)))) {
              if (lpOn) {
                const il = snapIl || (snapIl = new Uint8Array(W * H * 2));
                for (let i = 0, n = W * H; i < n; i++) { il[2 * i] = c.snapFb[i]; il[2 * i + 1] = c.snapLp[i]; }
                bind(U_SCRATCH, tSnap); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE_ALPHA, gl.UNSIGNED_BYTE, il);
              } else {
                bind(U_SCRATCH, tSnapL); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE, gl.UNSIGNED_BYTE, c.snapFb);
              }
              snapSent = new Uint8Array(c.snapFb); snapSentLp = lpOn ? new Uint8Array(c.snapLp) : null; snapUploads++;   // (copies: the caller's bytes may be a view that changes)
            }
            snapTex = lpOn ? tSnap : tSnapL;
          }
          lastFused = true;
          const snapOf = c.snapFb ? snapTex : null;
          return { idx: oIdx.t, lvl: oLvl.t, fuse: function (level) {
            drawState();
            setupCall(pr, c, arrTex, { lut: frame.defer.lut, plane: pl, away: awayOn, level: level, snap: snapOf });
            gl.bindFramebuffer(gl.FRAMEBUFFER, ft.f); gl.viewport(0, 0, W, H); gl.clear(gl.COLOR_BUFFER_BIT);
            gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
            gl.bindFramebuffer(gl.FRAMEBUFFER, null);
            return true;
          } };
        }
      }
      drawState();
      for (let j = 0; j < n; j++) {
        const c = calls[j];
        if (c.prog < 0 || c.prog >= progs.length) continue;
        const pr = progs[c.prog], sj = slotOf[j];
        let leaves = !!c.snapFb;
        if (keepLast && c.readsLast && slotFrozen[sj]) continue;   // drawn in its own tick: what it drew stays
        under[sj][0] = 0; under[sj][1] = 255;
        if (leaves && flatUnderOn && !pr.readsPic && c.x1 > c.x0 && c.y1 > c.y0 && c.x0 >= 0 && c.y0 >= 0 && c.x1 <= W && c.y1 <= H) {
          // The picture beneath this call is one flat colour (and one light) over the whole of its rectangle, and its shader does not read it: the call is
          // drawn like one with nothing to leave, and the final merge puts that colour where the shader left a pixel (red 16). No snapshot upload, no
          // merge of the picture, no fix-up pass.
          const lp = !!(c.plane && c.snapLp), v = c.snapFb[c.y0 * W + c.x0], l = lp ? c.snapLp[c.y0 * W + c.x0] : 255;
          let flat = v < 16;
          for (let y = c.y0; flat && y < c.y1; y++) {
            for (let i = y * W + c.x0, e = y * W + c.x1; i < e; i++) if (c.snapFb[i] !== v || (lp && c.snapLp[i] !== l)) { flat = false; break; }
          }
          if (flat) { leaves = false; under[sj][0] = v; under[sj][1] = l; flatCalls++; }
        }
        if (leaves) {
          bind(0, tFb); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE, gl.UNSIGNED_BYTE, c.snapFb);
          if (c.plane && c.snapLp) { bind(1, tLp); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE, gl.UNSIGNED_BYTE, c.snapLp); }
          resolve(c.plane && !!c.snapLp, 2, sT);
        }
        if (c.see) seePass(c);
        const arrTex = uploadArrays(pr, c);
        setupCall(pr, c, arrTex, null);
        if (pr.pic) { bind(0, sT.t); gl.uniform1i(pr.pic, 0); }
        const w = c.x1 - c.x0, h = c.y1 - c.y0;
        if (w <= 0 || h <= 0) continue;
        into(leaves ? pTmp : E[sj], c.x0, c.y0, w, h);
        gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
        if (keepLast && c.readsLast) slotFrozen[sj] = true;
        if (leaves) {
          gl.useProgram(pFixup);
          bind(0, pTmp.t); gl.uniform1i(uF.p, 0);
          bind(1, sT.t); gl.uniform1i(uF.s, 1);
          into(E[sj], c.x0, c.y0, w, h);
          gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
        }
      }
      uploadPlanes(frame, pl);
      resolve(pl, 0, oIdx, true);
      resolve(pl, 1, oLvl, true);
      if (keepLast && lastUpdate) resolve(pl, 2, lastT, true);   // this picture is the one before for the next tick
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      return { idx: oIdx.t, lvl: oLvl.t };
    }
    // ---- the picture of the tick before (plan 10.11): lastFrame(keep, epoch) before every render, keepPlain(frame) for a frame with no shade call ----
    function lastReset() {
      gl.clearColor(0, 0, 0, 1);
      gl.bindFramebuffer(gl.FRAMEBUFFER, lastT.f); gl.viewport(0, 0, W, H); gl.clear(gl.COLOR_BUFFER_BIT);
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      for (let s = 0; s < MAXCALLS; s++) { slotSerial[s] = 0; slotFrozen[s] = false; }
    }
    function lastFrame(keep, epoch) {
      keepLast = keep;
      if (!keep) { lastEpoch = -1; return; }
      if (epoch !== lastEpoch) { lastEpoch = epoch; lastReset(); }
    }
    function keepPlain(frame) {   // a frame with no shade call: the cart's own picture is the one shown
      lastFrame(!!frame.keepLast, frame.epoch | 0);
      if (!keepLast || !lastUpdate || !frame.fb) return;
      drawState();
      gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
      bind(0, tFb); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE, gl.UNSIGNED_BYTE, frame.fb);
      const pl = !!(frame.plane && frame.lp);
      if (pl) { bind(1, tLp); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE, gl.UNSIGNED_BYTE, frame.lp); }
      for (let j = 0; j < MAXCALLS; j++) slotOf[j] = j;
      resolve(pl, 2, lastT, false);
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    }
    // ---- grids a shader fills (plan 10.12): gridFrame(epoch, ws, hs) once a tick, fillGrid(k, call) for each fill in order, then the picture ----
    function gridFree(k) {
      const g = grids[k]; if (!g) return;
      g.t.forEach(function (t) { gl.deleteTexture(t); }); g.f.forEach(function (f) { gl.deleteFramebuffer(f); });
      grids[k] = null;
    }
    function gridFrame(epoch, ws, hs) {          // true, or an error text
      const fresh = epoch !== gridEpoch;
      gridEpoch = epoch;
      gl.getError();
      for (let k = 0; k < 4; k++) {
        if (k >= ws.length) { gridFree(k); continue; }
        const g = grids[k];
        if (g && !fresh && g.w === ws[k] && g.h === hs[k]) continue;
        gridFree(k);
        const zero = new Uint32Array(ws[k] * hs[k]), n = { w: ws[k], h: hs[k], t: [], f: [], cur: 0 };
        for (let i = 0; i < 2; i++) {
          gl.activeTexture(gl.TEXTURE0); const t = newTex(); gl.bindTexture(gl.TEXTURE_2D, t);
          gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
          gl.texImage2D(gl.TEXTURE_2D, 0, gl.R32UI, n.w, n.h, 0, gl.RED_INTEGER, gl.UNSIGNED_INT, zero);
          const f = gl.createFramebuffer(); gl.bindFramebuffer(gl.FRAMEBUFFER, f);
          gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, t, 0);
          n.t.push(t); n.f.push(f);
          if (gl.checkFramebufferStatus(gl.FRAMEBUFFER) !== gl.FRAMEBUFFER_COMPLETE) { gl.bindFramebuffer(gl.FRAMEBUFFER, null); grids[k] = n; gridFree(k); return 'this context cannot draw into a whole number target (grids)'; }
        }
        grids[k] = n;
        gl.bindFramebuffer(gl.FRAMEBUFFER, null);
        if (gl.getError() !== gl.NO_ERROR) return 'GL error while making a grid';
      }
      return true;
    }
    function fillGrid(k, c) {                     // true, or an error text
      const g = grids[k];
      if (!g) return 'a fill without a grid';
      if (c.prog < 0 || c.prog >= progs.length) return 'a fill without a program';
      gl.getError();
      const arrTex = uploadArrays(progs[c.prog], c);   // the arrays the grid's shader reads (a `u8` global, a game's own `@grid`), as for a call of the picture
      drawState();
      setupCall(progs[c.prog], c, arrTex, null);  // binds every grid (this one too: its current cells are what the shader reads of its own) and the globals
      gl.bindFramebuffer(gl.FRAMEBUFFER, g.f[1 - g.cur]); gl.viewport(0, 0, g.w, g.h);
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      if (gridSwap) g.cur = 1 - g.cur;
      const e = gl.getError();
      return e === gl.NO_ERROR ? true : 'GL error 0x' + e.toString(16) + ' while filling a grid';
    }
    function readGrid(k) {                        // tests: the cells as the chip holds them (Uint32Array) or null
      const g = grids[k]; if (!g) return null;
      const px = new Uint32Array(g.w * g.h * 4), out = new Uint32Array(g.w * g.h);
      gl.pixelStorei(gl.PACK_ALIGNMENT, 1);
      gl.bindFramebuffer(gl.FRAMEBUFFER, g.f[g.cur]);
      gl.readPixels(0, 0, g.w, g.h, gl.RGBA_INTEGER, gl.UNSIGNED_INT, px);
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      for (let i = 0; i < out.length; i++) out[i] = px[i * 4];
      return out;
    }
    function readLast() {   // tests: the picture before as the chip holds it
      const px = new Uint8Array(W * H * 4), idx = new Uint8Array(W * H), lvl = new Uint8Array(W * H);
      gl.pixelStorei(gl.PACK_ALIGNMENT, 1);
      gl.bindFramebuffer(gl.FRAMEBUFFER, lastT.f);
      gl.readPixels(0, 0, W, H, gl.RGBA, gl.UNSIGNED_BYTE, px);
      for (let i = 0; i < W * H; i++) { idx[i] = px[i * 4]; lvl[i] = px[i * 4 + 1]; }
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      return { idx: idx, lvl: lvl };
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
    // The run time limit: a fence after each picture, never waited for. paceStart(key) per cart on this driver; paceFrameStart() before render;
    // paceFrameEnd() after the picture is presented (a fused pass draws at present); pacePoll() every animation frame. paceOff() true: draw the CPU
    // version; paceSkip() true: show the picture before again.
    let pace = null, guard = null, paceKey = '', fence = null, fenceT = 0, frameT0 = 0, fenceN = 0, paceLinks = 0, busyMs = 0;
    let paceHooked = false;
    const nowMs = function () { return EPS.clock ? EPS.clock() : (typeof performance !== 'undefined' ? performance.now() : Date.now()); };   // EPS.clock: tests give their own
    function paceStart(key, opts) {
      paceStop();
      if (typeof gl.fenceSync !== 'function') return;
      paceKey = key + '|' + gl.getParameter(gl.VERSION);
      guard = EPS.Guard((opts && opts.storage) || (typeof localStorage !== 'undefined' ? localStorage : { getItem: function () { return null; }, setItem: function () {}, removeItem: function () {} }));
      guard.init();
      pace = EPS.Pace(opts && opts.limits);
      pace.start(guard.knownGood(paceKey), guard.locked(paceKey));
      if (pace.needsMarker()) guard.arm(paceKey);
      fenceN = 0;
      // a page that is closed, reloaded or left has not stopped the machine: the marker goes with it (and comes back when the page is shown again)
      if (!paceHooked && typeof addEventListener === 'function') {
        paceHooked = true;
        addEventListener('pagehide', function () { if (pace && guard) guard.disarm(); });
        addEventListener('pageshow', function (e) { if (e && e.persisted && pace && guard && pace.needsMarker() && !pace.off()) guard.arm(paceKey); });
      }
    }
    function paceStop() {
      if (fence) { gl.deleteSync(fence); fence = null; }
      if (pace && guard) guard.disarm();   // a clean end: the marker goes (a run that was off is not locked, only a run that stopped the machine)
      pace = null;
    }
    // A picture in which a program was built is not judged, nor one before it whose fence is still out (shader_gl.cpp pace_void): the driver builds in front of the draw, for
    // seconds, once. Counted, that one picture sent the cart to every other picture, and a second program built later on could turn its shaders off.
    function paceVoid() {
      if (links === paceLinks || EPS.paceJudgeAll) return false;   // (EPS.paceJudgeAll: tests, everything counted, as it was)
      if (fence) { gl.deleteSync(fence); fence = null; }
      return true;
    }
    // The host's own time is not the chip's (shader_gl.cpp pace_leave): a slow tick, a land being made. The host adds it up here (paceBusy) and it is taken off the picture that is out.
    // first: the first look of an animation frame. A fence that is still out there proves that the chip worked until now, so what was added before is the chip's, too; a later look
    // in the same frame proves nothing (a browser tells a fence's end only between two tasks). paceForget: a page that was hidden, a cart that was loaded: the picture that is out is not judged.
    function paceBusy(ms) { if (fence && !EPS.paceJudgeAll) busyMs += ms; }
    function paceForget() { if (fence) { gl.deleteSync(fence); fence = null; } }
    function pacePoll(first) {
      if (!pace || !fence || paceVoid()) return;
      const r = EPS.fakeFences ? gl.ALREADY_SIGNALED : gl.clientWaitSync(fence, gl.SYNC_FLUSH_COMMANDS_BIT, 0);   // EPS.fakeFences: headless tests run in virtual time and have no chip to wait for
      if (r !== gl.ALREADY_SIGNALED && r !== gl.CONDITION_SATISFIED) { if (first === true) busyMs = 0; return; }
      const now = nowMs();
      gl.deleteSync(fence); fence = null;
      const before = pace.state();
      pace.picture(Math.max(0, now - fenceT - busyMs), now);
      if (pace.takeMadeGood()) guard.recordGood(paceKey);
      else if (before !== pace.state() && !pace.needsMarker() && !pace.off()) guard.disarm();
      if (pace.state() === 3 && before !== 3 && !pace.off()) guard.arm(paceKey);   // a cart with a good record whose picture now takes over a second: the marker again
    }
    // TRY AGAIN: the record of this cart's stops goes, and the run starts as a new one
    function paceRetry() {
      if (fence) { gl.deleteSync(fence); fence = null; }
      if (!pace || !guard) return false;
      guard.tryAgain(paceKey);
      pace.start(guard.knownGood(paceKey), false);
      if (pace.needsMarker()) guard.arm(paceKey);
      fenceN = 0;
      return true;
    }
    function paceFrameStart() { frameT0 = nowMs(); pacePoll(); }
    function paceFrameEnd() {
      if (!pace) return;
      if (paceVoid()) { paceLinks = links; return; }
      if (fence || pace.off()) return;
      if (pace.state() === 1 && pace.level() === 0 && (++fenceN & 15) !== 0) return;   // a good shader is asked once in 16 pictures
      fence = gl.fenceSync(gl.SYNC_GPU_COMMANDS_COMPLETE, 0);
      fenceT = frameT0; busyMs = 0;
    }
    return { seeOk: seeOk, addProgram: addProgram, hasProgram: function (h) { return byHash[h] !== undefined; }, timesCleared: function () { return cleared; }, clearPrograms: clearPrograms, render: render, keepPlain: keepPlain, readLast: readLast, gridFrame: gridFrame, hasGrids: function () { return grids.some(function (g) { return !!g; }); }, fillGrid: fillGrid, readGrid: readGrid, setGridControl: function (on) { gridSwap = !!on; }, setLastControl: function (on) { lastUpdate = !!on; },
             paceStart: paceStart, paceStop: paceStop, pacePoll: pacePoll, paceBusy: paceBusy, paceForget: paceForget, paceFrameStart: paceFrameStart, paceFrameEnd: paceFrameEnd,
             paceNotice: function () { return pace ? pace.notice() : ''; }, paceRetry: paceRetry,
             paceOff: function () { return !!pace && pace.off(); }, paceSkip: function () { return !!pace && pace.skipPicture(); },
             paceState: function () { return pace ? { state: pace.state(), level: pace.level(), pictures: pace.pictures(), maxMs: pace.maxMs(), locked: pace.state() === 4, off: pace.off() } : null },
             paceContextLost: function () { if (pace) pace.contextLost(); }, readBack: readBack, readVoxCopy: readVoxCopy, farSeen: function () { return farSeen; }, readFar: function () { return farTex ? readInt(farTex, FAR_W, FAR_ROWS, farCell, new Uint8Array(FAR_W * FAR_ROWS * farCell)) : null; }, readVhCopy: readVhCopy, sunHas: function () { return !!sunTex[0]; }, sunStat: function () { return { calls: sunCalls, bytes: sunBytes }; },
             fused: function () { return lastFused; },
             seeStat: function () { return { boxDraws: seeBoxDraws, draws: seeDraws, skips: seeSkips, aimUploads: aimUploads, aimDraws: aimDraws, snapUploads: snapUploads, flatCalls: flatCalls }; }, setSeeSkip: function (on) { seeSkipOn = !!on; seeKey = null; }, setFlatUnder: function (on) { flatUnderOn = !!on; },
             voxStat: function () { return { calls: voxCalls, bytes: voxBytes, mapCalls: vhCalls, mapBytes: vhBytes }; }, version: gl.getParameter(gl.VERSION) };
  };

  // The core's side, read through the module's ec_shade_* exports into the objects EPS.create(...).render takes.
  // M = the Emscripten module. Programs are added on first use and kept by hash; `pipe` is an EPS pipeline.
  EPS.voxBudget = 512 * 1024;   // bytes of the block world a frame may send (the core's planner spreads a big change over frames)
  EPS.grids = function (M) {   // the sizes of the grids this cart has: { w: [...], h: [...] }
    const n = typeof M._ec_shade_grid_count === 'function' ? M._ec_shade_grid_count() : 0, w = [], h = [];
    for (let k = 0; k < n; k++) { w.push(M._ec_shade_grid_info(k, 0)); h.push(M._ec_shade_grid_info(k, 1)); }
    return { w: w, h: h };
  };
  // opts.fills: the fills of this tick (their numbers are 1048576 + i for the per-call accessors) instead of the picture's calls
  EPS.shaderHash = function (M, k) { return (M._ec_shader_info(k, 3) >>> 0).toString(16) + ':' + (M._ec_shader_info(k, 2) >>> 0).toString(16); };
  // The name of the loaded cart for the run time limit: all its shaders, asked of the core. (It was the list of the shaders drawn so far, which only a drawn picture renews: after one
  // cart's shaders were turned off no picture was drawn by the chip, so the next carts kept that cart's name and stayed off, too.)
  EPS.cartKey = function (M) { const n = typeof M._ec_shader_count === 'function' ? M._ec_shader_count() : 0, a = []; for (let k = 0; k < n; k++) a.push(EPS.shaderHash(M, k)); return a.join('|'); };
  EPS.maxRunBuilds = 64;   // (tests set another number)
  EPS.frame = function (M, pipe, state, opts) {
    const fills = !!(opts && opts.fills), base = fills ? 1048576 : 0;
    const n = fills ? M._ec_shade_fill_count() : M._ec_shade_count();
    const calls = [];
    state.vox = null; state.away = null;
    for (let i = 0; i < n; i++) {
      const ci = base + i, k = M._ec_shade_info(ci, 0);
      const hash = EPS.shaderHash(M, k);
      if (state.prog[k] === undefined || state.hash[k] !== hash) {      // a new cart (or a hot swap) reuses the numbers 0, 1, ...
        state.hash[k] = hash;
        // The programs the chip had to build for this cart (pocket_sdl.cpp cart_program): a picture in which one is built is not judged by the run time limit, so a cart that had more than
        // 64 built in one run is drawn by the processor for the rest of it. A changed cart (an author's edit) is another run, and so is one that starts again (its programs were thrown away).
        // (A page of the tests may hand in a pipe of its own that only builds: nothing is counted there.)
        if (pipe.hasProgram && !pipe.hasProgram(hash)) {
          const key = pipe.timesCleared() + ':' + EPS.cartKey(M);
          if (key !== state.buildKey) { state.buildKey = key; state.builds = 0; }
          if (++state.builds > EPS.maxRunBuilds) { state.error = 'the chip was to build more than ' + EPS.maxRunBuilds + ' programs in one run'; return calls; }
        }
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
      const up = M._ec_shade_uniforms(ci), nu = M._ec_shade_info(ci, 13);
      const sf = M._ec_shade_snap_fb(ci), sl = M._ec_shade_snap_lp(ci);
      const arrays = [];
      for (let a = 0; a < M._ec_shader_array_count(k); a++) {
        const ap = M._ec_shader_array_data(k, a), al = M._ec_shader_array_len(k, a);
        if (ap) arrays.push({ id: M._ec_shader_array_id(k, a), len: al, data: M.HEAPU8.subarray(ap, ap + al) });
      }
      const sr = M._ec_shader_see_info ? M._ec_shader_see_info(k) : 0;   // vox_see: 0 no, 1 yes (the reach is no global), else 2 + the uniform that holds the reach
      if (sr && !pipe.seeOk) state.error = 'vox_see: this browser cannot draw the walk pass into a whole number target';
      let seeReach = 176;
      if (sr > 1 && nu > sr - 2) seeReach = new Float32Array(M.HEAPU8.buffer.slice(up + 4 * (sr - 2), up + 4 * (sr - 1)))[0];
      const sk = sr ? M._ec_shader_info(k, 9) : 0;   // 0 a bounded world, 1 an endless one, 2 an endless one with a far map
      const seeF = sr && sk === 2 && M._ec_see_glsl_far;
      const seeE = sr && !seeF && M._ec_see_glsl_endless && sk >= 1;   // an older module has no text for an endless world
      if (sr && !seeE && !seeF && !state.seeGlsl) state.seeGlsl = M.UTF8ToString(M._ec_see_glsl());
      if (seeE && !state.seeGlslE) state.seeGlslE = M.UTF8ToString(M._ec_see_glsl_endless());
      if (seeF && !state.seeGlslF) state.seeGlslF = M.UTF8ToString(M._ec_see_glsl_far());
      // the shapes made of boxes: the second pass's text for a bounded world, drawn while a cell with such a shape may be in view (1; 2: the eye is in the cell of one: the first pass is not drawn)
      let seeB = null, seeA = false, seeC = false;
      if (sr && M._ec_vox_boxes && M._ec_vox_clear && M._ec_see_glsl_clear && M._ec_vox_boxes() && M._ec_vox_clear()) {   // glass or ice in view: the second pass's text with the bend (it carries the shapes' work, too)
        if (!state.seeGlslC) state.seeGlslC = {};
        if (state.seeGlslC[sk] === undefined) state.seeGlslC[sk] = M.UTF8ToString(M._ec_see_glsl_clear(sk));
        if (state.seeGlslC[sk]) { seeB = state.seeGlslC[sk]; seeA = M._ec_vox_boxes() === 2; seeC = true; }
      }
      if (!seeB && sr && M._ec_vox_boxes && M._ec_see_glsl_boxes) {   // (an older module has the text for a bounded world only: the others are empty there)
        const bx = M._ec_vox_boxes();
        if (bx) { if (!state.seeGlslB) state.seeGlslB = {}; if (state.seeGlslB[sk] === undefined) state.seeGlslB[sk] = M.UTF8ToString(M._ec_see_glsl_boxes(sk)); if (state.seeGlslB[sk]) { seeB = state.seeGlslB[sk]; seeA = bx === 2; } }
      }
      let aimT = null, aimS = null;   // the coarse start's two texts for this kind of world (an older module has neither)
      if (sr && M._ec_aim_glsl && M._ec_see_glsl_aimed) {
        if (!state.aimGlsl) { state.aimGlsl = {}; state.seeGlslA = {}; }
        if (state.aimGlsl[sk] === undefined) { state.aimGlsl[sk] = M.UTF8ToString(M._ec_aim_glsl(sk)); state.seeGlslA[sk] = M.UTF8ToString(M._ec_see_glsl_aimed(sk)); }
        if (state.aimGlsl[sk] && state.seeGlslA[sk]) { aimT = state.aimGlsl[sk]; aimS = state.seeGlslA[sk]; }
      }
      const ve = M._ec_shade_vend ? M._ec_shade_vend(ci) : 0;
      const ap2 = sr && M._ec_shade_aim ? M._ec_shade_aim(ci) : 0;
      const vc = M._ec_shade_vcam ? M._ec_shade_vcam(ci) : 0;
      const sp = typeof M._ec_shade_sun === 'function' ? M._ec_shade_sun(ci) : 0;   // the sun map the call kept (an older module has none)
      if ((M._ec_shader_info(k, 1) & 16) && !state.vox && M._ec_vox_info(0)) {   // the block world, once a frame
        if (M._ec_vox_rects) M._ec_vox_rects(1);   // this page carries out the ops of kinds 4 and 5 (voxFrame): only what changed is sent
        const nops = M._ec_vox_plan(EPS.voxBudget), ops = [];
        for (let o = 0; o < nops; o++) ops.push({ kind: M._ec_vox_op(o, 0), copy: M._ec_vox_op(o, 1), row: M._ec_vox_op(o, 2), rows: M._ec_vox_op(o, 3) });
        const cp = M._ec_vox_cells(), lp2 = M._ec_vox_look(), rows = M._ec_vox_info(5);
        const hp2 = typeof M._ec_vox_heights === 'function' ? M._ec_vox_heights() : 0;   // the map of heights (7.3 A): 320 rows of 1,024 bytes; an older module has none
        state.vox = { ops: ops, cells: cp ? M.HEAPU8.subarray(cp, cp + rows * 2048) : null, heights: hp2 ? M.HEAPU8.subarray(hp2, hp2 + 576 * 1024) : null, display: M._ec_vox_info(7),
                      lookH: M._ec_vox_info(12) || 176, look: M.HEAPU8.subarray(lp2, lp2 + 256 * (M._ec_vox_info(12) || 176)), lookVer: M._ec_vox_info(6),
                      dims: [M._ec_vox_info(1), M._ec_vox_info(2), M._ec_vox_info(3), M._ec_vox_info(4)], far: null };
        if (typeof M._ec_sun_rows === 'function') {   // the sun map: the rows this pipeline does not have yet
          if (pipe.sunHas && !pipe.sunHas()) M._ec_sun_resend();
          const sun = { bufs: [null, null, null], sent: function (b) { M._ec_sun_sent(b); } };
          for (let b = 0; b < 3; b++) { const n = M._ec_sun_rows(b, 1); if (n > 0) sun.bufs[b] = { first: M._ec_sun_rows(b, 0), rows: n, data: new Uint32Array(M.HEAPU8.buffer, M._ec_sun_data(b), 256 * 512) }; }
          state.vox.sun = sun;
        }
        if (M._ec_far_info && M._ec_far_info(0)) state.vox.far = EPS.farAsk(M, pipe.farSeen ? pipe.farSeen() : 0);
      }
      calls.push({
        see: sr ? (seeF ? state.seeGlslF : (seeE ? state.seeGlslE : state.seeGlsl)) : null, seeEndless: !!(seeE || seeF), seeFar: !!seeF, seeBoxes: seeB, seeClear: seeC, seeAlone: seeA, aimText: aimT, seeAimed: aimS, vend: ve ? new Int32Array(M.HEAPU8.buffer.slice(ve, ve + 32)) : null, seeReach: seeReach, aim: ap2 ? new Float32Array(M.HEAPU8.buffer.slice(ap2, ap2 + 20 * 18 * 4)) : null,
        vcam: vc ? new Float32Array(M.HEAPU8.buffer.slice(vc, vc + 96)) : null,
        sun: sp ? new Float32Array(M.HEAPU8.buffer.slice(sp, sp + 36)) : null, sunBuf: sp ? M._ec_shade_info(ci, 17) : -1,
        arrays: arrays,
        prog: state.prog[k], x0: M._ec_shade_info(ci, 1), y0: M._ec_shade_info(ci, 2), x1: M._ec_shade_info(ci, 3), y1: M._ec_shade_info(ci, 4),
        camX: M._ec_shade_info(ci, 5), camY: M._ec_shade_info(ci, 6), frame: M._ec_shade_info(ci, 7), dl: M._ec_shade_info(ci, 8),
        serial: M._ec_shade_info(ci, 16), readsLast: (M._ec_shader_info(k, 1) & 64) !== 0,
        fusable: (M._ec_shader_info(k, 1) & 3) === 0 || !!sf,   // the fused pass may draw it: it neither reads the picture nor may leave a pixel, or the call has the picture beneath it (the fused main takes it from u_snap)
        plane: M._ec_shade_info(ci, 9) !== 0, pal0: M._ec_shade_info(ci, 11), pal1: M._ec_shade_info(ci, 12),
        uniforms: nu ? new Uint32Array(M.HEAPU8.buffer.slice(up, up + 4 * nu)) : new Uint32Array(0),
        snapFb: sf ? M.HEAPU8.slice(sf, sf + W * H) : null, snapLp: sl ? M.HEAPU8.slice(sl, sl + W * H) : null });
    }
    const hp = M._ec_away_hu ? M._ec_away_hu() : 0, dp = M._ec_away_dist ? M._ec_away_dist() : 0;
    if (hp && dp) state.away = { hu: M.HEAPU8.subarray(hp, hp + W * H), dz: M.HEAPU8.subarray(dp, dp + W * H * 2) };
    return calls;
  };
  // The far map: its texels, how many bytes a cell has, the stamp and what changed since the stamp `seen` (the one the pipeline holds): n thin rectangles, or -1 for all of it. A browser may still hold a console
  // module of before this file: its map has two bytes a cell and it names whole rows. The land is then drawn as that module drew it (no far lamps, no shade behind hills), and the console of the browser says it once.
  let farOldSaid = false;
  EPS.farAsk = function (M, seen) {
    const fp = M._ec_far_data(), nb = M._ec_far_info(4), cell = nb === FAR_W * FAR_ROWS * 2 ? 2 : 4;
    const far = { data: M.HEAPU8.subarray(fp, fp + nb), cell: cell, stamp: M._ec_far_info(1), n: 0, rects: null };
    if (typeof M._ec_far_rects === 'function') {
      far.n = M._ec_far_rects(seen);
      if (far.n > 0) { const rp = M._ec_far_rect_data(); far.rects = new Int32Array(M.HEAP32.buffer.slice(rp, rp + far.n * 16)); }
    } else {
      const rows = M._ec_far_rows(seen, 1);
      if (rows > 0) { far.n = 1; far.rects = new Int32Array([0, M._ec_far_rows(seen, 0), FAR_W, rows]); }
      if (!farOldSaid) { farOldSaid = true; console.warn('Ember Pocket: the browser holds an older console module beside this page: far land is drawn without its lamps and hill shade. Load the page again without the cache to get both of one version.'); }
    }
    return far;
  };
  EPS.newState = function () { return { prog: [], hash: [], error: '' }; };
})();
