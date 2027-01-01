// node window/sample/rooms.mjs - a dungeon played room by room, page and server in one program to read: three rooms of sample/rooms.ember, each with its own params, all with one
// game.wasm. The server (check_run.mjs) makes the numbers of a room and keeps them beside the seed, the page plays with them and sends the log, and the server plays the log again with
// its own numbers. What it finds (hearts left, the door taken) goes into the next room. EW_DIST: the folder of the built files (build_window_web/dist).
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { runChecker } from './check_run.mjs';

const ROOMS = {       // what the server knows of its rooms: the size, the doors (north, east, south, west: the room behind, 0 a wall), three kinds of enemies [how many, how strong, how fast], hearts, seconds
  1: { size: [480, 270], doors: [0, 2, 0, 0], foes: [[6, 2, 4], [0, 0, 0], [0, 0, 0]], food: 1, seconds: 60 },
  2: { size: [640, 360], doors: [3, 0, 0, 1], foes: [[10, 2, 4], [4, 4, 6], [0, 0, 0]], food: 2, seconds: 60 },
  3: { size: [640, 360], doors: [0, 0, 1, 0], foes: [[12, 3, 4], [5, 5, 5], [1, 40, 3]], food: 2, seconds: 90 },
};
/** The params of a room, in the order that rooms.ember reads them. carried: { hearts, weapon, damage, speed } */
export const numbersOf = (room, carried) => [...ROOMS[room].size, carried.hearts, carried.weapon, carried.damage, carried.speed, ...ROOMS[room].doors, ...ROOMS[room].foes.flat(), ROOMS[room].food, ROOMS[room].seconds];

export const LIMITS = { steps: 5500, logBytes: 65536, workStep: 1000000, workRun: 400000000 };
const CLEAR_OF = 60, FOES = [0x71819aff, 0xd4401cff, 0x8e1d19ff];       // colours of rooms.ember
/** Plays like somebody at the screen: looks at the picture, shoots at the nearest enemy, keeps away from it, and leaves by the first open door. Gives a StepInput. */
export function player(run, params, KEYS) {
  const { words } = run.draw(0, params[0], params[1]), f = new Float32Array(words.buffer, words.byteOffset, words.length), d = new DataView(words.buffer, words.byteOffset, words.byteLength), DISC = 5;
  let me = [0, 0], near = null; const foes = [];
  for (let i = 0; i < words.length; i += words[i] >>> 8) if ((words[i] & 255) === DISC) { if (FOES.includes(d.getUint32(4 * (i + 4)))) foes.push([f[i + 1], f[i + 2]]); else me = [f[i + 1], f[i + 2]]; }     // (he is drawn last)
  const far = (p) => Math.hypot(p[0] - me[0], p[1] - me[1]); for (const p of foes) if (near === null || far(p) < far(near)) near = p;
  const [w, h] = [params[0] / 2, params[1] / 2], open = params.slice(6, 10).findIndex((to) => to !== 0), door = [[0, -h], [w, 0], [0, h], [-w, 0]][open];
  const aim = near ?? door; let to = [me[0] * 0.9, me[1] * 0.9];
  if (near === null) to = (open & 1 ? Math.abs(me[1]) > 8 : Math.abs(me[0]) > 8) ? [open & 1 ? me[0] : 0, open & 1 ? 0 : me[1]] : door;
  else if (far(near) < CLEAR_OF) { const s = Math.sign(near[0] * me[1] - near[1] * me[0]) || 1; to = [2 * me[0] - near[0] - s * (me[1] - near[1]), 2 * me[1] - near[1] + s * (me[0] - near[0])]; }
  const keys = [], go = (v, less, more) => { if (v < -3) keys.push(less); else if (v > 3) keys.push(more); };
  go(to[0] - me[0], KEYS.ArrowLeft, KEYS.ArrowRight); go(to[1] - me[1], KEYS.ArrowUp, KEYS.ArrowDown);
  const inside = (v, most) => Math.round(Math.max(-most, Math.min(most, v)) * 8);
  return { keys, mouseX: inside(aim[0], w), mouseY: inside(aim[1], h), buttons: 1, mouseIn: true, focused: true };
}

/** What the page does with a ticket: starts the run with the seed and the params it was given, plays, and sends the log. */
export function playRoom(engine, { source, compiled }, { seed, params }, KEYS) {
  const run = engine.start({ source, seed, params, compiled, limits: { steps: LIMITS.steps, workStep: LIMITS.workStep } });
  while (run.status() === 0) run.step(player(run, params, KEYS));
  const out = { log: run.takeLog(), steps: run.steps(), stateHash: run.stateHash() }; run.destroy();
  return out;
}

async function main() {
  const dist = path.resolve(process.env.EW_DIST || path.join(path.dirname(fileURLToPath(import.meta.url)), '..', '..', 'build_window_web', 'dist')), load = (f) => WebAssembly.compile(fs.readFileSync(path.join(dist, f)));
  const { createEngine, KEYS } = await import(pathToFileURL(path.join(dist, 'ember_window.mjs')).href), { compileGame } = await import(pathToFileURL(path.join(dist, 'ember_window_compile.mjs')).href);
  const source = fs.readFileSync(new URL('rooms.ember', import.meta.url), 'utf8'), module = await load('ember_window.wasm');
  // once, on the developer's machine: node ember_window_compile.mjs rooms.ember game.wasm
  const compiled = await WebAssembly.compile((await compileGame({ engine: module, compiler: await load('ember_window_compile.wasm'), source })).wasm);

  let clock = 0;      // (this player is faster than the clock, so the clock of this server goes with him; a real one leaves `now` out)
  const page = await createEngine({ module }), server = runChecker({ engine: await createEngine({ module }), source, compiled, limits: LIMITS, now: () => clock });
  let room = 1; const carried = { hearts: 5, weapon: 0, damage: 1, speed: 4 };
  for (let n = 0; n < 3; n++) {
    const ticket = server.begin(numbersOf(room, carried)), played = playRoom(page, { source, compiled }, ticket, KEYS); clock += played.steps / 60 * 1000;
    const t0 = performance.now(), a = server.check(ticket.id, played.log), ms = performance.now() - t0;
    if (a.verdict !== 'counts') { console.log(`room ${room}: ${a.verdict} ${a.why ?? ''}`); process.exitCode = 1; return; }
    console.log(`room ${room} [${ticket.params.join(' ')}]: ${(a.steps / 60).toFixed(0)} s, a log of ${played.log.length} bytes, checked in ${ms.toFixed(1)} ms: ${a.score} points, ${a.results[1]} hearts, ` + (a.finishReason === 1 ? `the door to room ${a.results[2]}` : 'not left'));
    if (a.finishReason !== 1) return;
    carried.hearts = a.results[1]; carried.damage += 1; carried.weapon = 1; room = a.results[2];      // (found on the way: another weapon and more damage)
  }
}
if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) await main();
