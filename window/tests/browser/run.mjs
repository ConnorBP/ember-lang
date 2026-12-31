// node window/tests/browser/run.mjs - the tests that need Chromium (HS): the renderer's pixels, the host with real events, T1, T2, T4, T5, the hidden tab, the lost context.
// EW_DIST names the folder with the built files; with it the built engine and host are used, the sample's page is played, and nothing may be left out. Without
// it these tests use the files of window/host, the stand-in run and, where a real run is needed, the plain loader of build_window_web/ember_window.wasm, and
// say so in the last line.
import { suite } from '../host/check.mjs';
import { session } from './lib.mjs';
import { renderTests } from './render_test.mjs';
import { hostTests, contextTests } from './host_test.mjs';
import { pageTests } from './page_test.mjs';
import { realTests, sampleTests, proofFolder, realKind, wasmPath } from './real_test.mjs';
import path from 'node:path';

const wp = await wasmPath(), built = realKind() === 'dist', extra = {};
if (wp) extra['/wasm/'] = path.dirname(wp);
if (built) extra['/proof/'] = proofFolder((await import('../wasm/data.mjs')).proofData());
const s = await session({ dist: process.env.EW_DIST, extra }), page = '/tests/browser/page.html' + (built ? '?dist=1' : '');
const t = suite('host (Chromium)');
try {
  await s.open(page);
  t.ok((await s.ev('(() => { const c = document.createElement("canvas"); return !!c.getContext("webgl2"); })()')), 'WebGL2 is there: ' + await s.ev('(() => { const gl = document.createElement("canvas").getContext("webgl2"); const e = gl.getExtension("WEBGL_debug_renderer_info"); return gl.getParameter(e ? e.UNMASKED_RENDERER_WEBGL : gl.RENDERER); })()'));
  await renderTests(s, t);
  await hostTests(s, t);
  await contextTests(s, t);
  await s.open(page);
  await pageTests(s, t, built);
  await s.open(page);
  await realTests(s, t);
  if (built) await sampleTests(s, t);
} finally { await s.close(); }
process.exit(t.done((built ? 'built engine and host' : 'plain loader of the real core, unbundled host') + ', stand-in run for the host tests') ? 0 : 1);
