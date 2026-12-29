#!/usr/bin/env node
// Compiles neo_noir_sunset.ember with Ember Pocket's real WASM compiler
// (web/console/ember_console.js) and emits neo_noir_shader.generated.js with
// the verbatim GLSL ES 3.00 fragment shader and uniform metadata.
//
// Usage: node examples/portfolio_shader/build_glsl.cjs [--check]
'use strict';
const fs = require('fs');
const path = require('path');

const DIR = __dirname;
const REPO = path.resolve(DIR, '..', '..');
const SRC_PATH = path.join(DIR, 'neo_noir_sunset.ember');
const OUT_PATH = path.join(DIR, 'neo_noir_shader.generated.js');
const CHECK = process.argv.includes('--check');

const MOODS = [
  {
    id: 'dusk',
    name: 'Neo-Noir Dusk',
    colors: [
      '#070614', '#110e29', '#211746', '#3e1e58',
      '#6b2768', '#a93870', '#df565e', '#f48148',
      '#ffb952', '#ffe38d', '#fff6da', '#1a243d',
      '#184a63', '#2896a8', '#7ae4e8', '#ff5c9e'
    ]
  },
  {
    id: 'rain',
    name: 'Midnight Rain',
    colors: [
      '#040812', '#091324', '#12233d', '#1d3557',
      '#2d4a6e', '#4c4c7a', '#7a3e7a', '#b04d82',
      '#e07aa0', '#f5c2d1', '#f0fbff', '#0f1e2e',
      '#124257', '#1f9eb5', '#7cf5ff', '#ff4d9a'
    ]
  },
  {
    id: 'rose',
    name: 'Rose Twilight',
    colors: [
      '#12091c', '#231233', '#3b1d52', '#5e2a66',
      '#8a3d72', '#bd5578', '#e3787a', '#f5a182',
      '#ffc996', '#ffe7c2', '#fff9ed', '#241d38',
      '#2e3d5c', '#4d8ca8', '#a6e4f2', '#ff7eb6'
    ]
  },
  {
    id: 'dawn',
    name: 'Amber Dawn',
    colors: [
      '#0a0d17', '#151e30', '#24344d', '#3e475e',
      '#6e4a52', '#a65544', '#d46e3b', '#f09446',
      '#ffc25e', '#ffe89e', '#fff8de', '#162430',
      '#234752', '#458c94', '#9be0d8', '#ff8e52'
    ]
  }
];

function cstr(M, fn, ...args) {
  const p = M[fn](...args);
  return p ? M.UTF8ToString(p) : '';
}

async function main() {
  const src = fs.readFileSync(SRC_PATH, 'utf8');
  const bytes = Buffer.from(src, 'utf8');
  const factory = require(path.join(REPO, 'web', 'console', 'ember_console.js'));
  const M = await factory();
  const sptr = M._ec_src_buffer(bytes.length);
  M.HEAPU8.set(bytes, sptr);
  const rc = M._ec_load(bytes.length, 1);

  const dptr = M._ec_diag_ptr();
  const dlen = M._ec_diag_len();
  const diag = dlen > 0 ? M.UTF8ToString(dptr, dlen) : '';
  if (rc !== 0) {
    console.error('Failed to compile neo_noir_sunset.ember (rc=' + rc + '):\n' + diag);
    process.exit(1);
  }
  if (diag && diag.trim()) {
    console.log('Compiler notes:\n' + diag.trim());
  }

  const sc = M._ec_shader_count();
  if (sc < 1) {
    console.error('No @shader functions found in neo_noir_sunset.ember');
    process.exit(1);
  }

  const gptr = M._ec_shader_glsl(0);
  const glen = M._ec_shader_glsl_len(0);
  const glsl = M.UTF8ToString(gptr, glen);
  const uCount = M._ec_shader_info(0, 0);
  const flags = M._ec_shader_info(0, 1);
  const costNs = M._ec_shader_info(0, 4);
  const steps = M._ec_shader_info(0, 5);
  const uniforms = [];
  for (let i = 0; i < uCount; i++) {
    const glslName = M.UTF8ToString(M._ec_shader_uniform_name(0, i));
    const kind = M._ec_shader_uniform_kind(0, i);
    uniforms.push({ name: glslName, key: glslName.replace(/^e_/, ''), kind });
  }

  const payload = {
    source: 'examples/portfolio_shader/neo_noir_sunset.ember',
    shaderName: 'noir_dusk',
    glslBytes: glsl.length,
    flags,
    costNs,
    steps,
    uniforms,
    moods: MOODS,
    glsl
  };

  const out =
    '// GENERATED FILE -- do not edit by hand.\n' +
    '// Built from neo_noir_sunset.ember by examples/portfolio_shader/build_glsl.cjs\n' +
    '// using Ember Pocket\'s real compiler (web/console/ember_console.js).\n' +
    '(function (root) {\n' +
    '  \'use strict\';\n' +
    '  var data = ' + JSON.stringify(payload, null, 2) + ';\n' +
    '  if (typeof module === \'object\' && module && module.exports) module.exports = data;\n' +
    '  root.EMBER_NOIR_SHADER = data;\n' +
    '})(typeof window !== \'undefined\' ? window : globalThis);\n';

  if (CHECK) {
    const cur = fs.existsSync(OUT_PATH) ? fs.readFileSync(OUT_PATH, 'utf8') : '';
    if (cur !== out) {
      console.error('neo_noir_shader.generated.js is stale; run node examples/portfolio_shader/build_glsl.cjs');
      process.exit(1);
    }
    console.log('neo_noir_shader.generated.js is current (' + glsl.length + ' GLSL bytes, ' + uniforms.length + ' uniforms, steps=' + steps + ', costNs=' + costNs + ')');
    return;
  }

  fs.writeFileSync(OUT_PATH, out, 'utf8');
  console.log('Wrote neo_noir_shader.generated.js (' + glsl.length + ' GLSL bytes, ' + uniforms.length + ' uniforms, steps=' + steps + ', costNs=' + costNs + ')');
  console.log('Uniforms:', uniforms.map(u => u.name).join(', '));
}

main().catch(err => {
  console.error(err);
  process.exit(1);
});
