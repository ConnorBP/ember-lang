// play_sample.mjs - plays the sample in its own page with real key, mouse and wheel events. A small bot looks at the picture the game draws (as a player
// does), aims at the nearest enemy and walks away from it. Used by run.mjs for a few seconds; by itself it plays a whole game and writes the run down:
//   HS=... EW_DIST=... node window/tests/browser/play_sample.mjs window/tests/sample_run.txt [SEED] [SHOTS_FOLDER]
// That file is what Node, workerd, Chromium and the native core have to play again to the same end (T1). It has to be made anew when arena.ember changes.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { session, sleep } from './lib.mjs';

const KEY = { KeyW: ['w', 87], KeyA: ['a', 65], KeyS: ['s', 83], KeyD: ['d', 68] };
// in the page: where the lamp and the nearest enemies are on the screen, out of the draw list
const LOOK = `(() => {
  const run = sample.run, v = run.view(), pic = run.draw(255, v.width, v.height), c = document.getElementById('screen');
  const S = Math.min(c.clientWidth / v.width, c.clientHeight / v.height), X = (x) => c.clientWidth / 2 + x * S, Y = (y) => c.clientHeight / 2 + y * S;
  const f = new Float32Array(1), u = new Uint32Array(f.buffer), num = (w) => { u[0] = w; return f[0]; };
  let lamp = null; const foes = [];
  if (pic) for (let i = 0; i < pic.words.length; i += pic.words[i] >>> 8) if ((pic.words[i] & 255) === 7) {
    const id = pic.words[i + 1] & 65535, p = [X(num(pic.words[i + 2])), Y(num(pic.words[i + 3]))];
    if (id === 1) lamp = p; else if (id >= 2 && id <= 4) foes.push(p);
  }
  return { steps: run.steps(), status: run.status(), lamp, foes, done: !!window.sampleResult };
})()`;

/** s: a session with EW_DIST. Plays until `steps` steps or the end of the game; onLook(look) after every look. Gives the run written down. */
export async function playSample(s, { seed = 20261231, steps = Infinity, onLook = async () => {} } = {}) {
  await s.open('/sample/index.html?seed=' + seed);
  if (!await s.ev('sample.ready')) throw new Error('the sample did not start: ' + await s.ev("document.getElementById('failedText').textContent"));
  const at = await s.ev("(() => { const r = document.getElementById('go').getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]; })()");
  await s.mouse('mousePressed', at[0], at[1], { button: 'left', buttons: 1, clickCount: 1 });
  await s.mouse('mouseReleased', at[0], at[1], { button: 'left', buttons: 0, clickCount: 1 });
  await s.waitFor('sample.run.steps() > 0');
  const held = new Set(); let down = false, turns = 0, look;
  const keys = async (want) => {
    for (const code of Object.keys(KEY)) if (want.has(code) !== held.has(code)) { await s.key(want.has(code) ? 'rawKeyDown' : 'keyUp', code, ...KEY[code]); if (want.has(code)) held.add(code); else held.delete(code); }
  };
  for (;;) {
    look = await s.ev(LOOK);
    if (look.done || look.status !== 0 || look.steps >= steps) break;
    await onLook(look);
    if (look.lamp) {
      const [lx, ly] = look.lamp, near = look.foes.map(([x, y]) => [x, y, Math.hypot(x - lx, y - ly)]).sort((a, b) => a[2] - b[2])[0];
      const size = await s.ev('[innerWidth, innerHeight]'), want = new Set();
      if (near) {
        await s.mouse('mouseMoved', near[0], near[1], { button: down ? 'left' : 'none', buttons: down ? 1 : 0 });
        const push = [(lx - near[0]) / near[2] * 2 + (size[0] / 2 - lx) / size[0] * 5, (ly - near[1]) / near[2] * 2 + (size[1] / 2 - ly) / size[1] * 5];
        if (push[0] > 0.6) want.add('KeyD'); if (push[0] < -0.6) want.add('KeyA'); if (push[1] > 0.6) want.add('KeyS'); if (push[1] < -0.6) want.add('KeyW');
      }
      await keys(want);
      if (!down && near) { await s.mouse('mousePressed', near[0], near[1], { button: 'left', buttons: 1, clickCount: 1 }); down = true; }
      if (turns++ % 40 === 39 && near) await s.mouse('mouseWheel', near[0], near[1], { deltaX: 0, deltaY: turns % 80 < 40 ? 100 : -100, buttons: down ? 1 : 0 });
    }
    await sleep(30);
  }
  await keys(new Set()); if (down) await s.mouse('mouseReleased', 5, 5, { button: 'left', buttons: 0, clickCount: 1 });
  // (the host may play another step between the two looks; one evaluation sees one state)
  return s.ev(`(() => { const r = sample.run; return { seed: ${seed}, steps: r.steps(), status: r.status(), finishReason: r.finishReason(), stateHash: r.stateHash(), results: r.results(), log: Array.from(r.takeLog()), engine: sample.engine.hash }; })()`);
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const [out, seed = '20261231', shots = ''] = process.argv.slice(2);
  if (!out || !process.env.EW_DIST) { console.error('usage: EW_DIST=... HS=... node play_sample.mjs OUT.txt [SEED] [SHOTS_FOLDER]'); process.exit(2); }
  const s = await session({ dist: process.env.EW_DIST });
  try {
    await s.size(960, 540, 1);
    let next = 600;
    const r = await playSample(s, { seed: Number(seed), onLook: async (l) => { if (shots && l.steps >= next) { await s.shot(path.join(shots, `j_play_${next}.png`)); next += 600; } } });
    if (r.status !== 1) throw new Error('the run did not finish: status ' + r.status);
    await s.waitFor("!document.getElementById('over').classList.contains('hidden')");
    if (shots) await s.shot(path.join(shots, 'j_play_end.png'));
    const page = await s.ev('window.sampleResult');
    if (!page.replayOk) throw new Error('the page could not play its own run again');
    r.log.fill(0xee, 32, 64);        // no engine's hash: the file is for every build
    const lines = ['# A run of window/sample/arena.ember, played in its page in Chromium with real events by window/tests/browser/play_sample.mjs. Do not edit.',
      ['seed', r.seed], ['limit_steps', 3800], ['limit_work_step', 1000000], ['steps', r.steps], ['finish_reason', r.finishReason], ['state_hash', r.stateHash], ['results', r.results.join(' ')],
      ['log', Buffer.from(r.log).toString('hex')]].map((l) => (Array.isArray(l) ? l.join('\t') : l));
    fs.writeFileSync(out, lines.join('\n') + '\n');
    console.log(`${r.steps} steps, ${r.log.length} bytes, score ${r.results[0]}, ${r.stateHash}, finish ${r.finishReason}`);
  } finally { await s.close(); }
}
