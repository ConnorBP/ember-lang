// clamp_check.cjs WASM - ember_block must refuse frames > ember_max_frames (nonzero return, nothing written past the channel buffers).
'use strict';
const fs = require('fs');
(async () => {
  const buf = fs.readFileSync(process.argv[2]);
  const { instance } = await WebAssembly.instantiate(buf, {});
  const e = instance.exports;
  const meta = JSON.parse(Buffer.from(WebAssembly.Module.customSections(new WebAssembly.Module(buf), 'ember.meta')[0]).toString());
  const dv = new DataView(e.memory.buffer);
  const canary = () => [0, 1, 2, 3].map(i => dv.getBigInt64(meta.globals_base + 8 * i, true).toString()).join(',');
  const want = '1111,2222,3333,4444';
  let bad = 0;
  const max = e.ember_max_frames.value;
  for (const n of [1, max]) { const rc = e.ember_block(n); if (rc !== 0 || canary() !== want) { console.log('FAIL: frames', n, 'rc', rc, canary()); bad = 1; } }
  for (const n of [max + 1, 2049, 3000, 100000]) {
    const rc = e.ember_block(n);
    if (rc === 0 || canary() !== want) { console.log('FAIL: frames', n, 'rc', rc, 'canary', canary()); bad = 1; }
  }
  process.exit(bad);
})();
