// bare_engine.mjs - a plain loader of ember_window.wasm with the surface of createEngine() (start, replay, hash): for the browser tests when the built
// ember_window.mjs of package B is not there (EW_DIST without it). It checks nothing the real loader checks (no limits ranges, no engine restart after a
// stop, no error codes): it exists so that the host can be tried against the real core. When EW_DIST has ember_window.mjs, the tests use that instead.
import { DEFAULT_LIMITS, LIMIT_NAMES } from '../../web/ember_window_const.mjs';

export async function createEngine({ module }) {
  let mem;
  const imports = { env: { emscripten_notify_memory_growth() {} }, wasi_snapshot_preview1: {
    environ_sizes_get(a, b) { const d = new DataView(mem.buffer); d.setUint32(a, 0, true); d.setUint32(b, 0, true); return 0; }, environ_get() { return 0; },
    fd_close() { return 0; }, fd_seek() { return 0; },
    fd_write(fd, iov, n, out) { const d = new DataView(mem.buffer); let t = 0; for (let i = 0; i < n; i++) t += d.getUint32(iov + i * 8 + 4, true); d.setUint32(out, t, true); return 0; } } };
  const inst = await WebAssembly.instantiate(module, imports);
  const x = inst.exports; mem = x.memory; if (x._initialize) x._initialize();
  const u8 = () => new Uint8Array(mem.buffer), dv = () => new DataView(mem.buffer);
  const enc = new TextEncoder(), dec = new TextDecoder();
  const put = (bytes) => { const p = x.ew_alloc(bytes.length || 1); u8().set(bytes, p); return p; };
  const hashText = (h) => 'ew1:' + h.toString(16).padStart(16, '0');
  const limitsPtr = (limits) => {
    if (!limits) return 0;
    const l = { ...DEFAULT_LIMITS, ...limits }, p = x.ew_alloc(32), d = dv();
    LIMIT_NAMES.slice(0, 6).forEach((n, i) => d.setUint32(p + 4 * i, l[n], true));
    d.setBigUint64(p + 24, BigInt(l.workRun), true);
    return p;
  };
  const cstring = (fn, run) => { const l = x.ew_alloc(4); const p = fn(run, l); const n = dv().getUint32(l, true); const out = u8().slice(p, p + n); x.ew_free(l); return out; };
  const diagnostics = (run) => dec.decode(cstring(x.ew_diag, run)).split('\n').filter(Boolean).map((t) => { const [kind, line, column, ...r] = t.split('\t'); return { kind, line: +line, column: +column, text: r.join('\t') }; });
  return {
    hash: Array.from(u8().slice(x.ew_engine_hash(), x.ew_engine_hash() + 32), (b) => b.toString(16).padStart(2, '0')).join(''),
    abiVersion: x.ew_abi_version(),
    memoryBytes: () => mem.buffer.byteLength,
    start({ source, seed, limits, record = true, sound = false }) {
      const b = typeof source === 'string' ? enc.encode(source) : source, p = put(b), lp = limitsPtr(limits);
      const run = x.ew_start(p, b.length, seed >>> 0, lp, (record ? 1 : 0) | (sound ? 2 : 0)); x.ew_free(p); if (lp) x.ew_free(lp);
      const st = x.ew_status(run);
      if (st === 3 || st === 2) { const e = new Error('start failed: ' + JSON.stringify(diagnostics(run))); e.code = st === 3 ? 'compile' : 'trap'; e.diagnostics = diagnostics(run); x.ew_destroy(run); throw e; }
      const inp = x.ew_input(run);
      return {
        step(input = {}) {
          const d = dv(), bits = input.keyBits || new Uint32Array(4);
          if (!input.keyBits && input.keys) for (const k of input.keys) bits[k >> 5] |= 1 << (k & 31);
          for (let i = 0; i < 4; i++) d.setUint32(inp + 4 * i, bits[i], true);
          d.setInt16(inp + 16, input.mouseX | 0, true); d.setInt16(inp + 18, input.mouseY | 0, true); d.setUint8(inp + 20, input.buttons | 0); d.setInt8(inp + 21, input.wheel | 0);
          d.setUint8(inp + 22, (input.mouseIn ? 1 : 0) | (input.focused ? 2 : 0)); d.setUint8(inp + 23, 0);
          return x.ew_step(run);
        },
        status: () => x.ew_status(run), finished: () => x.ew_status(run) === 1, finishReason: () => (x.ew_status(run) === 1 ? x.ew_finish_reason(run) : null), steps: () => x.ew_steps(run),
        results: () => Array.from(new BigInt64Array(mem.buffer, x.ew_results(run), 16), Number),
        stateHash: () => hashText(x.ew_state_hash(run)),
        takeLog: () => cstring(x.ew_log, run), diagnostics: () => diagnostics(run),
        takeTrace: () => { const s = dec.decode(cstring(x.ew_trace, run)); x.ew_trace_clear(run); return s.split('\n').filter(Boolean); },
        units: () => x.ew_units(run), unitsRun: () => Number(x.ew_units_run(run)), destroy() { x.ew_destroy(run); },
        view() { const q = x.ew_alloc(12); x.ew_view(run, q); const d = dv(); const v = { width: d.getInt32(q, true), height: d.getInt32(q + 4, true), mode: d.getInt32(q + 8, true) }; x.ew_free(q); return v; },
        sprites() {
          const out = [], o = x.ew_alloc(16);
          for (let id = 0; id < 256; id++) {
            const p = x.ew_sprite(run, id, o), d = dv(), kind = d.getUint32(o, true);
            if (kind === 1) out.push({ id, width: d.getUint32(o + 4, true), height: d.getUint32(o + 8, true), pixels: u8().slice(p, p + d.getUint32(o + 12, true)), name: null });
            else if (kind === 2) out.push({ id, width: 0, height: 0, pixels: null, name: dec.decode(u8().slice(p, p + d.getUint32(o + 12, true))) });
          }
          x.ew_free(o); return out;
        },
        draw(alpha, vw, vh) {
          if (x.ew_draw(run, alpha, vw, vh)) return null;
          const l = x.ew_alloc(4), p = x.ew_draw_list(run, l), n = dv().getUint32(l, true); x.ew_free(l);
          return { words: new Uint32Array(mem.buffer, p, n), cut: x.ew_draw_cut(run) };
        },
        sounds() {
          const o = x.ew_alloc(8), p = x.ew_sounds(run, o), d = dv(), n = d.getUint32(o, true), mf = d.getUint32(o + 4, true); x.ew_free(o);
          return { records: new Int32Array(mem.buffer, p, n * 5), musicFrom: mf, filters: new Int32Array(mem.buffer, x.ew_sound_filters(run), 24), mix: new Int32Array(mem.buffer, x.ew_sound_mix(run), 16) };
        },
      };
    },
    replay({ source, seed, limits, log, anyEngine = false }) {
      const b = enc.encode(source), p = put(b), lp = put(log), lm = limitsPtr(limits);
      const run = x.ew_replay(p, b.length, seed >>> 0, lm, lp, log.length, anyEngine ? 4 : 0); x.ew_free(p); x.ew_free(lp); if (lm) x.ew_free(lm);
      const reason = x.ew_reason(run);
      const out = { ok: reason === 0, reason, reasonName: String(reason), steps: x.ew_steps(run), results: Array.from(new BigInt64Array(mem.buffer, x.ew_results(run), 16), Number),
        finishReason: x.ew_status(run) === 1 ? x.ew_finish_reason(run) : null, stateHash: hashText(x.ew_state_hash(run)), diagnostics: diagnostics(run) };
      x.ew_destroy(run); return out;
    },
  };
}
