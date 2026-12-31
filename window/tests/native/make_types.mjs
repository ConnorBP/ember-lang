// make_types.mjs - writes types.txt: one game per type a global can have, and the hash of its state as the second implementation
// (../contract/reference.mjs) writes it down. test_hash.cpp and wasm_check.mjs play each game and compare. Run: node make_types.mjs > types.txt
import { Hash, hashHead, ZERO } from '../contract/reference.mjs';

const enc = new TextEncoder();
const f32bits = (v) => { const d = new DataView(new ArrayBuffer(4)); d.setFloat32(0, v, true); return d.getUint32(0, true); };
// a case: name, the globals (source text), @entry body, and the function that writes what the hash must see for the globals
const cases = [];
const add = (name, globals, entry, write) => cases.push({ name, globals, entry, write });

add('ints', 'global a: i8 = -5; global b: u8 = 250; global c: i16 = -300; global d: u16 = 60000; global e: i32 = -70000; global f: u32 = 4000000000; global g: i64 = -9000000000000; global h: u64 = 18000000000000000000;', '',
  (h) => { h.int(-5, 1).int(250, 1).int(-300, 2).int(60000, 2).int(-70000, 4).int(4000000000, 4).int(-9000000000000n, 8).int(18000000000000000000n, 8); });
add('bool', 'global t: bool = true; global f: bool = false;', '', (h) => { h.int(1, 1).int(0, 1); });
add('floats', 'global a: f32 = 1.5; global b: f64 = -0.0; global c: f64 = 1e300; global d: f32 = -2.25;', '',
  (h) => { h.f32(1.5).f64(-0.0).f64(1e300).f32(-2.25); });
add('nan_inf', 'global a: f64 = 0.0; global b: f32 = 0.0; global c: f64 = 0.0; global d: f32 = 0.0; global e: f64 = 0.0;',
  'let z: f64 = 0.0; a = z / z; b = (z / z) as f32; c = 1.0 / z; d = (-1.0 / z) as f32; e = -(z / z);',
  (h) => { h.f64(NaN).f32(NaN).f64(Infinity).f32(-Infinity).f64(NaN); });
add('enum_typed', 'enum Dir : u8 { N = 0, E = 1, S = 2 }\nenum Big : i64 { Lo = -5, Hi = 7000000000 }\nglobal d: Dir = Dir::S; global b: Big = Big::Hi; global c: Dir = Dir::E;', '',
  (h) => { h.int(2, 1).int(7000000000n, 8).int(1, 1); });
add('enum_payload', 'enum Shape { Circle { r: f32 }, Rect { w: i16, h: i16 }, Empty }\nglobal a: Shape; global b: Shape; global c: Shape;', 'a = Shape::Circle { r: 2.5 }; b = Shape::Rect { w: -3, h: 9 }; c = Shape::Empty;',
  (h) => { h.int(0, 4).f32(2.5); h.int(1, 4).int(-3, 2).int(9, 2); h.int(2, 4); });
add('struct_nested', 'struct In { a: u8; b: f32; }\nstruct Out { x: i64; i: In; ok: bool; j: In; }\nglobal o: Out;', 'o.x = -1; o.i.a = 7; o.i.b = 0.5; o.ok = true; o.j.a = 255;',
  (h) => { h.int(-1, 8).int(7, 1).f32(0.5).int(1, 1).int(255, 1).f32(0); });
add('array', 'global a: i32[4]; global b: u8[3] = [1, 2, 3];', 'a[0] = 10; a[3] = -10;',
  (h) => { h.int(10, 4).int(0, 4).int(0, 4).int(-10, 4); h.int(1, 1).int(2, 1).int(3, 1); });
add('array_2d', 'global g: i16[2][3];', 'for (let mut i: i64 = 0; i < 3; i += 1) { for (let mut j: i64 = 0; j < 2; j += 1) { g[i][j] = (i * 10 + j) as i16; } }',
  (h) => { for (let i = 0; i < 3; i++) for (let j = 0; j < 2; j++) h.int(i * 10 + j, 2); });
add('array_of_structs', 'struct P { x: i32; y: u8; }\nglobal ps: P[3];', 'ps[0].x = 1; ps[1].y = 2; ps[2].x = -3; ps[2].y = 4;',
  (h) => { h.int(1, 4).int(0, 1).int(0, 4).int(2, 1).int(-3, 4).int(4, 1); });
