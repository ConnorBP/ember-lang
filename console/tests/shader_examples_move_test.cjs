#!/usr/bin/env node
// shader_examples_move_test.cjs <REPO> [module.js]
// Every shader example (console/examples/shaders) must still move after a while: the picture at tick 10 and at tick 25 differ. A picture that stands still
// passes every other test (each single picture is right and the pictures a second are fine): a rule about what a call keeps under it once let the calls of a
// cart that never clears its screen fill all eight places, and nothing drawn afterwards showed. Prints "shader_examples_move_test: PASS".
'use strict';
const fs = require('fs'), path = require('path'), crypto = require('crypto');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const DIR = path.join(REPO, 'console', 'examples', 'shaders');
// a still picture on purpose, with the reason
const STILL = { 'voxel.ember': 'a landscape that only turns when the player does' };
(async () => {
  let bad = 0, n = 0;
  for (const f of fs.readdirSync(DIR).filter((x) => x.endsWith('.ember')).sort()) {
    const M = await L.openModule(MODULE);
    const src = fs.readFileSync(path.join(DIR, f));
    M.HEAPU8.set(src, M._ec_src_buffer(src.length));
    const rc = M._ec_load(src.length, 1);
    if (rc < 0) { bad++; console.log('FAIL ' + f + ' does not load'); continue; }
    const pic = [];
    for (let i = 1; i <= 25; i++) {
      M._ec_tick(0);
      if (i === 10 || i === 25) { const p = M._ec_framebuffer(); pic.push(crypto.createHash('sha256').update(Buffer.from(M.HEAPU8.slice(p, p + 160 * 144))).digest('hex')); }
    }
    n++;
    const moves = pic[0] !== pic[1];
    if (!moves && !STILL[f]) { bad++; console.log('FAIL ' + f + ' stands still: the pictures at tick 10 and 25 are the same (' + M._ec_shade_count() + ' shade calls kept)'); }
    if (moves && STILL[f]) { bad++; console.log('FAIL ' + f + ' moves now: take it off the list of still ones'); }
  }
  console.log(bad ? 'shader_examples_move_test: FAIL (' + bad + ')' : 'shader_examples_move_test: PASS (' + n + ' examples)');
  process.exit(bad ? 1 : 0);
})().catch((e) => { console.error(e); console.log('shader_examples_move_test: FAIL (exception)'); process.exit(1); });
