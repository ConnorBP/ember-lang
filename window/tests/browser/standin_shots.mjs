// node standin_shots.mjs OUTDIR - pictures of the host with the stand-in run (not the sample game): every command, and a busy scene, at several sizes.
import path from 'node:path';
import { session } from './lib.mjs';
const out = process.argv[2]; if (!out) throw new Error('give the folder for the pictures');
const s = await session();
try {
  await s.open('/tests/browser/page.html');
  const cases = [['everything', 'everything', 320, 240, 1, { width: 320, height: 180, mode: 0 }], ['everything', 'everything', 1280, 720, 1, { width: 320, height: 180, mode: 0 }],
    ['busy', 'busy', 1280, 720, 1, { width: 320, height: 180, mode: 1 }], ['busy', 'busy', 640, 360, 2, { width: 320, height: 180, mode: 0 }]];
  for (const [name, scene, w, h, ratio, view] of cases) {
    await s.size(w, h, ratio);
    await s.ev(`T.mount(${JSON.stringify({ scene, view, sprites: 'standin' })})`);
    await s.waitFor('T.run.steps() >= 3 && T.run.drawCalls >= 3');
    await s.waitFor('(T.errors.length === 0)');
    await s.shot(path.join(out, `c_standin_${name}_${w}x${h}_r${ratio}.png`));
    console.log('shot', name, w, h, ratio, await s.ev('JSON.stringify(T.errors)'));
  }
} finally { await s.close(); }