add('list', 'global xs: i64[..]; global empty: i32[..];', 'push(xs, 5); push(xs, -6); push(xs, 7); remove(xs, 1);',
  (h) => { h.int(2, 8).int(5, 8).int(7, 8); h.int(0, 8); });
add('list_of_structs', 'struct P { x: i32; ok: bool; }\nglobal ps: P[..];', 'push(ps, P { x: 1, ok: true }); push(ps, P { x: 2, ok: false });',
  (h) => { h.int(2, 8).int(1, 4).int(1, 1).int(2, 4).int(0, 1); });
add('list_bounded', 'global b: u16[..8]; global e: u16[..8];', 'push(b, 9); push(b, 65535);',
  (h) => { /* a struct: the length, then the whole array of its capacity */ h.int(2, 8).int(9, 2).int(65535, 2); for (let i = 2; i < 8; i++) h.int(0, 2); h.int(0, 8); for (let i = 0; i < 8; i++) h.int(0, 2); });
add('map_int', 'global m: map[i64]i64;', 'm[5] = 50; m[-1] = 10; m[5] = 51;',
  (h) => { /* the order of the map is its own: keys in the order they were put */ h.int(2, 8).int(5, 8).int(51, 8).int(-1, 8).int(10, 8); });
add('map_struct_value', 'struct V { a: i32; b: f32; }\nglobal m: map[u8]V;', 'm[3] = V { a: 4, b: 1.5 };',
  (h) => { h.int(1, 8).int(3, 1).int(4, 4).f32(1.5); });
add('map_text_key', 'global m: map[string]i64;', 'm["hello"] = 1; m["a"] = 2; m[""] = 3;',
  (h) => { h.int(3, 8); for (const [k, v] of [['hello', 1], ['a', 2], ['', 3]]) { const b = enc.encode(k); h.int(b.length, 8).bytes(b).int(v, 8); } });
add('map_text_value', 'global m: map[i64]string;', 'm[1] = "one"; m[2] = "";',
  (h) => { h.int(2, 8); for (const [k, v] of [[1, 'one'], [2, '']]) { const b = enc.encode(v); h.int(k, 8).int(b.length, 8).bytes(b); } });
add('slice_top', 'global buf: u8[8]; global s: u8[];', 'buf[0] = 9; buf[7] = 8; s = buf[2..6];',
  (h) => { /* the place is relative to the block: buf is at 0, 8 bytes */ h.int(9, 1); for (let i = 1; i < 7; i++) h.int(0, 1); h.int(8, 1); h.int(2, 8).int(4, 8); for (let i = 2; i < 6; i++) h.int(0, 1); });
add('fn_handle', 'fn a() {}\nfn b() {}\nglobal f: fn() -> void; global g: fn() -> void;', 'f = &a; g = &b;', null);
add('list_in_struct', 'struct Bag { n: i32; items: i64[..]; }\nglobal bag: Bag; global bags: Bag[2];', 'bag.n = 3; push(bag.items, 11); push(bags[1].items, 22); push(bags[1].items, 23); bags[0].n = 1;',
  (h) => { h.int(3, 4).int(1, 8).int(11, 8); h.int(1, 4).int(0, 8); h.int(0, 4).int(2, 8).int(22, 8).int(23, 8); });

const out = [];
for (const c of cases) {
  if (!c.write) continue;                      // fn_handle: its value is an address, so the table has no hash for it; test_hash.cpp looks at it itself
  const seed = 1, steps = 1;
  const h = hashHead({ step: steps, finished: false, finishReason: 0, random: BigInt(seed), results: [], view: [640, 360, 0], input: ZERO });
  // the globals: the count first. Count lines are the declared globals (no consts).
  const n = (c.globals.match(/\bglobal\b/g) || []).length;
  h.int(n, 4);
  c.write(h);
  const src = `${c.globals}\n@entry fn e() { ${c.entry} }\n@on_step fn s() { }\n`;
  out.push([c.name, seed, steps, h.text(), src.replace(/\n/g, '\\n')].join('\t'));
}
process.stdout.write(out.join('\n') + '\n');
