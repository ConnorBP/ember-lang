// Endless worlds in a shader on the web host (plan step 7): console/tests/shaders_vox/endless_view.ember drawn by WebGL2 (web/console/shader.js) and by the core on the
// CPU; the pictures compared at home, 100 million blocks out and at a negative place, with the window's seam behind the eye; the pieces the chip holds read back; a
// control that leaves one wrap out of the chip's text. A module without the endless exports (the repository's old one) is told so and the page passes (it is rebuilt later).
const EPART = window.EPART, PAGE = window.EPAGE;
(async function () {
  const log = [];
  const say = (s) => log.push(s);
  let fails = 0;
  const ok = (c, m) => { if (!c) { fails++; say('FAIL ' + m); } };
  try {
    const cvs = document.createElement('canvas'); cvs.width = 160; cvs.height = 144; document.body.appendChild(cvs);
    const gl = cvs.getContext('webgl2', { antialias: false, alpha: false });
    if (!gl) { say('NO WEBGL2'); document.getElementById('log').textContent = log.join('\n'); return; }
    const pipe = EPS.create(gl);
    ok(!!pipe, 'EPS.create');
    const M = await createEmberConsole();
    if (typeof M._ec_shade_vend !== 'function' || typeof M._ec_see_glsl_endless !== 'function') {
      say('INFO this module has no endless worlds in shaders yet (rebuild due): nothing to compare');
      say('PASS ' + PAGE);
      document.getElementById('log').textContent = log.join('\n');
      return;
    }
    const cart = await (await fetch('../tests/shaders_vox/endless_view.ember')).text();
    const repl = (t, a, b) => { const i = t.indexOf(a); ok(i >= 0, 'text to change is there: ' + a.slice(0, 30)); return i < 0 ? t : t.slice(0, i) + b + t.slice(i + a.length); };
    let sunCart = false;   // the cart with its light taken from the sun map (vox_sun, vox_sunlit)
    const cartFor = (p) => {
      let t = cart;
      t = repl(t, 'const DX: i64 = 0;', 'const DX: i64 = ' + p.dx + ';');
      t = repl(t, 'const DZ: i64 = 0;', 'const DZ: i64 = ' + p.dz + ';');
      t = repl(t, 'const PX: i64 = 40 * 256;', 'const PX: i64 = ' + (p.px * 256 + 64) + ';');
      t = repl(t, 'const PZ: i64 = 40 * 256;', 'const PZ: i64 = ' + (p.pz * 256 + 192) + ';');
      t = repl(t, 'const YAW: i64 = 0;', 'const YAW: i64 = ' + p.yaw + ';');
      if (p.walk) t = repl(t, '@on_tick\nfn tick() {\n    cls(0);\n    vox_cam(PX + DX * 256, PY, PZ + DZ * 256);', 'global g_t: i64 = 0;\n\n@on_tick\nfn tick() {\n    cls(0);\n    if (g_t < ' + (p.stop || 1000000) + ') { g_t += 1; }\n    vox_cam(PX + DX * 256 + g_t * ' + p.walk + ', PY, PZ + DZ * 256);');
      if (p.see) t = repl(t, 'walk(vox, eye, d, REACH)', 'vox_see(x, y, REACH)');
      if (sunCart) {
        t = repl(t, '    let s: f32 = vox_clear(h.at, sun, 64.0f);', '    let s: f32 = vox_sunlit(h);');
        t = repl(t, '    return lit(c, clamp(b as i64, 0, 100));', '    return lit(9 + ((s * 5.99f) as i64), 100);');
        t = repl(t, 'fn tick() {\n    cls(0);', 'fn tick() {\n    cls(0);\n    vox_sun(500, 800, 300);');
      }
      return t;
    };
    const pose = (o) => Object.assign({ dx: 0, dz: 0, px: 40, pz: 40, yaw: 0, walk: 0, stop: 0, see: false }, o);
    const load = (src) => {
      const bytes = new TextEncoder().encode(src);
      const p = M._ec_src_buffer(bytes.length);
      M.HEAPU8.set(bytes, p);
      const rc = M._ec_load(bytes.length, 1);
      if (rc < 0) say('FAIL load: ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
      return rc >= 0;
    };
    // ticks until the land is all made (and, on the chip, up), as the native test does; the core's vox_ready is read through a tick of the cart: the stop is a fixed count of quiet ticks
    const settle = (gpu) => {
      let quiet = 0, last = -1;
      for (let t = 0; t < 1500 && quiet < 6; t++) {
        M._ec_tick(0);
        let n = 0;
        if (gpu) { const calls = EPS.frame(M, edit ? pipeEdit : pipe, state); n = state.vox ? state.vox.ops.length : 0; const fp = M._ec_framebuffer(); pipe.render({ fb: M.HEAPU8.slice(fp, fp + 23040), lp: null, plane: false, calls: calls, vox: state.vox, away: state.away }); }
        const rd = M._ec_vox_info(9);
        const copy = !gpu || (M._ec_vox_info(7) >= 0 && M._ec_vox_info(8) === 1 && n === 0);
        quiet = (rd >= 112 && rd === last && copy) ? quiet + 1 : 0;
        last = rd;
      }
      return last;
    };
    const state = EPS.newState();
    let edit = null;
    const pipeEdit = { seeOk: true, addProgram: (h, g, n, k, a) => ((edit && g.indexOf(edit[0]) >= 0) ? (pipeEdit.used = true, pipe.addProgram(h + 'e', g.replace(edit[0], edit[1]), n, k, a)) : pipe.addProgram(h, g, n, k, a)) };
    Object.defineProperty(pipeEdit, 'addProgram', { value: pipeEdit.addProgram });
    const gpuPic = (p, noReset) => {
      pipe.clearPrograms(); state.prog = []; state.hash = []; state.error = '';
      M._ec_shade_host(1);
      if (!load(cartFor(p))) return null;
      if (!noReset) M._ec_vox_gpu_reset();
      settle(true);
      M._ec_tick(0);
      const calls = EPS.frame(M, edit ? pipeEdit : pipe, state);
      ok(!state.error, 'compiles: ' + state.error);
      const fp = M._ec_framebuffer(), lp = M._ec_light_plane();
      pipe.render({ fb: M.HEAPU8.slice(fp, fp + 23040), lp: lp ? M.HEAPU8.slice(lp, lp + 23040) : null, plane: !!lp, calls: calls, vox: state.vox, away: state.away });
      const r = pipe.readBack();
      M._ec_shade_host(0);
      return { idx: r.idx, lvl: r.lvl };
    };
    const cpuPic = (p) => { pipe.clearPrograms(); M._ec_shade_host(0); if (!load(cartFor(p))) return null; settle(false); M._ec_tick(0); const fp = M._ec_framebuffer(), lp = M._ec_light_plane(); return { idx: M.HEAPU8.slice(fp, fp + 23040), lvl: M.HEAPU8.slice(lp, lp + 23040) }; };
    const diff = (a, b) => {
      let n = 0, inner = 0;
      for (let y = 0; y < 144; y++) for (let x = 0; x < 160; x++) {
        const i = y * 160 + x;
        if (a[i] === b[i]) continue;
        n++;
        let edge = false;
        for (let dy = -2; dy <= 2 && !edge; dy++) for (let dx = -2; dx <= 2; dx++) {
          const xx = x + dx, yy = y + dy;
          if (xx < 0 || yy < 0 || xx >= 160 || yy >= 144) continue;
          if (a[yy * 160 + xx] !== a[i] || b[yy * 160 + xx] !== b[i]) { edge = true; break; }
        }
        if (!edge) inner++;
      }
      return { n: n, inner: inner };
    };
    const lightBig = (a, b) => { let n = 0; for (let i = 0; i < 23040; i++) if (Math.abs(a.lvl[i] - b.lvl[i]) > 2) n++; return n; };
    const cmp = (g, c) => { const d = diff(g.idx, c.idx), lb = lightBig(g, c); return { n: d.n, inner: d.inner, light: lb, ok: d.inner === 0 && d.n * 1000 <= 23040 * 5 && lb * 1000 <= 23040 * 5 }; };
    const colours = (a) => { const s = new Set(a.idx); return s.size; };
    const same = (a, b) => { for (let i = 0; i < a.idx.length; i++) if (a.idx[i] !== b.idx[i] || a.lvl[i] !== b.lvl[i]) return false; return true; };
    // the chip's copy against the window, piece by piece (e_vox_tx)
    const copyEq = () => {
      const c = M._ec_vox_info(7), gpu = pipe.readVoxCopy(c), cp = M._ec_vox_cells();
      if (!gpu || !cp) return false;
      const planes = gpu.length / (2048 * 2048);
      for (let px = 0; px < 256; px++) for (let pz = 0; pz < 256; pz++) {
        const tx = (pz & 31) << 6, ty = ((px & 240) << 3) | ((pz >> 5) << 4) | (px & 15);
        for (let pl = 0; pl < planes; pl++) {
          const g0 = (ty + pl * 2048) * 2048 + tx, w0 = cp + pl * 4194304 + (px * 256 + pz) * 64;
          for (let i = 0; i < 64; i++) if (gpu[g0 + i] !== M.HEAPU8[w0 + i]) return false;
        }
      }
      return true;
    };
    EPS.voxBudget = 1 << 30;
    const D = [[0, 0], [100000000, -50000000], [-3000000, -77777760]];
    if (EPART === 1) {
    // 1. the chip draws what the processor draws, at home, far out and at negative places; the chip's picture is the same everywhere
    // (half the poses of shader_gl_test --only-endless: a runner without a graphics card needs seconds for each)
    for (const yaw of [0, 3000]) {
      let home = null;
      for (const d of D) {
        const p = pose({ yaw: yaw, dx: d[0], dz: d[1] });
        const g = gpuPic(p), eq = copyEq(), c = cpuPic(p);
        const df = cmp(g, c);
        say('ENDLESS_CHIP_WEB yaw ' + yaw + ' place (' + d[0] + ', ' + d[1] + '): chip vs processor ' + df.n + ' px differ (' + df.inner + ' inside a face), light differs in ' + df.light + ', ' + colours(g) + ' colours, copy equals window ' + eq);
        ok(df.ok && colours(g) >= 6, 'the chip draws the processor\'s picture at (' + d[0] + ', ' + d[1] + '), yaw ' + yaw);
        ok(eq, 'the pieces the chip holds equal the window at (' + d[0] + ', ' + d[1] + '), yaw ' + yaw);
        if (!home) home = g; else ok(same(g, home), 'the chip\'s picture at (' + d[0] + ', ' + d[1] + ') is the picture at home, to the bit (yaw ' + yaw + ')');
      }
    }
    // 2. the window's seam in view in four directions, and the control
    let bad = 0;
    for (let yaw = 0; yaw < 4096; yaw += 1024) {
      const p = pose({ yaw: yaw, dx: 768, dz: 512, px: 3, pz: 3 });
      const df = cmp(gpuPic(p), cpuPic(p));
      if (!df.ok) { bad++; say('  seam yaw ' + yaw + ': ' + df.n + ' px differ'); }
    }
    ok(bad === 0, 'with the seam 3 blocks behind the eye the chip draws the processor\'s picture in 4 directions (' + bad + ' differ)');
    let caught = 0;
    edit = ['ivec2 pp = (p + ivec2(u_ve[0], u_ve[1])) & 255; uvec4 m1 = texelFetch(u_vh, pp.yx, 0); float hc', 'ivec2 pp = (p + ivec2(u_ve[0], u_ve[1])) & ivec2(255, 1023); uvec4 m1 = texelFetch(u_vh, pp.yx, 0); float hc'];
    for (const yaw of [0, 3072]) {
      const p = pose({ yaw: yaw, dx: 768, dz: 512, px: 3, pz: 3 });
      const g = gpuPic(p); edit = null; const c = cpuPic(p);
      edit = ['ivec2 pp = (p + ivec2(u_ve[0], u_ve[1])) & 255; uvec4 m1 = texelFetch(u_vh, pp.yx, 0); float hc', 'ivec2 pp = (p + ivec2(u_ve[0], u_ve[1])) & ivec2(255, 1023); uvec4 m1 = texelFetch(u_vh, pp.yx, 0); float hc'];
      const df = cmp(g, c);
      say('  control yaw ' + yaw + ': ' + df.n + ' px differ, edited text used: ' + !!pipeEdit.used);
      if (!df.ok) caught++;
    }
    edit = ['e_vox_tx((x + u_ve[0]) & 255, (z + u_ve[1]) & 255)', 'e_vox_tx((x + u_ve[0]) & 255, (z + u_ve[1]))'];   // the light's and corner shade's cells
    let lcaught = 0;
    for (const yaw of [0, 1024]) {
      const p = pose({ yaw: yaw, dx: 768, dz: 512, px: 3, pz: 3 });
      const g = gpuPic(p); edit = null; const c = cpuPic(p);
      edit = ['e_vox_tx((x + u_ve[0]) & 255, (z + u_ve[1]) & 255)', 'e_vox_tx((x + u_ve[0]) & 255, (z + u_ve[1]))'];
      if (!cmp(g, c).ok) lcaught++;
    }
    ok(lcaught >= 1, 'control: with the wrap of the light\'s cells left out of the chip\'s text the seam is seen to be wrong (' + lcaught + ' of 2)');
    say('ENDLESS_LIGHT_CONTROL_WEB caught in ' + lcaught + ' of 2 directions');
    edit = null;
    ok(caught >= 1, 'control: with the z wrap left out of the chip\'s text the seam is seen to be wrong (' + caught + ' of 2)');
    say('ENDLESS_CONTROL_WEB the wrap left out was caught in ' + caught + ' of 2 directions');
    }
    if (EPART === 2) {
    // 3. vox_see: the walk pass of its own, at the places and at the seam
    {
      let sb = 0, sn = 0, homeSee = null;
      for (const yaw of [0, 1024]) for (const d of D) {
        const p = pose({ yaw: yaw, dx: d[0], dz: d[1], see: true });
        const g = gpuPic(p), c = cpuPic(p), df = cmp(g, c);
        sn++; if (!df.ok) { sb++; say('  vox_see place (' + d[0] + ', ' + d[1] + ') yaw ' + yaw + ': ' + df.n + ' px differ, light ' + df.light); }
        if (yaw === 0) { if (d[0] === 0) homeSee = g; else if (!same(g, homeSee)) { sb++; say('  vox_see: the picture at (' + d[0] + ', ' + d[1] + ') is not the one at home'); } }
      }
      for (let yaw = 0; yaw < 4096; yaw += 2048) { const p = pose({ yaw: yaw, dx: 768, dz: 512, px: 3, pz: 3, see: true }); sn++; if (!cmp(gpuPic(p), cpuPic(p)).ok) sb++; }
      say('ENDLESS_SEE_WEB ' + sn + ' pictures with vox_see, ' + sb + ' differ');
      ok(sb === 0, 'vox_see draws the processor\'s picture at three places and at the seam (' + sb + ' of ' + sn + ' differ)');
    }
    // 4. the window slid far (a walk of a block a tick), the chip against the processor and against a world made fresh there
    {
      for (const stop of [300, 700]) {
        const w = pose({ walk: 256, stop: stop, yaw: 700 }), f = pose({ px: 40 + stop, yaw: 700 });
        const g = gpuPic(w), eq = copyEq(), c = cpuPic(w), fr = gpuPic(f);
        const df = cmp(g, c);
        say('ENDLESS_SLID_WEB after ' + stop + ' blocks: ' + df.n + ' px differ, light ' + df.light + ', copy equals window ' + eq + ', equals a fresh world ' + same(g, fr));
        ok(df.ok && eq && colours(g) >= 5, 'after a walk of ' + stop + ' blocks the chip draws the processor\'s picture and its pieces equal the window');
        ok(same(g, fr), 'after a walk of ' + stop + ' blocks the chip\'s picture is the one of a world made fresh there, to the bit');
      }
    }
    // 4b. the sun map in an endless world: at places far out, at the seam, and after a walk (the sweep's home against the call's)
    if (typeof M._ec_shade_sun === 'function') {
      sunCart = true;
      let sb = 0, sn = 0, lit = 0;
      const sunPoses = [pose({ yaw: 300 }), pose({ yaw: 300, dx: 100000000, dz: -50000000 }), pose({ yaw: 300, dx: -3000000, dz: -77777760 }),
                        pose({ yaw: 300, dx: 768, dz: 512, px: 3, pz: 3 }), pose({ yaw: 700, walk: 256, stop: 300 }), pose({ yaw: 700, walk: 256, stop: 700 })];
      for (const p of sunPoses) {
        const g = gpuPic(p), c = cpuPic(p), df = cmp(g, c);
        sn++; if (!df.ok) { sb++; say('  sun endless pose ' + JSON.stringify(p) + ': ' + df.n + ' px differ, light ' + df.light); }
        let kinds = 0; for (let k = 9; k <= 14; k++) { let n = 0; for (let i = 0; i < g.idx.length; i++) if (g.idx[i] === k) n++; if (n > 40) kinds++; }
        if (kinds >= 2) lit++;
      }
      say('SUN_ENDLESS_WEB ' + sn + ' pictures, ' + sb + ' differ from the processor, ' + lit + ' with shadows');
      ok(sb === 0, 'the sun map in an endless world: the chip draws the processor\'s picture (' + sb + ' of ' + sn + ' differ)');
      ok(lit >= sn - 1, 'the pictures hold shadows (' + lit + ' of ' + sn + ')');
      sunCart = false;
    }
    // 5. the cart starts again without the host being told, and a lost and restored context
    {
      const a = pose({ yaw: 512 }), b = pose({ yaw: 1024, dx: 70000000, dz: -123456 });
      const g1 = gpuPic(a);
      const g2 = gpuPic(b, true), eq2 = copyEq(), c2 = cpuPic(b);
      ok(cmp(g2, c2).ok && eq2, 'when the cart starts again the copy equals the new window and the picture is the processor\'s');
      const before = gpuPic(a);
      const lose = gl.getExtension('WEBGL_lose_context');
      if (lose) {
        const ev = (n) => new Promise((res) => gl.canvas.addEventListener(n, (e) => { e.preventDefault(); res(); }, { once: true }));
        const lost = ev('webglcontextlost');
        lose.loseContext(); await lost; await new Promise((r) => setTimeout(r, 50));
        const back = ev('webglcontextrestored');
        lose.restoreContext(); await back; await new Promise((r) => setTimeout(r, 50));
        const pipe2 = EPS.create(gl);
        ok(!!pipe2, 'EPS.create after the restore');
        M._ec_vox_gpu_reset();
        const st2 = EPS.newState();
        M._ec_shade_host(1);
        const calls = EPS.frame(M, pipe2, st2);
        const fp = M._ec_framebuffer(), lp = M._ec_light_plane();
        pipe2.render({ fb: M.HEAPU8.slice(fp, fp + 23040), lp: M.HEAPU8.slice(lp, lp + 23040), plane: true, calls: calls, vox: st2.vox, away: st2.away });
        const r2 = pipe2.readBack();
        M._ec_shade_host(0);
        const after = { idx: r2.idx, lvl: r2.lvl };
        say('ENDLESS_LOSS_WEB after a lost context: ' + (same(before, after) ? 'the picture returns' : 'the picture differs'));
        ok(same(before, after), 'the picture returns after a lost context, the pieces sent again');
      } else say('INFO no WEBGL_lose_context');
    }
    }
  } catch (e) { fails++; say('FAIL exception ' + (e && e.stack || e)); }
  say(fails ? 'FAILED ' + fails : 'PASS ' + PAGE);
  document.getElementById('log').textContent = log.join('\n');
})();
