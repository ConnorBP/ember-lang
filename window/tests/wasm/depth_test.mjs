// T7, the greatest depth (512 calls inside calls): five kinds of recursion end in a trap of the game, never in a stop of the engine, with half of Node's stack and
// only the optimised code (--stack-size=500 --no-liftoff). An older V8 (Node 20: 11.3) takes 1.2 KB for a level where 12.4 takes 0.8: 512 levels need 652 KB of
// its 984, so it gets 700 here. Control, and T12 with the real module: with a stack much smaller than that the engine is stopped, and
// the loader says so and goes on with a new instance.
import path from 'node:path';
import { execFileSync } from 'node:child_process';
import { WINDOW, api } from './data.mjs';

const HALF = Number(process.versions.v8.split('.')[0]) < 12 ? 700 : 500;     // KB
const child = (stack, depth) => JSON.parse(execFileSync(process.execPath, ['--no-liftoff', '--stack-size=' + stack, path.join(WINDOW, 'tests/wasm/depth_child.mjs'), String(depth)], { encoding: 'utf8', maxBuffer: 1 << 24 }));
export async function depthTests(s) {
  const most = api.MOST_LIMITS.depth, r = child(HALF, most);
  s.eq(Object.keys(r).length, 5, 'five kinds of recursion');
  for (const [kind, v] of Object.entries(r)) s.ok(/^401 .*(depth|deep|recurs)/i.test(v.first) && v.replay === 'TRAP' && v.next === 7, `T7 depth ${most} in ${HALF} KB of stack, ${kind}: a trap of the game`, JSON.stringify(v));
  const small = child(180, most);
  s.control(Object.entries(small).filter(([, v]) => v.first === 'crash').map(([k]) => k), 'T7 with a stack too small for 512 calls the engine is stopped');
  s.eq(Object.entries(small).filter(([, v]) => v.first === 'crash' && (v.replay !== 'ENGINE_STOPPED' || v.next !== 7)), [], 'T12 a real stop of the engine: step throws crash, replay answers ENGINE_STOPPED, the next game plays');
}
