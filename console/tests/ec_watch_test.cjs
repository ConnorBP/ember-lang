#!/usr/bin/env node
// ec_watch_test.cjs [REPO]: the read-only export ec_watch(name) of both web modules (the plain build and the wasm2js fallback). It reads
// a scalar global (integers of every width, a bool, floats), an element name[i] and the whole of a fixed array, a growable list, a bounded
// list and a map (the same text console_run --watch prints), says "unreadable" (null) for everything else, never changes the game, and
// follows the game from tick to tick. The controls: a stale reading and a changed game would show up as failures of the same checks.
// ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');

const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const WEB = path.join(REPO, 'web', 'console');
const enc = new TextEncoder();
let fails = 0, checks = 0;
function check(c, m) { checks++; console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) fails++; }

const SRC = `
global g_i64: i64 = -5;
global g_i32: i32 = -7;
global g_u8: u8 = 200;
global g_u16: u16 = 65000;
global g_bool: bool = true;
global g_f32: f32 = 1.5f;
global g_f64: f64 = 0.25;
global g_big: i64 = 123456789012;
global g_arr: i64[4];
global g_bytes: u8[10];
global g_words: i32[3];
global g_list: i64[..];
global g_cap: i64[..4];
global g_map: map[i64]i64;
global g_ticks: i64 = 0;
@entry fn boot() -> i64 {
    g_arr[1] = 11; g_arr[3] = -33;
    for (let mut i: i64 = 0; i < 10; i += 1) { g_bytes[i] = (i * 30) as u8; }
    g_words[2] = 70000;
    for (let mut i: i64 = 0; i < 11; i += 1) { g_list.push(i * 10); }
    g_cap.push(4); g_cap.push(5);
    g_map[7] = 70; g_map[9] = 90;
    return 1;
}
@on_tick fn tick() { g_ticks += 1; g_arr[0] = g_ticks; cls(1); }
`;

async function session(file) {
  const M = await require(file)({ print() {}, printErr() {} });
  const bytes = enc.encode(SRC);
  M.HEAPU8.set(bytes, M._ec_src_buffer(bytes.length));
  const rc = M._ec_load(bytes.length, 1);
  if (rc !== 0) throw new Error('the test game does not load: ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
  const watch = (name) => {
    const b = enc.encode(name);
    const p = M._ec_watch_buffer(b.length);
    if (!p) return undefined;
    M.HEAPU8.set(b, p);
    const q = M._ec_watch(b.length);
    return q ? M.UTF8ToString(q) : null;
  };
  return { M, watch, tick: () => M._ec_tick_ex(0, 0, 0, 0, 0) };
}

async function one(label, file) {
  const s = await session(file);
  const w = s.watch;
  const eq = (name, want) => { const got = w(name); check(got === want, label + ': ' + name + ' = ' + want + (got === want ? '' : ' (got ' + got + ')')); };
  check(typeof s.M._ec_watch === 'function' && typeof s.M._ec_watch_buffer === 'function', label + ': the module exports ec_watch and ec_watch_buffer');
  // scalars
  eq('g_i64', '-5'); eq('g_i32', '-7'); eq('g_u8', '200'); eq('g_u16', '65000'); eq('g_bool', '1');
  eq('g_f32', '1.5'); eq('g_f64', '0.25'); eq('g_big', '123456789012');
  // fixed arrays: an element, the whole
  eq('g_arr[1]', '11'); eq('g_arr[3]', '-33'); eq('g_arr[0]', '0');
  eq('g_bytes[9]', String((9 * 30) & 255)); eq('g_bytes[4]', '120'); eq('g_words[2]', '70000');
  eq('g_arr', '4[0,11,0,-33]');
  eq('g_bytes', '10[0,30,60,90,120,150,180,210..]');
  // lists and maps: what console_run --watch prints
  eq('g_list', '11[0,10,20,30,40,50,60,70..]'); eq('g_list[10]', '100'); eq('g_list[11]', 'none');
  eq('g_cap', '2[4,5]'); eq('g_cap[1]', '5');
  eq('g_map', '2{7:70,9:90}'); eq('g_map[9]', '90'); eq('g_map[8]', 'none');
  // what cannot be read says so (null), and a bad request does not hurt
  for (const bad of ['no_such', 'g_arr[4]', 'g_arr[-1]', 'g_arr[x]', 'g_i64[0]', 'g_arr[', 'g_', '[1]', '', 'g_i64 ']) {
    const got = w(bad);
    check(got === null, label + ': "' + bad + '" is unreadable (got ' + got + ')');
  }
  check(w('x'.repeat(300)) === undefined, label + ': a name of 300 letters is refused at the buffer');
  // reading is live: it follows the game
  const before = w('g_ticks');
  for (let i = 0; i < 5; i++) s.tick();
  eq('g_ticks', '5'); eq('g_arr[0]', '5');
  check(before === '0', label + ': control: the same name read before the ticks said 0 (so a stale reading would fail above)');
  // reading changes nothing: the picture, the log and the next tick are the same with and without it
  const t1 = await session(file), t2 = await session(file);
  for (let i = 0; i < 20; i++) { t1.tick(); t2.tick(); for (const n of ['g_ticks', 'g_arr', 'g_list', 'g_map', 'g_big', 'g_f32']) t1.watch(n); }
  check(t1.M._ec_stat(3) === t2.M._ec_stat(3) && t1.watch('g_ticks') === t2.watch('g_ticks') && t1.watch('g_arr') === t2.watch('g_arr'), label + ': reading all the time leaves the game exactly as it was (picture hash and values equal to a game never read)');
  check(t1.M._ec_stat(1) === t2.M._ec_stat(1), label + ': reading costs the game no units');
}

(async () => {
  await one('wasm', path.join(WEB, 'ember_console.js'));
  if (!process.env.EC_WATCH_SKIP_JS) await one('wasm2js', path.join(WEB, 'ember_console_js.js'));
  console.log('ec_watch_test: ' + checks + ' checks');
  if (fails) { console.log('ec_watch_test: FAIL (' + fails + ')'); process.exit(1); }
  console.log('ec_watch_test: PASS');
})().catch((e) => { console.log('ec_watch_test: FAIL ' + (e && e.stack || e)); process.exit(1); });
