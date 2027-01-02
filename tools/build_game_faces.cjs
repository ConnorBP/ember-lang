#!/usr/bin/env node
// tools/build_game_faces.cjs [--check]
// The names and the small pictures of the games that come with the page, for its Open panel: web/console/game_faces.js from console/carts/NAME/icon.bmp (or NAME.bmp),
// 24 x 24 pixels in the console's 16 colours, one hex digit a pixel, '.' is see-through, rows one after another. --check writes nothing and fails when the file is stale.
'use strict';
const fs = require('fs');
const path = require('path');
const ROOT = path.join(__dirname, '..');
const A = require(path.join(ROOT, 'web', 'console', 'auth_publish_ui.js'));
const CARTS = path.join(ROOT, 'console', 'carts'), OUT = path.join(ROOT, 'web', 'console', 'game_faces.js');
const ids = fs.readdirSync(CARTS).filter((f) => f.endsWith('.ember')).map((f) => f.slice(0, -6)).filter((id) => id !== 'launcher').sort();
const faces = {};
for (const id of ids) {
  const file = [path.join(CARTS, id, 'icon.bmp'), path.join(CARTS, id + '.bmp')].find((f) => fs.existsSync(f));
  const px = file && A.bmpPixels(new Uint8Array(fs.readFileSync(file)));
  if (!px) continue;
  let s = '';
  for (let i = 0; i < 576; i++) { const q = A.nearestConsoleColour(px[i * 4], px[i * 4 + 1], px[i * 4 + 2]).idx; s += q === 255 ? '.' : q.toString(16); }
  faces[id] = s;
}
const text = '/* Made by tools/build_game_faces.cjs: the 24 x 24 pictures of the games that come with the page. */\n(window.EP = window.EP || {}).GameFaces = {\n' + Object.keys(faces).map((id) => '  ' + id + ": '" + faces[id] + "'").join(',\n') + '\n};\n';
if (process.argv[2] === '--check') {
  if (!fs.existsSync(OUT) || fs.readFileSync(OUT, 'utf8') !== text) { console.error('web/console/game_faces.js is stale: node tools/build_game_faces.cjs'); process.exit(1); }
  console.log('game_faces.js is up to date (' + Object.keys(faces).length + ' pictures)');
} else { fs.writeFileSync(OUT, text); console.log('wrote ' + Object.keys(faces).length + ' pictures'); }
