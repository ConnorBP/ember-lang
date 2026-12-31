// node window/tests/browser/run.mjs - the tests that need Chromium (HS): the renderer's pixels, the host with real events, T1, T2, T4, T5, the hidden tab, the lost context.
// EW_DIST names the folder with the built files; with it the real engine is used and nothing may be left out. Without it these tests use the stand-in run
// and, where a real run is needed, the plain loader of build_window_web/ember_window.wasm when that is there, and say so in the last line.
import { suite } from '../host/check.mjs';
import { session } from './lib.mjs';
import { renderTests } from './render_test.mjs';
import { hostTests, contextTests } from './host_test.mjs';
import { realTests, realKind, wasmPath } from './real_test.mjs';
import path from 'node:path';

const wp = await wasmPath();
const s = await session({ dist: process.env.EW_DIST, extra: wp ? { '/wasm/': path.dirname(wp) } : {} });
const t = suite('host (Chromium)');
try {
  await s.open('/tests/browser/page.html?engine=none');
  t.ok((await s.ev('(() => { const c = document.createElement("canvas"); return !!c.getContext("webgl2"); })()')), 'WebGL2 is there: ' + await s.ev('(() => { const gl = document.createElement("canvas").getContext("webgl2"); const e = gl.getExtension("WEBGL_debug_renderer_info"); return gl.getParameter(e ? e.UNMASKED_RENDERER_WEBGL : gl.RENDERER); })()'));
  await renderTests(s, t);
  await hostTests(s, t);
  await contextTests(s, t);
  await s.open('/tests/browser/page.html?engine=real');
  await realTests(s, t);
} finally { await s.close(); }
process.exit(t.done((realKind() === 'dist' ? 'real engine' : 'plain loader of the real core') + ', stand-in for host tests') ? 0 : 1);
