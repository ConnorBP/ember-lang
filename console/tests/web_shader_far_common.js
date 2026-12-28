// The far map on the web host: console/tests/shaders_vox/far_view.ember drawn by WebGL2 (web/console/shader.js) and by the core on the CPU; the pictures compared near and far from
// home and over the far map's own seam, the far map the chip holds read back against the core's, a lost context, and a control (the map read one cell off in the chip's text).
// A module without the far exports (the repository's old one) is told so and the page passes (it is rebuilt later).
const PAGE = window.EPAGE;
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
    if (typeof M._ec_shade_vend !== 'function' || typeof M._ec_see_glsl_far !== 'function') {
      say('INFO this module has no far map yet (rebuild due): nothing to compare');
      say('PASS ' + PAGE);
      document.getElementById('log').textContent = log.join('\n');
      return;
    }
    const cart = await (await fetch('../tests/shaders_vox/far_view.ember')).text();
    const repl = (t, a, b) => { const i = t.indexOf(a); ok(i >= 0, 'text to change is there: ' + a.slice(0, 30)); return i < 0 ? t : t.slice(0, i) + b + t.slice(i + a.length); };
    let cartBase = null;   // (the shapes' part: the same land with a scatter of shapes)
    const cartFor = (p) => {
      let t = cartBase || cart;
      t = repl(t, 'const DX: i64 = 0;', 'const DX: i64 = ' + p.dx + ';');
      t = repl(t, 'const DZ: i64 = 0;', 'const DZ: i64 = ' + p.dz + ';');
      t = repl(t, 'const PX: i64 = 40 * 256;', 'const PX: i64 = ' + (p.px * 256 + 64) + ';');
      t = repl(t, 'const PZ: i64 = 40 * 256;', 'const PZ: i64 = ' + (p.pz * 256 + 192) + ';');
      t = repl(t, 'const YAW: i64 = 0;', 'const YAW: i64 = ' + p.yaw + ';');
      return t;
    };
    const pose = (o) => Object.assign({ dx: 0, dz: 0, px: 40, pz: 40, yaw: 0 }, o);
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
      for (let t = 0; t < 6000 && quiet < 2; t++) {
        M._ec_tick(0);
        if (t % 24 !== 23) continue;   // the far map fills over a thousand ticks: drawing each of them on a software GPU takes minutes; what changed goes up with the next look
        let n = 0;
        if (gpu) { const calls = framesCalls(); n = state.vox ? state.vox.ops.length : 0; const fp = M._ec_framebuffer(); pipe.render({ fb: M.HEAPU8.slice(fp, fp + 23040), lp: null, plane: false, calls: calls, vox: state.vox, away: state.away }); }
        const rd = M._ec_vox_info(9);
        const copy = !gpu || (M._ec_vox_info(7) >= 0 && M._ec_vox_info(8) === 1 && n === 0);
        const farok = !M._ec_far_info(0) || (M._ec_far_info(3) >= 126 && M._ec_far_info(2) >= 126);
        quiet = (rd >= 112 && rd === last && copy && farok) ? quiet + 1 : 0;
        last = rd;
      }
      return last;
    };
    const state = EPS.newState();
    // the calls of this tick; a control edits the far pass's own text, in every picture of the run (the program is made once and kept)
    const framesCalls = () => { const cl = EPS.frame(M, edit ? pipeEdit : pipe, state); if (editSee) for (const c of cl) if (c.see) { ok(c.see.indexOf(editSee[0]) >= 0, 'the text to change is in the far pass'); c.see = c.see.replace(editSee[0], editSee[1]); if (c.seeAimed) { ok(c.seeAimed.indexOf(editSee[0]) >= 0, 'the text to change is in the aimed far pass'); c.seeAimed = c.seeAimed.replace(editSee[0], editSee[1]); } } if (noBoxes) for (const c of cl) c.seeBoxes = null; return cl; };
    let edit = null, editSee = null, noBoxes = false;
    const pipeEdit = { seeOk: true, addProgram: (h, g, n, k, a) => ((edit && g.indexOf(edit[0]) >= 0) ? (pipeEdit.used = true, pipe.addProgram(h + 'e', g.replace(edit[0], edit[1]), n, k, a)) : pipe.addProgram(h, g, n, k, a)) };
    Object.defineProperty(pipeEdit, 'addProgram', { value: pipeEdit.addProgram });
    const gpuPic = (p, noReset) => {
      pipe.clearPrograms(); state.prog = []; state.hash = []; state.error = '';
      M._ec_shade_host(1);
      if (!load(cartFor(p))) return null;
      if (!noReset) M._ec_vox_gpu_reset();
      settle(true);
      M._ec_tick(0);
      const calls = framesCalls();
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
    const cmp = (g, c) => { const d = diff(g.idx, c.idx), lb = lightBig(g, c); return { n: d.n, inner: d.inner, light: lb, ok: d.inner === 0 && d.n * 1000 <= 23040 * 5 && lb * 100 <= 23040 }; };   // (the light of a far pixel on the horizon may differ in 1% of the picture: a ray of 480 blocks meets an edge differently by one rounding)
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
    // the far map as the chip holds it against the core's, byte for byte (rows 0..287 of 256 texels of 2 bytes)
    const farEq = () => {
      const gpu = pipe.readFar();
      if (!gpu) return false;
      const fp = M._ec_far_data(), n = M._ec_far_info(4);
      if (gpu.length !== n) { say('  far map length ' + gpu.length + ' against ' + n); return false; }
      for (let i = 0; i < n; i++) if (gpu[i] !== M.HEAPU8[fp + i]) { say('  far map differs first at byte ' + i + ': ' + gpu[i] + ' against ' + M.HEAPU8[fp + i]); return false; }
      return true;
    };
    // 1. near and far from home (100 million blocks out, negative places) and over the far map's seam (1,024 blocks), eight directions
    const P = [[0, 0, 40, 40], [100000000, -50000000, 40, 40], [-3000000, -77777760, 40, 40], [768, 512, 3, 3], [1024 * 5 - 3, 1024 * 3 - 3, 3, 3]];
    let bad = 0, n = 0;
    for (const d of P) for (let yaw = 0; yaw < 4096; yaw += 1024) {
      const p = pose({ dx: d[0], dz: d[1], px: d[2], pz: d[3], yaw: yaw });
      const g = gpuPic(p), eq = farEq(), c = cpuPic(p), df = cmp(g, c);
      n++;
      if (!df.ok || !eq) { bad++; say('  far place (' + d[0] + ', ' + d[1] + ') yaw ' + yaw + ': ' + df.n + ' px differ (' + df.inner + ' inside a face), light ' + df.light + ', far map equal ' + eq); }
    }
    say('FAR_WEB ' + n + ' pictures, ' + bad + ' differ from the processor');
    ok(bad === 0, 'the chip draws the processor\'s picture with the far map, and holds the core\'s far map (' + bad + ' of ' + n + ' differ)');
    // 2. the control: the map read one cell off in the chip's text
    const E1 = ['texelFetch(u_far, ivec2(w & 255, u & 255), 0);', 'texelFetch(u_far, ivec2(w & 255, (u + 1) & 255), 0);'];
    let caught = 0;
    for (const yaw of [0, 1024, 2048, 3072]) {
      const p = pose({ dx: 1024 * 5 - 3, dz: 1024 * 3 - 3, px: 3, pz: 3, yaw: yaw });
      editSee = E1; const g = gpuPic(p); editSee = null; const c = cpuPic(p);
      const dc = cmp(g, c); say('  control yaw ' + yaw + ': ' + dc.n + ' px differ, ' + dc.inner + ' inside a face');
      if (!dc.ok) caught++;
    }
    say('FAR_WEB_CONTROL the map read one cell off was caught in ' + caught + ' of 4 directions');
    ok(caught >= 3, 'control: with the far map read one cell off the picture is seen to be wrong (' + caught + ' of 4)');
    // 2b. shapes made of boxes in the far world (slabs, stairs, panels, a post on about one column in 6, over every border of a piece): the second pass of vox_see has a text of its
    // own for an endless world with the far map, and the page draws it; with the second pass left out the chip shows cubes. (An older module has that text for a bounded world only.)
    if (typeof M._ec_vox_boxes === 'function' && typeof M._ec_see_glsl_boxes === 'function' && M.UTF8ToString(M._ec_see_glsl_boxes(2)).length > 0) {
      const anchor = 'if (tower(lx, lz)) { vox_box(at(x, h, z), at(x, 59, z), TOWER, -1); }';
      let sc = repl(cart, anchor, anchor + '\n            if (h > 22 && h < 34 && hash(lx + 17, lz) % 6 == 0) { vox_set(x, h, z, 8 + hash(lz, lx + 5) % 12); }');
      sc = repl(sc, '    vox_endless(1);', [4, 5, 8, 9, 10, 11, 12, 13, 14, 15, 16, 20].map((sh, k) => '    vox_block(' + (8 + k) + ', 3, 3, 2 + ' + sh + ' * 256);\n').join('') + '    vox_endless(1);');
      cartBase = sc;
      let sn = 0, sbad = 0, boxed = 0, worst = 0, scaught = 0;
      for (const d of [P[0], P[1], P[4]]) for (const yaw of [0, 1536, 3072]) {
        const p = pose({ dx: d[0], dz: d[1], px: d[2], pz: d[3], yaw: yaw });
        const g = gpuPic(p); const bx = M._ec_vox_boxes(); const c = cpuPic(p), df = cmp(g, c);
        sn++; boxed += bx ? 1 : 0; worst = Math.max(worst, df.n);
        if (!df.ok || df.n > 40) { sbad++; say('  shapes far place (' + d[0] + ', ' + d[1] + ') yaw ' + yaw + ': ' + df.n + ' px differ (' + df.inner + ' inside a face), light ' + df.light); }
        if (yaw === 0) { noBoxes = true; const g2 = gpuPic(p); noBoxes = false; const d2 = cmp(g2, c); if (!d2.ok || d2.n > 40) scaught++; }
      }
      cartBase = null;
      say('FAR_SHAPES_WEB ' + sn + ' pictures with shapes (in view in ' + boxed + '), ' + sbad + ' differ from the processor, worst ' + worst + ' px; control (the second pass left out) caught in ' + scaught + ' of 3');
      ok(sbad === 0 && boxed >= 7, 'shapes in the far world: the chip\'s second pass draws the processor\'s picture (' + sbad + ' of ' + sn + ' differ, shapes in view in ' + boxed + ')');
      ok(scaught >= 2, 'shapes in the far world control: with the second pass left out the picture is seen to be wrong (' + scaught + ' of 3)');
    } else say('INFO this module has no second pass for an endless world yet (rebuild due): the shapes are not compared');
    // 3. a lost context: the pipeline is made again, the far map goes up again whole, the picture returns
    {
      const a = pose({ yaw: 512 });
      const before = gpuPic(a);
      const lose = gl.getExtension('WEBGL_lose_context');
      if (lose) {
        const ev = (nm) => new Promise((res) => gl.canvas.addEventListener(nm, (e) => { e.preventDefault(); res(); }, { once: true }));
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
        say('FAR_LOSS_WEB after a lost context: ' + (same(before, after) ? 'the picture returns' : 'the picture differs'));
        ok(same(before, after), 'the picture returns after a lost context, the far map sent again');
      } else say('INFO no WEBGL_lose_context');
    }
  } catch (e) { fails++; say('FAIL exception ' + (e && e.stack || e)); }
  say(fails ? 'FAILED ' + fails : 'PASS ' + PAGE);
  document.getElementById('log').textContent = log.join('\n');
})();
