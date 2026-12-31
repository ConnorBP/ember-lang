// The host's copy of the font (window/host/font.mjs) is the console's table (console/core/console_font.inc), and with EW_DIST also what the core gives out as
// ew_font(): the C interface has it, the Run of ember_window.d.ts does not, so the host cannot ask for it.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { FONT_3X5 } from '../../host/font.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../../..');
const ofConsole = () => { const m = /kFont3x5\[95\] = \{([\s\S]*?)\};/.exec(fs.readFileSync(path.join(root, 'console/core/console_font.inc'), 'utf8')); return m[1].replace(/\/\/.*$/gm, '').match(/0x[0-9a-fA-F]+/g).map(Number); };
async function ofCore(dist) {
  const x = (await WebAssembly.instantiate(await WebAssembly.compile(fs.readFileSync(path.join(dist, 'ember_window.wasm'))), new Proxy({}, { get: () => new Proxy({}, { get: () => () => 0 }) }))).exports;
  x._initialize(); return Array.from(new Uint16Array(x.memory.buffer, x.ew_font(), 95));
}
// a to z are drawn as A to Z (ember_window.hpp, ew_font)
const differences = (mine, theirs) => theirs.map((v, i) => [i, mine[i], v]).filter(([, a, b]) => a !== b);

export async function fontTests(s) {
  const mine = Array.from(FONT_3X5), theirs = ofConsole();
  s.eq([theirs.length, differences(mine, theirs)], [95, []], 'the font of the host is the console\'s');
  s.control(differences(mine.map((v, i) => (i === 40 ? v ^ 1 : v)), theirs), 'the font: one pixel of one letter changed');
  if (process.env.EW_DIST) s.eq(differences(mine, await ofCore(process.env.EW_DIST)), [], 'and the one ew_font() of the built module gives');
}
